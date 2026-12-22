///////////////////////////////////////////////////////////////////////////
// Name:        src/generic/gridctrl.cpp
// Purpose:     ibGrid controls
// Author:      Paul Gammans, Roger Gammans
// Modified by:
// Created:     11/04/2001
// Copyright:   (c) The Computer Surgery (paul@compsurg.co.uk)
// Licence:     wxWindows licence
/////////////////////////////////////////////////////////////////////////////

#include <wx/wxprec.h>


#if wxUSE_GRID

#include "gridextctrl.h"
#include "gridexteditors.h"

#ifndef WX_PRECOMP
#include <wx/textctrl.h>
#include <wx/dc.h>
#include <wx/combobox.h>
#include <wx/settings.h>
#include <wx/log.h>
#include <wx/checkbox.h>
#endif // WX_PRECOMP

#include <wx/tokenzr.h>
#include <wx/renderer.h>
#include "deskgui/univ/renderer.h"
#include "deskgui/univ/theme.h"
#include "deskgui/univ/colourScheme.h"  // the selection's and a disabled grid's colours: the theme's
#include "deskgui/univ/numFormatter.h"  // ibNumberFormatter - a number's text in the language's separators
#include "deskgui/dateconv.h"           // typeConv::UIDateFormat - the language's short date; a date's text read by the core

#include "gridextprivate.h"

#include <wx/private/window.h>

// ----------------------------------------------------------------------------
// ibGridCellRenderer
// ----------------------------------------------------------------------------

void ibGridCellRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rect,
	int WXUNUSED(row), int WXUNUSED(col),
	bool isSelected)
{
	dc.SetBackgroundMode(wxBRUSHSTYLE_SOLID);

	static wxBrush clr;

	if (grid.IsThisEnabled())
	{
		if (isSelected)
		{
			// SEAM vs wx: a grid without the focus keeps its selection, paler - the system's dark grey was the
			// selection of none of the theme's controls
			if (grid.HasFocus())
				clr.SetColour(grid.GetSelectionBackground());
			else
				clr.SetColour(grid.GetSelectionBackground().ChangeLightness(150));
		}
		else
		{
			clr.SetColour(attr.GetBackgroundColour());
		}
	}
	else // grey out fields if the grid is disabled
	{
		clr.SetColour(wxTHEME_COLOUR(CONTROL));
	}

	dc.SetBrush(clr);
	dc.SetPen(*wxTRANSPARENT_PEN);
	dc.DrawRectangle(rect);
}

void ibGridCellRenderer::SetTextColoursAndFont(const ibGrid& grid,
	const ibGridCellAttr& attr,
	wxDC& dc,
	bool isSelected)
{
	dc.SetBackgroundMode(wxBRUSHSTYLE_TRANSPARENT);

	// TODO some special colours for attr.IsReadOnly() case?

	// different coloured text when the grid is disabled
	if (grid.IsThisEnabled())
	{
		if (isSelected)
		{
			wxColour clr;
			if (grid.HasFocus())
				clr = grid.GetSelectionBackground();
			else
				clr = grid.GetSelectionBackground().ChangeLightness(150);
			dc.SetTextBackground(clr);
			dc.SetTextForeground(grid.GetSelectionForeground());
		}
		else
		{
			dc.SetTextBackground(attr.GetBackgroundColour());
			dc.SetTextForeground(attr.GetTextColour());
		}
	}
	else
	{
		dc.SetTextBackground(wxTHEME_COLOUR(CONTROL));
		dc.SetTextForeground(wxTHEME_COLOUR(CONTROL_TEXT_DISABLED));
	}

	// We need to adjust the font size by the ratio between the scale factor we
	// use and the default/global scale factor used when creating fonts.
	dc.SetFont(grid.GetScaledFont(attr.GetFont()));
}

// ----------------------------------------------------------------------------
// ibGridCellDateTimeRenderer
// ----------------------------------------------------------------------------

#if wxUSE_DATETIME

bool
ibGridPrivate::TryGetValueAsDate(wxDateTime& result,
	const DateParseParams& params,
	const ibGrid& grid,
	int row, int col)
{
	ibGridTableBase* table = grid.GetTable();

	if (table->CanGetValueAs(row, col, wxGRID_VALUE_DATETIME))
	{
		void* tempval = table->GetValueAsCustom(row, col, wxGRID_VALUE_DATETIME);

		if (tempval)
		{
			result = *((wxDateTime*)tempval);
			delete (wxDateTime*)tempval;

			return true;
		}

	}

	const wxString text = table->GetValue(row, col);

	wxString::const_iterator end;

	if (result.ParseFormat(text, params.format, &end) && end == text.end())
		return true;

	// Check if we can fall back to free-form parsing, which notably allows us
	// to parse strings such as "today" or "tomorrow" which would be never
	// accepted by ParseFormat().
	// SEAM vs wx: read by the core's one door for "this text as a date" - the language's names, not wx's English.
	if (params.fallbackParseDate) {
		ibDateTime read;
		if (read.FromString(ibString(text))) {
			result = typeConv::DateTimeToWxDateTime(read);
			return true;
		}
	}

	return false;
}

