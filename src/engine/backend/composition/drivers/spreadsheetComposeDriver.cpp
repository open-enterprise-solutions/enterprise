#include "backend/composition/drivers/spreadsheetComposeDriver.h"
#include "backend/backend_localization.h"                   // ibTranslateString — an appearance's format, in the language in force
#include "backend/backend_composition.h"                    // ibStoredValue — …unpacked from the appearance
#include "backend/system/value/valueSpreadsheetDetails.h"   // what a cell is stamped with — value + its links
#include "backend/session/session.h"                        // ibSession::RunState — the lines hear a cancel
#include "core/composition/compositionTheme.h"              // ibCompositionTheme — what the tints and the grid are

#include <algorithm>   // std::min — MSVC drags it in transitively, libstdc++ does not
#include <map>         // the per-level field counts the dimension layout is built from

namespace {
// One level of nesting, spelled in spaces. The indent is DECORATION over the outline group —
// the group is what actually folds; this is what makes the shape readable while everything is
// expanded, which is how a report is usually read.
constexpr int kIndentPerLevel = 3;
// HOW WIDE THE GAP BETWEEN TWO OUTPUTS IS. Two lines, because one reads as a row that failed to
// print rather than as the end of a report.
constexpr int kSectionGapLines = 2;

// COLUMN WIDTH FROM CONTENT. There is no device context here (this is the backend), so the width is
// counted in CHARACTERS and turned into pixels by an average glyph — near enough for a column that
// only has to stop clipping, and wrong in neither direction by more than a character or two.
// Clamped at both ends: never below the sheet's own default, never so wide that one long string
// pushes every other column off the screen.
constexpr int kPixelsPerChar = 7;
constexpr int kCellPadding   = 12;
constexpr int kMinColWidth   = 70;
constexpr int kMaxColWidth   = 420;

// ⭐ THE COLOURS ARE THE THEME'S (ibCompositionTheme). A grouping row and the header are tinted so the
// structure reads at a glance while the report is scrolled; the deeper the level, the paler the tint, so
// nesting is visible without a second mechanism. What the tints ARE is the palette a person picked on the
// Other settings page — they stood here as constants until 2026-09-29, and the first theme is them, colour for
// colour.

// ⭐⭐ THE GRID — what makes a printed report a TABLE rather than tinted stripes. A column is read
// DOWNWARD, and the eye needs to know where it ends sideways; a tint says "a level starts here" and
// says nothing at all about where a column is.
//
// ⚠ EVERY ROW IS CLOSED — verticals AND a line under it (Max, 2026-08-28: *"note that there is no
// line between the items"*). I left the horizontals out at first, reasoning that a line under every
// row would fight the tint; it does not — the tint is a FILL and the line is an EDGE, and a table
// whose rows run into one another is read by following a colour rather than a row.
//
// It also puts the bottom of the frame where it belongs. Drawn by the TOTAL row, as it was for an
// hour, the frame simply had no bottom whenever a report declared no resources — an edge that
// depends on whether some row happened to be there is not an edge.
//
// One pen for the whole table, made once per output from its theme — every edge of every cell is drawn with it.
ibSpreadsheetBorderDescription GridPen(const ibCompositionTheme& theme)
{
	ibSpreadsheetBorderDescription pen;
	pen.m_style  = ibPenStyle_Solid;
	pen.m_colour = theme.m_gridLine;
	pen.m_width  = 1;
	return pen;
}

// ONE CELL'S SHARE OF THE GRID — its verticals always, its horizontals when it is on an edge. Both
// the header and the rows draw through here, so the table cannot come out with two kinds of line.
void BoxCell(ibSpreadsheetObject& area, int row, int col, bool top, bool bottom,
	const ibSpreadsheetBorderDescription& pen)
{
	area.SetCellBorderLeft(row, col, pen);
	area.SetCellBorderRight(row, col, pen);
	if (top)
		area.SetCellBorderTop(row, col, pen);
	if (bottom)
		area.SetCellBorderBottom(row, col, pen);
}

// ⭐ A CELL'S LINK NAME, `Link_<row:8>_<col:4>` — one rule for every line written where it lands (PrintRow,
// WriteCrossTable), so a grouping's cell and a table's are found back the same way.
// ⚠ THE DIGITS BY HAND. `wxString << int` formats through a printf, and this name is spelled for every cell of the
// sheet — a quarter of the writing, in the samples (2026-09-12, Debug).
// ⚠ …AND AT A FIXED WIDTH, so the names come out in increasing order and each lands at the end of the sheet's
// parameters without a search (SetParameter is hinted there). A line was an area of its own, put by PutArea, whose
// `Cell_<col>_<row>_<col>` did not sort in the order it was written: the hint missed, and a third of composing 103
// thousand movements went on searching the sheet's parameters for every cell (2026-11-16).
ibString LinkName(int row, int col)
{
	ibChar text[32];
	size_t n = 0;
	const auto put = [&text, &n](int value, size_t width) {
		ibChar digits[12];
		size_t count = 0;
		unsigned int u = static_cast<unsigned int>(value < 0 ? 0 : value);
		do { digits[count++] = static_cast<ibChar>(ibT('0') + u % 10); u /= 10; } while (u != 0);
		while (count < width && count < sizeof(digits) / sizeof(digits[0]))
			digits[count++] = ibT('0');
		while (count > 0)
			text[n++] = digits[--count];
	};
	for (const ibChar* p = ibT("Link_"); *p != 0; ++p)
		text[n++] = *p;
	put(row, 8);
	text[n++] = ibT('_');
	put(col, 4);
	return ibString(text, n);
}

// (A DETAIL ROW IS NOT BLANK PAPER — its fill is the theme's too, m_detailFill: left untinted it comes out
//  pure white between the tinted group rows, and pure white is the loudest thing on a page of soft colour.
//  Max, 2026-08-19: "the last row stands out all white; give it something very neutral".)

// The horizontal ibAlignment, in the sheet's word for it — the sheet's centre is ibAlignmentHorz_Center.
int SheetAlignmentOf(const ibCompositionAttr& attr)
{
	return attr.m_horizontalAlignment == ibAlignment_Right ? ibAlignmentHorz_Right
		: attr.m_horizontalAlignment == ibAlignment_CenterHorizontal ? ibAlignmentHorz_Center : ibAlignmentHorz_Left;
}

// ⭐ WHAT A COMPOSITION DRAWS A CELL WITH, laid onto the sheet's cell — the walk's conditional appearance
// (ibCompositionAttr), over what the theme gave the cell. The report's own taking of it: a sheet's cell has properties
// a list's widget does not, and whatever the contract comes to carry for them is laid on here. (Its text is the
// cell's value side — see where the text is written.)
void ApplyAttr(ibSpreadsheetObject& area, int row, int col, const ibCompositionAttr& attr)
{
	if (attr.m_backgroundColour.IsOk())
		area.SetCellBackgroundColour(row, col, attr.m_backgroundColour);
	if (attr.m_textColour.IsOk())
		area.SetCellTextColour(row, col, attr.m_textColour);
	if (attr.m_font.IsSaid())
		area.SetCellFont(row, col, attr.m_font.Over(area.GetCellFont(row, col)));   // over the theme's, not instead of it
	if (attr.m_horizontalAlignment != ibAlignment_Default)
		area.SetCellAlignment(row, col, SheetAlignmentOf(attr), ibAlignmentVert_Center);
}

// …and over a cell's description, for the table written a whole cell at a time (SetCell).
void ApplyAttr(ibSpreadsheetCellDescription& cell, const ibCompositionAttr& attr)
{
	if (attr.m_backgroundColour.IsOk())
		cell.m_backgroundColour = attr.m_backgroundColour;
	if (attr.m_textColour.IsOk())
		cell.m_textColour = attr.m_textColour;
	if (attr.m_font.IsSaid())
		cell.m_font = attr.m_font.Over(cell.m_font.Over(ibDefaultSpreadsheetFont()));
	if (attr.m_horizontalAlignment != ibAlignment_Default) {
		cell.m_alignHorz = SheetAlignmentOf(attr);
		cell.m_alignVert = ibAlignmentVert_Center;
	}
}

} // namespace

// ⭐ THE SHAPE IS ASKED FOR ONCE, HERE, and everything downstream reads the answer off these three
// members rather than working it out again. The axis of a column is the OUTPUT INFO's answer
// (AxisOf) and not a comparison this file makes: a printer that re-derived it would be a second
// place holding the same rule, and the two drift.
void ibSpreadsheetComposeDriver::OnOutputBegin(const ibCompositionOutputInfo& info)
{
	m_columnTotalCells.clear();
	m_columnTotalSubtotals.clear();
	m_columnTotalAttrs.clear();
	m_crossGrandTotalAttr.reset();
	m_crossHasAttr = false;
	m_rowLevels = info.m_rowLevels;
	m_colLevels = 0;
	m_measureAt.clear();
	m_colPath.clear();
	m_colKeys.clear();
	m_colSubtotalKeys.clear();
	m_crossRows.clear();
	m_crossDetailRows = 0;
	m_detailsAcross = info.m_detailsAxis == ibTotalsAxis::Columns;
	// THE PALETTE, and the grid's pen made from it — a host that names none gets the platform's first.
	m_theme   = info.m_theme != nullptr ? info.m_theme : ibCompositionThemes().front();
	m_gridPen = GridPen(*m_theme);

	std::vector<int> columnDepths;
	for (size_t i = 0; i < info.m_schema.size(); ++i) {
		switch (info.AxisOf(info.m_schema[i])) {
		case ibCompositionAxis::Columns:
			// COUNT LEVELS, NOT COLUMNS. A level may group by several fields, so counting entries
			// here would make a two-field column heading look like two levels deep — the same slip
			// that once dropped the last row level off the page.
			if (std::find(columnDepths.begin(), columnDepths.end(), info.m_schema[i].m_level) == columnDepths.end())
				columnDepths.push_back(info.m_schema[i].m_level);
			break;
		case ibCompositionAxis::None:
			if (info.m_schema[i].m_role == ibQueryLowering::ibColumnRole::Measure)
				m_measureAt.push_back(i);
			break;
		default:
			break;
		}
	}
	m_colLevels = columnDepths.size();

	// ⭐ AND THE TABLE LAYOUT IS ONLY TAKEN WHEN THERE IS SOMETHING TO LAY OUT ACROSS. An output with
	// no column axis is the ordinary report, printed as it arrives — the streaming path is not a
	// fallback here, it is the right answer for the shape that has a known width.
	// ⭐ …AND RECORDS READING ACROSS THE PAGE ARE A COLUMN LEVEL, though no DIMENSION column marks
	// them: their key is what each record says. Counted as one, because that is what they are — one
	// level of column headings — and without it a table whose columns are its records would come out
	// as an ordinary report, laid out down the page.
	// …ONE MORE LEVEL, not "at least one": the records are the DEEPEST column level, under whatever
	// groupings stand above them (Max's structure: Attribute2 → Attribute21 → Detail records). Read
	// as a floor of its own, the header gets its line and the groupings above it get their folds.
	if (m_detailsAcross)
		++m_colLevels;
	m_cross = (m_colLevels > 0) && (info.m_kind == ibCompositionOutputKind::Table);
	m_schema = info.m_schema;
	// ⭐ AND WHAT TO WRITE OVER EACH COLUMN — the composition's answer, not the query's name. Taken
	// whole, because the header is printed later (a table has no width until its last row arrives)
	// and the info does not outlive this call.
	m_titles.clear();
	m_titles.reserve(info.m_schema.size());
	for (size_t i = 0; i < info.m_schema.size(); ++i)
		m_titles.push_back(info.TitleOf(i));
	// …AND WHAT EACH COLUMN IS A READING OF, for the cells rather than for the header. Asked the
	// same way and taken here for the same reason: the info does not outlive this call, and a table
	// binds its cells long after it.
	m_paths.clear();
	m_paths.reserve(info.m_schema.size());
	for (size_t i = 0; i < info.m_schema.size(); ++i)
		m_paths.push_back(info.PathOf(i));
	// …AND HOW EACH COLUMN WRITES ITS FIGURES — the format its field's APPEARANCE says, in the language in
	// force, else the one its type gives (ibQueryOutputColumn::GetTypeDesc) — the way a list column's Format stands
	// over its type (GetFormatFromColumn). Once here rather than once per cell.
	m_formats.clear();
	m_formats.resize(info.m_schema.size());
	for (size_t i = 0; i < info.m_schema.size(); ++i) {
		ibFormatString& format = m_formats[i];
		const ibString said = ibTranslateString(
			ibStoredValue(info.AppearanceOf(i).ValueInForce(ibAppearanceParameter::Format), info.m_metaData).GetString()).GetString();
		if (said.IsEmpty() || !ibFormatString::Parse(said, format)) {
			format = ibFormatString();
			ibFormatString::FromTypeDesc(info.m_schema[i].GetTypeDesc(), format);
		}
		// …and the report's own rule, where the format says nothing of its own: nothing is written empty.
		if (!format.m_number.m_zero)
			format.m_number.m_zero = ibString();
		if (!format.m_date.m_empty)
			format.m_date.m_empty = ibString();
	}
	// …AND WHICH OF THEM ARE SHOWN, taken here for the same reason as the two above: the layout is
	// decided later and the info does not outlive this call. And how they hang, for the same reason.
	m_shown = info.m_shown;
	m_columnTree = info.m_columnTree;
	// AN OUTPUT STARTS ITS OWN DESCENT. Outputs share the sheet, not their trees: a cell of the
	// second report standing under a heading of the first would be a link nobody can follow back.
	m_chainAtLevel.clear();
	// ⭐ AND THE OUTPUT'S NAME IS TAKEN, which is the whole reason it travels. It was written by the
	// composer and read by nobody (audit § C8, "write-only"), so a report of two outputs printed two
	// blocks of figures with nothing to say which was which — and naming them is exactly what the
	// structure window offers a person to do.
	m_outputName  = info.m_name;
	m_outputCount = info.m_outputCount;

	TakeSchema(info.m_schema);
}

