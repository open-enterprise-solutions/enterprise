#ifndef __SPREADSHEET_COMPOSE_DRIVER_H__
#define __SPREADSHEET_COMPOSE_DRIVER_H__

// ---------------------------------------------------------------------------
// L5-1 — the REPORT driver: one composition walk written into a spreadsheet
// document. The sibling of ibListFetchDriver (which accumulates rows for a
// list); this one PRINTS them.
//
// ⭐⭐ IT WRITES AREAS AND STATES A LEVEL — nothing else.
//
// Every row is built as a one-row document and handed to PutArea(row, level).
// The level is the only positional thing the driver says, and it is the one
// thing it actually knows: how deep the grouping is. WHERE the row lands, how
// far the group it opens extends, which line the fold marker belongs on — all
// of that follows from the order the rows were put and is the document's own
// business (Max, 2026-08-19: "when you push the row you give it the level, that
// is all that is required of you; the number you work out from the totals — the
// grouping levels — plus folders").
//
// A driver that also tracked its own row cursor was saying the same thing twice,
// and the second telling drifted: an all-empty row writes no cell, the cursor
// and the document disagreed by one, and every fold marker sat a line off.
//
// WHAT THE REPORT LOOKS LIKE (see docs/private/report-engine.md §4d):
//   * DIMENSIONS stack into ONE column, indented per level;
//   * MEASURES take a column each, numbers right-aligned;
//   * a grouping row is tinted per level and bold;
//   * A CELL THAT STANDS FOR SOMETHING CARRIES IT. A reference / object / enum
//     value is stored as a parameter of the row area and the cell is bound to
//     it — PutArea re-keys it into the target document, so drill-down survives
//     the move. Plain numbers and strings are not bound: nothing to open.
// ---------------------------------------------------------------------------

#include "backend/composition/drivers/compositionDriver.h"   // a DRIVER needs the contract, not the composer
#include "backend/composition/drivers/compositionColumnLayout.h"   // the column groups, in sheet cells
#include "core/spreadsheet/spreadsheetObject.h"
#include "core/formatString.h"   // how a column writes its figures — see m_formats

#include "backend/rowValues.h"   // a cross row's cells — sparse, column key index -> figures

#include <deque>    // the cross rows — see m_crossRows
#include <map>      // the column total's cells — see m_columnTotalCells
#include <memory>   // a cross row's conditional appearance — see CrossRow::m_attr
#include <vector>

class BACKEND_API ibSpreadsheetComposeDriver : public ibCompositionDriver
{
public:
	explicit ibSpreadsheetComposeDriver(ibSpreadsheetObject* document)
		: m_document(document) {}

	// THE HEADING — what this report is, and under what it was built. A report read a week later
	// without its parameters is a page of numbers nobody can defend: "sales by partner" means
	// nothing until it says WHICH PERIOD and WHICH FILTER produced it. Set before the walk; an
	// empty title and no lines simply produce no heading at all.
	void SetTitle(const ibString& title) { m_title = title; }
	void AddHeaderLine(const ibString& line) { m_headerLines.push_back(line); }

	// A REPORT ENDS WITH ITS TOTAL. Whatever the composition's text asks for, a printed report shows
	// what everything above it adds up to — so the walk is asked for the tree's root, and the row it
	// hands over is held and written last (Max, 2026-08-22: "the grand total is needed, at the
	// bottom").
	virtual bool WantsGrandTotal() const override { return true; }

	// (…AND A TABLE IS STILL CLOSED BY THE COLUMN TOTALS, but nothing has to be ASKED for them any
	//  more: they are the cells of the root heading and arrive with the rest of the fold.)

	// ⭐ WHAT SHAPE IS COMING, asked before the first row. A cross-table is not a different KIND of
	// drawing — it is the same sheet, the same cells, the same bindings, laid out the other way — so
	// it is this driver in its other layout rather than a driver of its own. (A CHART would be the
	// other thing: a picture, and that is a driver question. See the note in valueDataComposition.)
	virtual void OnOutputBegin(const ibCompositionOutputInfo& info) override;