using namespace ibGridPrivate;

// Enables a grid cell to display a formatted date

ibGridCellDateRenderer::ibGridCellDateRenderer(const wxString& outformat)
	: ibGridCellStringRenderer()
{
	if (outformat.empty())
	{
		m_oformat = typeConv::UIDateFormat();   // SEAM vs wx: the client's language's short date, not wx's locale's
	}
	else
	{
		m_oformat = outformat;
	}
	m_tz = wxDateTime::Local;
}

wxString ibGridCellDateRenderer::GetString(const ibGrid& grid, int row, int col)
{
	wxString text;

	DateParseParams params;
	GetDateParseParams(params);

	wxDateTime val;
	if (TryGetValueAsDate(val, params, grid, row, col))
		text = val.Format(m_oformat, m_tz);

	// If we failed to parse string just show what we where given?
	return text;
}

void
ibGridCellDateRenderer::GetDateParseParams(DateParseParams& params) const
{
	params = DateParseParams::WithFallback(m_oformat);
}

void ibGridCellDateRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected)
{
	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	SetTextColoursAndFont(grid, attr, dc, isSelected);

	wxRect rect = rectCell;
	rect.Inflate(-1);

	// draw the text right aligned by default
	grid.DrawTextRectangle(dc, GetString(grid, row, col), rect, attr,
		wxALIGN_RIGHT);
}

wxSize ibGridCellDateRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	return DoGetBestSize(attr, dc, GetString(grid, row, col));
}

wxSize ibGridCellDateRenderer::GetMaxBestSize(ibGrid& WXUNUSED(grid),
	ibGridCellAttr& attr,
	wxDC& dc)
{
	wxSize size;

	// Try to produce the longest string in the current format: as we don't
	// know which month is the longest, we need to try all of them.
	for (int m = wxDateTime::Jan; m <= wxDateTime::Dec; ++m)
	{
		const wxDateTime d(28, static_cast<wxDateTime::Month>(m), 9999);

		size.IncTo(DoGetBestSize(attr, dc, d.Format(m_oformat, m_tz)));
	}

	return size;
}

void ibGridCellDateRenderer::SetParameters(const wxString& params)
{
	if (!params.empty())
		m_oformat = params;
}


// Enables a grid cell to display a formatted date and or time

ibGridCellDateTimeRenderer::ibGridCellDateTimeRenderer(const wxString& outformat, const wxString& informat)
	: ibGridCellDateRenderer(outformat)
	, m_iformat(informat)
{
}

void
ibGridCellDateTimeRenderer::GetDateParseParams(DateParseParams& params) const
{
	params = DateParseParams::WithoutFallback(m_iformat);
}

#endif // wxUSE_DATETIME

// ----------------------------------------------------------------------------
// ibGridCellChoiceRenderer
// ----------------------------------------------------------------------------

ibGridCellChoiceRenderer::ibGridCellChoiceRenderer(const wxString& choices)
	: ibGridCellStringRenderer()
{
	if (!choices.empty())
		SetParameters(choices);
}

ibGridCellChoiceRenderer::ibGridCellChoiceRenderer(const ibGridCellChoiceRenderer& other)
	: ibGridCellStringRenderer(other),
	m_choices(other.m_choices)
{
}

wxSize ibGridCellChoiceRenderer::GetMaxBestSize(ibGrid& WXUNUSED(grid),
	ibGridCellAttr& attr,
	wxDC& dc)
{
	wxSize size;

	for (size_t n = 0; n < m_choices.size(); ++n)
	{
		size.IncTo(DoGetBestSize(attr, dc, m_choices[n]));
	}

	return size;
}

void ibGridCellChoiceRenderer::SetParameters(const wxString& params)
{
	m_choices.clear();

	if (params.empty())
		return;

	wxStringTokenizer tk(params, wxT(','));
	while (tk.HasMoreTokens())
	{
		m_choices.Add(tk.GetNextToken());
	}
}