// ⭐ WHICH HEADING THIS IS, asked of the walk instead of read off `hasChildren`. A row heading with
// no columns under it and a column heading are both "a node with children"; only the depth and the
// seam say which, and the seam is what OnOutputBegin was told.
void ibSpreadsheetComposeDriver::OnGroupBegin(const ibCompositionLine& line, const std::vector<ibValue>& values)
{
	if (!m_cross) {
		PrintRow(line, values);   // the ordinary report, printed as it arrives
		return;
	}
	OnCrossHeading(line.m_level, ThemeOf(line), line.m_attr, values);
}

// A COLUMN — a heading that reads ACROSS the page. The walk says so now (it knows each level's
// axis), where this driver used to work it out from the depth and the row-level count it had been
// told separately. Same drawing, one fewer thing to keep in step.
void ibSpreadsheetComposeDriver::OnColumn(const ibCompositionLine& line,
	const std::vector<ibValue>& values)
{
	if (!m_cross)
		return;   // no column axis in this output — there is nowhere across to write
	// WHERE IT IS DRAWN across the sheet — the rung plus the step into its tree, the same number the
	// row axis lays out by. (It was `line.Page()` computed at the callsite; the line states it now.)
	if (line.m_kind == ibSelectorNodeKind::Detail)
		PrintCrossDetail(line.Page(), ThemeOf(line), line.m_attr, values);
	else
		OnCrossHeading(line.Page(), ThemeOf(line), line.m_attr, values);
}

// ⭐⭐ A HEADING IS CLOSED — everything under it has been written, so its figures are final.
//
// 🛑 THIS IS WHERE THE GRAND TOTAL BELONGS, and the lack of it is why the total used to be stashed
// in a field: a pre-order walk hands the root over FIRST, so printing it as it arrived put the sum
// of everything above the first group, where a reader looks for column titles (Max, 2026-08-21:
// "the totals must always be at the end"). Closing the root IS the end of the section, so the line
// goes here and nothing has to be remembered between two events.
void ibSpreadsheetComposeDriver::OnGroupEnd(const ibCompositionLine& line, const std::vector<ibValue>& values)
{
	if (m_document == nullptr || m_cross)
		return;   // a table writes its totals with the table itself (WriteCrossTable)
	// ⭐ "IS THIS THE ROOT" IS A QUESTION ABOUT THE RUNG, not about where the node is drawn — a folder
	// deep inside the first rung is still rung zero, and its page number is not. The two callers used
	// to disagree on exactly this (`Page()` from the walk, `m_level` from the RAM composer); they agree
	// wherever indent is zero, which is why nothing has shown it yet.
	if (line.m_level != 0 || !m_hasMeasures)
		return;   // only the root carries the grand total, and only where there are figures to show
	WriteTotalLine(0, values, /*grand*/true, line.m_attr);
	m_hasGrandTotal = false;   // …written here, so the end of the output has nothing left to do
}

// ⭐⭐ A DETAIL RECORD IS A LINE OF THE TABLE, WITH CELLS ACROSS IT (Max, 2026-08-26: "its own line,
// cells by the columns").
//
// 🛑 IT USED TO BE DROPPED, and the note here argued the drop: "a cell holds what was computed, not
// what it was computed from". That answered a question nobody asked. A detail record was never
// going INTO a cell — it is a ROW, exactly like a heading is, and what stands across a row are its
// columns. The fold hangs its cells under it (ibStreamingFold::Feed), and a row of a table whose
// figures happen to come from ONE source row is still a row of that table. What made the argument
// look right was the shape the fold had: the detail level came after the column keys, so a detail
// really did land inside a cell — a defect of the ladder, read as a fact about detail records.
//
// Its own values go where a heading's do: down the leftmost area, one line, indented past the last
// grouping. Empty ones are skipped — a record is identified by what it says, not by its blanks.
void ibSpreadsheetComposeDriver::OnRow(const ibCompositionLine& line, const std::vector<ibValue>& values)
{
	if (!m_cross) {
		PrintRow(line, values);
		return;
	}
	PrintCrossDetail(line.m_level, ThemeOf(line), line.m_attr, values);
}

void ibSpreadsheetComposeDriver::PrintCrossDetail(int level, const ibCompositionTheme& theme,
	ibCompositionLineAttr* attr, const std::vector<ibValue>& values)
{
	if (attr != nullptr)
		m_crossHasAttr = true;   // …kept below, wherever this record lands

	// ITS FIGURES, pulled out by role — the same as for a heading, because in a table a record IS
	// figured like one: COUNT is 1, SUM is the value (see ibStreamingFold::Finish).
	std::vector<ibValue> measures;
	measures.reserve(m_measureAt.size());
	for (const size_t slot : m_measureAt)
		measures.push_back(slot < values.size() ? values[slot] : ibValue());

	// ⭐⭐ A RECORD ON THE COLUMN AXIS IS A COLUMN, NOT A LINE. Same node, same kind, the other way
	// round: down the page each record is a line of the table, across it each one is a column of its
	// own — its key is what the record SAYS, and its figures are the cell where it meets the heading
	// it hangs under (Max, 2026-08-26: "exactly as in the rows, so in the columns").
	if (m_detailsAcross) {
		std::vector<ibValue> key;
		for (size_t i = 0; i < m_schema.size() && i < values.size(); ++i)
			if (m_schema[i].m_role == ibQueryLowering::ibColumnRole::Detail && !values[i].IsEmpty())
				key.push_back(values[i]);
		if (key.empty())
			key.push_back(ibValue(static_cast<int>(m_colKeys.size() + 1)));   // a record with nothing to show still owns a column

		// ⚠ IT IS THE DEEPEST COLUMN LEVEL, NOT A KEY OF ITS OWN. The groupings it hangs under are
		// already on `m_colPath`, and a record replaces only the floor it stands on — clearing the
		// path would take every record out of its group and flatten the header.
		if (m_colPath.size() >= m_colLevels)
			m_colPath.resize(m_colLevels - 1);
		m_colPath.push_back(key);
		const size_t at = ColumnKeyIndex(m_colPath);
		if (m_crossRows.empty()) {
			m_columnTotalCells[at] = measures;     // …under the root: what that column adds up to
			KeepAttr(m_columnTotalAttrs, m_colPath, attr);
		}
		else {
			m_crossRows.back().m_cells[at] = measures;
			KeepAttr(m_crossRows.back().m_crossingAttrs, m_colPath, attr);
		}
		++m_crossDetailRows;
		return;
	}

	CrossRow row;
	row.m_detail = true;
	row.m_theme  = &theme;
	if (attr != nullptr)
		row.m_attr = std::make_unique<ibCompositionLineAttr>(std::move(*attr));
	// PAST THE LAST GROUPING, whatever the fold numbered it. The tint and the indent are what a
	// reader sees, and both are about where the line sits UNDER the headings — not about which
	// level of the config produced it.
	row.m_level  = static_cast<int>(m_rowLevels) + 1;

	// WHAT THE RECORD SAYS, side by side in the heading area — the fields the query projects, in
	// the order it projects them. The dimensions are already written on the headings above and the
	// measures stand in the cells, so neither is repeated here.
	for (size_t i = 0; i < m_schema.size() && i < values.size(); ++i) {
		if (m_schema[i].m_role != ibQueryLowering::ibColumnRole::Detail)
			continue;
		if (!values[i].IsEmpty())
			row.m_heading.push_back(values[i]);
	}

	row.m_measures = measures;

	m_colPath.clear();   // a new line starts a new sweep across the columns
	m_crossRows.push_back(std::move(row));
	++m_crossDetailRows;
}

