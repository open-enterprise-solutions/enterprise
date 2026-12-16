#include "core/spreadsheet/spreadsheetObject.h"
#include "core/spreadsheet/sheetFormat.h"   // a table that came from somewhere else (Excel today)
#include "core/localization/localization.h"   // ibLocalization — a caption, a template, a value in the language asked for

#include <limits>   // an axis an area does not narrow (TakeDrawings)

#define spreadsheetNotify \
	for (auto notify : m_spreadsheetNotifiers) notify

#pragma region __notifier_h__

void ibSpreadsheetObject::ClearSpreadsheet(int count)
{
	spreadsheetNotify->ClearSpreadsheet();
	m_spreadsheetDesc.ClearSpreadsheet(count);
}

void ibSpreadsheetObject::EnableEditing(bool edit)
{
	spreadsheetNotify->EnableEditing(edit);
	m_editable = edit;
}

void ibSpreadsheetObject::EnableGridLines(bool enable)
{
	spreadsheetNotify->EnableGridLines(enable);
	m_gridLines = enable;
}

void ibSpreadsheetObject::EnableHeaders(bool enable)
{
	spreadsheetNotify->EnableHeaders(enable);
	m_headers = enable;
}

void ibSpreadsheetObject::SetLangCode(const ibString& strLangCode)
{
	spreadsheetNotify->SetLangCode(strLangCode);
	m_docLangCode = strLangCode;
}

//area 
namespace {

// ⭐ AN AREA TAKES THE DRAWINGS WHOSE TOP LEFT CORNER STANDS IN IT, whole and moved with it to its origin — a drawing that
// runs on past the area's edge runs on past it where the area is put, as it did in the template. The rows and columns
// are inclusive; an axis the area does not narrow is asked with its whole range and the origin 0.
void TakeDrawings(const ibSpreadsheetDescription& from, ibSpreadsheetDescription& into,
	int firstRow, int lastRow, int firstCol, int lastCol, int originRow, int originCol)
{
	for (int idx = 0; idx < from.GetDrawingCount(); idx++) {
		const ibSpreadsheetDrawingDescription* drawing = from.GetDrawingByIdx(idx);
		if (drawing->m_from.m_row < firstRow || drawing->m_from.m_row > lastRow
			|| drawing->m_from.m_col < firstCol || drawing->m_from.m_col > lastCol)
			continue;
		ibSpreadsheetDrawingDescription taken(*drawing);
		taken.Move(-originRow, -originCol);
		into.AddDrawing(taken);
	}
}

constexpr int kWholeAxis = std::numeric_limits<int>::max();

} // namespace