// ----------------------------------------------------------------------------
// ibGridCellEnumRenderer
// ----------------------------------------------------------------------------
// Renders a number as a textual equivalent.
// eg data in cell is 0,1,2 ... n the cell could be rendered as "John","Fred"..."Bob"


wxString ibGridCellEnumRenderer::GetString(const ibGrid& grid, int row, int col)
{
	ibGridTableBase* table = grid.GetTable();
	wxString text;
	if (table->CanGetValueAs(row, col, wxGRID_VALUE_NUMBER))
	{
		int choiceno = table->GetValueAsLong(row, col);
		text.Printf(wxT("%s"), m_choices[choiceno]);
	}
	else
	{
		text = table->GetValue(row, col);
	}


	//If we faild to parse string just show what we where given?
	return text;
}

void ibGridCellEnumRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected)
{
	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	SetTextColoursAndFont(grid, attr, dc, isSelected);

	wxRect rect = rectCell;
	rect.Inflate(-1);

	// draw the text right aligned by default
	grid.DrawTextRectangle(dc, GetString(grid, row, col), rect, attr,
		wxALIGN_RIGHT);
}

wxSize ibGridCellEnumRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	return DoGetBestSize(attr, dc, GetString(grid, row, col));
}

// ----------------------------------------------------------------------------
// ibGridCellAutoWrapStringRenderer
// ----------------------------------------------------------------------------


void
ibGridCellAutoWrapStringRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected) {


	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	// now we only have to draw the text
	SetTextColoursAndFont(grid, attr, dc, isSelected);

	int horizAlign, vertAlign;
	attr.GetAlignment(&horizAlign, &vertAlign);

	wxRect rect = rectCell;
	rect.Inflate(-1);

	// Do not use here the overload taking the attribute, as this would
	// ellipsize the text, which is never necessary with this renderer.
	grid.DrawTextRectangle(dc, GetTextLines(grid, dc, attr, rect, row, col),
		rect, horizAlign, vertAlign);
}


wxArrayString
ibGridCellAutoWrapStringRenderer::GetTextLines(ibGrid& grid,
	wxDC& dc,
	const ibGridCellAttr& attr,
	const wxRect& rect,
	int row, int col)
{
	// ⚠ THE FONT THE WRAPPING IS MEASURED WITH HAS TO BE THE FONT IT WILL BE DRAWN WITH. This read
	// the unscaled one while measuring against `rect`, which IS scaled — so at 200% twice as many
	// words were fitted onto a line as would actually fit, and at 50% the text broke early. The two
	// sides of the same renderer already pass the zoom (Draw and GetBestSize); this was the one that
	// did not.
	dc.SetFont(grid.GetScaledFont(attr.GetFont()));
	const wxCoord maxWidth = rect.GetWidth();

	// Transform logical lines into physical ones, wrapping the longer ones.
	const wxArrayString
		logicalLines = wxSplit(grid.GetCellValue(row, col), '\n', '\0');

	// Trying to do anything if the column is hidden anyhow doesn't make sense
	// and we run into problems in BreakLine() in this case.
	if (maxWidth <= 0)
		return logicalLines;

	wxArrayString physicalLines;
	for (wxArrayString::const_iterator it = logicalLines.begin();
		it != logicalLines.end();
		++it)
	{
		const wxString& line = *it;

		if (dc.GetTextExtent(line).x > maxWidth)
		{
			// Line does not fit, break it up.
			BreakLine(dc, line, maxWidth, physicalLines);
		}
		else // The entire line fits as is
		{
			physicalLines.push_back(line);
		}
	}

	return physicalLines;
}

void
ibGridCellAutoWrapStringRenderer::BreakLine(wxDC& dc,
	const wxString& logicalLine,
	wxCoord maxWidth,
	wxArrayString& lines)
{
	wxCoord lineWidth = 0;
	wxString line;

	// For each word
	wxStringTokenizer wordTokenizer(logicalLine, wxS(" \t"), wxTOKEN_RET_DELIMS);
	while (wordTokenizer.HasMoreTokens())
	{
		const wxString word = wordTokenizer.GetNextToken();
		const wxCoord wordWidth = dc.GetTextExtent(word).x;
		if (lineWidth + wordWidth < maxWidth)
		{
			// Word fits, just add it to this line.
			line += word;
			lineWidth += wordWidth;
		}
		else
		{
			// Word does not fit, check whether the word is itself wider that
			// available width
			if (wordWidth < maxWidth)
			{
				// Word can fit in a new line, put it at the beginning
				// of the new line.
				lines.push_back(line);
				line = word;
				lineWidth = wordWidth;
			}
			else // Word cannot fit in available width at all.
			{
				if (!line.empty())
				{
					lines.push_back(line);
					line.clear();
					lineWidth = 0;
				}

				// Break it up in several lines.
				lineWidth = BreakWord(dc, word, maxWidth, lines, line);
			}
		}
	}

	if (!line.empty())
		lines.push_back(line);
}