void ibSpreadsheetComposeDriver::TakeSchema(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema)
{
	if (m_document == nullptr)
		return;

	// ⭐ AN OUTPUT IS A SECTION OF ONE SHEET (Max). The composition hands its outputs to the SAME
	// driver, one after another, and each prints below the previous one — so the document is
	// cleared for the FIRST section only.
	//
	// Clearing on every section is what would make a second output erase the first: the report
	// would show whichever output happened to print last and look as if the others were never
	// declared. A NEW COMPOSITION still replaces the old one — the run starts with m_started false
	// (change a filter, press Compose again), and appending there would double the data.
	// ⚠ ONE FLAG ANSWERS "IS THIS THE FIRST SECTION", and everything that depends on it reads THAT
	// one. Clearing keyed on `m_started` while the heading and the freeze keyed on
	// `m_rowsWritten == 0` are the same question asked two ways — and they disagree the moment a
	// first output returns NO ROWS: the second one then prints the title again and freezes a second
	// time, which is the "scroll does nothing" fault by another road.
	const bool firstSection = !m_started;
	if (firstSection) {
		m_document->ClearSpreadsheet();
		m_rowsWritten = 0;
		m_started = true;
	}
	else {
		// ⭐ A CLEAR GAP BETWEEN SECTIONS (Max). One blank line is not a separation — it reads as a
		// row that failed to print. Two say "this report ended, another begins", which is what a
		// person needs to see before the next header.
		//
		// Written at level 0 and left WHITE: the gap belongs to no grouping, and tinting it would
		// make it look like a heading of its own.
		for (int line = 0; line < kSectionGapLines; ++line) {
			std::shared_ptr<ibSpreadsheetObject> gap(std::make_shared<ibSpreadsheetObject>());
			gap->SetCellValue(0, 0, ibEmptyString);
			m_document->PutArea(gap, 0);
		}
	}

	// ⭐ A TABLE HAS NO WIDTH YET. Its columns are the DISTINCT column keys, and the first of them
	// has not arrived — so there is nothing to lay out, nothing to head, and nothing to freeze. All
	// of it is written by WriteCrossTable, where the width is finally known.
	//
	// The section above it still happened: clearing, and the gap after a previous output, are about
	// where this output STARTS, which is known now and stops being knowable later — and so is
	// WHETHER THIS IS THE FIRST section, which is what decides the freeze. Carried rather than
	// re-derived at print time: "is this the first section" asked a second way is exactly the fault
	// the flag above exists to prevent.
	if (m_cross) {
		m_crossFirstSection = firstSection;
		return;
	}

	// ⭐⭐ THE LAYOUT IS THE REPORT'S, NOT THE QUERY'S. A schema is a list of columns; a report is
	// three different things laid out three different ways, and the roles the lowering stamps say
	// which is which:
	//
	//   * DIMENSIONS stack into ONE column, read DOWN the page — each level indented under the one
	//     above. Giving every level its own column spreads a two-level report across the screen and
	//     leaves both columns mostly empty.
	//   * MEASURES take a column each, numbers to the right — those are the figures the eye scans.
	//   * DETAILS (a query with no TOTALS at all) are the ordinary case: a column each.
	m_layout.assign(schema.size(), -1);
	m_dimLevel.assign(schema.size(), -1);
	m_band.assign(schema.size(), 0);

	// ⭐ A LEVEL MAY BE MADE OF SEVERAL FIELDS, AND THEY ARE WELDED TOGETHER (Max): they belong to
	// ONE heading, so they are written SIDE BY SIDE on its row — not one under another, which would
	// read as three levels where the author declared one.
	//
	// So the dimension area is as wide as the widest level, and a field's column is its position
	// INSIDE its level. Counting dimension columns as if each were a level — which is what this did
	// — put the second field of one level where the next level belonged, and the last level fell off
	// the page: exactly the "the date disappears" report.
	size_t widestLevel = 1;
	{
		std::map<int, size_t> perLevel;
		for (const ibQueryLowering::ibQueryOutputColumn& column : schema)
			if (column.m_role == ibQueryLowering::ibColumnRole::Dimension)
				widestLevel = std::max(widestLevel, ++perLevel[column.m_level]);
	}

	int next = 0;
	const int dimBase = next;
	std::map<int, int> filledInLevel;   // level -> how many of its fields are already placed
	bool anyDimension = false;
	for (size_t i = 0; i < schema.size(); ++i)
		if (schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension) { anyDimension = true; break; }
	if (anyDimension)
		next += static_cast<int>(widestLevel);
	// ⭐ HOW WIDE THE DIMENSION AREA IS — 0 when this output has no dimensions at all (resources with
	// no grouping: one grand total over everything). A total line writes its caption INSIDE that
	// area; with no area there is no free column, and writing into column 0 anyway would overwrite
	// the first FIGURE with the word "Total".
	m_dimWidth = anyDimension ? static_cast<int>(widestLevel) : 0;

	for (size_t i = 0; i < schema.size(); ++i)
		if (schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension) {
			const int level = schema[i].m_level;
			m_dimLevel[i] = level;
			m_layout[i] = dimBase + filledInLevel[level]++;   // its place INSIDE its own level
		}
	int deepestLevel = 0;
	for (const int level : m_dimLevel)
		deepestLevel = std::max(deepestLevel, level + 1);

	// ⭐⭐ …AND EVERY OTHER COLUMN WHERE THE OUTPUT HANGS IT (ibCompositionOutputInfo::m_columnTree), laid out by the
	// table's own law in sheet cells (ibCompositionColumnLayout, docs/private/selected-field-groups.md §5.5). The tree
	// already holds the report's order: the details as they were asked for, and THE RESOURCES LAST unless a group
	// holds them (Max, 2026-08-28 — in schema order `COUNT(Number)` landed second, between two fields, and the
	// figures a reader scans were scattered through the text ones). A projected field nobody shows is not in it at
	// all — not blanked, absent, header and width with it (m_shown). With no group: a column each, on one line.
	ibCompositionColumnLayout columns;
	columns.Rebuild(m_columnTree, next, std::max(1, deepestLevel));
	for (const ibCompositionColumnPlacement& place : columns.GetPlacements())
		if (place.m_column < schema.size()) {
			m_layout[place.m_column] = place.m_col;
			m_band[place.m_column]   = place.m_band;
		}
	m_columnCount = next + columns.GetColumnCount();
	m_lineBands   = columns.GetRowBandCount();
	WidenTo(m_columnCount, firstSection);

	// ONE PRINTED LINE, CELL BY CELL — the dimension area spans every band; every other cell is a placement's main
	// cell, or covered by one.
	m_lineSpans.assign(static_cast<size_t>(m_lineBands * std::max(m_columnCount, 0)), LineSpan());
	const auto lineAt = [this](int band, int col) -> LineSpan& {
		return m_lineSpans[static_cast<size_t>(band * m_columnCount + col)];
	};
	for (int col = 0; col < m_dimWidth; ++col) {
		lineAt(0, col).m_rows = m_lineBands;
		lineAt(0, col).m_cols = 1;
	}
	for (const ibCompositionColumnPlacement& place : columns.GetPlacements()) {
		LineSpan& span = lineAt(place.m_band, place.m_col);
		span.m_rows = place.m_bandSpan;
		span.m_cols = place.m_colSpan;
		span.m_ruleRight = !place.m_mergedRight;
	}
	for (const ibCompositionColumnPlacement& place : columns.GetPlacements())
		if (place.m_mergedRight && place.m_col + place.m_colSpan < m_columnCount)
			lineAt(place.m_band, place.m_col + place.m_colSpan).m_ruleLeft = false;

	// HAS THIS OUTPUT ANY FIGURES? The grand-total row (depth 0) carries no dimension value — it
	// stands for everything — so with no measures it has nothing at all to say, and printing it
	// leaves a blank stripe above the first heading.
	m_hasMeasures = false;
	for (const ibQueryLowering::ibQueryOutputColumn& column : schema)
		if (column.m_role == ibQueryLowering::ibColumnRole::Measure) { m_hasMeasures = true; break; }

	// THE TITLE AND THE PARAMETER LINES BELONG TO THE REPORT, not to each section — repeating them
	// over every output would say the same thing three times on one page.
	if (firstSection)
		WriteHeading();
	WriteOutputCaption();

	// THE HEADER IS AS TALL AS THE DIMENSIONS ARE DEEP: one line per level, each naming its own
	// level, stacked in the same column they will be read in — or as the groups' titles need, where
	// they need more (the layout was told the first, and answers the deeper of the two). A measure
	// names itself on the first line and its column stays clear underneath. Written as ONE area, put
	// at level 0 — a heading is not inside any grouping.
	const int headerRows = columns.GetHeaderBandCount();
	std::shared_ptr<ibSpreadsheetObject> header(std::make_shared<ibSpreadsheetObject>());
	// …cell by cell, as a line is (m_lineSpans): every cell of it a main one or covered by one.
	std::vector<LineSpan> headerSpans(static_cast<size_t>(headerRows * std::max(m_columnCount, 0)));
	const auto headerAt = [&headerSpans, this](int row, int col) -> LineSpan& {
		return headerSpans[static_cast<size_t>(row * m_columnCount + col)];
	};
	// ⭐⭐ A COLUMN THAT SAYS ONE THING SAYS IT OVER THE WHOLE HEIGHT (Max, 2026-08-28: *"make the
	// cells merge when they are in the same space… and centre them"*, and then *"use the room
	// sensibly — if a resource or an extra field lands with emptiness above it, let it use that
	// place"*).
	//
	// The header is as tall as the groupings are deep, because the dimension column has to carry
	// `Ref` over `Date` — one line per LEVEL. Every OTHER column has a single title and nothing to
	// say on the remaining lines, and left alone it sits on its own line with blank cells over or
	// under it, which reads as a column whose heading went missing.
	//
	// ⚠ THE QUESTION IS "HOW MANY THINGS DOES THIS COLUMN SAY", not "which role is it". Asking the
	// role would answer the resources only, and the emptiness is not theirs alone: a dimension that
	// exists at the second level but not at the first has the SAME blank cell, just above instead of
	// below. Counting the captions covers both, and covers whichever new case is next by construction.
	//
	// (The columns past the dimension area say one thing each by construction, and the layout gives each the height
	// it has: the whole header for a plain column, its own band in a stack — ibCompositionColumnLayout.)
	std::vector<int> captions(static_cast<size_t>(std::max(0, m_dimWidth)), 0);
	for (size_t i = 0; i < schema.size(); ++i)
		if (m_dimLevel[i] >= 0 && m_layout[i] >= 0 && m_layout[i] < m_dimWidth)
			++captions[static_cast<size_t>(m_layout[i])];
	for (int col = 0; col < m_dimWidth; ++col) {
		if (captions[static_cast<size_t>(col)] == 1 && headerRows > 1) {
			headerAt(0, col) = LineSpan{ headerRows, 1 };   // alone: one cell, the whole height
			continue;
		}
		for (int row = 0; row < headerRows; ++row)
			headerAt(row, col) = LineSpan{ 1, 1 };
		// …and where the groups' titles make the header deeper than the levels, the deepest level's line takes
		// the rest of the height rather than leaving blank cells under it.
		if (deepestLevel >= 1 && headerRows > deepestLevel) {
			headerAt(deepestLevel - 1, col).m_rows = headerRows - deepestLevel + 1;
			for (int row = deepestLevel; row < headerRows; ++row)
				headerAt(row, col) = LineSpan();
		}
	}
	// WHAT A PERSON READS OVER THE COLUMN — the composition's title for it. The query's NAME is
	// what a script looks the column up by and may have been qualified to stay unique; the
	// header is not the place that difference should ever show (see m_titles).
	for (size_t i = 0; i < schema.size(); ++i) {
		const int col = m_layout[i];
		if (m_dimLevel[i] < 0 || col < 0 || col >= m_dimWidth)
			continue;
		const bool alone = headerAt(0, col).m_rows == headerRows && headerRows > 1;
		const int row = alone ? 0 : std::max(0, m_dimLevel[i]);   // one header line per LEVEL, not per dimension column
		const ibString caption = ColumnTitle(i, schema);
		header->SetCellValue(row, col, caption);
		m_widest[static_cast<size_t>(col)] = std::max(m_widest[static_cast<size_t>(col)], caption.length());
		if (headerAt(row, col).m_rows > 1)   // taller than its line: beside the middle of its height
			header->SetCellAlignment(row, col, ibAlignmentHorz_Left, ibAlignmentVert_Center);
	}
	// …and over every other column what the layout puts there: its title, or its group's — a group's over the
	// middle of what it holds, a column's, where it is taller or wider than its place, beside the middle of it.
	for (const ibCompositionHeaderCell& place : columns.GetHeaderCells()) {
		headerAt(place.m_band, place.m_col) = LineSpan{ place.m_bandSpan, place.m_colSpan };
		const bool ofGroup = place.m_column == ibCompositionColumnNode::npos;
		const ibString caption = ofGroup ? place.m_title : ColumnTitle(place.m_column, schema);
		header->SetCellValue(place.m_band, place.m_col, caption);
		if (place.m_colSpan == 1)   // a title over several columns widens none of them
			m_widest[static_cast<size_t>(place.m_col)] = std::max(m_widest[static_cast<size_t>(place.m_col)], caption.length());
		if (ofGroup)
			header->SetCellAlignment(place.m_band, place.m_col, ibAlignmentHorz_Center, ibAlignmentVert_Center);
		else if (place.m_bandSpan > 1 || place.m_colSpan > 1)
			header->SetCellAlignment(place.m_band, place.m_col, ibAlignmentHorz_Left, ibAlignmentVert_Center);
	}
	// …and a cell that takes more than its own place is merged over it.
	for (int row = 0; row < headerRows; ++row)
		for (int col = 0; col < m_columnCount; ++col) {
			const LineSpan& span = headerAt(row, col);
			if (span.m_rows > 1 || span.m_cols > 1)
				header->SetCellSize(row, col, span.m_rows, span.m_cols);
		}
	// 🛑 THE TINT SKIPS WHAT A MERGE COVERS. Touching a cell CREATES it in the description, the grid
	// then loads it and asks for its size, and a cell already inside somebody's span carries a negative
	// one — `ibGrid::SetCellSize: setting cell size that is already part of another cell`, an int 3 at
	// LOAD time, far from here (the cross layout hit this on 2026-08-25 and says so at its own tint).
	// A merged cell paints its whole span from its main cell, so skipping them costs nothing on screen.
	for (int row = 0; row < headerRows; ++row)
		for (int col = 0; col < m_columnCount; ++col)
			if (!headerAt(row, col).IsCovered())
				header->SetCellBackgroundColour(row, col, m_theme->m_headerFill);

	// ⭐⭐ THE HEADER IS BOXED, and the rest of the table hangs off its lines. A report is read as a
	// TABLE — the eye follows a column down and needs to know where that column ends sideways — and
	// a tint alone does not draw an edge (Max, 2026-08-28, on a reference report: *"I want borders,
	// so they neatly mark the start and the end"*).
	//
	// ⚠ AND EVERY LINE OF IT IS CLOSED, not just the last. A header is one line per grouping LEVEL —
	// `Ref` over `Date` — and without a rule between them the two titles run together into one tall
	// cell, so a reader cannot tell which caption belongs to which level (Max, 2026-08-28: *"lines
	// should also be between the groupings in the header"*).
	//
	// ⚠ AND BOTH SIDES OF AN INNER EDGE ARE DRAWN. The header is ONE area of several rows, and an
	// edge inside it is shared by two cells — the bottom of the line above and the top of the one
	// below. Setting only the bottom left it undrawn (measured live), so each row states both: the
	// data rows do not need this because each of them is an area of its own, where the edge is on
	// the outside.
	//
	// ⚠ AND A MERGED CELL IS BOXED ONCE. It IS the whole span, so a rule per row would be asking for an
	// edge in the middle of a single cell — the very line the merge exists to remove.
	for (int row = 0; row < headerRows; ++row)
		for (int col = 0; col < m_columnCount; ++col)
			if (!headerAt(row, col).IsCovered())
				BoxCell(*header, row, col, /*top*/ true, /*bottom*/ true, m_gridPen);

	m_document->PutArea(header, 0);

	// Everything down to and including the column titles stays put while the rows scroll under it.
	//
	// ⚠ THE FIRST SECTION ONLY. Freezing again on the next output would pin everything printed so
	// far — the whole previous report plus this header — and the sheet stops scrolling: the rows
	// keep coming, the view does not move, which is exactly "with two reports the scroll does
	// nothing". A frozen area is the page's, not the section's.
	if (firstSection)
		m_document->SetRowFreeze(m_document->GetNumberRows());
}

// THE HEADING — title, then one line per parameter. Written across the table's whole width (a merged
// cell), because a title that stops at the first column reads as a value of that column.
// See the header: the widths are the SHEET's, so they are cleared once per composition and only
// ever grow after that.
void ibSpreadsheetComposeDriver::WidenTo(int columns, bool firstSection)
{
	const size_t want = static_cast<size_t>(std::max(0, columns));
	if (firstSection)
		m_widest.assign(want, 0);
	else if (m_widest.size() < want)
		m_widest.resize(want, 0);
}

// ⭐ THE OUTPUT NAMES ITSELF over its own block — under the report's heading and above its own
// column titles, because it captions one block and the heading captions the page. Written the same
// way for both layouts, so a table and a grouping are captioned by one rule and neither has its own.
//
// An output nobody named prints nothing at all: a blank caption line reads as a row that failed. Nor
// does the only output of a run — a caption tells blocks apart, and a lone output's name (`ByWarehouse`)
// stood over the figures as if it were the report's title (2026-09-28).
void ibSpreadsheetComposeDriver::WriteOutputCaption()
{
	if (m_document == nullptr || m_outputName.IsEmpty() || m_outputCount < 2)
		return;

	std::shared_ptr<ibSpreadsheetObject> caption(std::make_shared<ibSpreadsheetObject>());
	caption->SetCellValue(0, 0, m_outputName);
	ibFont font = ibDefaultSpreadsheetFont();
	font.m_weight = ibFONTWEIGHT_BOLD;
	caption->SetCellFont(0, 0, font);
	m_document->PutArea(caption, 0);
}

void ibSpreadsheetComposeDriver::WriteHeading()
{
	if (m_title.IsEmpty() && m_headerLines.empty())
		return;   // nothing to say — the table starts at the top, exactly as before

	const int span = (m_columnCount > 0) ? m_columnCount : 1;
	std::shared_ptr<ibSpreadsheetObject> heading(std::make_shared<ibSpreadsheetObject>());
	int row = 0;

	// ⭐ THE TITLE IS WHAT THE PAGE IS, so it is read first: large, bold, in the theme's deepest colour (Max,
	// 2026-09-29: "24 points, bold, so it catches the eye - in the theme's style"). The row takes its height from
	// the text, as every row does; a height written here would be a second answer to that.
	if (!m_title.IsEmpty()) {
		heading->SetCellValue(row, 0, m_title);
		heading->SetCellSize(row, 0, 1, span);
		ibFont font = ibDefaultSpreadsheetFont();
		font.m_pointSize = 24;
		font.m_weight = ibFONTWEIGHT_BOLD;
		heading->SetCellFont(row, 0, font);
		heading->SetCellTextColour(row, 0, m_theme->m_titleText);
		++row;
	}

	for (const ibString& line : m_headerLines) {
		heading->SetCellValue(row, 0, line);
		heading->SetCellSize(row, 0, 1, span);
		++row;
	}

	heading->SetCellValue(row, 0, ibEmptyString);   // one blank line between the heading and the table

	m_document->PutArea(heading, 0);
}

// ⭐⭐ THE VALUE, PACKED WITH WHAT IT STOOD UNDER. A cell used to be bound to the bare value; it is
// bound to the same value wrapped, and the wrapper is what makes a click answerable: from the field
// clicked the reader takes the parent and works out what the figure was (Max, 2026-08-28).
//
// ⚠ UNWRAPPED FIRST, always. A value can reach here already packed — a row printed through the
// total line, a figure carried from one area into another — and wrapping a wrapper would build a
// chain out of the same fact stated twice.
ibValue ibSpreadsheetComposeDriver::PackDetails(size_t column, const ibValue& value,
	const ibValue& under, const ibValue& alsoUnder) const
{
	const ibQueryLowering::ibColumnRole role = column < m_schema.size()
		? m_schema[column].m_role : ibQueryLowering::ibColumnRole::Detail;


	ibValueSpreadsheetDetails* details = new ibValueSpreadsheetDetails(
		ColumnPath(column), role, ibValueSpreadsheetDetails::Unwrap(value));
	details->LinkTo(under);
	details->LinkTo(alsoUnder);   // …the column heading, in a table; empty in a grouping
	return ibValue(details);
}

ibValue ibSpreadsheetComposeDriver::ChainAbove(int level) const
{
	const size_t depth = level > 0 ? static_cast<size_t>(level) : 0;
	if (depth == 0 || depth - 1 >= m_chainAtLevel.size())
		return ibValue();   // the top of this output — a row that stands under nothing
	return m_chainAtLevel[depth - 1];
}