ibSpreadsheetDescription ibSpreadsheetObject::GetArea(int rowLeft, int rowRight, int colTop, int colBottom)
{
	ibSpreadsheetDescription spreadsheetDesc;

	// ⭐ THE SAME RULE AS GetAreaByName BELOW, and for the same reason: the free side of a
	// half-specified range is bounded by the sheet's CONTENT, never by its page breaks. See the
	// long note there — this is the coordinate-taking twin of that function and carried the same
	// defect, so both are fixed together rather than one being left to be found again.
	const int lastRow = std::max(0, m_spreadsheetDesc.GetNumberRows() - 1);
	const int lastCol = std::max(0, m_spreadsheetDesc.GetNumberCols() - 1);

	if (rowLeft >= 0 && colTop >= 0 && rowRight > 0 && colBottom > 0) {
		for (int row = rowLeft; row < rowRight; row++) {
			for (int col = colTop; col < colBottom; col++) {
				spreadsheetDesc.GetOrCreateCell(row - rowLeft, col - colTop, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		// A height only where the row has one — a row without keeps its automatic height (HasRowSize).
		for (int row = rowLeft; row < rowRight; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row - rowLeft, m_spreadsheetDesc.GetRowSize(row));

		for (int col = colTop; col < colBottom; col++)
			spreadsheetDesc.SetColSize(col - colTop, m_spreadsheetDesc.GetColSize(col));

		// ⚠ THE FRAGMENT'S OWN LAST INDEX — subtracted the right way round, and −1 because this
		// function's range is EXCLUSIVE (`row < rowRight`) while the marker is an index.
		// It used to read `rowLeft - rowRight`, which is NEGATIVE whenever the range is non-empty:
		// the fragment shipped with a stored break at, say, −3. Inert for pagination, since no loop
		// counter matches a negative, but it made GetMaxRowBrake() answer a negative number, kept
		// IsEmptySpreadsheet() from ever being true for such a fragment, and was serialised.
		// GetAreaByName states the same fact correctly (`m_end - m_start`), so the two halves of
		// one file disagreed.
		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, rowLeft, rowRight - 1, colTop, colBottom - 1, rowLeft, colTop);
		spreadsheetDesc.SetRowBrake(std::max(0, rowRight - rowLeft - 1));
		spreadsheetDesc.SetColBrake(std::max(0, colBottom - colTop - 1));
	}
	else if (rowLeft >= 0 && colTop < 0 && rowRight > 0 && colBottom < 0)
	{
		// Rows given, columns not: the whole width of what is written.
		for (int row = rowLeft; row < rowRight; row++) {
			for (int col = 0; col <= lastCol; col++) {
				// ⚠ NOT `col - colTop`. colTop is the ABSENCE marker (-1) on this branch, so
				// subtracting it shifted every cell one column to the right — a sentinel used as
				// an origin. The origin is 0 here, because the columns were not narrowed.
				spreadsheetDesc.GetOrCreateCell(row - rowLeft, col, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		for (int row = rowLeft; row < rowRight; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row - rowLeft, m_spreadsheetDesc.GetRowSize(row));

		for (int col = 0; col <= lastCol; col++)
			spreadsheetDesc.SetColSize(col, m_spreadsheetDesc.GetColSize(col));

		// Its own last row (exclusive range → −1); the column side is the sheet's, unnarrowed.
		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, rowLeft, rowRight - 1, 0, kWholeAxis, rowLeft, 0);
		spreadsheetDesc.SetRowBrake(std::max(0, rowRight - rowLeft - 1));
		spreadsheetDesc.SetColBrake(lastCol);
	}
	else if (rowLeft < 0 && colTop >= 0 && rowRight < 0 && colBottom > 0) {
		// Columns given, rows not: the whole height of what is written.
		for (int row = 0; row <= lastRow; row++) {
			for (int col = colTop; col < colBottom; col++) {
				// ⚠ NOT `row - rowLeft` — rowLeft is the absence marker here, same trap, other axis.
				spreadsheetDesc.GetOrCreateCell(row, col - colTop, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		for (int row = 0; row <= lastRow; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row, m_spreadsheetDesc.GetRowSize(row));

		for (int col = colTop; col < colBottom; col++)
			spreadsheetDesc.SetColSize(col - colTop, m_spreadsheetDesc.GetColSize(col));

		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, 0, kWholeAxis, colTop, colBottom - 1, 0, colTop);
		spreadsheetDesc.SetRowBrake(lastRow);
		spreadsheetDesc.SetColBrake(std::max(0, colBottom - colTop - 1));
	}

	return spreadsheetDesc;
}

ibSpreadsheetDescription ibSpreadsheetObject::GetAreaByName(const ibString& strAreaLeftName, const ibString& strAreaTopName)
{
	const ibSpreadsheetAreaDescription* r = m_spreadsheetDesc.GetRowAreaByName(strAreaLeftName);
	const ibSpreadsheetAreaDescription* c = m_spreadsheetDesc.GetColAreaByName(strAreaTopName);

	ibSpreadsheetDescription spreadsheetDesc;

	// ⭐ HOW WIDE (AND HOW TALL) THE SHEET IS — asked of its CONTENT, not of its page breaks.
	//
	// The two asymmetric branches below used to bound the free side by GetMaxColBrake() /
	// GetMaxRowBrake(), which is the position of the last PAGE BREAK and returns 0 when the sheet
	// declares none. A break says where the PAPER ends; it knows nothing about how many columns
	// were written. So a template built without one yielded areas exactly ONE column wide, and
	// since every cell of a printed form lives to the right of column 0, every area came out
	// structurally right and completely empty — the correct number of rows, no content.
	//
	// The giveaway was that the receiving side already measures the other way: PutArea walks
	// doc->GetNumberCols(), the real extent. One width, two roads, disagreeing at the ends of a
	// single operation. (2026-08-31, an empty print form.)
	const int lastRow = std::max(0, m_spreadsheetDesc.GetNumberRows() - 1);
	const int lastCol = std::max(0, m_spreadsheetDesc.GetNumberCols() - 1);

	if (r != nullptr && c != nullptr) {
		for (int row = r->m_start; row <= (int)r->m_end; row++) {
			for (int col = c->m_start; col <= (int)c->m_end; col++) {
				spreadsheetDesc.GetOrCreateCell(row - r->m_start, col - c->m_start, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		// A height only where the row has one — see GetArea.
		for (int row = r->m_start; row <= (int)r->m_end; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row - r->m_start, m_spreadsheetDesc.GetRowSize(row));

		for (int col = c->m_start; col <= (int)c->m_end; col++)
			spreadsheetDesc.SetColSize(col - c->m_start, m_spreadsheetDesc.GetColSize(col));

		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, r->m_start, r->m_end, c->m_start, c->m_end, r->m_start, c->m_start);
		spreadsheetDesc.SetRowBrake(r->m_end - r->m_start);
		spreadsheetDesc.SetColBrake(c->m_end - c->m_start);
	}
	else if (r != nullptr) {
		// A ROW AREA IS AS WIDE AS THE SHEET. Nothing bounds it on the free side but the content.
		for (int row = r->m_start; row <= (int)r->m_end; row++) {
			for (int col = 0; col <= lastCol; col++) {
				spreadsheetDesc.GetOrCreateCell(row - r->m_start, col, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		for (int row = r->m_start; row <= (int)r->m_end; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row - r->m_start, m_spreadsheetDesc.GetRowSize(row));

		for (int col = 0; col <= lastCol; col++)
			spreadsheetDesc.SetColSize(col, m_spreadsheetDesc.GetColSize(col));

		// The fragment's own edges, the way the symmetric branch above states them — its last row
		// and its last column. Passing the SOURCE's break through put the mark at column 0 on a
		// sheet that declared none, which is a page break drawn before the first column.
		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, r->m_start, r->m_end, 0, kWholeAxis, r->m_start, 0);
		spreadsheetDesc.SetRowBrake(r->m_end - r->m_start);
		spreadsheetDesc.SetColBrake(lastCol);
	}
	else if (c != nullptr) {
		// …and a COLUMN area is as tall as the sheet. Same rule, other axis.
		for (int row = 0; row <= lastRow; row++) {
			for (int col = c->m_start; col <= (int)c->m_end; col++) {
				spreadsheetDesc.GetOrCreateCell(row, col - c->m_start, m_spreadsheetDesc.GetCell(row, col));
			}
		}

		for (int row = 0; row <= lastRow; row++)
			if (m_spreadsheetDesc.HasRowSize(row))
				spreadsheetDesc.SetRowSize(row, m_spreadsheetDesc.GetRowSize(row));

		for (int col = c->m_start; col <= (int)c->m_end; col++)
			spreadsheetDesc.SetColSize(col - c->m_start, m_spreadsheetDesc.GetColSize(col));

		TakeDrawings(m_spreadsheetDesc, spreadsheetDesc, 0, kWholeAxis, c->m_start, c->m_end, 0, c->m_start);
		spreadsheetDesc.SetRowBrake(lastRow);
		spreadsheetDesc.SetColBrake(c->m_end - c->m_start);
	}

	return spreadsheetDesc;
}

namespace {

// ⭐ ACROSS SELECTION, as the reference lays it out: a cell that says so is aligned across the run of cells around it
// that say the same, not across itself. The run is a fact of the WHOLE row, and a row is whole only where an area lands
// on the sheet — a print puts a heading's first columns, the optional ones and the last ones side by side, and only
// then is the heading's run there. So it is laid out here, each time rows are put, and stated with what every reader of a
// sheet already draws: the run becomes one merged cell holding the text, aligned as the text was. The screen, the
// printout, the PDF and Excel then show it without knowing the rule.
//
// A run: the cells side by side that say so, each a unit — a cell of its own, or a merge one row high that says so.
// A merge is a unit because a row is put more than once: its first piece lands in a sheet of its own and is laid out
// there, then the row lands in the document, and the run laid out in the piece is one unit of the longer one (were it
// left as it is, the heading would stay over the first piece's columns). In a run with several texts each takes the
// empty units nearer to it, an even split to the left one. A piece is merged only when it looks like one cell
// already — no rule between its units, the same fill and the same rules above and below as its text — else it stays
// as it is, the text in its own unit.
void SpanAcrossSelection(ibSpreadsheetObject& sheet, int firstRow, int lastRow)
{
	const ibSpreadsheetDescription& desc = sheet.GetSpreadsheetDesc();
	const int numberCols = desc.GetNumberCols();

	// the columns the unit at (row, col) goes across; 0 — not one: no flag, covered by another, more than a row high
	const auto unitWidth = [&desc](int row, int col) {
		const ibSpreadsheetCellDescription* cell = desc.GetCell(row, col);
		return cell != nullptr && cell->m_acrossSelection && cell->m_row_size == 1 && cell->m_col_size >= 1
			? cell->m_col_size : 0;
	};

	for (int row = firstRow; row <= lastRow; row++) {
		for (int start = 0; start < numberCols; ) {
			if (unitWidth(row, start) == 0) {
				start++;
				continue;
			}

			// the run's units by the column each starts at, the one past the last for its end
			std::vector<int> units;
			int end = start;
			for (int width = unitWidth(row, end); width != 0; width = end < numberCols ? unitWidth(row, end) : 0) {
				units.push_back(end);
				end += width;
			}
			units.push_back(end);

			std::vector<size_t> texts;
			for (size_t unit = 0; unit + 1 < units.size(); unit++)
				if (!desc.GetCell(row, units[unit])->m_value.IsEmpty())
					texts.push_back(unit);

			for (size_t idx = 0; idx < texts.size(); idx++) {
				const size_t text = texts[idx];
				const size_t first = idx == 0 ? 0 : texts[idx - 1] + (text - texts[idx - 1]) / 2 + 1;
				const size_t last = idx + 1 == texts.size() ? units.size() - 2 : text + (texts[idx + 1] - text) / 2;
				if (first == last)
					continue;

				const ibSpreadsheetCellDescription& owner = *desc.GetCell(row, units[text]);
				bool oneCell = true;
				for (size_t unit = first; unit <= last && oneCell; unit++) {
					const ibSpreadsheetCellDescription& cell = *desc.GetCell(row, units[unit]);
					oneCell = cell.m_backgroundColour == owner.m_backgroundColour
						&& cell.m_borderAt[2] == owner.m_borderAt[2] && cell.m_borderAt[3] == owner.m_borderAt[3]
						&& (unit == last || (cell.m_borderAt[1].m_style == ibPenStyle_Transparent
							&& desc.GetCell(row, units[unit + 1])->m_borderAt[0].m_style == ibPenStyle_Transparent));
				}
				if (!oneCell)
					continue;

				// the text to the piece's first column, with the rules of the piece's two ends
				ibSpreadsheetCellDescription merged(owner);
				merged.m_borderAt[0] = desc.GetCell(row, units[first])->m_borderAt[0];
				merged.m_borderAt[1] = desc.GetCell(row, units[last])->m_borderAt[1];
				ibSpreadsheetCellDescription emptied(owner);
				emptied.m_value = ibString();
				emptied.m_detailsParameter = ibString();

				// a merge inside the piece gives its columns back before the piece takes them
				for (size_t unit = first + 1; unit <= last; unit++)
					if (units[unit + 1] - units[unit] > 1)
						sheet.SetCellSize(row, units[unit], 1, 1);
				if (text != first)
					sheet.SetCell(row, units[text], emptied);
				sheet.SetCell(row, units[first], merged);
				sheet.SetCellSize(row, units[first], 1, units[last + 1] - units[first]);
			}
			start = end;
		}
	}
}

} // namespace

void ibSpreadsheetObject::PutArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel,
	const ibString& strReaderLangCode)
{
	const int maxRowBrake = GetNumberRows();
	const int maxColBrake = GetNumberCols();

	// 🛑 A DOCUMENT THAT NAMES NO LANGUAGE READ IN NONE — every user got the language written first, unless a script
	// had set LanguageCode (#680). The order now: this document's, else the area's own, else its reader's.
	const ibString& strLangCode = !m_docLangCode.IsEmpty() ? m_docLangCode
		: !doc->m_docLangCode.IsEmpty() ? doc->m_docLangCode : strReaderLangCode;

	spreadsheetNotify->PutArea(doc, groupLevel);

	for (int row = 0; row < doc->GetNumberRows(); row++) {
		for (int col = 0; col < doc->GetNumberCols(); col++) {

			ibSpreadsheetCellDescription* cell =
				m_spreadsheetDesc.GetOrCreateCell(maxRowBrake + row, col, doc->GetSpreadsheetDesc().GetCell(row, col));

			// ⭐⭐ WHAT LANDS IS THE TEXT, in THIS document's language. The template keeps every language
			// and its fill instructions; the document it is put into keeps what they came to — a caption
			// included, which used to arrive as it was written down, every language at once, and was
			// printed that way. Rendered once here, so the grid, the printout, a script and an export all
			// read the same text and none of them has to take a stored form apart.
			cell->m_value = doc->ComputeStringValueFromParameters(cell->m_value, cell->m_fillSetType, strLangCode);
			cell->m_fillSetType = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;

			const ibString& detailsParameter =
				cell->m_detailsParameter;

			if (!detailsParameter.IsEmpty()) {

				// 🛑 SEPARATED, so the name is one per cell. Glued without anything between them, `Cell_1` at
				// row 121 column 1 and `Cell_11` at row 2 column 11 both came out `Cell_11211`: past ten
				// columns and a hundred rows one cell's details replaced another's (found 2026-09-12).
				ibString detailsComputeParameter;
				detailsComputeParameter << detailsParameter << ibT('_') << maxRowBrake + row << ibT('_') << col;

				SetParameter(detailsComputeParameter, doc->GetParameter(detailsParameter));
				cell->m_detailsParameter = detailsComputeParameter;
			}
		}
	}

	// A height only where the area's row has one — a row without keeps its automatic height (HasRowSize).
	for (int row = 0; row < doc->GetNumberRows(); row++)
		if (doc->GetSpreadsheetDesc().HasRowSize(row))
			SetRowSize(maxRowBrake + row, doc->GetRowSize(row));

	for (int col = 0; col < doc->GetNumberCols(); col++)
		SetColSize(col, doc->GetColSize(col));

	// …and its drawings, as far down as its cells went
	for (int idx = 0; idx < doc->GetSpreadsheetDesc().GetDrawingCount(); idx++) {
		ibSpreadsheetDrawingDescription drawing(*doc->GetSpreadsheetDesc().GetDrawingByIdx(idx));
		drawing.Move(maxRowBrake, 0);
		AddDrawing(drawing);
	}

	// ⭐ A PAGE BREAK ASKED WHERE THIS AREA STARTS STAYS ONE: PutHorizontalPageBreak stood the sheet's end on this row,
	// and the end moves on past it now (valueSpreadsheet.cpp)
	const bool rowPage = maxRowBrake > 0 && IsRowBrake(maxRowBrake);
	const bool colPage = maxColBrake > 0 && IsColBrake(maxColBrake);

	SetRowBrake(maxRowBrake + doc->GetNumberRows() - 1);
	if (rowPage) AddRowBrake(maxRowBrake);

	// an area put below starts at the first column, so a wider one ends at its own last — it was put past the
	// columns already there, as if it had been joined
	if (maxColBrake < doc->GetNumberCols()) {
		SetColBrake(doc->GetNumberCols() - 1);
		if (colPage) AddColBrake(maxColBrake);
	}

	if (groupLevel > 0 && doc->GetNumberRows() > 0) {
		m_spreadsheetDesc.AddRowGroup(
			maxRowBrake, maxRowBrake + doc->GetNumberRows() - 1, groupLevel);
	}

	// the rows put are whole now — a cell aligned across selection finds its run among them
	SpanAcrossSelection(*this, maxRowBrake, maxRowBrake + doc->GetNumberRows() - 1);
}

void ibSpreadsheetObject::JoinArea(const std::shared_ptr<ibSpreadsheetObject>& doc, unsigned int groupLevel,
	const ibString& strReaderLangCode)
{
	const int maxRowBrake = GetNumberRows();
	const int maxColBrake = GetNumberCols();

	// …in this document's language, else the area's, else its reader's — see PutArea
	const ibString& strLangCode = !m_docLangCode.IsEmpty() ? m_docLangCode
		: !doc->m_docLangCode.IsEmpty() ? doc->m_docLangCode : strReaderLangCode;

	spreadsheetNotify->JoinArea(doc, groupLevel);

	for (int col = 0; col < doc->GetNumberCols(); col++) {
		for (int row = 0; row < doc->GetNumberRows(); row++) {

			ibSpreadsheetCellDescription* cell =
				m_spreadsheetDesc.GetOrCreateCell(row, maxColBrake + col, doc->GetSpreadsheetDesc().GetCell(row, col));

			// what lands is the text, in this document's language — see PutArea
			cell->m_value = doc->ComputeStringValueFromParameters(cell->m_value, cell->m_fillSetType, strLangCode);
			cell->m_fillSetType = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;

			const ibString& detailsParameter =
				cell->m_detailsParameter;

			if (!detailsParameter.IsEmpty()) {

				ibString detailsComputeParameter;   // separated, one name per cell — see PutArea
				detailsComputeParameter << detailsParameter << ibT('_') << row << ibT('_') << maxColBrake + col;

				SetParameter(detailsComputeParameter, doc->GetParameter(detailsParameter));
				cell->m_detailsParameter = detailsComputeParameter;
			}
		}
	}

	// a height only where the area's row has one — see PutArea
	for (int row = 0; row < doc->GetNumberRows(); row++)
		if (doc->GetSpreadsheetDesc().HasRowSize(row))
			SetRowSize(row, doc->GetRowSize(row));

	for (int col = 0; col < doc->GetNumberCols(); col++)
		SetColSize(maxColBrake + col, doc->GetColSize(col));

	// …and its drawings, as far right as its cells went
	for (int idx = 0; idx < doc->GetSpreadsheetDesc().GetDrawingCount(); idx++) {
		ibSpreadsheetDrawingDescription drawing(*doc->GetSpreadsheetDesc().GetDrawingByIdx(idx));
		drawing.Move(0, maxColBrake);
		AddDrawing(drawing);
	}

	// a page break asked where this area starts stays one — see PutArea
	const bool rowPage = maxRowBrake > 0 && IsRowBrake(maxRowBrake);
	const bool colPage = maxColBrake > 0 && IsColBrake(maxColBrake);

	if (maxRowBrake < doc->GetNumberRows()) {   // …and one joined from the first row ends at its own last — see PutArea
		SetRowBrake(doc->GetNumberRows() - 1);
		if (rowPage) AddRowBrake(maxRowBrake);
	}

	SetColBrake(maxColBrake + doc->GetNumberCols() - 1);
	if (colPage) AddColBrake(maxColBrake);

	if (groupLevel > 0 && doc->GetNumberCols() > 0) {
		m_spreadsheetDesc.AddColGroup(
			maxColBrake, maxColBrake + doc->GetNumberCols() - 1, groupLevel);
	}
}

// ----- block-style grouping ---------------------------------------------

void ibSpreadsheetObject::BeginRowGroup()
{
	m_rowGroupStack.push_back(GetNumberRows());
}

void ibSpreadsheetObject::EndRowGroup()
{
	if (m_rowGroupStack.empty()) return;
	const int start = m_rowGroupStack.back();
	m_rowGroupStack.pop_back();
	const int end = GetNumberRows() - 1;
	if (end < start) return;
	// Depth after the pop gives the outer nesting count, so the group we're
	// closing is one level deeper — matches the "outer level 1, inner level 2"
	// convention the user expects.
	const unsigned int level = (unsigned int)m_rowGroupStack.size() + 1;
	m_spreadsheetDesc.AddRowGroup((unsigned)start, (unsigned)end, level);
	spreadsheetNotify->RowAreaAdded((unsigned)start, (unsigned)end, level);
}

void ibSpreadsheetObject::BeginColGroup()
{
	m_colGroupStack.push_back(GetNumberCols());
}

void ibSpreadsheetObject::EndColGroup()
{
	if (m_colGroupStack.empty()) return;
	const int start = m_colGroupStack.back();
	m_colGroupStack.pop_back();
	const int end = GetNumberCols() - 1;
	if (end < start) return;
	const unsigned int level = (unsigned int)m_colGroupStack.size() + 1;
	m_spreadsheetDesc.AddColGroup((unsigned)start, (unsigned)end, level);
	spreadsheetNotify->ColAreaAdded((unsigned)start, (unsigned)end, level);
}

//size 
void ibSpreadsheetObject::SetRowSize(int row, int height)
{
	spreadsheetNotify->SetRowSize(row, height);
	m_spreadsheetDesc.SetRowSize(row, height);
}

void ibSpreadsheetObject::SetColSize(int col, int width)
{
	spreadsheetNotify->SetColSize(col, width);
	m_spreadsheetDesc.SetColSize(col, width);
}

//freeze 
void ibSpreadsheetObject::SetRowFreeze(int row)
{
	spreadsheetNotify->SetRowFreeze(row);
	m_spreadsheetDesc.SetRowFreeze(row);
}

void ibSpreadsheetObject::SetColFreeze(int col)
{
	spreadsheetNotify->SetColFreeze(col);
	m_spreadsheetDesc.SetColFreeze(col);
}

// ------ row and col formatting
//

void ibSpreadsheetObject::SetCellBackgroundColour(int row, int col, const ibColour& colour)
{
	spreadsheetNotify->SetCellBackgroundColour(row, col, colour);
	m_spreadsheetDesc.SetCellBackgroundColour(row, col, colour);
}

void ibSpreadsheetObject::SetCellTextColour(int row, int col, const ibColour& colour)
{
	spreadsheetNotify->SetCellTextColour(row, col, colour);
	m_spreadsheetDesc.SetCellTextColour(row, col, colour);
}

void ibSpreadsheetObject::SetCellTextOrient(int row, int col, const int orient)
{
	spreadsheetNotify->SetCellTextOrient(row, col, orient);
	m_spreadsheetDesc.SetCellTextOrient(row, col, orient);
}

void ibSpreadsheetObject::SetCellFont(int row, int col, const ibFont& font)
{
	spreadsheetNotify->SetCellFont(row, col, font);
	m_spreadsheetDesc.SetCellFont(row, col, font);
}

void ibSpreadsheetObject::SetCellAlignment(int row, int col, const int horiz, const int vert)
{
	spreadsheetNotify->SetCellAlignment(row, col, horiz, vert);
	m_spreadsheetDesc.SetCellAlignment(row, col, horiz, vert);
}

void ibSpreadsheetObject::SetCellBorderLeft(int row, int col, const ibSpreadsheetBorderDescription& desc)
{
	spreadsheetNotify->SetCellBorderLeft(row, col, desc);
	m_spreadsheetDesc.SetCellBorderLeft(row, col, desc);
}

void ibSpreadsheetObject::SetCellBorderRight(int row, int col, const ibSpreadsheetBorderDescription& desc)
{
	spreadsheetNotify->SetCellBorderRight(row, col, desc);
	m_spreadsheetDesc.SetCellBorderRight(row, col, desc);
}

void ibSpreadsheetObject::SetCellBorderTop(int row, int col, const ibSpreadsheetBorderDescription& desc)
{
	spreadsheetNotify->SetCellBorderTop(row, col, desc);
	m_spreadsheetDesc.SetCellBorderTop(row, col, desc);
}

void ibSpreadsheetObject::SetCellBorderBottom(int row, int col, const ibSpreadsheetBorderDescription& desc)
{
	spreadsheetNotify->SetCellBorderBottom(row, col, desc);
	m_spreadsheetDesc.SetCellBorderBottom(row, col, desc);
}

void ibSpreadsheetObject::SetCell(int row, int col, const ibSpreadsheetCellDescription& desc)
{
	// The listeners in the single setters' order, so a view sees what it would have seen (the details name
	// is not announced — SetCellDetailsParameter does not announce it either).
	// ⚠ ASKED ONCE WHETHER ANYBODY LISTENS: a document composed from code has no view at all, and each
	// announcement walked the empty list anyway — a pair of iterators made and dropped under a checked
	// build's global lock, for every cell of a 400-thousand-cell sheet.
	if (!m_spreadsheetNotifiers.empty()) {
		spreadsheetNotify->SetCellValue(row, col, desc.m_value);
		spreadsheetNotify->SetCellAlignment(row, col, desc.m_alignHorz, desc.m_alignVert);
		spreadsheetNotify->SetCellBackgroundColour(row, col, desc.m_backgroundColour);
		spreadsheetNotify->SetCellTextColour(row, col, desc.m_textColour);
		spreadsheetNotify->SetCellTextOrient(row, col, desc.m_textOrient);
		spreadsheetNotify->SetCellFont(row, col, desc.m_font);
		spreadsheetNotify->SetCellBorderLeft(row, col, desc.m_borderAt[0]);
		spreadsheetNotify->SetCellBorderRight(row, col, desc.m_borderAt[1]);
		spreadsheetNotify->SetCellBorderTop(row, col, desc.m_borderAt[2]);
		spreadsheetNotify->SetCellBorderBottom(row, col, desc.m_borderAt[3]);
		spreadsheetNotify->SetCellFitMode(row, col, desc.m_fitMode);
		spreadsheetNotify->SetCellReadOnly(row, col, desc.m_isReadOnly);
	}
	m_spreadsheetDesc.SetCell(row, col, desc);
}

void ibSpreadsheetObject::SetCellSize(int row, int col, int num_rows, int num_cols)
{
	spreadsheetNotify->SetCellSize(row, col, num_rows, num_cols);
	m_spreadsheetDesc.SetCellSize(row, col, num_rows, num_cols);
}

void ibSpreadsheetObject::SetCellFitMode(int row, int col, ibSpreadsheetCellDescription::ibFitMode fitMode)
{
	spreadsheetNotify->SetCellFitMode(row, col, fitMode);
	m_spreadsheetDesc.SetCellFitMode(row, col, fitMode);
}

void ibSpreadsheetObject::SetCellReadOnly(int row, int col, bool isReadOnly)
{
	spreadsheetNotify->SetCellReadOnly(row, col, isReadOnly);
	m_spreadsheetDesc.SetCellReadOnly(row, col, isReadOnly);
}

// ------ cell brake accessors
//
//support printing 
void ibSpreadsheetObject::AddRowBrake(int row)
{
	spreadsheetNotify->AddRowBrake(row);
	m_spreadsheetDesc.AddRowBrake(row);
}

void ibSpreadsheetObject::AddColBrake(int col)
{
	spreadsheetNotify->AddColBrake(col);
	m_spreadsheetDesc.AddColBrake(col);
}

void ibSpreadsheetObject::DeleteRowBrake(int row)
{
	spreadsheetNotify->DeleteRowBrake(row);
	m_spreadsheetDesc.DeleteRowBrake(row);
}

void ibSpreadsheetObject::DeleteColBrake(int col)
{
	spreadsheetNotify->DeleteColBrake(col);
	m_spreadsheetDesc.DeleteColBrake(col);
}

void ibSpreadsheetObject::SetRowBrake(int row)
{
	spreadsheetNotify->SetRowBrake(row);
	m_spreadsheetDesc.SetRowBrake(row);
}

void ibSpreadsheetObject::SetColBrake(int col)
{
	spreadsheetNotify->SetColBrake(col);
	m_spreadsheetDesc.SetColBrake(col);
}

// ------ cell value accessors
//

void ibSpreadsheetObject::SetCellFillType(int row, int col, ibSpreadsheetFillType type)
{
	spreadsheetNotify->SetCellFillType(row, col, type);
	m_spreadsheetDesc.SetCellFillType(row, col, type);
}

void ibSpreadsheetObject::SetCellValue(int row, int col, const ibString& s)
{
	spreadsheetNotify->SetCellValue(row, col, s);
	m_spreadsheetDesc.SetCellValue(row, col, s);
}

bool ibSpreadsheetObject::GetParameter(const ibString& strParameter, ibVariant& valueParam) const
{
	// FOUND, NOT WALKED — the map folds case in its comparator (ibStringCaseFoldLess), the rule this lookup always
	// had. It ran IsSameAs over every name instead: 90 reads from script on a composed sheet of 400
	// thousand links took some 375 s (Debug, 2026-09-12), and a cell's drill-down asks here too. Two names
	// that differ only in case are one parameter now, which is what this lookup always took them for.
	const auto iterator = m_paramVector.find(strParameter);
	if (iterator == m_paramVector.end())
		return false;

	valueParam = iterator->second;
	return true;
}

void ibSpreadsheetObject::SetParameter(const ibString& strParameter, const ibVariant& valueParam)
{
	// ⚠ ASKED WHETHER ANYBODY LISTENS, as SetCell asks: a composed sheet has no view while it is made, and names a
	// parameter for every cell's link — a pair of iterators each under a checked build's global lock.
	if (!m_spreadsheetNotifiers.empty())
		spreadsheetNotify->SetParameter(strParameter, valueParam);

	// ⚠ HINTED AT THE END — a writer that names its parameters in increasing order (a composed table
	// numbers every cell's link, row by row) lands each one there at once, where an unhinted insert walked
	// a tree of hundreds of thousands of names for every cell (2026-09-12). A name that belongs elsewhere
	// is placed where it belongs; the hint only ever saves a search.
	m_paramVector.insert_or_assign(m_paramVector.end(), strParameter, valueParam);
}

// 🛑 IT HANDED BACK THE STORED FORM. A caption came out as it was written down — every language at once,
// `en = '…'; ru = '…';` — and a filled template or parameter came out WRAPPED into that form again, so
// each reader had to take it apart itself: the grid did, the printout did not and put every language on
// the paper (2026-09-21), a script's Value did with a fallback of its own. Now the door answers with
// the text, and every value read through it — a caption, a template, a parameter's value — is read the
// one way a translated text is read (GetTranslateGetRawLocText).
ibString ibSpreadsheetObject::ComputeStringValueFromParameters(const ibString& strValue, ibSpreadsheetFillType type, const ibString& strAskedLangCode) const
{
	const ibString& strLangCode = strAskedLangCode.IsEmpty() ? m_docLangCode : strAskedLangCode;

	if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter) {
		ibVariant cVal;//scratch for one call — see the template below
		if (!strValue.IsEmpty() && GetParameter(strValue, cVal))
			return ibLocalization::GetTranslateGetRawLocText(strLangCode, cVal.GetString());
		return ibString();
	}

	if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate) {

		if (!strValue.IsEmpty()) {

			ibString strTemplateValue = ibLocalization::GetTranslateGetRawLocText(strLangCode, strValue);

			size_t start_pos = 0, end_pos = 0;

			// Find the first opening or closing bracket
			start_pos = strTemplateValue.find_first_of(ibT("[]"), start_pos);

			while (start_pos != ibString::npos) {

				// Find the next bracket of any type
				end_pos = strTemplateValue.find_first_of(ibT("[]"), start_pos + 1);

				if (end_pos != ibString::npos) {
					// Extract the substring between the brackets
					// +1 to start after the opening bracket
					const ibString& token =
						strTemplateValue.substr(start_pos + 1, end_pos - start_pos - 1);
					if (!token.empty()) {

						// NOT static — this is scratch for one call. Shared, a holder
						// makes concurrent renders race on its value's refcount, and even
						// one thread clobbers it if GetParameter re-enters. Constructing
						// one is cheap; the static was not a win.
						ibVariant cVal;
						const ibString replacement = GetParameter(token, cVal)
							? ibLocalization::GetTranslateGetRawLocText(strLangCode, cVal.GetString())
							: ibString();
						strTemplateValue.replace(start_pos, end_pos - start_pos + 1, replacement);

						// Resume right after what was ACTUALLY written, not at an index computed
						// against the pre-replace length (#485): a value shorter than its own
						// [HoleName] shifts everything after it left, and scanning on from the old
						// end_pos landed in the middle of — or past — the real next hole whenever
						// the first substitution shrank the text (an equal-or-longer value happened
						// to still land close enough, which is why it looked hole-order-dependent).
						start_pos += replacement.length();
					}
					else {
						strTemplateValue.replace(start_pos, end_pos - start_pos, ibT(""));
						// Nothing was inserted, so the text that followed the removed character is
						// now sitting at start_pos itself.
					}
				}
				else {
					// No matching end bracket found, stop
					break;
				}

				// Find the next opening bracket for the next iteration
				start_pos = strTemplateValue.find_first_of(ibT("[]"), start_pos);
			}

			return strTemplateValue;
		}

		return ibString();
	}

	return ibLocalization::GetTranslateGetRawLocText(strLangCode, strValue);
}

bool ibSpreadsheetObject::GetShownValue(const ibSpreadsheetCellDescription& cell, ibString& value) const
{
	// A caption in the document's language, a parameter by its value, a template filled in — a plain text the same in
	// every language is shown as it is stored.
	value = ComputeStringValueFromParameters(cell.m_value, cell.m_fillSetType);
	return value != cell.m_value || cell.m_fillSetType != ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
}

#pragma endregion

void ibSpreadsheetObject::SetCellDetailsParameter(int row, int col, const ibString& s)
{
	//spreadsheetNotify->SetCellValue(row, col, s);
	m_spreadsheetDesc.SetCellDetailsParameter(row, col, s);
}

bool ibSpreadsheetObject::GetCellDetails(int row, int col, ibVariant& value) const
{
	ibString parameter;
	GetCellDetailsParameter(row, col, parameter);
	return !parameter.IsEmpty() && GetParameter(parameter, value);
}

// (⚠ NO `OpenCellDetailsParameter` HERE ANY MORE. Opening a value is the RUNTIME's — a caller asks
//  the cell what it is bound to and shows that value, which is the two lines this verb wrapped. A
//  sheet that also knew how to open things was a door in front of a door, and the door belonged to
//  the value: `ibValue::ShowValue` resolves through references and wrappers on its own.)

// ----- drawings over the cells -------------------------------------------

void ibSpreadsheetObject::AddDrawing(const ibSpreadsheetDrawingDescription& drawing)
{
	m_spreadsheetDesc.AddDrawing(drawing);
	spreadsheetNotify->DrawingsChanged();
}

void ibSpreadsheetObject::SetDrawing(int idx, const ibSpreadsheetDrawingDescription& drawing)
{
	if (idx >= 0 && m_spreadsheetDesc.SetDrawing(idx, drawing))
		spreadsheetNotify->DrawingsChanged();
}

void ibSpreadsheetObject::DeleteDrawing(int idx)
{
	if (idx >= 0 && idx < m_spreadsheetDesc.GetDrawingCount()) {
		m_spreadsheetDesc.DeleteDrawing(idx);
		spreadsheetNotify->DrawingsChanged();
	}
}

#pragma region __fs_h__

// ⭐⭐ WHICH FORMAT READS THIS NAME — one question, and OUR OWN LAYOUT IS ONE OF THE
// ANSWERS (core/spreadsheet/sheetFormat.h; the formats are the backend's). There is no "ours or theirs" branch here, and that
// is the point: `.oxl` and an Excel workbook are two entries in one registry, so a
// third format changes neither this function nor the file dialog that offers them.
//
// ⚠ THE READER FILLS A COPY and this document is replaced only once it succeeded: a
// caller told `false` must be free to keep the document it had.
bool ibSpreadsheetObject::LoadFromFile(const ibString& strFileName)
{
	const ibSheetFormat* format = ibSheetFormatFor(strFileName);
	if (format == nullptr)
		return false;   // a name nothing here reads — said plainly, not guessed at

	ibSpreadsheetDescription read;
	if (!format->ReadFile(strFileName, read))
		return false;

	m_spreadsheetDesc = read;
	return true;
}

bool ibSpreadsheetObject::SaveToFile(const ibString& strFileName)
{
	// …and the same question on the way out: the name a person chose in the Save
	// dialog is what says which format they meant.
	const ibSheetFormat* format = ibSheetFormatFor(strFileName);
	if (format == nullptr)
		return false;

	return format->WriteFile(strFileName, m_spreadsheetDesc);
}

#pragma endregion 