	// ⭐⭐ THE FOUR THAT DRAW — a heading opens, rows and columns are written under it, the heading
	// closes. With no column axis everything falls through to the streaming path, so the ordinary
	// report is unchanged down to the order the cells are written in.
	virtual void OnGroupBegin(const ibCompositionLine& line, const std::vector<ibValue>& values) override;
	virtual void OnRow(const ibCompositionLine& line, const std::vector<ibValue>& values) override;
	virtual void OnColumn(const ibCompositionLine& line, const std::vector<ibValue>& values) override;
	virtual void OnGroupEnd(const ibCompositionLine& line, const std::vector<ibValue>& values) override;
	virtual void OnOutputEnd(bool totals) override;

	// How many lines the walk printed under the heading, the totals among them.
	int GetRowsWritten() const { return m_rowsWritten; }
	// WAS NO LINE WRITTEN — a heading and a total over nothing are printed all the same (ibIsFiguresAlone). A
	// legitimate answer and not an error: the caller decides what to say.
	bool IsEmpty() const { return m_isEmpty; }

private:
	// ⭐⭐ A COLUMN'S WIDTH BELONGS TO THE SHEET, NOT TO THE OUTPUT. Outputs share one sheet, so
	// column 3 is the SAME column for all of them and has to fit whatever the widest of them puts
	// there. Reset per output, the second report sized the columns to its own text and the first
	// one's values were clipped in place — nothing said so, they simply stopped being readable
	// (Max, 2026-08-25: "with several reports you have to fit the widths so everything goes in").
	//
	// Cleared only when a NEW composition starts (the first section), grown otherwise: a later
	// output may be wider, and a shorter one must not shrink what an earlier one needed.
	void WidenTo(int columns, bool firstSection);
	// The heading (title + parameter lines) as an area of its own.
	void WriteHeading();
	// …and the output's own name over its block, under that heading. Both layouts call it, so a
	// table and a grouping are captioned by one rule.
	void WriteOutputCaption();

	// The widest text written in each column, in characters — the report sizes its own columns
	// (a composed report has no author to drag a border, and a value clipped to the default width
	// reads as a different value).
	std::vector<size_t>         m_widest;

	// WHAT IS WRITTEN OVER EACH COLUMN — one per schema entry, handed over by the composition
	// (ibCompositionOutputInfo::TitleOf). NOT the query's column name: that one is what a script
	// looks the column up by and may have been qualified to stay unique, and a reader should never
	// meet the qualification.
	std::vector<ibString>       m_titles;

	// …ASKED, never indexed into: a schema and a list beside it can always disagree about length,
	// and the answer where they do is the column's own name.
	//
	// ⚠ AGAINST THE SCHEMA IN HAND, because OnColumns can be entered with one this driver has not
	// been told about: the whole layout is derived from the schema PASSED to it, and a caller that
	// lays out columns without announcing an output (a bare header, every test that does exactly
	// that) has no titles here at all. Reading the member instead printed a header of empty cells —
	// the column names simply vanished.
	ibString ColumnTitle(size_t column, const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema) const {
		if (column < m_titles.size() && !m_titles[column].IsEmpty())
			return m_titles[column];
		return column < schema.size() ? schema[column].m_name : ibString();
	}
	ibString ColumnTitle(size_t column) const { return ColumnTitle(column, m_schema); }

	// ⭐ WHAT FIELD EACH COLUMN IS A READING OF — taken beside the titles and never printed. This is
	// what a cell's DETAILS PARAMETER is stamped with: a title is written for a person and may
	// repeat, while a path is what a grouping and a filter line are written with, and the detail is
	// going to write both.
	std::vector<ibString>       m_paths;
	// Which schema columns are shown at all — a projected field fetched only for a filter or a sort
	// takes no column. See ibCompositionOutputInfo::m_shown.
	std::vector<bool>           m_shown;
	// …and how the shown ones hang — the selected fields' groups (ibCompositionOutputInfo::m_columnTree).
	std::vector<ibCompositionColumnNode> m_columnTree;
	ibString ColumnPath(size_t column) const {
		return column < m_paths.size() ? m_paths[column] : ibString();
	}