ibValue ibSpreadsheetComposeDriver::DeepestChain() const
{
	for (size_t at = m_chainAtLevel.size(); at > 0; --at)
		if (!m_chainAtLevel[at - 1].IsEmpty())
			return m_chainAtLevel[at - 1];
	return ibValue();
}

void ibSpreadsheetComposeDriver::KeepChain(int level, const ibValue& chain)
{
	const size_t depth = level > 0 ? static_cast<size_t>(level) : 0;
	if (m_chainAtLevel.size() <= depth)
		m_chainAtLevel.resize(depth + 1);
	m_chainAtLevel[depth] = chain;
	// …AND NOTHING DEEPER IS IN SCOPE. A pre-order walk never returns to a level it has left, so a
	// chain kept below this one belongs to a branch already printed — dropped here rather than
	// guarded against at every read.
	m_chainAtLevel.resize(depth + 1);
}

// ⭐⭐ TWO NUMBERS, TWO QUESTIONS. `level` is the RUNG — it says WHICH grouping this line carries, and
// that is what decides whose key goes in which column (`ownDim` below). `indent` is the step INSIDE that
// rung, which only a hierarchy has. Where the line is DRAWN — its indent text and the document's own fold
// level — is the two added; what it IS remains the rung.
//
// 🛑 Given the sum alone this function answered both from it, and a tree two steps deep broke both at
// once: a nested folder came out as "level 2" where one dimension exists, so `ownDim` pointed at a
// dimension nobody declared and the key was written to no column, while PutArea folded the line INTO the
// one above as though it were the next grouping (Max, 2026-08-29: the nested element with an empty
// reference, and row 5 counted as a group).
void ibSpreadsheetComposeDriver::PrintRow(const ibCompositionLine& line, const std::vector<ibValue>& values)
{
	if (m_document == nullptr)
		return;
	const int  level = line.m_level;   // what it IS — the rung, and so which dimension it carries
	const int  page  = line.Page();    // where it is DRAWN — the rung plus the hierarchy step
	// A RECORD OPENS NOTHING, whatever the fold recorded on the node it came from.
	const bool hasChildren = line.m_kind != ibSelectorNodeKind::Detail && line.m_hasChildren;

	// THE GRAND TOTAL IS A ROW ONLY IF THERE IS A TOTAL. Depth 0 is the level above every heading:
	// it holds no dimension value, so with no measures declared it prints an empty tinted line
	// between the header and the first group — which reads as a drawing fault, not as a total.
	if (level == 0 && hasChildren && !m_hasMeasures)
		return;

	// ⭐ AND IT IS WRITTEN LAST (Max, 2026-08-21: "the totals must always be at the end"). The walk
	// is pre-order, so the root arrives BEFORE every heading — printed where it arrives it sits
	// above the first group, which is where a reader looks for the column titles, not for the sum
	// of everything. Held here and written by OnComplete, at the bottom of this output's section.
	if (level == 0 && hasChildren) {
		m_grandTotal = values;
		m_hasGrandTotal = true;
		return;
	}

	// ⚠ NO "TOTAL" LINE UNDER EVERY GROUP. It was tried and it is nonsense (Max, 2026-08-22): the
	// heading already carries the group's RESOURCES beside its name, so a line repeating them under
	// the group says the same thing twice — a group is "name + figures", one row. Only the GRAND
	// total stands on its own, at the end of the section (OnComplete).

	// WHICH DIMENSION THIS ROW IS. The walk is pre-order and `level` is the depth, so a row at level
	// N carries level N's own value — the levels above it are already written on the rows above, and
	// repeating them would print the parent's name on every child.
	const size_t ownDim = (level > 0) ? static_cast<size_t>(level - 1) : 0;

	// ⭐⭐ WRITTEN WHERE IT LANDS, as a table's lines are (WriteCrossTable): one description per cell, set in one
	// call, its link filed under the table's name for it (LinkName). The line used to be an area of its own — a
	// document made, styled a setter at a time, copied across by PutArea, its links renamed there, and freed — and
	// that was nearly all of composing a large report: 103 thousand movements took 32 s to write, a third of it the
	// sheet's parameters searched for every cell (PutArea's `Cell_<col>_<row>_<col>` does not sort in the order it
	// is written, so the hint at the end missed), a quarter the names spelled through Format (Debug, 2026-11-16).
	const int at = m_document->GetNumberRows();   // the row this line becomes

	// ⭐⭐ THE ROW'S OWN CHAIN, BUILT BEFORE ANYTHING IS WRITTEN — every figure of this row hangs
	// under this row's heading, and a figure cannot link to a wrapper that does not exist yet.
	//
	// A level may group by several fields; they are one heading, so they link one under the next and
	// the first links under the level above. Read upwards that is one context ("this region, this
	// city"), which is exactly what the detail filters by.
	std::vector<ibValue> packed(values.size());
	ibValue chain = ChainAbove(level);
	bool ownHeading = false;   // did this row state a dimension of its own?
	for (size_t i = 0; i < values.size() && i < m_layout.size(); ++i) {
		if (m_layout[i] < 0 || values[i].IsEmpty())
			continue;
		if (i >= m_dimLevel.size() || m_dimLevel[i] < 0 || static_cast<size_t>(m_dimLevel[i]) != ownDim)
			continue;   // not a heading of THIS level — the levels above are already linked
		chain = PackDetails(i, values[i], chain);
		packed[i] = chain;
		ownHeading = true;
	}
	// ⭐⭐ A ROW WITH NO HEADING OF ITS OWN BELONGS TO THE HEADING IT WAS PRINTED UNDER — the deepest
	// one still open. Its DEPTH cannot answer that: the ladder numbers a records node by its own
	// rung, and the flat road hands every row over at level 0 (dataComposerRun, OnRow(0, row)) — so
	// a record read by depth hangs off whatever happens to be one line above it, which at level 0 is
	// nothing at all. That is a cell that cannot be followed back, and it looks exactly like a
	// working one.
	if (!ownHeading) {
		const ibValue open = DeepestChain();
		if (!open.IsEmpty())
			chain = open;
	}
	KeepChain(level, chain);

	// WHAT EACH CELL OF THE LINE SAYS, gathered first and then written in one call per cell. Two fields may stand in
	// one column — every level's dimensions start at the dimension area's first column, and a record of a list keeps
	// them all — so a cell keeps the text of the last of them, and its link and its alignment from the last that had
	// one: what the area's setters left it with. A line is `m_lineBands` sheet rows (a vertical group's members one
	// under another), so a cell is found by its band as well as its column.
	struct LineCell {
		ibString m_text;
		ibValue  m_bound;            // what the cell's link carries
		bool     m_linked = false;
		bool     m_right  = false;   // a number — read down its right edge
	};
	const int bands = m_lineBands;
	std::vector<LineCell> cells(static_cast<size_t>(bands * std::max(m_columnCount, 0)));

	for (size_t i = 0; i < values.size() && i < m_layout.size(); ++i) {
		const int col = m_layout[i];
		const int band = BandOf(i);
		if (col < 0 || col >= m_columnCount || band >= bands)
			continue;

		const bool isDimension = i < m_dimLevel.size() && m_dimLevel[i] >= 0;
		// EVERY FIELD OF THIS LEVEL, and only this level's. They are welded into one heading, so
		// they all go on this row, side by side; the levels above are already written above.
		//
		// ⭐⭐ …AND A RECORD OF A LIST KEEPS ITS OWN, THE GROUPED ONES INCLUDED. Suppressing them is a
		// REPORT's rule and it is a good one THERE: a grouping's name repeated down every one of its
		// rows is noise beside the figures the eye is scanning. Where there are no figures there is no
		// noise to spare a reader — there is a TABLE, and a row of a table with a hole where its own
		// field belongs is not a row of anything (Max, 2026-08-29, on the tabular section and again on
		// the document list: *"the same way they lie in the table"*).
		//
		// ⭐ ASKED OF THE MEASURES, not of a flag saying "this is a list". The difference between the
		// two is not something a caller has to declare — a composition that folds has resources and one
		// that does not is a listing, and that is already on the schema. One question, both roads, and
		// nothing to keep in step.
		const bool keepsOwnDimensions =
			line.m_kind == ibSelectorNodeKind::Detail && !m_hasMeasures;
		if (isDimension && !keepsOwnDimensions && static_cast<size_t>(m_dimLevel[i]) != ownDim)
			continue;

		const ibValue& value = values[i];
		// …in what its conditional appearance has it say, where that says anything (the attribute's text).
		ibString text = ColumnText(i, value, line.m_attr != nullptr ? &line.m_attr->AttrOf(i) : nullptr);
		// The indent rides on the FIRST field of the level — the column the grouping is read down.
		if (isDimension && page > 0 && m_layout[i] == 0)
			text.insert(0, page * kIndentPerLevel, ibT(' '));

		if (static_cast<size_t>(col) < m_widest.size() && SpanAt(band, col).m_cols == 1)   // a value over several columns widens none
			m_widest[static_cast<size_t>(col)] = std::max(m_widest[static_cast<size_t>(col)], text.length());

		LineCell& said = cells[static_cast<size_t>(band * m_columnCount + col)];
		said.m_text = std::move(text);

		// A CELL CARRIES ITS VALUE, and WHAT that means is the value's own business: the click ends in
		// ibValue::ShowValue, and a value with nothing to show simply shows
		// nothing. Asking here which types are "openable" would be a second, poorer answer to a
		// question the value already answers (Max, 2026-08-19). The value is filed in the sheet under
		// the cell's link name, below.
		//
		// ⭐ …AND IT CARRIES WHAT IT STOOD UNDER. A heading is bound to the wrapper built for it
		// above; everything else on the row — its figures, a record's own fields — hangs under the
		// row's chain, which is what the click reads back.
		if (!value.IsEmpty()) {
			said.m_bound  = packed[i].IsEmpty() ? PackDetails(i, value, chain) : packed[i];
			said.m_linked = true;
		}

		// A NUMBER READS DOWN ITS RIGHT EDGE. Measures are what the eye scans and compares, and
		// left-aligned figures cannot be compared without reading each one.
		if (value.GetType() == ibValueTypes::TYPE_NUMBER)
			said.m_right = true;
	}

	// A GROUPING ROW IS TINTED ACROSS ITS WHOLE WIDTH AND BOLD — the tint says "a level starts here"
	// while scrolling, the weight still says it in print. A detail row is tinted too, faintly: left
	// white it would be the only pure white on a page of soft colour. Both in the palette of the line's node.
	// ⭐ …AND A HEADING WITH NOTHING UNDER IT IS STILL ONE, where the output reads further down: a month the fold
	// filled in because nothing moved in it printed as a record among its bold neighbours (Max, 2026-09-29). The
	// deepest heading of a report that reads no records stays as it was — nothing is under any of them.
	const bool groupRow = line.m_kind != ibSelectorNodeKind::Detail && (hasChildren || line.m_levelReadsDeeper);
	const ibCompositionTheme& theme = ThemeOf(line);
	// ONE DESCRIPTION OF THE LINE'S CELL, as a table's: the line's fill and weight, and its share of the grid — the
	// verticals that carry a column down the page, and the lines that close the row at both ends.
	//
	// ⚠ IT STATES ITS OWN TOP, and the reason is the merged header above it. A merged cell is asked
	// for a bottom edge on its MAIN cell, and the grid draws that edge under the main cell's row —
	// which for a span is a line inside itself, not the underside of the header. So the columns that
	// merged lost the rule between the header and the first row while the unmerged one kept it (Max,
	// 2026-08-28, with R6C4 selected: *"there is no line"*, Top: None). Every horizontal edge is now
	// stated by the side that is never merged.
	ibSpreadsheetCellDescription cell(0, 0);
	const int plainHorz = cell.m_alignHorz, plainVert = cell.m_alignVert;
	cell.m_backgroundColour = groupRow ? theme.GroupFill(level) : theme.m_detailFill;
	if (groupRow) {
		cell.m_font = ibDefaultSpreadsheetFont();
		cell.m_font.m_weight = ibFONTWEIGHT_BOLD;
	}
	for (ibSpreadsheetBorderDescription& edge : cell.m_borderAt)
		edge = m_gridPen;
	const ibCompositionLineAttr* const attr = line.m_attr;
	for (int band = 0; band < bands; ++band)
		for (int col = 0; col < m_columnCount; ++col) {
			// A cell another's span covers is never written — the main one draws the whole span.
			const LineSpan& span = SpanAt(band, col);
			if (span.IsCovered())
				continue;
			LineCell& said = cells[static_cast<size_t>(band * m_columnCount + col)];
			cell.m_value = std::move(said.m_text);
			cell.m_alignHorz = said.m_right ? ibAlignmentHorz_Right : plainHorz;
			cell.m_alignVert = said.m_right ? ibAlignmentVert_Center : plainVert;
			// No rule between the columns of an in-cell group — they are one cell showing two values.
			cell.m_borderAt[0] = span.m_ruleLeft ? m_gridPen : ibSpreadsheetBorderDescription();
			cell.m_borderAt[1] = span.m_ruleRight ? m_gridPen : ibSpreadsheetBorderDescription();
			cell.m_detailsParameter = said.m_linked ? LinkName(at + band, col) : ibString();
			if (said.m_linked)
				m_document->SetParameter(cell.m_detailsParameter, said.m_bound);
			if (attr == nullptr)
				m_document->SetCell(at + band, col, cell);
			else {
				// …its conditional appearance over it, on a copy — the description is the next cell's too: the line's,
				// then the column's own where it has one (ApplyLineAttr's order).
				ibSpreadsheetCellDescription dressed = cell;
				ApplyAttr(dressed, attr->m_line);
				for (const std::pair<size_t, ibCompositionAttr>& own : attr->m_cells)
					if (own.first < m_layout.size() && m_layout[own.first] == col && BandOf(own.first) == band)
						ApplyAttr(dressed, own.second);
				m_document->SetCell(at + band, col, dressed);
			}
			if (span.m_rows > 1 || span.m_cols > 1)
				m_document->SetCellSize(at + band, col, span.m_rows, span.m_cols);
		}

	// ⭐ AND THE ONLY POSITIONAL THING THIS DRIVER SAYS: how deep the row is DRAWN — the rung plus the
	// hierarchy step — the group it folds into at that depth (what PutArea said about a line besides its
	// cells, with the end of the printed rows). Where it lands, how far the group reaches, which line
	// carries the fold marker — all of that follows from the order the rows arrived in, and belongs to
	// the document and the grid. A line of several bands folds whole.
	const int last = at + bands - 1;
	m_document->SetRowBrake(last);
	if (page > 0)
		m_document->GetSpreadsheetDesc().AddRowGroup(static_cast<unsigned int>(at), static_cast<unsigned int>(last),
			static_cast<unsigned int>(page));
	++m_rowsWritten;
}

