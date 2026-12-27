////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko, wxwidgets community
//	Description : grid printer 
////////////////////////////////////////////////////////////////////////////

#include "gridPrintout.h"
#include "frmclient/win/picture.h"   // ibProtocolImage — a picture over the cells, as the page's image

#include <algorithm>   // std::max — the room the margins leave
#include <cstdlib>     // std::abs — how much further a centred text runs on one side

ibGridEditorPrintout::ibGridEditorPrintout(const wxString& title) : ibPrintout(title)
{
	SetStyle(wxGP_SHOW_NONE);

	m_minPage = 1;
	m_maxPage = 1;
	m_selPageFrom = 1;
	m_selPageTo = 1;
	m_screenScale = 1.0;
	m_userScale = 1.0;
}

ibGridEditorPrintout::ibGridEditorPrintout(const std::shared_ptr<ibSpreadsheetObject>& doc, int style, const wxString& title) : ibPrintout(title)
{
	m_doc = doc;
	SetStyle(style);

	// On the paper, at the margins and the scale its document says — the print window opens with them.
	if (doc != nullptr)
		m_printParameters = doc->GetPrintParameters();

	m_minPage = 1;
	m_maxPage = 1;
	m_selPageFrom = 1;
	m_selPageTo = 1;
	m_screenScale = 1.0;
	m_userScale = 1.0;
}

void ibGridEditorPrintout::SetStyle(int style)
{
	m_style = style;

	m_showCl = false;
	m_showRl = false;
	m_showClAlways = false;
	m_showRlAlways = false;

	if (m_style & wxGP_DEFAULT) {
		m_showCl = true;
		m_showRl = true;
		m_showClAlways = true;
		m_showRlAlways = true;

		return;
	}
	if (m_style & wxGP_SHOW_CL)
		m_showCl = true;
	if (m_style & wxGP_SHOW_RL)
		m_showRl = true;
	if (m_style & wxGP_SHOW_CL_ALWAYS)
		m_showClAlways = true;
	if (m_style & wxGP_SHOW_RL_ALWAYS)
		m_showRlAlways = true;
}

int ibGridEditorPrintout::GetStyle() const
{
	return m_style;
}

// ⭐⭐ PRINT ASKS THE DOCUMENT THE SAME QUESTION THE SCREEN ASKS (Max, 2026-08-28: *"print must
// simply get the same thing the render gets"*). The document holds the translation too, and it
// knows how to hand out the string — `ComputeStringValueFromParameters` is that door, and the
// notifier that fills the grid goes through it (gridEditorDoc, `SetValueAsCustom`).
//
// 🛑 PRINTING DID NOT. It called the translator itself, on the RAW cell value, and threw the answer
// away — and that answer is `false` for anything that is not a localisation envelope, in which case
// the translator CLEARS the string. So every cell printed as nothing while the same cell on screen
// read fine: fills and rules on paper, not one character of text.
wxString ibGridEditorPrintout::CellText(int row, int col) const
{
	return m_doc->ComputeStringValueFromParameters(
		m_doc->GetCellValue(row, col), m_doc->GetCellFillType(row, col));
}

// ⭐⭐ A PAGE BREAK MAY NOT FALL INSIDE A MERGED CELL (Max, 2026-08-28: *"you have a merged cell and
// it somehow carries it over, tears it"*). The pagination measured row heights and knew nothing
// about spans, so a break could land in the middle of one — and then the sheet showed the damage
// twice: the main cell drew its whole height past the bottom of its page, and on the NEXT page its
// remaining rows are `CellSpan_Inside`, which the drawing loop skips entirely. A blank band.
//
// A covered cell carries the NEGATIVE offset to the cell that owns it (wxGrid's convention), so the
// place the break belongs is simply that owner: the whole block moves to the next page.
//
// ⚠ …A BLOCK THAT FITS ONE. Taller or wider than the page it is torn wherever it starts, so it moves no break: moved to
// it, what stands before it was left on a page of its own - a narrow margin column before a title wider than the page
// printed as a blank first page (#808). The PDF's Paginate goes by the same rule, or its pages are not the printout's.
int ibGridEditorPrintout::RowBreakAt(int row) const
{
	int highest = row;
	for (int col = 0, cols = m_doc->GetSpreadsheetDesc().GetShownCols(); col < cols; col++) {
		int cell_rows = 0, cell_cols = 0;
		if (m_doc->GetCellSize(row, col, &cell_rows, &cell_cols) != ibGrid::CellSpan_Inside || row + cell_rows >= highest)
			continue;
		const int owner = row + cell_rows;
		int block_rows = 0, block_cols = 0;
		m_doc->GetCellSize(owner, col + cell_cols, &block_rows, &block_cols);
		int height = m_showClAlways ? m_doc->GetColLabelSize() : 0;
		for (int i = owner; i < owner + block_rows; i++)
			height += RowSize(i);
		if (height <= m_maxHeight)
			highest = owner;
	}
	return highest;
}