	// ⭐ HOW EACH COLUMN WRITES ITS FIGURES (ibCompositionOutputInfo::FormatOf), taken beside the titles, once per column
	// in OnOutputBegin. No codes where the type states nothing — an average, a product — and the value's own text is
	// written. Nothing is cut before this: the figure travels whole to here.
	std::vector<ibFormatString> m_formats;
	ibString ColumnText(size_t column, const ibValue& value) const {
		if (column < m_formats.size())
			return m_formats[column].Apply(value);
		return value.GetString();
	}
	// …OR WHAT ITS CONDITIONAL APPEARANCE HAS IT SAY INSTEAD — a Text, or the value in its Format — where that says
	// anything (ibCompositionAttr::TextOf).
	ibString ColumnText(size_t column, const ibValue& value, const ibCompositionAttr* attr) const {
		ibString text;
		if (attr != nullptr && attr->TextOf(value, text))
			return text;
		return ColumnText(column, value);
	}

	// ⭐⭐ WHAT A CELL WAS COMPOSED FROM, PACKED WHERE IT IS WRITTEN. The value a figure shows and
	// the headings it stands under are both known HERE and nowhere afterwards: the sheet keeps rows,
	// not the tree they were folded from. So the parameter a cell is bound to stops being the bare
	// value and becomes the value WITH its links — same name in the cell, more under it.
	//
	// ⭐ TWO LINKS, because a cell of a table has two headings over it — its row and its column. A
	// grouping's cell passes one and the second stays empty, which is the truth about a report that
	// only reads down the page.
	ibValue PackDetails(size_t column, const ibValue& value,
		const ibValue& under, const ibValue& alsoUnder = ibValue()) const;

	// THE CHAIN A ROW OF THIS DEPTH HANGS UNDER — the heading one level up, empty at the top.
	ibValue ChainAbove(int level) const;
	// …AND THE DEEPEST HEADING STILL OPEN, whatever depth the walk gave the row asking. A RECORD has
	// no heading of its own, so its depth says nothing about what it stands under — see PrintRow.
	ibValue DeepestChain() const;
	// …and this row's own chain, kept for the rows below it. A pre-order walk never comes back to a
	// level it has left, so everything deeper is dropped here instead of being checked for later.
	void KeepChain(int level, const ibValue& chain);
	// One entry per depth walked. Values rather than pointers: the links have to survive PutArea,
	// which re-keys every parameter it copies.
	std::vector<ibValue>        m_chainAtLevel;

	// WHERE EACH SCHEMA ENTRY LANDS — the sheet column per schema index (-1 = not written). See
	// OnColumns for why the layout is by ROLE rather than by schema order.
	std::vector<int>            m_layout;
	// WHICH LEVEL each schema entry belongs to (-1 = not a dimension). A level may hold several
	// fields, so this is what tells "the second field of level 1" from "the first field of level 2";
	// counting dimension columns instead is how the last level used to disappear.
	std::vector<int>            m_dimLevel;
	// …and WHICH BAND of a printed line it is written on — 0 but under a vertical group (ibCompositionColumnLayout).
	std::vector<int>            m_band;
	int BandOf(size_t column) const { return column < m_band.size() ? m_band[column] : 0; }

	// ⭐ ONE PRINTED LINE, CELL BY CELL — a record, a heading and a total are each `m_lineBands` sheet rows by
	// `m_columnCount` columns, laid out once per output. An entry is the span of the cell it is the main cell of,
	// {0, 0} where another's span covers it: such a cell is never written — touching one inside somebody's span is
	// how a sheet comes to assert at load (see the header's tint). The dimension area spans every band.
	struct LineSpan {
		int  m_rows = 0, m_cols = 0;
		bool m_ruleLeft = true, m_ruleRight = true;   // no rule inside an in-cell group
		bool IsCovered() const { return m_rows == 0; }
	};
	int                         m_lineBands = 1;
	std::vector<LineSpan>       m_lineSpans;
	const LineSpan& SpanAt(int band, int col) const {
		return m_lineSpans[static_cast<size_t>(band) * static_cast<size_t>(m_columnCount) + static_cast<size_t>(col)];
	}