void ibSpreadsheetComposeDriver::ApplyLineAttr(ibSpreadsheetObject& area, const ibCompositionLineAttr* attr) const
{
	if (attr == nullptr)
		return;
	for (int band = 0; band < m_lineBands; ++band)
		for (int col = 0; col < m_columnCount; ++col)
			if (!SpanAt(band, col).IsCovered())
				ApplyAttr(area, band, col, attr->m_line);
	for (const std::pair<size_t, ibCompositionAttr>& cell : attr->m_cells)   // the columns with an own, over the line's
		if (cell.first < m_layout.size() && m_layout[cell.first] >= 0)
			ApplyAttr(area, BandOf(cell.first), m_layout[cell.first], cell.second);
}

// The total line itself — the measures, plus a caption saying what they add up.
//
// ⚠ ASCII ONLY IN THE CAPTION for the same reason every literal here is: this file is read as ANSI
// by MSVC unless it carries a BOM.
void ibSpreadsheetComposeDriver::WriteTotalLine(int level, const std::vector<ibValue>& values, bool grand,
	const ibCompositionLineAttr* attr)
{
	if (m_document == nullptr || !m_hasMeasures)
		return;   // nothing to total — a line saying "Total" with no figure says nothing

	std::shared_ptr<ibSpreadsheetObject> row(std::make_shared<ibSpreadsheetObject>());

	// THE CAPTION GOES INSIDE THE DIMENSION AREA — the column the groupings are read down, which is
	// where a reader looks for what a row IS.
	//
	// ⚠ WITH NO DIMENSIONS THERE IS NO SUCH AREA (resources and no grouping: one row over
	// everything). Column 0 is then a FIGURE, and writing the word "Total" into it would replace the
	// first number with a caption — so the line is figures only, which is unambiguous when it is the
	// only row of the section.
	if (m_dimWidth > 0) {
		const ibString caption = _("Grand total");
		row->SetCellValue(0, 0, caption);
		if (!m_widest.empty())
			m_widest[0] = std::max(m_widest[0], caption.length());
	}
	(void)grand;   // one total line exists now — the grand one; see the header

	// THE FIGURES, in their own columns — the same cells an ordinary row writes, so a total reads
	// down the same edge as the numbers it sums.
	for (size_t i = 0; i < values.size() && i < m_layout.size(); ++i) {
		const int col = m_layout[i];
		const int band = BandOf(i);
		const bool isDimension = i < m_dimLevel.size() && m_dimLevel[i] >= 0;
		if (col < m_dimWidth || isDimension || col >= m_columnCount || band >= m_lineBands)
			continue;
		const ibValue& value = values[i];
		const ibString text = ColumnText(i, value, attr != nullptr ? &attr->AttrOf(i) : nullptr);
		row->SetCellValue(band, col, text);
		// ⭐ THE GRAND TOTAL STANDS UNDER NOTHING — it is the figure over everything, so its cells are
		// packed with no links at all. A click on it still opens the value; there is simply no
		// context to break down by, which is the truth about that line. (Named by the cell's place in the line —
		// its column, on a line of one band.)
		if (!value.IsEmpty()) {
			const ibString name = ibString::Format(ibT("Cell_%d"), band * m_columnCount + col);
			row->SetParameter(name, PackDetails(i, value, ibValue()));
			row->SetCellDetailsParameter(band, col, name);
		}
		if (value.GetType() == ibValueTypes::TYPE_NUMBER)
			row->SetCellAlignment(band, col, ibAlignmentHorz_Right, ibAlignmentVert_Center);
		if (static_cast<size_t>(col) < m_widest.size() && SpanAt(band, col).m_cols == 1)
			m_widest[static_cast<size_t>(col)] = std::max(m_widest[static_cast<size_t>(col)], text.length());
	}

	// TINTED AND BOLD LIKE THE HEADING IT BELONGS TO — a total is the group's other half, so it reads
	// as part of it rather than as a stray row. The grand total is the output's own line, in its palette.
	// Cell by cell as the line is laid out: a covered cell is never touched, a main one merged over its span, and
	// no rule inside an in-cell group.
	const ibColour fill = m_theme->GroupFill(level);
	ibFont font = ibDefaultSpreadsheetFont();
	font.m_weight = ibFONTWEIGHT_BOLD;
	for (int band = 0; band < m_lineBands; ++band)
		for (int col = 0; col < m_columnCount; ++col) {
			const LineSpan& span = SpanAt(band, col);
			if (span.IsCovered())
				continue;
			if (span.m_rows > 1 || span.m_cols > 1)
				row->SetCellSize(band, col, span.m_rows, span.m_cols);
			row->SetCellBackgroundColour(band, col, fill);
			row->SetCellFont(band, col, font);
			BoxCell(*row, band, col, /*top*/ true, /*bottom*/ true, m_gridPen);   // closed like every other row, both ends
			if (!span.m_ruleLeft)
				row->SetCellBorderLeft(band, col, ibSpreadsheetBorderDescription());
			if (!span.m_ruleRight)
				row->SetCellBorderRight(band, col, ibSpreadsheetBorderDescription());
		}
	ApplyLineAttr(*row, attr);

	m_document->PutArea(row, static_cast<unsigned int>(std::max(0, level)));
	++m_rowsWritten;
}

// ===========================================================================
//  The cross-table — walked into a rectangle, printed when its width is known
// ===========================================================================

namespace {

// THE VALUES ONE LEVEL OWNS. A level may group by several fields; they are welded into one heading,
// so all of them belong to it and none of them to the levels above (which are already written).
std::vector<ibValue> ibValuesOfLevel(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema,
	const std::vector<ibValue>& values, int dimLevel)
{
	std::vector<ibValue> own;
	for (size_t i = 0; i < schema.size() && i < values.size(); ++i)
		if (schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension && schema[i].m_level == dimLevel)
			own.push_back(values[i]);
	return own;
}

// …AND WHICH COLUMNS THOSE WERE, in the same order. The values above travel on their own — a key
// keeps figures, not schema indices — so when a cell has to say WHAT FIELD its value is a reading
// of, this is what maps the n-th value of a level back to the column it came from.
std::vector<size_t> ibColumnsOfLevel(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema, int dimLevel)
{
	std::vector<size_t> own;
	for (size_t i = 0; i < schema.size(); ++i)
		if (schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension && schema[i].m_level == dimLevel)
			own.push_back(i);
	return own;
}

} // namespace

// What one level of a key reads as in a header cell — its fields, side by side, because they are
// one heading and not several; each written as its own column writes it.
ibString ibSpreadsheetComposeDriver::HeadingText(const std::vector<ibValue>& values, int dimLevel) const
{
	const std::vector<size_t> at = ibColumnsOfLevel(m_schema, dimLevel);
	ibString text;
	for (size_t f = 0; f < values.size(); ++f) {
		if (!text.IsEmpty())
			text += ibT(" ");
		text += ColumnText(f < at.size() ? at[f] : m_schema.size(), values[f]);
	}
	return text;
}

size_t ibSpreadsheetComposeDriver::ColumnKeyIndex(const CrossKey& key)
{
	// THE ONE AFTER THE LAST FIRST — a row's cells arrive in the order the columns were met, so the
	// next cell is usually the next column; only a miss walks them all. Asked per cell of the table.
	const size_t next = m_colKeyHint + 1;
	if (next < m_colKeys.size() && m_colKeys[next] == key)
		return m_colKeyHint = next;
	for (size_t i = 0; i < m_colKeys.size(); ++i)
		if (m_colKeys[i] == key)
			return m_colKeyHint = i;
	m_colKeys.push_back(key);
	return m_colKeyHint = m_colKeys.size() - 1;
}

void ibSpreadsheetComposeDriver::KeepAttr(std::vector<std::pair<CrossKey, ibCompositionLineAttr>>& kept,
	const CrossKey& key, ibCompositionLineAttr* attr)
{
	if (attr == nullptr)
		return;
	for (std::pair<CrossKey, ibCompositionLineAttr>& held : kept)
		if (held.first == key) { held.second = std::move(*attr); return; }
	kept.emplace_back(key, std::move(*attr));
}

const ibCompositionLineAttr* ibSpreadsheetComposeDriver::AttrAt(
	const std::vector<std::pair<CrossKey, ibCompositionLineAttr>>& kept, const CrossKey& key)
{
	for (const std::pair<CrossKey, ibCompositionLineAttr>& held : kept)
		if (held.first == key)
			return &held.second;
	return nullptr;
}

void ibSpreadsheetComposeDriver::OnCrossHeading(int level, const ibCompositionTheme& theme,
	ibCompositionLineAttr* attr, const std::vector<ibValue>& values)
{
	if (attr != nullptr)
		m_crossHasAttr = true;   // …kept below, wherever this heading lands
	// THE FIGURES, PULLED OUT BY ROLE. A table stores measures, never the row as it arrived: its
	// cells are laid out per measure, and a row holds the dimension slots too. (The streaming layout
	// keeps the whole row and reads it through `m_layout` — the same values, a different question,
	// which is why the two do not share a member.)
	std::vector<ibValue> measures;
	measures.reserve(m_measureAt.size());
	for (const size_t at : m_measureAt)
		measures.push_back(at < values.size() ? values[at] : ibValue());

	// THE ROOT IS THE GRAND TOTAL, exactly as in the streaming layout — the walk is pre-order, so it
	// arrives first and is printed last.
	if (level <= 0) {
		m_crossGrandTotal = measures;
		m_hasGrandTotal   = true;
		if (attr != nullptr)
			m_crossGrandTotalAttr = std::make_unique<ibCompositionLineAttr>(std::move(*attr));
		return;
	}

	const size_t depth = static_cast<size_t>(level);

	// ⭐⭐ A COLUMN HEADING WITH NO ROW OPEN YET IS THE ROOT'S — the column TOTAL. The walk is
	// pre-order and the fold puts a heading's cells before its sub-headings, so everything that
	// arrives across the page before the first row heading belongs to the heading over everything.
	//
	// 🛑 THIS USED TO BE A SECOND READ of the whole output, with a flag saying which pass the driver
	// was in. It is the same figure either way — and asking the tree for it means the two can no
	// longer disagree about which column a total sits under, which was the one thing the second pass
	// had to be careful about.
	//
	// ⭐ AND THE COLUMN ORDER IS SETTLED HERE, by the total: the keys are numbered as the ROOT met
	// them, so every row afterwards lands in a column that already exists.
	if (m_crossRows.empty() && depth > m_rowLevels) {
		const size_t inColumns = depth - m_rowLevels;
		if (m_colPath.size() >= inColumns)
			m_colPath.resize(inColumns - 1);
		m_colPath.push_back(ibValuesOfLevel(m_schema, values, level - 1));
		KeepAttr(m_columnTotalAttrs, m_colPath, attr);

		// AN UPPER LEVEL TOTALS A PREFIX — and the bottom line needs that figure too, because the
		// table has a column for it (see BuildColumnSlots).
		if (inColumns != m_colLevels) {
			if (std::find(m_colSubtotalKeys.begin(), m_colSubtotalKeys.end(), m_colPath) == m_colSubtotalKeys.end())
				m_colSubtotalKeys.push_back(m_colPath);
			for (std::pair<CrossKey, std::vector<ibValue>>& kept : m_columnTotalSubtotals)
				if (kept.first == m_colPath) { kept.second = measures; return; }
			m_columnTotalSubtotals.emplace_back(m_colPath, measures);
			return;
		}
		m_columnTotalCells[ColumnKeyIndex(m_colPath)] = measures;
		return;
	}

	// A ROW HEADING. Its own figures ARE the row's total — the fold already computed them at this
	// node, so a table gets its row totals for nothing and needs no second pass for them.
	if (depth <= m_rowLevels) {
		m_colPath.clear();   // out of the columns of the row before: a new heading starts a new sweep
		// Built where it lives — one per row heading, forty thousand of them, none copied or moved.
		CrossRow& row = m_crossRows.emplace_back();
		row.m_level    = level;
		row.m_theme    = &theme;
		row.m_heading  = ibValuesOfLevel(m_schema, values, level - 1);
		row.m_measures = std::move(measures);
		if (attr != nullptr)
			row.m_attr = std::make_unique<ibCompositionLineAttr>(std::move(*attr));
		return;
	}

	// A COLUMN HEADING, under the row heading that is open. Its depth INSIDE the column axis says
	// how much of the current key it replaces — everything from here down is new.
	const size_t inColumns = depth - m_rowLevels;             // 1-based within the column axis
	if (m_colPath.size() >= inColumns) {
		// THE SLOT THIS LEVEL HAD, REFILLED — the same key the removal and the push made, without a
		// vector freed and another made for every cell of the table (a cell per row per column key).
		m_colPath.resize(inColumns);
		std::vector<ibValue>& own = m_colPath[inColumns - 1];
		own.clear();
		for (size_t i = 0; i < m_schema.size() && i < values.size(); ++i)
			if (m_schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension && m_schema[i].m_level == level - 1)
				own.push_back(values[i]);   // …exactly what ibValuesOfLevel collects
	}
	else
		m_colPath.push_back(ibValuesOfLevel(m_schema, values, level - 1));
	// (A column with no row open at all is the ROOT's — the column total — and it was taken above.)
	KeepAttr(m_crossRows.back().m_crossingAttrs, m_colPath, attr);

	// ⭐ THE DEEPEST COLUMN HEADING IS A CELL; THE ONES ABOVE IT ARE SUBTOTALS. A column axis of
	// Warehouse then Month has a figure per month AND a figure per warehouse, and the fold already
	// computed both — the upper node carries its own. They are kept under their PREFIX key, which is
	// what a subtotal is: the answer for everything that starts this way.
	if (inColumns == m_colLevels) {
		m_crossRows.back().m_cells[ColumnKeyIndex(m_colPath)] = std::move(measures);
		return;
	}
	std::vector<std::pair<CrossKey, std::vector<ibValue>>>& held = m_crossRows.back().m_subtotals;
	for (std::pair<CrossKey, std::vector<ibValue>>& kept : held)
		if (kept.first == m_colPath) { kept.second = measures; return; }
	held.emplace_back(m_colPath, measures);
	// AND THE PREFIX IS REMEMBERED FOR THE WHOLE TABLE, so a subtotal column exists even where the
	// row that first showed it has nothing else — the grid is one width for every row.
	if (std::find(m_colSubtotalKeys.begin(), m_colSubtotalKeys.end(), m_colPath) == m_colSubtotalKeys.end())
		m_colSubtotalKeys.push_back(m_colPath);
}