int ibGridEditorPrintout::ColBreakAt(int col) const
{
	int leftmost = col;
	for (int row = 0, rows = m_doc->GetSpreadsheetDesc().GetShownRows(); row < rows; row++) {
		int cell_rows = 0, cell_cols = 0;
		if (m_doc->GetCellSize(row, col, &cell_rows, &cell_cols) != ibGrid::CellSpan_Inside || col + cell_cols >= leftmost)
			continue;
		const int owner = col + cell_cols;
		int block_rows = 0, block_cols = 0;
		m_doc->GetCellSize(row + cell_rows, owner, &block_rows, &block_cols);
		int width = m_showRlAlways ? m_doc->GetRowLabelSize() : 0;
		for (int i = owner; i < owner + block_cols; i++)
			width += m_doc->GetColSize(i);
		if (width <= m_maxWidth)
			leftmost = owner;
	}
	return leftmost;
}

int ibGridEditorPrintout::RowSize(int row) const
{
	if (row >= 0 && row < static_cast<int>(m_rowHeights.size()))
		return m_rowHeights[row];
	return m_doc->GetRowSize(row);
}

bool ibGridEditorPrintout::OnPrintPage(int page)
{
	wxDC* dc = GetDC();

	if (dc == nullptr)
		return false;

	ArrangePage(dc);

	dc->SetUserScale(m_overallScale, m_overallScale);
	// The top-left margin, on the device: the printer's resolution, not the document's scale (ArrangePage).
	dc->SetDeviceOrigin(wxRound(SheetPixels(m_printParameters.m_marginLeft) * m_screenScale),
		wxRound(SheetPixels(m_printParameters.m_marginTop) * m_screenScale));

	// 🛑 NO CLIPPING REGION HERE. Tried (2026-09-22) to keep a torn merged cell inside the margins, and the
	// page came out cut along a DIAGONAL: every cell's text goes through a wxDCClipper
	// (ibGrid::DrawTextRectangle), which puts back the region it found by reading GetClippingBox and
	// setting it again - a round trip through logical units that, under the print scale, rounds down each
	// time. So the region shrank a little with every cell, and the rows down the page lost more and more
	// on the right. A torn block is kept inside its band where it is drawn instead (DrawPage).
	return DrawPage(dc, page);
}

// ⚠ THE PAGE HAS TO EXIST. This said yes to any number at all, while `DrawPage` indexes
// `m_colsPerPage` by it without a check — the bound was stated in one place and trusted in another.
bool ibGridEditorPrintout::HasPage(int page)
{
	return page >= m_minPage && page <= m_maxPage;
}

void ibGridEditorPrintout::GetPageInfo(int* minPage, int* maxPage, int* selPageFrom, int* selPageTo)
{
	*minPage = m_minPage;
	*maxPage = m_maxPage;
	*selPageFrom = m_selPageFrom;
	*selPageTo = m_selPageTo;
}