	ibSpreadsheetObject*        m_document = nullptr;
	// ⭐ THE PALETTE — the output's (ibCompositionOutputInfo::m_theme): its header, its foot, and every line whose
	// node names none of its own. And the GRID's pen, made from it once per output: the lines are the table's,
	// so a node's own theme tints its rows and never redraws the grid.
	const ibCompositionTheme*   m_theme = nullptr;
	ibSpreadsheetBorderDescription m_gridPen;
	// …and what the output closes with (ibCompositionOutputInfo): the line under it, a table's last column.
	bool                        m_showsGrandTotal = true;
	bool                        m_showsRowTotals = true;
	// THE PALETTE A LINE IS PAINTED IN — its node's, else the output's.
	const ibCompositionTheme& ThemeOf(const ibCompositionLine& line) const {
		return *(line.m_theme != nullptr ? line.m_theme : m_theme);
	}
	ibString                    m_title;
	// What THIS output is called — its caption over its own block. Empty for an output nobody named,
	// and then nothing is printed: a blank caption line would read as a row that failed.
	ibString                    m_outputName;
	size_t                      m_outputCount = 1;   // how many outputs the run draws (ibCompositionOutputInfo)
	std::vector<ibString>       m_headerLines;
	int                         m_columnCount = 0;
	int                         m_rowsWritten = 0;
	bool                        m_isEmpty = true;
	bool                        m_figuresAlone = false;
	// HAS ANYTHING BEEN PRINTED YET? The first section clears the document; the ones after it print
	// below, because a composition's outputs share one sheet.
	bool                        m_started = false;
	// Does this output declare any measures? Without them the grand-total row has nothing to show.
	bool                        m_hasMeasures = false;
	// How many columns the DIMENSION area occupies (0 = this output has none). A total line writes
	// its caption inside that area and its figures outside it.
	int                         m_dimWidth = 0;
	// ⭐ THE GRAND TOTAL, HELD UNTIL THE END. The walk hands it over FIRST (it is the root of the
	// folded tree, and the walk is pre-order); a report reads it at the BOTTOM. Kept as the row it
	// arrived as and written by OnComplete through the ordinary row road, so nothing about how a
	// total looks is decided twice.
	std::vector<ibValue>        m_grandTotal;
	bool                        m_hasGrandTotal = false;

	// ⚠ NO PER-GROUP TOTAL LINE, and it was tried: a group's heading already carries its resources
	// beside its name, so a "Total …" row under every group repeats what the line above it says and
	// the report stops being readable (Max, 2026-08-22). One total row exists — the grand one, at
	// the end of the section.
	// `attr` — what the line's conditional appearance draws it with (null = nothing applied).
	void WriteTotalLine(int level, const std::vector<ibValue>& values, bool grand,
		const ibCompositionLineAttr* attr = nullptr);
	// …and those attributes applied to the line's cells: the line's on every cell, each column's on its own.
	void ApplyLineAttr(ibSpreadsheetObject& area, const ibCompositionLineAttr* attr) const;

	// -----------------------------------------------------------------------
	//  THE CROSS-TABLE LAYOUT
	//
	// ⭐⭐ A CROSS-TABLE CANNOT BE PRINTED AS IT ARRIVES, and that is its one real difference. A
	// grouping's width is known from the schema before the first row; a table's is the number of
	// DISTINCT column keys, which is known only when the last row has been read. So this layout
	// holds what it walked and prints in OnComplete.
	//
	// ⚠ AND WHAT IT HOLDS IS GROUPS, NOT ROWS — headings × column keys, never the detail records
	// underneath. That is the same bound the reports arc was built to: "the memory is the number of
	// GROUPS, not of rows". A cross-table IS a table of groups, so holding one does not walk that
	// back; holding the rows it was folded from would.
	// -----------------------------------------------------------------------

	// ⭐ A COLUMN KEY IS A KEY PER LEVEL, NOT A LIST OF VALUES — because a level may group by several
	// fields, welded into ONE heading. Flattening them would make a two-field column heading look
	// two levels deep, which is the same slip that once dropped the last row level off the page
	// (see the note beside the dimension layout in OnColumns).
	using CrossKey = std::vector<std::vector<ibValue>>;