// ⭐⭐ THE WHOLE TABLE, WRITTEN ONCE, WHEN ITS WIDTH IS FINALLY KNOWN.
//
// The layout: the row headings on the left, then one BLOCK PER COLUMN KEY (a column per measure
// inside it), then the row total. The header is as tall as the column axis is deep, plus a line of
// measure names when there is more than one — because with two measures a single line would say
// "Warehouse A" over two figures and never say which is which.
//
// ⭐ AND THE UPPER HEADER LINES ARE MERGED AND MADE FOLDABLE — the same outline the rows have had
// since 2026-08-19, turned on its side. `AddColGroup` is what `PutArea` does for rows, so this is
// the mechanism that was already there rather than a second one (grid: ibGridColOutlineWindow).
// ⭐⭐ THE COLUMNS, IN THE ORDER THEY PRINT. The keys in the order they were first seen, and after
// each upper heading — the moment the next key stops sharing its prefix — that heading's own total.
//
// Deepest first when several close at once: `Warehouse/Dec` followed by `Store/Jan` closes the month
// group inside Warehouse and then Warehouse itself, and a total printed the other way round would
// put the wider figure inside the narrower one.
//
// ⚠ A PREFIX GETS A COLUMN ONLY IF SOMETHING TOTALLED IT (m_colSubtotalKeys). With a single-level
// column axis nothing does, and this returns exactly the keys — which is why the common table is
// laid out the same as before there were subtotals at all.
std::vector<ibSpreadsheetComposeDriver::ColumnSlot> ibSpreadsheetComposeDriver::BuildColumnSlots() const
{
	std::vector<ColumnSlot> slots;
	slots.reserve(m_colKeys.size() + m_colSubtotalKeys.size());

	const auto totalled = [this](const CrossKey& prefix) {
		return std::find(m_colSubtotalKeys.begin(), m_colSubtotalKeys.end(), prefix) != m_colSubtotalKeys.end();
	};

	// ⭐⭐ THE COLUMNS ARE ARRANGED BY THEIR PATH — a group is a BLOCK, and a block is what a header
	// can span and a fold can close.
	//
	// 🛑 THEY USED TO STAND IN FIRST-SEEN ORDER, and "this group opens here" was decided by comparing
	// a key with the one before it. That holds while the keys arrive grouped — which they do when the
	// column axis is made of GROUPINGS, because the fold walks them nested. It stops holding the
	// moment the deepest column level is the RECORDS: those arrive in the order the rows were read,
	// so two groups interleave, each opens many times, and its heading is printed over every fragment
	// (Max, 2026-08-26, looking at one typed-in value repeating across the header: "isn't that a
	// duplicate?"). It was not a duplicate — it was one group torn into pieces.
	//
	// The order of the GROUPS themselves is first-seen, level by level, and this driver sorts nothing: it
	// keeps together what belongs together. Which comes first is the fold's — a column level stands in the
	// order of its key unless a sort of its own says otherwise (ibDataDBComposer::LevelOrder), and the root's
	// cells, which arrive first, bring the whole axis in that order.
	std::vector<std::vector<CrossKey>> seen(std::max<size_t>(m_colLevels, 1));
	for (const CrossKey& key : m_colKeys)
		for (size_t d = 0; d < seen.size() && d < key.size(); ++d) {
			const CrossKey prefix(key.begin(), key.begin() + static_cast<std::ptrdiff_t>(d) + 1);
			if (std::find(seen[d].begin(), seen[d].end(), prefix) == seen[d].end())
				seen[d].push_back(prefix);
		}
	const auto rank = [&seen](const CrossKey& key, size_t d) -> size_t {
		if (d >= key.size())
			return static_cast<size_t>(-1);   // shorter than this floor — it sorts after what has one
		const CrossKey prefix(key.begin(), key.begin() + static_cast<std::ptrdiff_t>(d) + 1);
		return static_cast<size_t>(std::find(seen[d].begin(), seen[d].end(), prefix) - seen[d].begin());
	};

	std::vector<size_t> order(m_colKeys.size());
	for (size_t i = 0; i < order.size(); ++i)
		order[i] = i;
	std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
		for (size_t d = 0; d < seen.size(); ++d) {
			const size_t ra = rank(m_colKeys[a], d), rb = rank(m_colKeys[b], d);
			if (ra != rb)
				return ra < rb;
		}
		return false;
	});

	for (size_t k = 0; k < order.size(); ++k) {
		const size_t i = order[k];
		// ⭐⭐ A HEADING'S TOTAL IS ITS FIRST COLUMN, and that is what makes the fold possible at all.
		//
		// A row group folds because the group HAS a row of its own — its heading — which stays behind
		// when the children are hidden. A column group has no column of its own: its heading lives in
		// a merged cell ABOVE the children and collapses with them. Its total column IS that missing
		// column: expanded it shows what the group adds up to, collapsed it is all that is left, and
		// the fold marker sits on it.
		//
		// Read off the reference report Max found (2026-08-26): two collapsed periods show exactly one
		// column each, carrying the period's total, and the expanded one shows its total followed by
		// its single shop — a duplicate figure, and the whole reason it earns a column.
		//
		// 🛑 SO IT IS PRINTED EVEN OVER A SINGLE CHILD, which reads as a repeat until the group is
		// collapsed. Both readings were tried in one night: totals last (the children first, "the
		// order a report reads down the page") and no total over one child ("the group shows it
		// anyway") — and each left a group nothing could fold.
		for (size_t depth = 1; depth < m_colLevels; ++depth) {
			if (depth > m_colKeys[i].size())
				break;
			const CrossKey prefix(m_colKeys[i].begin(), m_colKeys[i].begin() + depth);
			// OPENED = this is the first column PRINTED, or the one printed before it did not start
			// this way. Asked in the printed order, not in the order the keys were met — that is the
			// whole point of arranging them above.
			bool opened = (k == 0);
			if (!opened) {
				const CrossKey& previous = m_colKeys[order[k - 1]];
				opened = previous.size() < depth
					|| !std::equal(prefix.begin(), prefix.end(), previous.begin());
			}
			if (!opened || !totalled(prefix))
				continue;
			ColumnSlot sub;
			sub.m_key      = prefix;
			sub.m_subtotal = true;
			slots.push_back(sub);
		}

		ColumnSlot slot;
		slot.m_key = m_colKeys[i];
		slot.m_at  = i;
		slots.push_back(slot);
	}
	return slots;
}

// ⭐ A COLUMN, AS SOMETHING TO FOLLOW BACK. The key holds figures per level and nothing about the
// fields they were read from, so the columns of each level are asked for here and the values are
// matched to them by position — the same order both were built in (ibValuesOfLevel).
ibValue ibSpreadsheetComposeDriver::ChainOfColumnKey(const CrossKey& key) const
{
	ibValue chain;
	for (size_t depth = 0; depth < key.size(); ++depth) {
		const std::vector<size_t> at = ibColumnsOfLevel(m_schema, static_cast<int>(m_rowLevels + depth));
		for (size_t f = 0; f < key[depth].size(); ++f) {
			if (key[depth][f].IsEmpty())
				continue;
			chain = PackDetails(f < at.size() ? at[f] : m_schema.size(), key[depth][f], chain);
		}
	}
	return chain;
}