bool ibGridEditorPrintout::DrawPage(wxDC* dc, int page)
{
	int columnPages = m_colsPerPage.Count();

	int colIndex, rowIndex;

	page--;

	colIndex = page % columnPages;
	rowIndex = page / columnPages;

	int toCol;
	if (colIndex == m_colsPerPage.Count() - 1)
		toCol = m_doc->GetSpreadsheetDesc().GetShownCols();
	else
		toCol = m_colsPerPage.Item(colIndex + 1);
	int toRow;
	if (rowIndex == m_rowsPerPage.Count() - 1)
		toRow = m_doc->GetSpreadsheetDesc().GetShownRows();
	else
		toRow = m_rowsPerPage.Item(rowIndex + 1);

	int countWidth = 0;
	int countHeight = 0;

	int cellInitialH = 0;
	int cellInitialW = 0;

	//draw column headers if requested //
	if ((m_showCl && rowIndex == 0) || m_showClAlways) {
		if ((m_showRl && colIndex == 0) || m_showRlAlways) {
			dc->SetBrush(*wxLIGHT_GREY_BRUSH);
			dc->DrawRectangle(countWidth, 0, m_doc->GetRowLabelSize(), m_doc->GetColLabelSize());
			countWidth += m_doc->GetRowLabelSize();
		}
		for (int i = m_colsPerPage.Item(colIndex); i < toCol; i++) {
			dc->SetBrush(*wxLIGHT_GREY_BRUSH);
			wxString str = m_doc->GetColLabelValue(i);
			wxRect rect = wxRect(countWidth, 0, m_doc->GetColSize(i), m_doc->GetColLabelSize());
			wxFont fnt = typeConv::FontToWxFont(m_doc->GetLabelFont());
			DrawTextInRectangle(*dc, str, rect, fnt, *wxBLACK, wxALIGN_CENTER, wxALIGN_CENTER);
			countWidth += m_doc->GetColSize(i);
		}

		cellInitialH = m_doc->GetColLabelSize();
	}
	//////////////////////////////////////

	//draw row headers if requested //
	countHeight = cellInitialH;
	if ((m_showRl && colIndex == 0) || m_showRlAlways) {
		for (int i = m_rowsPerPage.Item(rowIndex); i < toRow; i++) {
			dc->SetBrush(*wxLIGHT_GREY_BRUSH);
			wxString str = m_doc->GetRowLabelValue(i);
			wxRect rct = wxRect(0, countHeight, m_doc->GetRowLabelSize(), RowSize(i));
			wxFont fnt = typeConv::FontToWxFont(m_doc->GetLabelFont());
			DrawTextInRectangle(*dc, str, rct, fnt, *wxBLACK, wxALIGN_CENTER, wxALIGN_CENTER);
			countHeight += RowSize(i);
		}
		cellInitialW = m_doc->GetRowLabelSize();
	}
	
	////////////////////////////////

	// Every cell of the page a block does not cover, with its rect. ⚠ ONLY AS FAR AS THIS PAGE GOES: a block
	// wider or taller than the page is torn by the pagination (OnPreparePrinting), and drawn whole from here it
	// would run through the margin to the paper's edge; the part on this page is the part inside its band.
	const auto forEachCell = [&](const auto& draw) {
		int y = cellInitialH;
		for (int row = m_rowsPerPage.Item(rowIndex); row < toRow; row++) {
			int x = cellInitialW;
			for (int col = m_colsPerPage.Item(colIndex); col < toCol; col++) {
				int cell_rows = 1, cell_cols = 1;
				if (m_doc->GetCellSize(row, col, &cell_rows, &cell_cols) != ibGrid::CellSpan_Inside) {
					int colSize = 0, rowSize = 0;
					for (int i = col; i < wxMin(col + cell_cols, toCol); i++)
						colSize += m_doc->GetColSize(i);
					for (int i = row; i < wxMin(row + cell_rows, toRow); i++)
						rowSize += RowSize(i);
					draw(row, col, cell_cols, wxRect(x, y, colSize, rowSize));
				}
				x += m_doc->GetColSize(col);
			}
			y += RowSize(row);
		}
	};

	// ⭐ THE FILLS FIRST, THE TEXTS OVER ALL OF THEM, THE RULES LAST: a text let out over the empty cells beside it
	// lies over their fills, and drawn cell by cell the next cell's fill painted it out — the PDF draws in the
	// same three passes (sheetFormatPdf.cpp).
	forEachCell([&](int row, int col, int, const wxRect& rect) {
		const ibColour backgroundColour = m_doc->GetCellBackgroundColour(row, col);
		dc->SetBrush(typeConv::ColourToWxColour(backgroundColour.IsOk() ? backgroundColour : ibDefaultSpreadsheetBackgroundColour()));
		dc->SetPen(*wxTRANSPARENT_PEN);
		dc->DrawRectangle(rect.x + 1, rect.y, rect.width - 1, rect.height);
	});

	// The texts measured as the rows were (OnPreparePrinting): on a screen's DC, in the printout's unit.
	wxScreenDC screen;
	const wxString langCode = m_doc->GetLangCode();
	forEachCell([&](int row, int col, int cell_cols, wxRect rect) {
		const auto textWidth = [&](int atRow, int atCol) { return ibSpreadsheetTextWidth(*m_doc, atRow, atCol, screen, langCode); };

		// ⭐ LET OUT OVER THE EMPTY CELLS BESIDE IT, as the screen runs it on, as far as this page's band goes on either
		// side (GetCellOverflowCols). Cut at its own edge, an Auto heading over empty cells printed a piece of itself.
		int colsLeft = 0, colsRight = 0;
		m_doc->GetCellOverflowCols(row, col, m_colsPerPage.Item(colIndex), toCol, &colsLeft, &colsRight, textWidth);
		int before = 0, after = 0;
		for (int i = col - colsLeft; i < col; i++)
			before += m_doc->GetColSize(i);
		for (int i = col + cell_cols; i < col + cell_cols + colsRight; i++)
			after += m_doc->GetColSize(i);
		const wxRect run(rect.x - before, rect.y, rect.width + before + after, rect.height);

		int horz, vert;
		m_doc->GetCellAlignment(row, col, &horz, &vert);

		// A centred text stays centred on its cell, however far each side lets it out: placed in a rectangle let out the
		// same both ways and cut at the run's edges. One across selection is centred in the run itself.
		rect = run;
		if (horz == wxALIGN_CENTRE && m_doc->GetSpreadsheetDesc().GetCellAcrossCols(row, col, toCol) == 0) {
			rect.x -= wxMax(0, after - before);
			rect.width += std::abs(after - before);
		}
		wxDCClipper clipper(*dc, run);

		const ibColour textColour = m_doc->GetCellTextColour(row, col);
		DrawTextInRectangle(*dc, CellText(row, col),
			rect,
			typeConv::FontToWxFont(m_doc->GetCellFont(row, col)),
			typeConv::ColourToWxColour(textColour.IsOk() ? textColour : ibDefaultSpreadsheetTextColour()),
			horz, vert,
			m_doc->GetCellTextOrient(row, col),
			m_doc->IsCellWrapped(row, col, textWidth) ? ibGridFitMode::Wrap() : ibToGridFitMode(m_doc->GetCellFitMode(row, col))
		);
	});

	forEachCell([&](int row, int col, int, const wxRect& rect) {
		ibSpreadsheetBorderDescription borderLeft = m_doc->GetCellBorderLeft(row, col);
		if (borderLeft.m_style != ibPenStyle_Transparent) {
			dc->SetPen(wxPen(typeConv::ColourToWxColour(borderLeft.m_colour), borderLeft.m_width, static_cast<wxPenStyle>(borderLeft.m_style)));
			dc->DrawLine(rect.GetLeft() + 1, rect.GetTop(), rect.GetLeft() + 1, rect.GetBottom() + 1);
		}

		ibSpreadsheetBorderDescription borderRight = m_doc->GetCellBorderRight(row, col);
		if (borderRight.m_style != ibPenStyle_Transparent) {
			dc->SetPen(wxPen(typeConv::ColourToWxColour(borderRight.m_colour), borderRight.m_width, static_cast<wxPenStyle>(borderRight.m_style)));
			dc->DrawLine(rect.GetRight() + 2, rect.GetTop(), rect.GetRight() + 2, rect.GetBottom() + 1);
		}

		ibSpreadsheetBorderDescription borderTop = m_doc->GetCellBorderTop(row, col);
		if (borderTop.m_style != ibPenStyle_Transparent) {
			dc->SetPen(wxPen(typeConv::ColourToWxColour(borderTop.m_colour), borderTop.m_width, static_cast<wxPenStyle>(borderTop.m_style)));
			dc->DrawLine(rect.GetLeft() + 1, rect.GetTop(), rect.GetRight() + 2, rect.GetTop());
		}

		ibSpreadsheetBorderDescription borderBottom = m_doc->GetCellBorderBottom(row, col);
		if (borderBottom.m_style != ibPenStyle_Transparent) {
			dc->SetPen(wxPen(typeConv::ColourToWxColour(borderBottom.m_colour), borderBottom.m_width, static_cast<wxPenStyle>(borderBottom.m_style)));
			dc->DrawLine(rect.GetLeft() + 1, rect.GetBottom() + 1, rect.GetRight() + 2, rect.GetBottom() + 1);
		}
	});

	// ⭐ THE DRAWINGS OVER THE CELLS, after them, on every page their box crosses and cut to the page's band (the PDF
	// writer's rule, sheetFormatPdf.cpp): a corner is a line's start and its offset; a line before or past the band is
	// measured from its edge.
	const int firstCol = m_colsPerPage.Item(colIndex), firstRow = m_rowsPerPage.Item(rowIndex);
	const auto left = [&](int col) {
		int at = cellInitialW;
		for (int c = firstCol; c < col; c++) at += m_doc->GetColSize(c);
		for (int c = col; c < firstCol; c++) at -= m_doc->GetColSize(c);
		return at;
	};
	const auto top = [&](int row) {
		int at = cellInitialH;
		for (int r = firstRow; r < row; r++) at += RowSize(r);
		for (int r = row; r < firstRow; r++) at -= RowSize(r);
		return at;
	};
	const wxRect band(cellInitialW, cellInitialH, left(toCol) - cellInitialW, top(toRow) - cellInitialH);
	const ibSpreadsheetDescription& desc = m_doc->GetSpreadsheetDesc();
	for (int idx = 0; idx < desc.GetDrawingCount(); idx++) {
		const ibSpreadsheetDrawingDescription& drawing = *desc.GetDrawingByIdx(idx);
		const int x = left(drawing.m_from.m_col) + drawing.m_from.m_colOffset;
		const int y = top(drawing.m_from.m_row) + drawing.m_from.m_rowOffset;
		const wxRect place(x, y, left(drawing.m_to.m_col) + drawing.m_to.m_colOffset - x,
			top(drawing.m_to.m_row) + drawing.m_to.m_rowOffset - y);
		if (!wxRect(place).Inflate(drawing.m_type == ibDrawingType_Line ? 1 : 0).Intersects(band))   // …a level line's box has no height
			continue;
		// …what it shows, by its type, cut to its box
		ibRect drawn;
		if (drawing.m_type == ibDrawingType_Picture
			&& drawing.m_picture.GetDrawRect(ibSize(place.width, place.height), drawn) && drawn.m_width > 0 && drawn.m_height > 0) {
			wxDCClipper clip(*dc, place.Intersect(band));
			// …as fine as paper takes it (ibPicture::ScaleForPrint), and drawn at the page's scale the finer: its pixels kept.
			const wxImage image = ibProtocolImage(drawing.m_picture.m_picture.ScaleForPrint(ibSize(drawn.m_width, drawn.m_height)).GetData());
			if (image.IsOk()) {
				double scaleX = 1.0, scaleY = 1.0;
				dc->GetUserScale(&scaleX, &scaleY);
				const double finerX = double(image.GetWidth()) / drawn.m_width, finerY = double(image.GetHeight()) / drawn.m_height;
				dc->SetUserScale(scaleX / finerX, scaleY / finerY);
				dc->DrawBitmap(wxBitmap(image), wxRound((x + drawn.m_x) * finerX), wxRound((y + drawn.m_y) * finerY), true);
				dc->SetUserScale(scaleX, scaleY);
			}
		}
		if (drawing.m_type == ibDrawingType_Rectangle && drawing.m_shape.m_backgroundColour.IsOk()) {
			wxDCClipper clip(*dc, place.Intersect(band));
			dc->SetPen(*wxTRANSPARENT_PEN);
			dc->SetBrush(wxBrush(typeConv::ColourToWxColour(drawing.m_shape.m_backgroundColour)));
			dc->DrawRectangle(place);
		}
		// ⭐ …and the line round its box, with nothing in it too, AS A CELL'S EDGES ARE DRAWN (above): across on the line
		// after the column's start, down on the row's own — and cut to the page's band only, wide by the pen. Cut to the
		// box, the pen standing on its edge lost half of the left and the top line, and the right and the bottom whole.
		const ibSpreadsheetBorderDescription& border = drawing.m_border;
		if (border.m_style != ibPenStyle_Transparent) {
			wxDCClipper clip(*dc, wxRect(band).Inflate(std::max(border.m_width, 1) + 1));
			dc->SetPen(wxPen(typeConv::ColourToWxColour(border.m_colour), border.m_width, static_cast<wxPenStyle>(border.m_style)));
			const int right = place.GetRight() + 2, bottom = place.GetBottom() + 1;
			if (drawing.m_type == ibDrawingType_Line) {   // …its own, across the box
				dc->DrawLine(place.GetLeft() + 1, drawing.m_shape.m_rising ? bottom : place.GetTop(),
					right, drawing.m_shape.m_rising ? place.GetTop() : bottom);
				continue;
			}
			dc->DrawLine(place.GetLeft() + 1, place.GetTop(), place.GetLeft() + 1, bottom);
			dc->DrawLine(right, place.GetTop(), right, bottom + 1);   // …a line's end not drawn: the corner a cell's
			dc->DrawLine(place.GetLeft() + 1, place.GetTop(), right, place.GetTop());   // neighbour closes, the box's own
			dc->DrawLine(place.GetLeft() + 1, bottom, right + 1, bottom);
		}
	}

	////////////////////////////////

	//dc->SetBrush(*wxTRANSPARENT_BRUSH);
	//dc->SetPen(*wxBLACK_PEN);
	//dc->DrawRectangle(1, 1, m_maxWidth, m_maxHeight);

	return true;
}