	// ONE HEADING DOWN THE PAGE, with whatever was found across it.
	struct CrossRow
	{
		int                  m_level = 0;      // depth of the heading — indent and tint read off it
		const ibCompositionTheme* m_theme = nullptr;   // …and the palette its node paints it in (ThemeOf)
		// …and what its conditional appearance draws it with, taken from the line (the walk's lives only as long as
		// its event) and kept until the table is written. Each line paints the cells IT writes: the row's own — its
		// heading and its total — and each crossing's own, under the key or the prefix it stands at. Null and empty
		// where no rule held.
		std::unique_ptr<const ibCompositionLineAttr>            m_attr;
		std::vector<std::pair<CrossKey, ibCompositionLineAttr>> m_crossingAttrs;
		std::vector<ibValue> m_heading;        // its own dimension values (its level's fields)
		std::vector<ibValue> m_measures;       // the heading's own figures = the row's total
		// column key index -> the figures where that column meets this row. Sparse on purpose: a
		// pair that never occurred has no cell, and an empty cell is what "never happened" looks
		// like — printing a zero there would state a fact nobody measured.
		// ONE SORTED VECTOR (rowValues.h), not a tree: a row holds a cell per column key — three for
		// an employee — and a tree gave each a heap node and every row a head of its own, 120
		// thousand nodes for one payroll sheet (2026-09-12).
		ibRowValues<size_t, std::vector<ibValue>> m_cells;
		// …and the SUBTOTALS, under the prefix they total. A column axis deeper than one level has a
		// figure per upper heading too, and the fold computed it at that node — so it costs nothing
		// to keep and would cost a third read to recover.
		//
		// ⚠ A LIST, NOT A MAP, and deliberately: a map would order the prefixes by `ibValue::operator<`,
		// which compares across types and RAISES where they do not compare — on a key made of a
		// reference and a date that is a throw in the middle of printing. Prefixes are few (one per
		// upper heading) and are found by walking, which needs only equality.
		std::vector<std::pair<CrossKey, std::vector<ibValue>>> m_subtotals;
		// IS THIS LINE A RECORD RATHER THAN A HEADING? A detail row lays out exactly like a heading
		// — its own line, its cells across it — and differs only in how it is DRESSED: no bold, the
		// faint fill every detail row on a printed report has. Said as a fact of the row, because
		// the depth cannot answer it: a detail sits one past the last dimension, and so does the
		// first column key.
		bool                 m_detail = false;
	};

	// ⭐ ONE COLUMN OF THE PRINTED TABLE — either a column KEY, or the SUBTOTAL of an upper heading
	// that has just closed. They are one list because the grid is one row of columns: what makes a
	// slot a subtotal is what it is asked for, not where it sits.
	struct ColumnSlot
	{
		CrossKey m_key;                   // the full key, or the prefix a subtotal totals
		size_t   m_at       = 0;          // index into m_colKeys — meaningless for a subtotal
		bool     m_subtotal = false;
	};

	// `theme` — the palette the line is painted in when the table is printed (ThemeOf); `attr` — what its
	// conditional appearance draws it with (null = nothing applied).
	void OnCrossHeading(int level, const ibCompositionTheme& theme, ibCompositionLineAttr* attr,
		const std::vector<ibValue>& values);
	// The STREAMING layout's row — an ordinary report's heading or record, printed as it arrives.
	// Split off from the event when the kind started travelling on it: the dispatch is one question
	// ("which layout is this output in"), the printing is another.
	void PrintRow(const ibCompositionLine& line, const std::vector<ibValue>& values);
	// …and a DETAIL record in the cross layout — its own line, with the cells across it.
	void PrintCrossDetail(int level, const ibCompositionTheme& theme, ibCompositionLineAttr* attr,
		const std::vector<ibValue>& values);
	// The output's columns, taken as the output begins. Not an event of its own any more: "which
	// columns" is part of "an output is starting", and two verbs for it were two places to answer.
	void TakeSchema(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema);
	void WriteCrossTable();
	// What one level of a column key reads as in a header cell — the key of dimension level `dimLevel`.
	ibString HeadingText(const std::vector<ibValue>& values, int dimLevel) const;
	// THE COLUMNS IN PRINTING ORDER — the keys as they came, with each upper heading's subtotal
	// inserted where that heading ends. Built once per table, because the header and every row have
	// to agree about which column is which.
	std::vector<ColumnSlot> BuildColumnSlots() const;
	// A COLUMN KEY'S OWN CHAIN — one link per column level, each under the one above it. Built per
	// SLOT before the rows are written: every cell of a column stands under the same headings, so
	// building it per cell would be that chain rebuilt once per row.
	ibValue ChainOfColumnKey(const CrossKey& key) const;
	// The schema, kept because a table's header is written at the END — when the width is finally
	// known — and by then the walk is over.
	std::vector<ibQueryLowering::ibQueryOutputColumn> m_schema;
	// WHERE A COLUMN KEY SITS, adding it if this is its first sighting. First-seen order IS the
	// column order — the read already came back sorted (the query's ORDER BY, the level's own sort),
	// so re-sorting here would be a second opinion about an order somebody already stated.
	size_t ColumnKeyIndex(const CrossKey& key);
	// A CROSSING'S ATTRIBUTE, kept under the key it stands at — taken from the line, not copied; a later one at the
	// same key replaces it, and nothing is kept where no rule held — and found again when the table is written.
	static void KeepAttr(std::vector<std::pair<CrossKey, ibCompositionLineAttr>>& kept, const CrossKey& key,
		ibCompositionLineAttr* attr);
	static const ibCompositionLineAttr* AttrAt(const std::vector<std::pair<CrossKey, ibCompositionLineAttr>>& kept,
		const CrossKey& key);