void ibSpreadsheetComposeDriver::WriteCrossTable()
{
	// HOW WIDE THE ROW-HEADING AREA IS — the widest row level, exactly as the streaming layout
	// measures it: a level's fields are welded side by side, so the area fits the widest heading.
	size_t rowDimWidth = 0;
	{
		std::map<int, size_t> perLevel;
		for (const ibQueryLowering::ibQueryOutputColumn& column : m_schema)
			if (column.m_role == ibQueryLowering::ibColumnRole::Dimension
			    && column.m_level >= 0 && static_cast<size_t>(column.m_level) < m_rowLevels)
				rowDimWidth = std::max(rowDimWidth, ++perLevel[column.m_level]);
		// …AND A DETAIL LINE IS AS WIDE AS WHAT IT SAYS. Its fields are welded side by side exactly
		// as a level's are, and an area measured off the headings alone would clip the record to
		// them — silently, which is the one thing a report must not do with data it read.
		for (const CrossRow& line : m_crossRows)
			if (line.m_detail)
				rowDimWidth = std::max(rowDimWidth, line.m_heading.size());
	}
	const std::vector<ColumnSlot> slots = BuildColumnSlots();

	// …AND WHAT EACH COLUMN STANDS UNDER, once per column rather than once per cell. A subtotal slot
	// chains its PREFIX — which is what it totals, and what a click on it should break down by.
	std::vector<ibValue> slotChain(slots.size());
	for (size_t s = 0; s < slots.size(); ++s)
		slotChain[s] = ChainOfColumnKey(slots[s].m_subtotal ? slots[s].m_key
			: (slots[s].m_at < m_colKeys.size() ? m_colKeys[slots[s].m_at] : CrossKey()));

	const int dimWidth  = static_cast<int>(std::max<size_t>(rowDimWidth, 1));
	const int measures  = static_cast<int>(m_measureAt.size());
	const int keys      = static_cast<int>(slots.size());
	const int perKey    = std::max(measures, 1);   // a table with no resources still has one column per key
	const int totalCols = dimWidth + keys * perKey + (measures > 0 ? measures : 0);

	m_columnCount = totalCols;
	m_dimWidth    = dimWidth;
	WidenTo(m_columnCount, m_crossFirstSection);

	// The report's own heading spans the table, so it is written now — the width it needs is the
	// number just worked out, and before this moment there was none. The output's caption follows
	// it, in that order: the report is what this page IS, the output is one block of it.
	if (m_crossFirstSection)
		WriteHeading();
	WriteOutputCaption();

	// ---- the header -------------------------------------------------------
	const int headerRows = static_cast<int>(m_colLevels) + (measures > 1 ? 1 : 0);
	std::shared_ptr<ibSpreadsheetObject> header(std::make_shared<ibSpreadsheetObject>());
	// WHICH HEADER CELLS A MERGE COVERS — kept as it is built, because "is this cell somebody else's"
	// is not a question the document can be asked afterwards without reading its spans back out.
	std::vector<std::vector<bool>> covered(static_cast<size_t>(std::max(1, headerRows)),
		std::vector<bool>(static_cast<size_t>(std::max(1, totalCols)), false));
	const auto mergeAt = [&](int row, int col, int rowSpan, int colSpan) {
		if (rowSpan <= 1 && colSpan <= 1)
			return;
		header->SetCellSize(row, col, rowSpan, colSpan);
		for (int r = row; r < row + rowSpan && r < std::max(1, headerRows); ++r)
			for (int c = col; c < col + colSpan && c < totalCols; ++c)
				if (r != row || c != col)
					covered[static_cast<size_t>(r)][static_cast<size_t>(c)] = true;
	};

	// ⭐ THE ROW HEADINGS SHARE ONE COLUMN, SO THEIR NAMES SHARE ONE CELL. Every row level is read
	// down the same column — that is what the indent is for — so the caption over it has to name all
	// of them, joined: `Ref / YTFDS`.
	//
	// 🛑 IT WROTE THEM BY THEIR POSITION WITHIN THEIR OWN LEVEL, which is the right rule for the
	// LAYOUT (a level of two fields takes two columns) and the wrong one for the CAPTION: level 0's
	// first field and level 1's first field are both "column 0", so each level overwrote the one
	// above and the header showed the DEEPEST name alone (Max, 2026-08-26: "the group heading is not
	// shown").
	{
		std::map<int, ibString> caption;   // column within the dimension area -> its names, joined
		std::map<int, int> filled;
		for (size_t i = 0; i < m_schema.size(); ++i) {
			const ibQueryLowering::ibQueryOutputColumn& column = m_schema[i];
			if (column.m_role != ibQueryLowering::ibColumnRole::Dimension
			    || column.m_level < 0 || static_cast<size_t>(column.m_level) >= m_rowLevels)
				continue;
			const int col = filled[column.m_level]++;
			if (col >= dimWidth)
				continue;
			ibString& into = caption[col];
			if (!into.IsEmpty())
				into += ibT(" / ");
			into += ColumnTitle(i);
		}
		// ⭐ AND IT TAKES THE WHOLE HEIGHT. The column keys stack above — one line per column level —
		// while this caption has one line to say and used to say it on the LAST of them, leaving blank
		// cells over a heading that names the entire left side of the table (Max, 2026-08-28: *"if a
		// field lands with emptiness above it, let it use that place"*).
		for (const std::pair<const int, ibString>& named : caption) {
			header->SetCellValue(0, named.first, named.second);
			if (headerRows > 1) {
				mergeAt(0, named.first, headerRows, 1);
				header->SetCellAlignment(0, named.first, ibAlignmentHorz_Left, ibAlignmentVert_Center);
			}
			if (static_cast<size_t>(named.first) < m_widest.size())
				m_widest[static_cast<size_t>(named.first)] =
					std::max(m_widest[static_cast<size_t>(named.first)], named.second.length());
		}
	}

	// ⭐⭐ A COLUMN NAMES ITSELF ON ITS OWN LINE, AND ONLY THERE. The heading of a level is printed
	// over that level's TOTAL column — stretched down to the measures — and the children that follow
	// carry only their own names. Read off a reference report Max showed (2026-08-25): the responsible
	// person stands over their total, and above each of their orders the upper line is BLANK.
	//
	// 🛑 IT WAS A MERGE ACROSS THE WHOLE RUN, which said the same thing a second way: "Warehouse"
	// spread over its months AND its total. That reads well until two headings sit side by side —
	// then the run and the totals disagree about where one ends, and the fold markers with them.
	// A node states what it adds up to and then breaks itself down; that is the whole rule.
	// ⭐⭐ A HEADING COVERS ITS WHOLE GROUP — its own total AND every child under it (Max, 2026-08-25:
	// "the grouping has to run to the END; it must include all the groupings under it, and they open
	// up beneath it"). So each line of the header is a run of slots that agree down to that level,
	// merged into one cell; the levels below break that run into its parts.
	//
	// 🛑 I HAD IT NAMING ONLY ITS OWN TOTAL COLUMN, read off that screenshot — and that is a
	// different statement: it leaves the children with nothing above them, so nothing on the page
	// says whose they are. The reference has the heading over the whole band; the total is simply
	// the first column INSIDE it.
	for (size_t depthAt = 0; depthAt < m_colLevels; ++depthAt) {
		size_t runStart = 0;
		while (runStart < slots.size()) {
			size_t runEnd = runStart;
			while (runEnd + 1 < slots.size()) {
				const CrossKey& a = slots[runStart].m_key;
				const CrossKey& b = slots[runEnd + 1].m_key;
				bool same = true;
				for (size_t f = 0; f <= depthAt && same; ++f)
					same = (f < a.size() && f < b.size() && a[f] == b[f]);
				if (!same)
					break;
				++runEnd;
			}
			const int  first = dimWidth + static_cast<int>(runStart) * perKey;
			const int  span  = static_cast<int>(runEnd - runStart + 1) * perKey;
			const CrossKey& key = slots[runStart].m_key;
			// The level's value where the key reaches this deep; where it stops, this slot is the
			// TOTAL of the level above — and that is the word its own line carries.
			const ibString text = (depthAt < key.size()) ? HeadingText(key[depthAt], static_cast<int>(m_rowLevels + depthAt))
				: (slots[runStart].m_subtotal && depthAt == key.size() ? ibString(_("Total")) : ibString());

			if (!text.IsEmpty()) {
				header->SetCellValue(static_cast<int>(depthAt), first, text);
				if (static_cast<size_t>(first) < m_widest.size())
					m_widest[static_cast<size_t>(first)] =
						std::max(m_widest[static_cast<size_t>(first)], text.length());
			}
			if (span > 1)
				mergeAt(static_cast<int>(depthAt), first, 1, span);
			runStart = runEnd + 1;
		}
	}

	// ⭐⭐ AND THE FOLD MARKS, STATED THE WAY A ROW STATES ITS OWN (Max, 2026-08-25: "add the groups
	// the way you did for rows"). A row says only how DEEP it is — `PutArea(row, level)` — and the
	// grid works out what folds what. So a column says the same: one entry per column, carrying its
	// depth, and `ibGrid::NormalizeColGroups` shapes them into bands.
	//
	// That reads directly off the layout, because the layout already has the shape the normaliser
	// expects: a heading's own total column comes FIRST and its children follow, deeper. The band it
	// makes is "everything under this heading", and the heading itself stays visible — which is what
	// a collapsed warehouse should look like.
	//
	// 🛑 IT USED TO HAND OVER FINISHED RANGES, reaching into the description for AddColGroup. That
	// worked only because nothing else ever produced column groups: the normaliser for them did not
	// exist, and a producer that stated depths — the way every row producer does — got one fold per
	// heading over itself and nothing else.
	// ⭐⭐ A BAND IS "THIS HEADING'S CHILDREN", AND ITS TOTAL STAYS. Now that the total CLOSES a group
	// rather than opening it, there is no line before the band to hang the button on — so the range
	// is stated finished, with the marker on its own first column (`m_head`). That is also what
	// collapsing should leave behind: the children fold away and the figure that sums them remains.
	//
	// 🛑 THE DEPTH-PER-COLUMN FORM CANNOT SAY THIS. `NormalizeColGroups` reads a list of headings and
	// folds what FOLLOWS each of them, which is only true while the heading comes first; fed this
	// order it would hand every total the NEXT group's children. The normaliser now steps aside when
	// a range says where its marker is (see it).
	// ⭐⭐ A FOLD BELONGS TO A HEADING THAT HAS CHILDREN — not to one that has a TOTAL. The two were
	// tied together while the total was what stayed visible on collapse; the reference report shows
	// otherwise (Max, 2026-08-26): its date headings fold, and there is not a total column in sight.
	// So the band is worked out from the KEYS, and what stays behind is the group's first child —
	// the column the marker sits on, and the only one that can carry it.
	// ⭐⭐ WHAT FOLDS IS THE CHILDREN; WHAT STAYS IS THE GROUP'S TOTAL COLUMN. A subtotal slot opens
	// its group, so it is both the anchor for the marker and the one column a collapsed group shows
	// — which is exactly what the reference does: a collapsed period is one column carrying its own
	// figure (Max, 2026-08-26).
	for (size_t s = 0; s < slots.size(); ++s) {
		if (!slots[s].m_subtotal)
			continue;
		const CrossKey& prefix = slots[s].m_key;

		// Everything after it that still starts with its key is what it folds.
		size_t last = s;
		for (size_t k = s + 1; k < slots.size(); ++k) {
			const CrossKey& other = slots[k].m_key;
			if (other.size() < prefix.size()
			    || !std::equal(prefix.begin(), prefix.end(), other.begin()))
				break;
			last = k;
		}
		if (last == s)
			continue;   // a total with nothing under it folds nothing

		const int head = dimWidth + static_cast<int>(s) * perKey;
		m_document->GetSpreadsheetDesc().AddColGroup(
			static_cast<unsigned>(head + perKey),                              // the children
			static_cast<unsigned>(dimWidth + static_cast<int>(last + 1) * perKey - 1),
			static_cast<unsigned>(prefix.size()), /*collapsed*/false, /*head*/head);
	}

	// The measure names, when there is more than one — otherwise the key above says it all. Over the row total
	// too, the block after the last key: its word is merged over them and promises them underneath.
	if (measures > 1) {
		for (int k = 0; k <= keys; ++k)
			for (int m = 0; m < measures; ++m) {
				const int col = dimWidth + k * perKey + m;
				const ibString name = ColumnTitle(m_measureAt[static_cast<size_t>(m)]);
				header->SetCellValue(headerRows - 1, col, name);
				if (static_cast<size_t>(col) < m_widest.size())
					m_widest[static_cast<size_t>(col)] = std::max(m_widest[static_cast<size_t>(col)], name.length());
			}
	}

	// THE ROW TOTAL closes the table on the right. It is not a column key — it is what the row adds
	// up to — so it stands outside the key blocks and outside their folds.
	if (measures > 0) {
		const int first = dimWidth + keys * perKey;
		header->SetCellValue(0, first, _("Total"));
		if (measures > 1)
			mergeAt(0, first, static_cast<int>(m_colLevels), measures);   // the measure names go underneath
		else if (headerRows > 1) {
			mergeAt(0, first, headerRows, 1);   // nothing goes underneath, so the word takes the height
			header->SetCellAlignment(0, first, ibAlignmentHorz_Left, ibAlignmentVert_Center);
		}
		if (static_cast<size_t>(first) < m_widest.size())
			m_widest[static_cast<size_t>(first)] = std::max<size_t>(m_widest[static_cast<size_t>(first)], 5);
	}

	// 🛑 TINT THE MAIN CELLS ONLY — NEVER THE ONES A MERGE COVERS. Touching a cell CREATES it in the
	// description, and the grid then loads it and asks for its size; a cell that some merge already
	// covers is marked with a negative span, and setting a size on it trips
	// `ibGrid::SetCellSize: setting cell size that is already part of another cell` — an int 3 in a
	// Debug build, at LOAD time, long after the report was composed (dump 2026-08-25 22:26, cell 2,2).
	//
	// This is the first place in the tree where a merged header and a full-width tint meet: the
	// streaming layout tints everything and merges nothing, the report heading merges and tints
	// nothing. A merged cell paints its whole span from its main cell anyway, so skipping the covered
	// ones costs nothing on screen.
	// ⭐ AND ITS SHARE OF THE GRID, on the same terms as the tint. A table was drawn with fills and
	// weight alone, so nothing separated one column of figures from the next — the one shape where
	// that matters most, since a table is read ACROSS. Boxed through the same call the streaming
	// layout uses, so a report and a table cannot come out with two kinds of line.
	//
	// ⚠ COVERED CELLS ARE SKIPPED HERE TOO — a merged heading paints and draws its whole span from
	// its main cell, and touching what a span covers is what trips the grid's own size check.
	for (int row = 0; row < std::max(1, headerRows); ++row)
		for (int col = 0; col < totalCols; ++col)
			if (!covered[static_cast<size_t>(row)][static_cast<size_t>(col)]) {
				header->SetCellBackgroundColour(row, col, m_theme->m_headerFill);
				BoxCell(*header, row, col, /*top*/ true, /*bottom*/ true, m_gridPen);
			}
	m_document->PutArea(header, 0);
	// THE FIRST SECTION ONLY — freezing again would pin everything printed so far and the sheet
	// stops scrolling (see OnColumns).
	if (m_crossFirstSection)
		m_document->SetRowFreeze(m_document->GetNumberRows());

	// ---- the rows ---------------------------------------------------------
	// ⭐⭐ WRITTEN WHERE THEY LAND. Each line used to be built as an area of its own — a whole document
	// object per row, every cell styled there — and PutArea then copied each cell across, renamed its
	// link and filed it in the sheet: forty thousand documents made, copied and freed for one payroll
	// sheet, the heaviest single thing in composing it (MEASURED 2026-09-12, Debug: 17 s of 52). The
	// sheet now takes the same values, styles, links and row groups directly, at the row the line
	// becomes. (The header and the bottom line are one area each and keep the area road.)
	//
	// ⚠ A CELL'S LINK IS FILED AS `Link_<row>_<col>` (see linkName below). PutArea spells the name by
	// gluing the area's own name to the row and the column with nothing between them — `Cell_1` + 121 +
	// 1 and `Cell_11` + 2 + 11 are both `Cell_11211` — so past ten columns and a hundred rows two cells
	// could share a link and one breakdown answered for the other. A separator makes it one name per
	// cell by construction.
	ibFont boldFont = ibDefaultSpreadsheetFont();
	boldFont.m_weight = ibFONTWEIGHT_BOLD;
	// WHAT EACH CELL OF A LINE SAYS, gathered first and written in ONE call per cell (SetCell) — its
	// text, its alignment, its link and its look — instead of a setter per attribute, each finding the
	// cell again. Kept across the lines so their storage is reused.
	const size_t width = static_cast<size_t>(std::max(totalCols, 0));
	std::vector<ibString> cellText(width), cellLink(width);
	std::vector<char>     cellSaid(width), cellRight(width);
	// …and what its conditional appearance draws it with — the attribute of the line that wrote the cell: the row's
	// on its heading and its total, a crossing's on its own figures. Null where no rule held; EMPTY where no line of
	// the table carries one (m_crossHasAttr), so a table with no conditional appearance does nothing for it per cell.
	std::vector<const ibCompositionAttr*> cellAttr(m_crossHasAttr ? width : 0);
	// …AND A CANCEL IS HEARD LINE BY LINE — the composing session's own run (ibSession::RunState), as on the
	// composer's walk: these lines are written after the walk has ended, so it cannot hear it for them.
	ibSession* const composing = ibSession::Current();
	const std::atomic<ibRunState>* const cancel = composing != nullptr ? composing->RunState() : nullptr;
	// WHICH COLUMNS A LEVEL'S HEADING STANDS IN — asked of the schema once per level: each of forty thousand
	// lines asked it again, and made and freed a vector to hold the answer (stack samples 2026-09-12, Debug).
	std::vector<std::vector<size_t>> headingAtLevel;
	// THE LINES AND CELLS ABOUT TO BE WRITTEN ARE KNOWN — one line per row of the table, every column of
	// each — so the sheet is told once, and sizes its indexes for them rather than as they fill.
	m_document->GetSpreadsheetDesc().ReserveSpreadsheet(m_crossRows.size(), m_crossRows.size() * width);
	for (const CrossRow& source : m_crossRows) {
		if (ibRunCancelled(cancel))
			ibBackendInterruptException::Error();
		const int at = m_document->GetNumberRows();   // the row this line becomes
		std::fill(cellSaid.begin(), cellSaid.end(), 0);
		std::fill(cellRight.begin(), cellRight.end(), 0);
		std::fill(cellAttr.begin(), cellAttr.end(), nullptr);
		for (ibString& link : cellLink)
			link.clear();

		// ⭐ THE ROW'S CHAIN — its own heading fields, one under the next, under the heading above it.
		// The same ladder the streaming layout builds, kept in the same place, so a cell of a table
		// and a cell of a grouping are followed back the same way.
		const size_t levelAt = static_cast<size_t>(std::max(source.m_level, 0));
		while (headingAtLevel.size() <= levelAt)
			headingAtLevel.push_back(ibColumnsOfLevel(m_schema, static_cast<int>(headingAtLevel.size()) - 1));
		const std::vector<size_t>& headingAt = headingAtLevel[levelAt];
		ibValue rowChain = ChainAbove(source.m_level);

		// The heading, indented by its depth — the same indent the streaming layout uses, so a
		// nested row heading reads the same in both shapes.
		// (A record's fields are the ones it says, its blanks skipped — no longer its columns, so its line's own.)
		const ibCompositionLineAttr* const rowAttr = source.m_attr.get();
		for (size_t f = 0; f < source.m_heading.size() && static_cast<int>(f) < dimWidth; ++f) {
			const size_t column = !source.m_detail && f < headingAt.size() ? headingAt[f] : m_schema.size();
			const ibCompositionAttr* const drawn = rowAttr != nullptr ? &rowAttr->AttrOf(column) : nullptr;
			if (drawn != nullptr)
				cellAttr[f] = drawn;
			ibString text = ColumnText(f < headingAt.size() ? headingAt[f] : m_schema.size(), source.m_heading[f], drawn);
			if (f == 0)
				text.insert(0, source.m_level * kIndentPerLevel, ibT(' '));
			if (f < m_widest.size())
				m_widest[f] = std::max(m_widest[f], text.length());
			cellText[f] = std::move(text);
			cellSaid[f] = 1;
			if (!source.m_heading[f].IsEmpty()) {
				cellLink[f] = LinkName(at, static_cast<int>(f));
				rowChain = PackDetails(f < headingAt.size() ? headingAt[f] : m_schema.size(),
					source.m_heading[f], rowChain);
				m_document->SetParameter(cellLink[f], rowChain);
			}
		}
		KeepChain(source.m_level, rowChain);
		// …and the rest of the heading area is the row's too, as wide as the widest heading.
		for (size_t f = source.m_heading.size(); rowAttr != nullptr && f < static_cast<size_t>(dimWidth); ++f)
			cellAttr[f] = &rowAttr->m_line;

		// THE CELLS. A pair that never occurred writes nothing — an empty cell is what "this never
		// happened" looks like, and a zero would state a measurement nobody made.
		auto writeFigures = [&](int firstCol, const std::vector<ibValue>& figures, const ibValue& colChain,
			const ibCompositionLineAttr* attr) {
			for (size_t m = 0; m < figures.size() && static_cast<int>(m) < std::max(measures, 1); ++m) {
				const int col = firstCol + static_cast<int>(m);
				if (col >= totalCols)
					break;
				const size_t c = static_cast<size_t>(col);
				const size_t column = m < m_measureAt.size() ? m_measureAt[m] : m_schema.size();
				const ibCompositionAttr* const drawn = attr != nullptr ? &attr->AttrOf(column) : nullptr;
				if (drawn != nullptr)
					cellAttr[c] = drawn;
				cellText[c] = ColumnText(column, figures[m], drawn);
				cellSaid[c] = 1;
				if (figures[m].GetType() == ibValueTypes::TYPE_NUMBER)
					cellRight[c] = 1;
				// ⭐ A CELL OF A TABLE STANDS UNDER TWO HEADINGS — its row and its column — and that
				// is the whole difference between a table's figure and a grouping's. Both links, or
				// the breakdown of a cell would silently drop one of the two things that made it.
				if (!figures[m].IsEmpty()) {
					cellLink[c] = LinkName(at, col);
					m_document->SetParameter(cellLink[c], PackDetails(
						m < m_measureAt.size() ? m_measureAt[m] : m_schema.size(),
						figures[m], rowChain, colChain));
				}
				if (c < m_widest.size())
					m_widest[c] = std::max(m_widest[c], cellText[c].length());
			}
		};
		// BY SLOT, because a slot is what a column IS — a key's figures, or an upper heading's own.
		for (size_t s = 0; s < slots.size(); ++s) {
			const int slotCol = dimWidth + static_cast<int>(s) * perKey;   // the slot's first column (`at` is the row)
			const ibCompositionLineAttr* const crossingAttr = AttrAt(source.m_crossingAttrs, slots[s].m_key);
			if (!slots[s].m_subtotal) {
				if (const std::vector<ibValue>* cell = source.m_cells.find_value(slots[s].m_at))
					writeFigures(slotCol, *cell, slotChain[s], crossingAttr);
				continue;
			}
			for (const std::pair<CrossKey, std::vector<ibValue>>& kept : source.m_subtotals)
				if (kept.first == slots[s].m_key) { writeFigures(slotCol, kept.second, slotChain[s], crossingAttr); break; }
		}
		// THE ROW TOTAL stands under the ROW only — it is what this heading adds up to across every
		// column, so naming one of them would be a link that is not true.
		if (measures > 0)
			writeFigures(dimWidth + keys * perKey, source.m_measures, ibValue(), rowAttr);

		// A HEADING IS TINTED BY ITS LEVEL AND BOLD; A RECORD IS NEITHER — same rule the streaming
		// layout follows (OnRow), so a table and a grouping dress their lines alike — in the palette of the
		// line's node, else the output's.
		const ibCompositionTheme& theme = source.m_theme != nullptr ? *source.m_theme : *m_theme;
		const ibColour fill = source.m_detail ? theme.m_detailFill : theme.GroupFill(source.m_level);
		// …and closed at both ends, like every row of a grouping: each line is an area of its own, so
		// the horizontal edge is on its outside and belongs to it. One description of the line's cell,
		// set in one call per cell — the same text, alignment, link, fill, font and edges the single
		// setters gave it, the cell found once instead of nine times. What a cell does not say stays as
		// a new cell has it.
		ibSpreadsheetCellDescription cell(0, 0);
		const int plainHorz = cell.m_alignHorz, plainVert = cell.m_alignVert;
		cell.m_backgroundColour = fill;
		if (!source.m_detail)
			cell.m_font = boldFont;
		for (ibSpreadsheetBorderDescription& edge : cell.m_borderAt)
			edge = m_gridPen;
		for (int col = 0; col < totalCols; ++col) {
			const size_t c = static_cast<size_t>(col);
			if (cellSaid[c])
				cell.m_value = std::move(cellText[c]);   // the line's texts are written afresh for the next
			else
				cell.m_value.clear();
			cell.m_alignHorz = cellRight[c] ? ibAlignmentHorz_Right : plainHorz;
			cell.m_alignVert = cellRight[c] ? ibAlignmentVert_Center : plainVert;
			cell.m_detailsParameter = std::move(cellLink[c]);   // …and its links cleared at its top
			if (c >= cellAttr.size() || cellAttr[c] == nullptr) {
				m_document->SetCell(at, col, cell);
				continue;
			}
			// …its conditional appearance over it, on a copy: the description is the next cell's too.
			ibSpreadsheetCellDescription dressed = cell;
			ApplyAttr(dressed, *cellAttr[c]);
			m_document->SetCell(at, col, dressed);
		}
		// …and what PutArea said about the line besides its cells: the end of the printed rows, and the
		// group it folds into at its depth. NO HEIGHT: a line of a report has automatic height, taller
		// where its text needs it (spreadsheetDescription.h, HasRowSize) — the 15 it used to be given was
		// the default written down as a height of its own.
		m_document->SetRowBrake(at);
		if (source.m_level > 0)
			m_document->GetSpreadsheetDesc().AddRowGroup(static_cast<unsigned int>(at), static_cast<unsigned int>(at),
				static_cast<unsigned int>(source.m_level));
		++m_rowsWritten;
	}

	// ---- the bottom line: what each column adds up to, and the grand total in the corner --------
	//
	// ⭐ ONE ROW, NOT TWO. The column totals and the grand total are the same sentence — "and
	// altogether" — read across and then closed at the right. A separate grand-total line under
	// them would repeat the corner figure a row lower with nothing new to say.
	if (!m_columnTotalCells.empty() || m_hasGrandTotal) {
		std::shared_ptr<ibSpreadsheetObject> totals(std::make_shared<ibSpreadsheetObject>());
		// The root's line, as the streaming layout's (WriteTotalLine) — one word for it in both, the person's.
		totals->SetCellValue(0, 0, _("Grand total"));

		// The caption stands where the root's heading would — the root's line draws it, as a row's draws its heading.
		std::fill(cellAttr.begin(), cellAttr.end(), nullptr);
		for (size_t f = 0; m_crossGrandTotalAttr != nullptr && f < static_cast<size_t>(dimWidth) && f < width; ++f)
			cellAttr[f] = &m_crossGrandTotalAttr->m_line;

		int wrote = 0;   // …and how many cells this line actually filled — see the journal below
		auto writeAt = [&](int firstCol, const std::vector<ibValue>& figures, const ibValue& colChain,
			const ibCompositionLineAttr* attr) {
			for (size_t m = 0; m < figures.size() && static_cast<int>(m) < std::max(measures, 1); ++m) {
				++wrote;
				const int col = firstCol + static_cast<int>(m);
				if (col >= totalCols)
					break;
				const size_t column = m < m_measureAt.size() ? m_measureAt[m] : m_schema.size();
				const ibCompositionAttr* const drawn = attr != nullptr ? &attr->AttrOf(column) : nullptr;
				if (drawn != nullptr)
					cellAttr[static_cast<size_t>(col)] = drawn;
				const ibString text = ColumnText(column, figures[m], drawn);
				totals->SetCellValue(0, col, text);
				if (figures[m].GetType() == ibValueTypes::TYPE_NUMBER)
					totals->SetCellAlignment(0, col, ibAlignmentHorz_Right, ibAlignmentVert_Center);
				// ⭐ THE BOTTOM LINE IS FOLLOWABLE TOO, and under its COLUMN only: a column total is
				// that column over every row, so it breaks down by the column heading and by nothing
				// on the row axis. (The corner figure is under neither — it is everything.)
				if (!figures[m].IsEmpty()) {
					const ibString name = ibString::Format(ibT("Cell_%d"), col);
					totals->SetParameter(name, PackDetails(
						m < m_measureAt.size() ? m_measureAt[m] : m_schema.size(),
						figures[m], colChain));
					totals->SetCellDetailsParameter(0, col, name);
				}
				if (static_cast<size_t>(col) < m_widest.size())
					m_widest[static_cast<size_t>(col)] = std::max(m_widest[static_cast<size_t>(col)], text.length());
			}
		};
		for (size_t s = 0; s < slots.size(); ++s) {
			const int at = dimWidth + static_cast<int>(s) * perKey;
			const ibCompositionLineAttr* const totalAttr = AttrAt(m_columnTotalAttrs, slots[s].m_key);
			if (!slots[s].m_subtotal) {
				const auto cell = m_columnTotalCells.find(slots[s].m_at);
				if (cell != m_columnTotalCells.end())
					writeAt(at, cell->second, slotChain[s], totalAttr);
				continue;
			}
			for (const std::pair<CrossKey, std::vector<ibValue>>& kept : m_columnTotalSubtotals)
				if (kept.first == slots[s].m_key) { writeAt(at, kept.second, slotChain[s], totalAttr); break; }
		}
		if (m_hasGrandTotal && measures > 0)
			writeAt(dimWidth + keys * perKey, m_crossGrandTotal, ibValue(), m_crossGrandTotalAttr.get());

		ibFont font = ibDefaultSpreadsheetFont();
		font.m_weight = ibFONTWEIGHT_BOLD;
		for (int col = 0; col < totalCols; ++col) {
			totals->SetCellBackgroundColour(0, col, m_theme->m_headerFill);
			totals->SetCellFont(0, col, font);
			BoxCell(*totals, 0, col, /*top*/ true, /*bottom*/ true, m_gridPen);   // the line that closes the table
			if (static_cast<size_t>(col) < cellAttr.size() && cellAttr[static_cast<size_t>(col)] != nullptr)
				ApplyAttr(*totals, 0, col, *cellAttr[static_cast<size_t>(col)]);
		}
		m_document->PutArea(totals, 0);
		++m_rowsWritten;
		// ⚠ WHAT THE BOTTOM LINE ACTUALLY FILLED. It is not enough to know that the second fold
		// returned figures — they still have to LAND, and a figure whose key does not match a slot
		// lands nowhere and says nothing about it. Journalled because that gap is invisible on screen:
		// an empty totals row looks exactly like a report that had no totals to show.
		ibJournalInfo(ibT("composer.cross"), ibT("totals row: %d cell(s) from %u key total(s) + %u subtotal(s) over %d slot(s)"),
			wrote, static_cast<unsigned>(m_columnTotalCells.size()),
			static_cast<unsigned>(m_columnTotalSubtotals.size()), static_cast<int>(slots.size()));
	}
	m_hasGrandTotal = false;
	m_crossGrandTotal.clear();

	// ⚠ WHAT THE TABLE ACTUALLY CAME OUT AS, said out loud — the two numbers a complaint is always
	// about ("nothing above the sub-groups", "the records are missing") read straight off this line.
	ibJournalInfo(ibT("composer.cross"), ibT("%d line(s) x %d column key(s), %d measure(s); %d column total(s), %d detail row(s)"),
		static_cast<int>(m_crossRows.size()), keys, measures,
		static_cast<int>(m_columnTotalCells.size()), m_crossDetailRows);
	m_crossDetailRows = 0;
	m_columnTotalCells.clear();
	m_columnTotalSubtotals.clear();   // the table is printed; whatever comes next is its own output
	m_columnTotalAttrs.clear();
	m_crossGrandTotalAttr.reset();
	m_crossHasAttr = false;

	// ⚠ EVERY COLUMN OF THE SHEET, not of this output. A narrower output would otherwise leave the
	// columns past its own edge at whatever the previous one set — and, worse, re-set the shared
	// ones to its own shorter text (see WidenTo).
	for (size_t col = 0; col < m_widest.size(); ++col) {
		const int width = static_cast<int>(m_widest[col]) * kPixelsPerChar + kCellPadding;
		m_document->SetColSize(static_cast<int>(col), std::min(std::max(width, kMinColWidth), kMaxColWidth));
	}
	m_document->EnableEditing(false);
}