wxCoord
ibGridCellAutoWrapStringRenderer::BreakWord(wxDC& dc,
	const wxString& word,
	wxCoord maxWidth,
	wxArrayString& lines,
	wxString& line)
{
	wxArrayInt widths;
	dc.GetPartialTextExtents(word, widths);

	// TODO: Use binary search to find the first element > maxWidth.
	const unsigned count = widths.size();
	unsigned n;
	for (n = 0; n < count; n++)
	{
		if (widths[n] > maxWidth)
			break;
	}

	if (n == 0)
	{
		// This is a degenerate case: the first character of the word is
		// already wider than the available space, so we just can't show it
		// completely and have to put the first character in this line.
		n = 1;
	}

	lines.push_back(word.substr(0, n));

	// Check if the remainder of the string fits in one line.
	//
	// Unfortunately we can't use the existing partial text extents as the
	// extent of the remainder may be different when it's rendered in a
	// separate line instead of as part of the same one, so we have to
	// recompute it.
	const wxString rest = word.substr(n);
	const wxCoord restWidth = dc.GetTextExtent(rest).x;
	if (restWidth <= maxWidth)
	{
		line = rest;
		return restWidth;
	}

	// Break the rest of the word into lines.
	//
	// TODO: Perhaps avoid recursion? The code is simpler like this but using a
	// loop in this function would probably be more efficient.
	return BreakWord(dc, rest, maxWidth, lines, line);
}

wxSize
ibGridCellAutoWrapStringRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	// We have to make a choice here and fix either width or height because we
	// don't have any naturally best size. This choice is mostly arbitrary, but
	// we need to be consistent about it, otherwise ibGrid auto-sizing code
	// would get confused. For now we decide to use a single line of text and
	// compute the width needed to fully display everything.
	const int height = dc.GetCharHeight();

	return wxSize(GetBestWidth(grid, attr, dc, row, col, height), height);
}

static const int AUTOWRAP_Y_MARGIN = 4;

int
ibGridCellAutoWrapStringRenderer::GetBestHeight(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col,
	int width)
{
	const int lineHeight = dc.GetCharHeight();

	// Use as many lines as we need for this width and add a small border to
	// improve the appearance.
	return GetTextLines(grid, dc, attr, wxSize(width, lineHeight),
		row, col).size() * lineHeight + AUTOWRAP_Y_MARGIN;
}

int
ibGridCellAutoWrapStringRenderer::GetBestWidth(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col,
	int height)
{
	const int lineHeight = dc.GetCharHeight();

	// Base the maximal number of lines either on how many fit or how many
	// (new)lines the cell's text contains, whichever results in the most lines.
	//
	// It's important to take the newlines into account as GetTextLines() splits
	// based on them and the number of lines returned can never drop below that,
	// resulting in the while loop below never exiting if there are already more
	// lines in the text than can fit in the available height.
	const size_t maxLines = wxMax(
		(height - AUTOWRAP_Y_MARGIN) / lineHeight,
		1 + grid.GetCellValue(row, col).Freq(wxS('\n')));

	// Increase width until all the text fits.
	//
	// TODO: this is not the most efficient to do it for the long strings.
	const int charWidth = dc.GetCharWidth();
	int width = 2 * charWidth;
	while (GetTextLines(grid, dc, attr, wxSize(width, height),
		row, col).size() > maxLines)
		width += charWidth;

	return width;
}

// ----------------------------------------------------------------------------
// ibGridCellStringRenderer
// ----------------------------------------------------------------------------

wxSize ibGridCellStringRenderer::DoGetBestSize(const ibGridCellAttr& attr,
	wxDC& dc,
	const wxString& text)
{
	dc.SetFont(attr.GetFont());
	return dc.GetMultiLineTextExtent(text);
}

wxSize ibGridCellStringRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	if (grid.IsEmptyCell(row, col))
		return wxSize(0, 0);

	dc.SetFont(grid.GetScaledFont(attr.GetFont()));
	return dc.GetMultiLineTextExtent(grid.GetCellValue(row, col));
}

void ibGridCellStringRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected)
{
	// 🛑 IN FROM THE SIDES ONLY. Taken in by one on all four, the text lost two pixels of the height, and
	// DrawTextRectangle starts it a margin down besides: out of a row of 15 (one line of the 8 pt default
	// font, 13 high) the text kept 11, so every default row cut its descenders - "by" read "bv", and a line
	// of underscores to sign on was not there at all. The printout gives the same row its whole height, so
	// paper and screen disagreed on every line, and a row fitted to its text (ibSpreadsheetRowHeight) came
	// out cut on the screen alone (2026-09-22).
	wxRect rect = rectCell;
	rect.Inflate(-1, 0);

	// erase only this cells background, overflow cells should have been erased
	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	// ⭐ ACROSS THE COLUMNS ITS OWNER GAVE (SetAcrossCols — a sheet's cell aligned across selection): the text is
	// placed in the cell and those columns as in one, aligned and broken as the cell says, and drawn a column at a
	// time — each over its own background, which drawing the column paints — the cell's own last. The run's cells
	// are empty, so whichever of them is drawn brings the cell to be drawn after it (DrawGridCellArea).
	if (attr.GetAcrossCols() > 0)
	{
		int cell_rows, cell_cols;
		attr.GetSize(&cell_rows, &cell_cols);
		int col_end = col + cell_cols + attr.GetAcrossCols();   // the column past the run
		if (col_end > grid.GetNumberCols())
			col_end = grid.GetNumberCols();

		wxRect run = rect;
		for (int i = col + cell_cols; i < col_end; i++)
			run.width += grid.GetColSize(i, grid.GetGridZoom());

		wxRect clip = rectCell;
		clip.x += rectCell.width;
		for (int i = col + cell_cols; i < col_end; i++)
		{
			grid.DrawCell(dc, ibGridCellCoords(row, i));

			clip.width = grid.GetColSize(i, grid.GetGridZoom());
			wxDCClipper clipper(dc, clip);
			SetTextColoursAndFont(grid, attr, dc, grid.IsInSelection(row, i));

			// read after the column is drawn: its renderer may be this one, and its value went in the same string
			grid.GetCellValue(row, col, m_cacheString);
			grid.DrawTextRectangle(dc, m_cacheString, run, attr);
			clip.x += clip.width;
		}

		wxDCClipper clipper(dc, rectCell);
		SetTextColoursAndFont(grid, attr, dc, isSelected);
		grid.GetCellValue(row, col, m_cacheString);
		grid.DrawTextRectangle(dc, m_cacheString, run, attr);
		return;
	}

	// ⭐ OVER THE COLUMNS ITS OWNER LET IT RUN ON OVER (SetOverflowCols), on either side: the text stays where the cell
	// aligns it, in a rectangle let out by what is over on the side it runs to — on both for a centred one, each by half —
	// and is drawn a column at a time, as across a run, over the columns it reaches and no more of those given.
	int cols_left, cols_right;
	attr.GetOverflowCols(&cols_left, &cols_right);
	if (cols_left > 0 || cols_right > 0)
	{
		int hAlign, vAlign;
		attr.GetAlignment(&hAlign, &vAlign);
		int cell_rows, cell_cols;
		attr.GetSize(&cell_rows, &cell_cols);

		// what is kept around the text: a pixel and a margin at each side (ibSpreadsheetTextWidth counts the same)
		int over = wxMax(0, GetBestSize(grid, attr, dc, row, col).GetWidth() + 4 - rectCell.width);
		if (hAlign & wxALIGN_CENTRE_HORIZONTAL)
			over = (over + 1) / 2;

		wxRect run = rect;
		if (hAlign & (wxALIGN_RIGHT | wxALIGN_CENTRE_HORIZONTAL))
		{
			run.x -= over;
			run.width += over;
		}
		if (!(hAlign & wxALIGN_RIGHT))
			run.width += over;

		const auto drawColumn = [&](int at, int x, int width) {
			grid.DrawCell(dc, ibGridCellCoords(row, at));

			wxDCClipper clipper(dc, wxRect(x, rectCell.y, width, rectCell.height));
			SetTextColoursAndFont(grid, attr, dc, grid.IsInSelection(row, at));

			// read after the column is drawn: its renderer may be this one, and its value went in the same string
			grid.GetCellValue(row, col, m_cacheString);
			grid.DrawTextRectangle(dc, m_cacheString, run, attr);
		};

		int x = rectCell.x;
		for (int i = col - 1; i >= wxMax(0, col - cols_left) && x > run.x; i--)
		{
			const int width = grid.GetColSize(i, grid.GetGridZoom());
			x -= width;
			if (width > 0)
				drawColumn(i, x, width);
		}

		x = rectCell.x + rectCell.width;
		const int col_end = wxMin(grid.GetNumberCols(), col + cell_cols + cols_right);
		for (int i = col + cell_cols; i < col_end && x < run.x + run.width; i++)
		{
			const int width = grid.GetColSize(i, grid.GetGridZoom());
			if (width > 0)
				drawColumn(i, x, width);
			x += width;
		}

		wxDCClipper clipper(dc, rectCell);
		SetTextColoursAndFont(grid, attr, dc, isSelected);
		grid.GetCellValue(row, col, m_cacheString);
		grid.DrawTextRectangle(dc, m_cacheString, run, attr);
		return;
	}

	if (attr.CanOverflow())
	{
		int hAlign, vAlign;
		attr.GetAlignment(&hAlign, &vAlign);

		int overflowCols = 0;
		int cols = grid.GetNumberCols();
		int best_width = GetBestSize(grid, attr, dc, row, col).GetWidth();
		int cell_rows, cell_cols;
		attr.GetSize(&cell_rows, &cell_cols); // shouldn't get here if <= 0
		if ((best_width > rectCell.width) && (col < cols) && grid.GetTable())
		{
			int i, c_cols, c_rows;
			for (i = col + cell_cols; i < cols; i++)
			{
				bool is_empty = true;
				for (int j = row; j < row + cell_rows; j++)
				{
					// check w/ anchor cell for multicell block
					grid.GetCellSize(j, i, &c_rows, &c_cols);
					if (c_rows > 0)
						c_rows = 0;
					if (!grid.IsEmptyCell(j + c_rows, i))
					{
						is_empty = false;
						break;
					}
				}

				if (is_empty)
				{
					rect.width += grid.GetColSize(i, grid.GetGridZoom());
				}
				else
				{
					i--;
					break;
				}

				if (rect.width >= best_width)
					break;
			}

			overflowCols = i - col - cell_cols + 1;
			if (overflowCols >= cols)
				overflowCols = cols - 1;
		}

		if (overflowCols > 0) // redraw overflow cells w/ proper hilight
		{
			hAlign = wxALIGN_LEFT; // if oveflowed then it's left aligned
			// 🛑 THE SEGMENTS START AT THE NEIGHBOUR'S OWN EDGE. `rect` is the TEXT rect — inflated by
			// one at the top of this method — so `rect.x + rectCell.width` lands one pixel INSIDE the
			// first overflow column, and that pixel's worth of text is never drawn: the same hole as
			// the `- 1`s below, at the first boundary.
			wxRect clip = rect;
			clip.x = rectCell.x + rectCell.width;
			// draw each overflow cell individually
			int col_end = col + cell_cols + overflowCols;
			if (col_end >= grid.GetNumberCols())
				col_end = grid.GetNumberCols() - 1;
			for (int i = col + cell_cols; i <= col_end; i++)
			{
				// redraw the cell to update the background
				ibGridCellCoords coords(row, i);
				grid.DrawCell(dc, coords);

				// 🛑⭐ THE WHOLE COLUMN, NOT ONE PIXEL SHORT OF IT. Overflowing text is drawn in
				// SEGMENTS, one per column it runs across, each clipped to that column — so the
				// segments have to TILE. Clipped to `size - 1` they do not: one pixel of text at every
				// column boundary was never painted, and the background showing through it reads as a
				// thin white line lying across the text (Max, 2026-08-28: "the line is still there,
				// where the letter is"). It is not a line at all — it is a hole.
				//
				// ⚠ AND THE ADVANCE HAD THE SAME `- 1`, so every following segment started a pixel
				// early: the holes were the visible half, a creeping misalignment the other.
				//
				// (The pixel was being left for the grid LINE at the boundary — which the line does not
				//  need: it is drawn AFTER the cells and paints that pixel itself. All the gap did was
				//  take a slice out of the text.)
				clip.width = grid.GetColSize(i, grid.GetGridZoom());
				wxDCClipper clipper(dc, clip);

				SetTextColoursAndFont(grid, attr, dc,
					grid.IsInSelection(row, i));

				grid.GetCellValue(row, col, m_cacheString);
				grid.DrawTextRectangle(dc, m_cacheString,
					rect, hAlign, vAlign);
				clip.x += grid.GetColSize(i, grid.GetGridZoom());
			}

			rect = rectCell;
			rect.Inflate(-1, 0);   // from the sides only - see the top of this method
			rect.width++;
		}
	}

	// now we only have to draw the text
	SetTextColoursAndFont(grid, attr, dc, isSelected);

	grid.GetCellValue(row, col, m_cacheString);
	grid.DrawTextRectangle(dc, m_cacheString,
		rect, attr);
}