	bool   m_cross = false;      // does this output have a column axis at all?
	size_t m_rowLevels = 0;      // dimensions that read down the page; the rest read across
	size_t m_colLevels = 0;

	std::vector<size_t> m_measureAt;   // schema indices of the measures, in the order declared
	CrossKey              m_colPath;   // the column key being walked — one entry per column level
	std::vector<CrossKey> m_colKeys;   // the distinct column keys, in first-seen order
	size_t m_colKeyHint = static_cast<size_t>(-1);   // the key found last — see ColumnKeyIndex
	// …and the distinct PREFIXES that carry a subtotal — the upper column headings. Held for the
	// whole table, not per row: a column exists or it does not, and one row having nothing under a
	// heading is not the heading going away.
	std::vector<CrossKey> m_colSubtotalKeys;
	// ⚠ A DEQUE — a line is added per row heading, forty thousand of them on a payroll sheet, and a
	// vector moved every line it held at each doubling: a moved map is a fresh one allocated (MSVC), and
	// the moves stood in the stack samples of the walk (2026-09-12).
	std::deque<CrossRow> m_crossRows;
	// DO THE RECORDS READ ACROSS THE PAGE? Told by the output (ibCompositionOutputInfo::m_detailsAxis),
	// because a node says it IS a record and never says which axis it belongs to.
	bool m_detailsAcross = false;
	// How many detail records a table printed as lines of its own. Journalled beside the headings
	// and the keys, because "the rows did not come out" is a complaint about exactly this number —
	// and it reads the same whether the ladder never declared them or the walk never reached them.
	int m_crossDetailRows = 0;
	// Was this table the first section on the sheet? Answered where the section began, because by
	// the time it prints, the answer has stopped being visible.
	bool m_crossFirstSection = false;

	// THE BOTTOM LINE — what each column adds up to. They arrive as the cells of the ROOT heading,
	// before the first row (OnCrossHeading), so the column order is settled by the totals and every
	// row afterwards lands in a column that already exists.
	std::map<size_t, std::vector<ibValue>> m_columnTotalCells;
	// …and the bottom line's figures for the SUBTOTAL columns — the same prefixes, one level up.
	std::vector<std::pair<CrossKey, std::vector<ibValue>>> m_columnTotalSubtotals;
	// The grand total AS MEASURES — a table lays its cells out per measure, so it stores the figures
	// rather than the row they arrived in. (The streaming layout keeps the whole row in m_grandTotal
	// and reads it through m_layout: same values, different question.)
	std::vector<ibValue> m_crossGrandTotal;
	// …and what the bottom line's conditional appearance draws it with — the root's (its caption and the corner) and
	// each column total's, under its key or prefix, the way a row keeps its crossings' (CrossRow::m_crossingAttrs).
	std::unique_ptr<const ibCompositionLineAttr>            m_crossGrandTotalAttr;
	std::vector<std::pair<CrossKey, ibCompositionLineAttr>> m_columnTotalAttrs;
	// …and whether ANY line of the table carries one — a table with no conditional appearance keeps nothing per cell
	// for it when it is written (Max, 2026-09-30: "no conditional appearance, nothing to count").
	bool m_crossHasAttr = false;
};

#endif // __SPREADSHEET_COMPOSE_DRIVER_H__