void ibSpreadsheetComposeDriver::OnOutputEnd(bool /*totals*/)
{
	if (m_document == nullptr)
		return;

	if (m_cross) {
		WriteCrossTable();
		return;
	}

	// THE GRAND TOTAL, at the bottom of the section it belongs to — written through the same total
	// line every group closes with, so a report has ONE shape of total row. The flag is cleared: the
	// next output has its own.
	if (m_hasGrandTotal) {
		const std::vector<ibValue> grand = m_grandTotal;
		m_hasGrandTotal = false;
		m_grandTotal.clear();
		WriteTotalLine(0, grand, /*grand*/true);
	}

	// EACH COLUMN AS WIDE AS WHAT IT HOLDS. A composed report has nobody to drag a border, and a
	// clipped value reads as a different value. Character count × an average glyph, clamped: never
	// narrower than the default, never so wide that one long string pushes the rest off-screen.
	// ⚠ EVERY COLUMN OF THE SHEET, not of this output. A narrower output would otherwise leave the
	// columns past its own edge at whatever the previous one set — and, worse, re-set the shared
	// ones to its own shorter text (see WidenTo).
	for (size_t col = 0; col < m_widest.size(); ++col) {
		const int width = static_cast<int>(m_widest[col]) * kPixelsPerChar + kCellPadding;
		m_document->SetColSize(static_cast<int>(col), std::min(std::max(width, kMinColWidth), kMaxColWidth));
	}

	// 🔒 A REPORT IS READ, NOT EDITED (Max, 2026-08-19: "by default the table comes up read-only, to
	// guarantee it stays as composed and that drill-down works"). Typing into a composed cell would
	// leave a document whose numbers no longer follow from the query that produced them, and whose
	// cell no longer matches the value bound behind it.
	m_document->EnableEditing(false);
}