void ibGridEditorPrintout::SetPrintParameters(const ibPrintParameters& printParams)
{
	m_printParameters = printParams;

	// ⭐ SET IN THE PRINT WINDOW — the document's from then on, printed or not: a PDF written after goes on them (Max,
	// 2026-12-16: «перед тем, как сохранить в PDF, указать параметры, как этот PDF будет сохраняться»). The window
	// sets both its printouts, the pages' and the printing's: the second finds the document holds them already, and
	// nobody is told twice.
	if (!m_doc || m_doc->GetPrintParameters() == printParams)
		return;
	m_doc->SetPrintParameters(printParams);
	if (m_printHandler)
		m_printHandler(printParams);
}

void ibGridEditorPrintout::OnPreparePrinting()
{
	wxDC* dc = GetDC();
	if (dc == nullptr)
		return;   // …as OnPrintPage already checks; this dereferenced it regardless

	// ⭐ THE ROWS AT THE HEIGHTS THE SCREEN SHOWS THEM AT, not the default each row without a height of its
	// own stores: a caption in a larger font or wrapped over several lines got 15 on paper and ran over the
	// row below. Measured on a screen DC — the printout's unit is a screen pixel (CalculateScale), and a
	// script prints a sheet no grid has shown (PrintSpreadsheetDocument), so there is no grid to ask. Before the
	// page is arranged: a sheet fitted down one page is fitted to its rows' heights.
	{
		wxScreenDC screen;
		const wxString langCode = m_doc->GetLangCode();
		m_rowHeights.resize(m_doc->GetSpreadsheetDesc().GetShownRows());
		for (int row = 0; row < static_cast<int>(m_rowHeights.size()); row++)
			m_rowHeights[row] = ibSpreadsheetRowHeight(*m_doc, row, screen, langCode);
	}

	ArrangePage(dc);

	long widthCount = 0, heightCount = 0;

	//Calculate pages per columns
	m_colsPerPage.Clear();
	m_colsPerPage.Add(0);

	if (m_showRl || m_showRlAlways)
		widthCount = m_doc->GetRowLabelSize();

	// 🛑⭐ THE WHOLE SHEET IS WALKED, AND THE EXTENT MARKER IS NOT A BREAK (2026-09-22).
	//
	// `m_colBrakeAt` holds two kinds of thing: real page breaks (AddColBrake) and an EXTENT MARKER that
	// SetColBrake writes over the list's maximum — PutArea stamps it on every put
	// (spreadsheetObject.cpp), and typing a value stamps it too (gridext.cpp, "set new brake pos").
	// ⚠ The marker is the LAST column of the content, not the one after it: SetColBrake caps it at
	// GetNumberCols() - 1.
	//
	// The walk used to stop BEFORE the marker, so the last column was never measured — while the last
	// band draws to GetNumberCols(). Nothing sent it to a page of its own when it did not fit, and
	// fitting to the page's width left it out of the width it fitted: the rest filled the room between
	// the margins exactly, and the last column ran over the right margin to the paper's edge (a
	// register's list, 2026-09-22 — a margin on the left, none on the right).
	//
	// It stopped there because it could not tell the marker from a break: walking past it broke a page
	// before the last column of every sheet (2026-08-31: a one-page report printed as four, reverted).
	// So the walk goes to the end of the sheet and the list's maximum is not taken as a break — it IS the
	// end of the sheet, by design (Max, 2026-09-22: *"the last page break is the last row — you do not
	// need to work out where the content ends"*), which is why a break of one's own belongs above it and
	// the door that places one keeps it there (sheet_band).
	const int colExtent = m_doc->GetMaxColBrake();
	for (int i = 0, cols = m_doc->GetSpreadsheetDesc().GetShownCols(); i < cols; i++) {
		const int size = m_doc->GetColSize(i);
		const bool overflows = (widthCount + size) > m_maxWidth;
		const bool asked = m_colsPerPage.Last() != i && i != colExtent && m_doc->IsColBrake(i);

		if (overflows || asked) {
			// Not here if that tears a merged cell — the block goes over whole.
			int at = ColBreakAt(i);

			// 🛑 …UNLESS THE BLOCK IS WIDER THAN THE PAGE, and then it is torn here, as a spreadsheet tears
			// it. Moved to its owner, the break landed where the page already began and was not taken at
			// all: a title merged across a table too wide for the page kept every column in one band,
			// and the table ran off the paper on a sheet counted as one page (a register's list,
			// 2026-09-22 — "it cuts it off, and there should be two pages"). What it tears is clipped to
			// the page when drawn (OnPrintPage).
			if (at <= m_colsPerPage.Last())
				at = i;

			// ⚠ AND ONLY IF THE BREAK MOVES. A column wider than the whole sheet overflows the moment
			// it starts, so breaking before it puts it at the head of the next page where it overflows
			// again — the old loop added the same index forever and the page array grew without end.
			// A column that cannot share a page gets one to itself.
			if (at > m_colsPerPage.Last()) {
				m_colsPerPage.Add(at);
				widthCount = m_showRlAlways ? m_doc->GetRowLabelSize() : 0;
				i = at - 1;         // …and the walk resumes AT the break
				continue;
			}
		}
		widthCount += size;
	}

	//Calculate pager per rows
	m_rowsPerPage.Clear();
	m_rowsPerPage.Add(0);

	if (m_showCl || m_showClAlways)
		heightCount = m_doc->GetColLabelSize();

	// Same down the page — see the note on the column pass above: the last row is measured too.
	const int rowExtent = m_doc->GetMaxRowBrake();
	for (int i = 0, rows = m_doc->GetSpreadsheetDesc().GetShownRows(); i < rows; i++) {
		const int size = RowSize(i);
		const bool overflows = (heightCount + size) > m_maxHeight;
		const bool asked = m_rowsPerPage.Last() != i && i != rowExtent && m_doc->IsRowBrake(i);

		if (overflows || asked) {
			int at = RowBreakAt(i);
			if (at <= m_rowsPerPage.Last())   // a block taller than the page is torn - see the column pass
				at = i;
			if (at > m_rowsPerPage.Last()) {
				m_rowsPerPage.Add(at);
				heightCount = m_showClAlways ? m_doc->GetColLabelSize() : 0;
				i = at - 1;
				continue;
			}
		}
		heightCount += size;
	}

	// 🛑 THE PAGES WORKED OUT HERE ARE NOT WRITTEN INTO THE DOCUMENT. They were for a day (2026-11-26), to show on the
	// sheet where its pages end — and a page worked out for one setup was asked as a break by the next: a wide report
	// previewed as it is was cut into two bands, and fitted to the page's width then printed the first band alone on a
	// page of its own (Max: "it all fitted on one page before"). The pages are the paper's; the breaks are somebody's.

	m_maxPage = m_rowsPerPage.GetCount() * m_colsPerPage.GetCount();
}