// ----------------------------------------------------------------------------
// ibGridCellNumberRenderer
// ----------------------------------------------------------------------------

wxString ibGridCellNumberRenderer::GetString(const ibGrid& grid, int row, int col)
{
	ibGridTableBase* table = grid.GetTable();
	wxString text;
	if (table->CanGetValueAs(row, col, wxGRID_VALUE_NUMBER))
	{
		text.Printf(wxT("%ld"), table->GetValueAsLong(row, col));
	}
	else
	{
		text = table->GetValue(row, col);
	}

	return text;
}

void ibGridCellNumberRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected)
{
	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	SetTextColoursAndFont(grid, attr, dc, isSelected);

	wxRect rect = rectCell;
	rect.Inflate(-1);

	// draw the text right aligned by default
	grid.DrawTextRectangle(dc, GetString(grid, row, col), rect, attr,
		wxALIGN_RIGHT);
}

wxSize ibGridCellNumberRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	return DoGetBestSize(attr, dc, GetString(grid, row, col));
}

wxSize ibGridCellNumberRenderer::GetMaxBestSize(ibGrid& WXUNUSED(grid),
	ibGridCellAttr& attr,
	wxDC& dc)
{
	// In theory, it's possible that there is a value in min..max range which
	// is longer than both min and max, e.g. we could conceivably have "88" be
	// wider than both "87" and "91" with some fonts, but it seems something
	// too exotic to worry about in practice.
	wxSize size = DoGetBestSize(attr, dc, wxString::Format("%ld", m_minValue));
	size.IncTo(DoGetBestSize(attr, dc, wxString::Format("%ld", m_maxValue)));

	return size;
}