void ibGridEditorPrintout::CalculateScale(wxDC* dc)
{
	// You might use THIS code to set the printer DC to roughly
	// reflect the screen text size. This page also draws lines of
	// actual length 5cm on the page.

	// Get the logical pixels per inch of screen and printer
	int ppiScreenX, ppiScreenY;
	GetPPIScreen(&ppiScreenX, &ppiScreenY);
	int ppiPrinterX, ppiPrinterY;
	GetPPIPrinter(&ppiPrinterX, &ppiPrinterY);

	// This scales the DC so that the printout roughly represents the
	// the screen scaling.
	float scale = (float)((float)ppiPrinterX / (float)ppiScreenX);

	// Now we have to check in case our real page size is reduced
	// (e.g. because we're drawing to a print preview memory DC)
	int pageWidth, pageHeight;
	int w, h;
	dc->GetSize(&w, &h);
	GetPageSizePixels(&pageWidth, &pageHeight);

	// If printer pageWidth == current DC width, then this doesn't
	// change. But w might be the preview bitmap width,
	// so scale down.
	float screenScale = scale * (float)(w / (float)pageWidth);

	m_screenScale = screenScale;
}

void ibGridEditorPrintout::SetUserScale(float scale)
{
	m_userScale = scale;
	m_overallScale = m_screenScale * m_userScale * m_printScale;
}

// ⭐⭐ ONE LAYOUT FOR BOTH HALVES. The pagination and the drawing each worked the scale out for themselves,
// and the margin was a literal in two places — 50 as the origin, 100 off the room — that the user scale
// pulled in with it, while the printout's own four margins (m_leftMargin …, 50 each since the
// constructors) were read by nobody. With a scale of 1 that never showed. Fitting the page's width IS a
// scale below 1, and then a table shrunk to the page brought its margins in too: less room than the
// pagination had counted on, on a page that no longer looked like the others. Now the four margins are
// READ — the document's, in millimetres, turned into the sheet's units and scaled to the printer's
// resolution, NOT by the document's scale — and the room is what lies between them, in whatever units the
// scale makes. The scale is the document's (ibPrintParameters::GetScale), the PDF's on the server.
void ibGridEditorPrintout::ArrangePage(wxDC* dc)
{
	CalculateScale(dc);

	int width = 0, height = 0;
	dc->GetSize(&width, &height);

	// margins wider than a till roll leave it a pixel, not a page of no room (the PDF's Paginate, the same)
	const double roomWidth = std::max(1.0, width - (SheetPixels(m_printParameters.m_marginLeft) + SheetPixels(m_printParameters.m_marginRight)) * static_cast<double>(m_screenScale));
	const double roomHeight = std::max(1.0, height - (SheetPixels(m_printParameters.m_marginTop) + SheetPixels(m_printParameters.m_marginBottom)) * static_cast<double>(m_screenScale));

	// A FIT ONLY EVER SHRINKS: a table smaller than the page is left at its size - blown up to the width it
	// would print in type nobody chose.
	const int contentWidth = ContentWidth(), contentHeight = ContentHeight();
	const double onDevice = static_cast<double>(m_screenScale) * m_userScale;
	m_printScale = static_cast<float>(m_printParameters.GetScale(roomWidth, roomHeight, contentWidth * onDevice, contentHeight * onDevice));

	m_overallScale = m_screenScale * m_userScale * m_printScale;

	m_maxWidth  = static_cast<int>(roomWidth / m_overallScale);
	m_maxHeight = static_cast<int>(roomHeight / m_overallScale);

	// ⚠ …and where the content goes across or down one page at this scale, the room is the content's own width
	// or height, not one unit less: a division that rounds down would leave the last column or row a unit over
	// the edge and send it to a page of its own - the one thing fitting was asked to prevent.
	// (half a device pixel of slack: a fit's scale is the room over the content, and back it may come a hair over)
	if (m_maxWidth < contentWidth && contentWidth * onDevice * m_printScale <= roomWidth + 0.5)
		m_maxWidth = contentWidth;
	if (m_maxHeight < contentHeight && contentHeight * onDevice * m_printScale <= roomHeight + 0.5)
		m_maxHeight = contentHeight;
}