void ibGridCellNumberRenderer::SetParameters(const wxString& params)
{
	if (params.empty())
		return;

	wxString maxStr;
	const wxString minStr = params.BeforeFirst(',', &maxStr);

	if (!minStr.ToLong(&m_minValue) || !maxStr.ToLong(&m_maxValue))
	{
		wxLogDebug("Invalid ibGridCellNumberRenderer parameters \"%s\"", params);
	}
}

// ----------------------------------------------------------------------------
// ibGridCellFloatRenderer
// ----------------------------------------------------------------------------

ibGridCellFloatRenderer::ibGridCellFloatRenderer(int width,
	int precision,
	int format)
	: ibGridCellStringRenderer()
{
	SetWidth(width);
	SetPrecision(precision);
	SetFormat(format);
}

wxString ibGridCellFloatRenderer::GetString(const ibGrid& grid, int row, int col)
{
	ibGridTableBase* table = grid.GetTable();

	bool hasDouble;
	double val;
	wxString text;
	if (table->CanGetValueAs(row, col, wxGRID_VALUE_FLOAT))
	{
		val = table->GetValueAsDouble(row, col);
		hasDouble = true;
	}
	else
	{
		text = table->GetValue(row, col);
		hasDouble = ibNumberFormatter::FromString(text, &val);
	}

	if (hasDouble)
	{
		if (!m_format)
		{
			if (m_width == -1)
			{
				if (m_precision == -1)
				{
					// default width/precision
					m_format = wxT("%");
				}
				else
				{
					m_format.Printf(wxT("%%.%d"), m_precision);
				}
			}
			else if (m_precision == -1)
			{
				// default precision
				m_format.Printf(wxT("%%%d."), m_width);
			}
			else
			{
				m_format.Printf(wxT("%%%d.%d"), m_width, m_precision);
			}

			bool isUpper = ((m_style & wxGRID_FLOAT_FORMAT_UPPER) == wxGRID_FLOAT_FORMAT_UPPER);
			if ((m_style & wxGRID_FLOAT_FORMAT_SCIENTIFIC) == wxGRID_FLOAT_FORMAT_SCIENTIFIC)
				m_format += isUpper ? wxT('E') : wxT('e');
			else if ((m_style & wxGRID_FLOAT_FORMAT_COMPACT) == wxGRID_FLOAT_FORMAT_COMPACT)
				m_format += isUpper ? wxT('G') : wxT('g');
			else
				m_format += wxT('f');
		}

		text = ibNumberFormatter::Format(m_format, val);
	}
	//else: text already contains the string

	return text;
}

void ibGridCellFloatRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rectCell,
	int row, int col,
	bool isSelected)
{
	ibGridCellRenderer::Draw(grid, attr, dc, rectCell, row, col, isSelected);

	SetTextColoursAndFont(grid, attr, dc, isSelected);

	wxRect rect = rectCell;
	rect.Inflate(-1);

	// draw the text right aligned by default
	grid.DrawTextRectangle(dc, GetString(grid, row, col), rect, attr,
		wxALIGN_RIGHT);
}