int ibGridEditorPrintout::ContentHeight() const
{
	// The rows as the pagination walks them (m_rowHeights, measured before the page is arranged), under the column
	// labels when they are printed.
	int height = (m_showCl || m_showClAlways) ? m_doc->GetColLabelSize() : 0;
	for (const int row : m_rowHeights)
		height += row;
	return height;
}

int ibGridEditorPrintout::SheetPixels(int millimetres)
{
	// The sheet counts in screen pixels at 96 to the inch (CalculateScale), as the PDF does.
	return wxRound(millimetres * 96.0 / 25.4);
}

int ibGridEditorPrintout::ContentWidth() const
{
	// The same extent the column walk in OnPreparePrinting runs to — the whole sheet, its last column
	// included (see the note on the walk there).
	int width = (m_showRl || m_showRlAlways) ? m_doc->GetRowLabelSize() : 0;
	for (int col = 0, cols = m_doc->GetSpreadsheetDesc().GetShownCols(); col < cols; col++)
		width += m_doc->GetColSize(col);
	return width;
}

void ibGridEditorPrintout::DrawTextInRectangle(wxDC& dc, const wxString& strValue, wxRect& rect, const wxFont& font, const wxColour& fontClr,
	int horizAlign, int vertAlign, int textOrientation, ibGridFitMode fitMode)
{
	rect.x += 2;
	rect.width -= 2;

	// ⚠ The font goes on the dc BEFORE any measuring - a width measured in the wrong face wraps in
	// the wrong place, and that is invisible until the paper comes out.
	dc.SetFont(font);
	dc.SetTextBackground(fontClr);
	dc.SetTextForeground(fontClr);

	// 🛑 PLACED BY THE SCREEN'S OWN ROAD (ibGrid::DrawTextRectangle with the mode): broken into lines, masked or
	// ellipsized as the grid does it. This broke lines itself at a width of its own, two pixels wider than the
	// grid's, and knew no placement but Wrap — an ellipsized cell printed cut (2026-11-26).
	ibGridEditor::DrawTextRectangle(dc, strValue, rect, fitMode, horizAlign, vertAlign, textOrientation);
}