wxSize ibGridCellFloatRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int row, int col)
{
	return DoGetBestSize(attr, dc, GetString(grid, row, col));
}

void ibGridCellFloatRenderer::SetParameters(const wxString& params)
{
	if (!params)
	{
		// reset to defaults
		SetWidth(-1);
		SetPrecision(-1);
		SetFormat(wxGRID_FLOAT_FORMAT_DEFAULT);
	}
	else
	{
		wxString rest;
		wxString tmp = params.BeforeFirst(wxT(','), &rest);
		if (!tmp.empty())
		{
			long width;
			if (tmp.ToLong(&width))
			{
				SetWidth((int)width);
			}
			else
			{
				wxLogDebug(wxT("Invalid ibGridCellFloatRenderer width parameter string '%s ignored"), params);
			}
		}

		tmp = rest.BeforeFirst(wxT(','));
		if (!tmp.empty())
		{
			long precision;
			if (tmp.ToLong(&precision))
			{
				SetPrecision((int)precision);
			}
			else
			{
				wxLogDebug(wxT("Invalid ibGridCellFloatRenderer precision parameter string '%s ignored"), params);
			}
		}

		tmp = rest.AfterFirst(wxT(','));
		if (!tmp.empty())
		{
			if (tmp[0] == wxT('f'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_FIXED);
			}
			else if (tmp[0] == wxT('e'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_SCIENTIFIC);
			}
			else if (tmp[0] == wxT('g'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_COMPACT);
			}
			else if (tmp[0] == wxT('E'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_SCIENTIFIC |
					wxGRID_FLOAT_FORMAT_UPPER);
			}
			else if (tmp[0] == wxT('F'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_FIXED |
					wxGRID_FLOAT_FORMAT_UPPER);
			}
			else if (tmp[0] == wxT('G'))
			{
				SetFormat(wxGRID_FLOAT_FORMAT_COMPACT |
					wxGRID_FLOAT_FORMAT_UPPER);
			}
			else
			{
				wxLogDebug("Invalid ibGridCellFloatRenderer format "
					"parameter string '%s ignored", params);
			}
		}
	}
}

// ----------------------------------------------------------------------------
// ibGridCellBoolRenderer
// ----------------------------------------------------------------------------

wxSize ibGridCellBoolRenderer::GetBestSize(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	int WXUNUSED(row),
	int WXUNUSED(col))
{
	return GetMaxBestSize(grid, attr, dc);
}

wxSize ibGridCellBoolRenderer::GetMaxBestSize(ibGrid& grid,
	ibGridCellAttr& WXUNUSED(attr),
	wxDC& WXUNUSED(dc))
{
	static wxPrivate::DpiDependentValue<wxSize> s_sizeCheckMark;

	// Get the check mark size in pixels if it hadn't been done yet or if the
	// DPI has changed.
	if (s_sizeCheckMark.HasChanged(&grid))
	{
		// SEAM vs wx: the box Draw draws - the grid's renderer's
		s_sizeCheckMark.SetAtNewDPI
		(
			grid.GetRenderer()->GetCheckBoxSize(&grid, wxCONTROL_CELL)
		);
	}

	return s_sizeCheckMark.Get();
}

void ibGridCellBoolRenderer::Draw(ibGrid& grid,
	ibGridCellAttr& attr,
	wxDC& dc,
	const wxRect& rect,
	int row, int col,
	bool isSelected)
{
	ibGridCellRenderer::Draw(grid, attr, dc, rect, row, col, isSelected);

	int hAlign = wxALIGN_LEFT;
	int vAlign = wxALIGN_CENTRE_VERTICAL;
	attr.GetNonDefaultAlignment(&hAlign, &vAlign);

	const wxRect checkBoxRect =
		wxGetContentRect(GetBestSize(grid, attr, dc, row, col),
			rect, hAlign, vAlign);

	bool value;
	if (grid.GetTable()->CanGetValueAs(row, col, wxGRID_VALUE_BOOL))
	{
		value = grid.GetTable()->GetValueAsBool(row, col);
	}
	else
	{
		wxString cellval(grid.GetTable()->GetValue(row, col));
		value = ibGridCellBoolEditor::IsTrueValue(cellval);
	}

	int flags = wxCONTROL_CELL;
	if (value)
		flags |= wxCONTROL_CHECKED;

	// SEAM vs wx: the grid's renderer draws the box - the theme's, as the bool editor's ibCheckBox; wx asked the
	// native one
	grid.GetRenderer()->DrawCheckBox(&grid, dc, checkBoxRect, flags);
}

#endif // wxUSE_GRID

