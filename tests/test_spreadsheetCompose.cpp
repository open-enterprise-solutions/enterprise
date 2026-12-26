////////////////////////////////////////////////////////////////////////////
//	Description : ibSpreadsheetComposeDriver — the composition's LAYOUT into a
//	              spreadsheet document. No window, no database: the driver is fed
//	              the same calls the composer makes and the DOCUMENT is read back.
//
//	              This is the point of putting the output in the backend — the
//	              numbers and the shape of a report can be asserted with nothing
//	              on screen. A frontend that draws it is a second reader.
//
//	⚠ THE CRT LEAK DUMP ON EXIT IS EXPECTED HERE, AND IT IS NOT A LEAK.
//	  Every ibSpreadsheetCellDescription carries `wxFont m_font` and two wxColour
//	  members seeded from wxSystemSettings. Those are GDI objects with shared data
//	  that wxEntryCleanup releases — and a console test never runs it, so anything
//	  that writes ONE cell reports a few live blocks at exit. Tests that touch no
//	  cells (DataNode) are clean, which is what makes the dump look like ours.
//	  Diagnosed 2026-08-18 by narrowing to a bare ibSpreadsheetDescription on the
//	  stack; do not spend the afternoon on it twice.
//
//	  (Worth knowing for a different reason: a font plus two colours PER CELL is
//	  what a large report pays for. A 10k x 10 sheet is 100k cells carrying 300k
//	  GDI handles' worth of members — a real cost, and a real optimisation target
//	  the day a report gets big.)
////////////////////////////////////////////////////////////////////////////

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/composition/drivers/spreadsheetComposeDriver.h"
#include "backend/composition/drivers/tableComposeDriver.h"   // ibGroupingComposeDriver — the same run, read as rows
#include "backend/system/value/valueSpreadsheetDetails.h"   // what a composed cell is bound to

namespace {

// One output column, named. The driver reads the NAME only, so a schema entry
// with no query column behind it is enough here.
ibQueryLowering::ibQueryOutputColumn Col(const ibString& name) {
	ibQueryLowering::ibQueryOutputColumn c;
	c.m_name = name;
	return c;
}

std::vector<ibQueryLowering::ibQueryOutputColumn> Schema() {
	return { Col(wxT("Partner")), Col(wxT("Amount")) };
}

// ⭐ HOW THE COLUMNS HANG, as the composer hangs a selection with no group in it (ibComposerColumnTreeOf): every
// shown column that is not a heading's key, a leaf each, the details first and the figures last. The driver lays out
// what it is told — a column the tree does not hold has no place on the sheet.
void HangFlat(ibCompositionOutputInfo& info) {
	for (const bool figures : { false, true })
		for (size_t i = 0; i < info.m_schema.size(); ++i) {
			const ibQueryLowering::ibColumnRole role = info.m_schema[i].m_role;
			if (role == ibQueryLowering::ibColumnRole::Dimension || !info.ShowsColumn(i)
				|| (role == ibQueryLowering::ibColumnRole::Measure) != figures)
				continue;
			ibCompositionColumnNode leaf;
			leaf.m_column = i;
			info.m_columnTree.push_back(leaf);
		}
}

// ⭐ AN OUTPUT IS ANNOUNCED WITH ITS SCHEMA — there is no separate "here are the columns" event any
// more, because which columns an output has is part of that output starting. The titles default to
// the column names, which is what the composer fills in when nothing overrode them.
ibCompositionOutputInfo SchemaInfo(std::vector<ibQueryLowering::ibQueryOutputColumn> schema) {
	ibCompositionOutputInfo info;
	info.m_schema = std::move(schema);
	for (const ibQueryLowering::ibQueryOutputColumn& column : info.m_schema) {
		info.m_titles.push_back(column.m_name);
		// …AND THE FIELD ITSELF, which is what a cell's details parameter is stamped with. Here the
		// path and the name are the same word; in a composition they are not, which is precisely why
		// the driver is handed both.
		info.m_paths.push_back(column.m_name);
	}
	HangFlat(info);
	return info;
}

// ⭐ A LINE HANDED TO THE DRIVER — the rung it stands on, and what it IS. The driver used to take
// these as loose positional arguments (`OnRow(level, values)`, `OnGroupBegin(level, kind, hasKids,
// shows, values)`); they travel as one `ibCompositionLine` now, because a line's rung, its step
// inside that rung and its kind are one fact about one node and were being kept in step by hand.
// Named here so a test reads as what it means rather than as a struct literal.
ibCompositionLine RowAt(int level) {
	ibCompositionLine line;
	line.m_level = level;
	line.m_kind  = ibSelectorNodeKind::Detail;   // a record opens nothing — the truthful answer
	return line;
}

ibCompositionLine HeadAt(int level, ibSelectorNodeKind kind, bool hasChildren, bool showsWhatIsUnder) {
	ibCompositionLine line;
	line.m_level            = level;
	line.m_kind             = kind;
	line.m_hasChildren      = hasChildren;
	line.m_showsWhatIsUnder = showsWhatIsUnder;
	return line;
}

// A document the driver writes into, held as every owner of a sheet holds it.
std::shared_ptr<ibSpreadsheetObject> MakeDocument() {
	return std::make_shared<ibSpreadsheetObject>();
}

// ⭐ A DIMENSION SAYS WHICH LEVEL IT BELONGS TO, and the driver reads that rather than counting
// dimension columns — a level may be made of SEVERAL fields, so "the n-th dimension column" and
// "the n-th level" stopped being the same number. A schema entry with no level (-1) is not a
// dimension the layout can place, so every Dim() here names its own.
ibQueryLowering::ibQueryOutputColumn Dim(const ibString& name, int level) {
	ibQueryLowering::ibQueryOutputColumn c;
	c.m_name = name;
	c.m_role = ibQueryLowering::ibColumnRole::Dimension;
	c.m_level = level;
	return c;
}

ibQueryLowering::ibQueryOutputColumn Measure(const ibString& name) {
	ibQueryLowering::ibQueryOutputColumn c;
	c.m_name = name;
	c.m_role = ibQueryLowering::ibColumnRole::Measure;
	return c;
}

// A PROJECTED FIELD — what a DETAIL row says about itself. Not a dimension and not a figure, which
// is exactly the role the lowering stamps on everything a query merely selects.
ibQueryLowering::ibQueryOutputColumn Detail(const ibString& name) {
	ibQueryLowering::ibQueryOutputColumn c;
	c.m_name = name;
	c.m_role = ibQueryLowering::ibColumnRole::Detail;
	return c;
}

} // namespace

// A document nobody wrote into is empty — and it is also the CONTROL for the leak
// check: if this one reports allocations at exit, they belong to the document, not
// to the driver's layout.
TEST(SpreadsheetCompose, EmptyDocument_IsEmpty)
{
	auto doc = MakeDocument();
	EXPECT_TRUE(doc->IsEmptyDocument());
	EXPECT_EQ(0, doc->GetNumberRows());
}

// A bare composition starts at the top: row 0 is the column header, rows follow.
TEST(SpreadsheetCompose, NoHeading_ColumnTitlesOnFirstRow)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
	driver.OnOutputEnd(false);

	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Amount"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(1, 0));
	EXPECT_EQ(1, driver.GetRowsWritten());
}

// A REPORT WRITES NOTHING WHERE THERE IS NOTHING: a zero figure is an empty cell, so a column of
// amounts reads as the rows that have one — and a figure that is there keeps its text.
TEST(SpreadsheetCompose, ZeroFigure_IsAnEmptyCell)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(0) });
	driver.OnRow(RowAt(0), { ibValue(ibT("Beta")), ibValue(10) });
	driver.OnOutputEnd(false);

	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(1, 0));
	EXPECT_TRUE(doc->GetCellValue(1, 1).IsEmpty());
	EXPECT_EQ(wxT("10"), doc->GetCellValue(2, 1));
}

// WHAT compose_run SAYS OF A FIGURE IS WHAT THE SHEET WRITES IN ITS CELL — one run handed to both drivers: as many digits
// as the column's type keeps, a zero as nothing, what a conditional appearance has the cell say. The figure itself whole.
TEST(SpreadsheetCompose, ARowReadAsDataSaysWhatItsCellDoes)
{
	std::vector<ibQueryLowering::ibQueryOutputColumn> schema = Schema();
	schema[1].m_type.SetDefaultMetaType(g_valueNumberCLSID);
	schema[1].m_type.SetNumber(15, 2);
	const ibCompositionOutputInfo info = SchemaInfo(schema);

	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver sheet(doc.get());
	ibGroupingComposeDriver rows;
	for (ibCompositionDriver* const driver : std::initializer_list<ibCompositionDriver*>{ &sheet, &rows }) {
		ibCompositionAttr said;
		said.m_text = ibString(wxT("below cost"));
		ibCompositionLineAttr attr;
		attr.m_cells.emplace_back(1, said);
		ibCompositionLine marked = RowAt(0);
		marked.m_attr = &attr;

		driver->OnOutputBegin(info);
		driver->OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(1500) });
		driver->OnRow(RowAt(0), { ibValue(ibT("Beta")), ibValue(0) });
		driver->OnRow(marked, { ibValue(ibT("Gamma")), ibValue(7) });
		driver->OnOutputEnd(false);
	}

	ASSERT_EQ(3u, rows.Lines().size());
	for (int row = 0; row < 3; ++row)
		for (int column = 0; column < 2; ++column)
			EXPECT_EQ(doc->GetCellValue(row + 1, column), rows.ColumnText(column, rows.Lines()[row])) << row << ", " << column;
	EXPECT_TRUE(rows.ColumnText(1, rows.Lines()[0]).EndsWith(wxT("00"))) << "two digits after the point";
	EXPECT_TRUE(rows.ColumnText(1, rows.Lines()[1]).IsEmpty());
	EXPECT_EQ(wxT("below cost"), rows.ColumnText(1, rows.Lines()[2]));
	EXPECT_EQ(ibNumber(7), rows.Lines()[2].m_values[1].GetNumber());
}

// A heading pushes the table down and leaves ONE blank row between the two, so
// the parameters never read as a row of the table.
TEST(SpreadsheetCompose, Heading_PushesTableDownWithOneBlankRow)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());
	driver.SetTitle(wxT("Gross profit by partner"));
	driver.AddHeaderLine(wxT("Period >= 01.01.2011"));

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
	driver.OnOutputEnd(false);

	EXPECT_EQ(wxT("Gross profit by partner"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Period >= 01.01.2011"), doc->GetCellValue(1, 0));
	EXPECT_TRUE(doc->GetCellValue(2, 0).IsEmpty());     // the blank separator
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(3, 0)); // column titles below it
	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(4, 0));
	EXPECT_EQ(1, driver.GetRowsWritten());
}

// NESTING IS THE INDENT, and it rides on the column the GROUPINGS are read down —
// they share one, so the depth has to show inside it. (Before the layout knew about
// roles the indent went on column 0 whatever stood there; a detail field is not a
// level and gets none.)
TEST(SpreadsheetCompose, DeeperLevel_IsIndentedInTheDimensionColumn)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Product"), 1), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Group")), ibValue(),             ibValue(100) });
	driver.OnRow(RowAt(2), { ibValue(),             ibValue(ibT("Leaf")), ibValue(40)  });
	driver.OnOutputEnd(true);

	// Two heading lines (one per level), then the rows.
	EXPECT_TRUE(doc->GetCellValue(2, 0).EndsWith(wxT("Group")));
	EXPECT_TRUE(doc->GetCellValue(3, 0).EndsWith(wxT("Leaf")));
	EXPECT_TRUE(doc->GetCellValue(3, 0).StartsWith(wxT(" ")));
	EXPECT_LT(doc->GetCellValue(2, 0).length(), doc->GetCellValue(3, 0).length());
}

// EVERY NON-EMPTY CELL CARRIES ITS VALUE, and WHAT that means is the value's own
// business: a click ends in ibValue::ShowValue, and a value with nothing to show
// shows nothing. Deciding here which types are "openable" would be a second, poorer
// answer to a question the value already answers (2026-08-20).
TEST(SpreadsheetCompose, EveryNonEmptyCell_CarriesItsValue)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
	driver.OnRow(RowAt(0), { ibValue(), ibValue(20) });
	driver.OnOutputEnd(false);

	ibString details;
	doc->GetCellDetailsParameter(1, 0, details);
	EXPECT_FALSE(details.IsEmpty());
	doc->GetCellDetailsParameter(1, 1, details);
	EXPECT_FALSE(details.IsEmpty());

	// …and an EMPTY value binds nothing: there is no value behind that cell at all.
	doc->GetCellDetailsParameter(2, 0, details);
	EXPECT_TRUE(details.IsEmpty());
}

// ⭐⭐ …AND IT CARRIES WHAT IT STOOD UNDER. A figure was composed under a heading, and the only place
// that is knowable is here — the sheet keeps rows, not the tree they were folded from. So the cell
// is bound to the value WRAPPED: the same value to anything that reads it, plus the links a detail
// follows back (Max, 2026-08-28).
TEST(SpreadsheetCompose, AFigureIsLinkedToItsHeading)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnOutputEnd(true);

	ibString name;
	doc->GetCellDetailsParameter(1, 1, name);   // the figure's own cell
	ASSERT_FALSE(name.IsEmpty());

	ibValue bound = ibValue(doc->GetParameter(name));
	ibValueSpreadsheetDetails* figure = ibValueSpreadsheetDetails::From(bound);
	ASSERT_TRUE(figure != nullptr);
	EXPECT_EQ(wxT("Amount"), figure->GetPath());
	EXPECT_TRUE(figure->GetRole() == ibQueryLowering::ibColumnRole::Measure);
	// OUTSIDE, IT IS THE VALUE IT WRAPS — which is what keeps `[Cell_1]` and "Open value" unchanged.
	EXPECT_EQ(wxT("100"), figure->GetString());

	ASSERT_EQ(size_t(1), figure->GetParents().size());
	ibValueSpreadsheetDetails* heading =
		ibValueSpreadsheetDetails::From(figure->GetParents().front());
	ASSERT_TRUE(heading != nullptr);
	EXPECT_EQ(wxT("Partner"), heading->GetPath());

	// ⭐ THE CONTEXT IS THE ASCENT, DIMENSIONS ONLY. A figure is what was measured, never something
	// to filter by — so the breakdown of this cell is "Partner = Alpha" and nothing else.
	std::vector<ibValueSpreadsheetDetails::ibSpreadsheetDetailsField> context;
	figure->CollectContext(context);
	ASSERT_EQ(size_t(1), context.size());
	EXPECT_EQ(wxT("Partner"), context.front().m_path);
	EXPECT_EQ(wxT("Alpha"), context.front().m_value.GetString());
}

// ⭐ A HEADING IS PART OF ITS OWN CONTEXT — the same walk, and the ROLE is what decides rather than
// the caller: click the figure and you get the heading, click the heading and you get itself.
TEST(SpreadsheetCompose, AHeadingIsItsOwnContext)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnOutputEnd(true);

	ibString name;
	doc->GetCellDetailsParameter(1, 0, name);
	ASSERT_FALSE(name.IsEmpty());

	ibValue bound = ibValue(doc->GetParameter(name));
	ibValueSpreadsheetDetails* heading = ibValueSpreadsheetDetails::From(bound);
	ASSERT_TRUE(heading != nullptr);

	std::vector<ibValueSpreadsheetDetails::ibSpreadsheetDetailsField> context;
	heading->CollectContext(context);
	ASSERT_EQ(size_t(1), context.size());
	EXPECT_EQ(wxT("Partner"), context.front().m_path);
}

// COMPOSING TWICE REPLACES. Changing a filter and pressing Generate again is the
// ordinary case; appending would grow a report that looks like its data doubled.
//
// ⭐ AND A COMPOSE IS A DRIVER. The composition builds one per run (valueDataComposition::Compose),
// so "compose again" is a NEW driver over the same document — which is what clears it. Reusing one
// driver means something else entirely; see the test below.
TEST(SpreadsheetCompose, SecondCompose_ReplacesTheFirst)
{
	auto doc = MakeDocument();
	{
		ibSpreadsheetComposeDriver driver(doc.get());
		driver.OnOutputBegin(SchemaInfo(Schema()));
		driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
		driver.OnRow(RowAt(0), { ibValue(ibT("Beta")), ibValue(20) });
		driver.OnOutputEnd(false);
		EXPECT_EQ(2, driver.GetRowsWritten());
	}

	ibSpreadsheetComposeDriver again(doc.get());
	again.OnOutputBegin(SchemaInfo(Schema()));
	again.OnRow(RowAt(0), { ibValue(ibT("Gamma")), ibValue(30) });
	again.OnOutputEnd(false);

	EXPECT_EQ(1, again.GetRowsWritten());
	EXPECT_EQ(wxT("Gamma"), doc->GetCellValue(1, 0));
	EXPECT_TRUE(doc->GetCellValue(2, 0).IsEmpty());   // the second row of the first run is gone
}

// ⭐ AN OUTPUT IS A SECTION OF ONE SHEET (Max). A composition hands its outputs to the SAME driver,
// one after another, and each prints BELOW the previous one — clearing per output is what made a
// second output erase the first. Between them go two blank lines: one reads as a row that failed to
// print, two say "this report ended, another begins".
TEST(SpreadsheetCompose, SecondOutput_PrintsBelowTheFirstAfterAGap)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
	driver.OnOutputEnd(false);

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Gamma")), ibValue(30) });
	driver.OnOutputEnd(false);

	// The first section stayed where it was.
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Alpha"),   doc->GetCellValue(1, 0));
	// …then the gap, then the second section's own header and row.
	EXPECT_TRUE(doc->GetCellValue(2, 0).IsEmpty());
	EXPECT_TRUE(doc->GetCellValue(3, 0).IsEmpty());
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(4, 0));
	EXPECT_EQ(wxT("Gamma"),   doc->GetCellValue(5, 0));
	// The count is the REPORT's, not the section's — both rows are on the sheet.
	EXPECT_EQ(2, driver.GetRowsWritten());
}

// ===========================================================================
//  The layout is the REPORT's, not the query's (2026-08-19/20)
// ===========================================================================

// GROUPINGS STACK INTO ONE COLUMN, read DOWN the page; a resource takes a column of
// its own. Giving every level a column of its own spreads a two-level report across
// the screen and leaves both columns mostly empty.
TEST(SpreadsheetCompose, DimensionsShareOneColumn_MeasuresGetTheirOwn)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Product"), 1), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Alpha")), ibValue(),               ibValue(100) });
	driver.OnRow(RowAt(2), { ibValue(),             ibValue(ibT("Widget")), ibValue(40)  });
	driver.OnOutputEnd(true);

	// Two heading lines — one per level, in the column they are read in.
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Product"), doc->GetCellValue(1, 0));
	// …and the measure names itself once, in a column of its own.
	EXPECT_EQ(wxT("Amount"), doc->GetCellValue(0, 1));

	// Both levels land in column 0, the deeper one indented.
	EXPECT_TRUE(doc->GetCellValue(2, 0).EndsWith(wxT("Alpha")));
	EXPECT_TRUE(doc->GetCellValue(3, 0).EndsWith(wxT("Widget")));
	EXPECT_LT(doc->GetCellValue(2, 0).length(), doc->GetCellValue(3, 0).length());
}

// A ROW SAYS ONLY HOW DEEP IT IS; the outline is what the SEQUENCE means. A row
// followed by deeper rows heads a group — the rows under it are what folds.
TEST(SpreadsheetCompose, RowLevels_BecomeOutlineGroups)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnRow(RowAt(2), { ibValue(ibT("Widget")), ibValue(40) });
	driver.OnOutputEnd(true);

	// The document carries the levels as groups — one per heading that has something under it.
	EXPECT_GT(doc->GetSpreadsheetDesc().GetGroupNumberRows(), 0);
}

// A COMPOSED REPORT COMES UP READ-ONLY. Not decoration: the drill-down only answers
// a click while the sheet is not editable, so a report left editable is a report
// whose cells stop opening.
TEST(SpreadsheetCompose, ComposedDocument_IsReadOnly)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	EXPECT_TRUE(doc->IsEditable());   // a fresh document is a sheet somebody may fill in

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("Alpha")), ibValue(10) });
	driver.OnOutputEnd(false);

	EXPECT_FALSE(doc->IsEditable());
}

// EACH COLUMN AS WIDE AS WHAT IT HOLDS — a composed report has nobody to drag a
// border, and a clipped value reads as a different value.
TEST(SpreadsheetCompose, Columns_AreSizedFromTheirContent)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo(Schema()));
	driver.OnRow(RowAt(0), { ibValue(ibT("a name long enough to need more than the default width")), ibValue(10) });
	driver.OnOutputEnd(false);

	EXPECT_GT(doc->GetColSize(0), doc->GetColSize(1));
}

// ⭐ THE GRAND TOTAL IS WRITTEN LAST, whatever order it ARRIVES in. The fold's walk is pre-order,
// so the root — the row standing for everything — is handed over BEFORE the first heading; printed
// where it arrives it sits above the column titles' first group, which is not where a reader looks
// for the sum of a report (Max, 2026-08-21: "the totals must always be at the end").
TEST(SpreadsheetCompose, GrandTotal_ArrivesFirstAndIsPrintedLast)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, true),  { ibValue(),             ibValue(140) });   // the root — everything
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Beta")),  ibValue(40)  });
	driver.OnOutputEnd(true);

	// Row 0 is the header; the two groups follow; the total closes the section.
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));
	EXPECT_TRUE(doc->GetCellValue(1, 0).EndsWith(wxT("Alpha")));
	EXPECT_TRUE(doc->GetCellValue(2, 0).EndsWith(wxT("Beta")));
	EXPECT_EQ(wxT("140"), doc->GetCellValue(3, 1));
	EXPECT_FALSE(doc->GetCellValue(3, 0).IsEmpty());   // and it says what it is
}

// ⭐ …AND NOT AT ALL WHERE THE SETTINGS SAY SO (ibOutputParameter::ShowGrandTotal): the last group ends the section. The
// root closed (OnGroupEnd) prints none either — it is the other place the line is written.
TEST(SpreadsheetCompose, GrandTotalNotAskedFor_TheLastGroupEndsTheSection)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info = SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) });
	info.m_showsGrandTotal = false;
	driver.OnOutputBegin(info);
	const ibCompositionLine root = HeadAt(0, ibSelectorNodeKind::Group, true, true);
	driver.OnGroupBegin(root, { ibValue(), ibValue(140) });
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(140) });
	driver.OnGroupEnd(root, { ibValue(), ibValue(140) });
	driver.OnOutputEnd(true);

	EXPECT_TRUE(doc->GetCellValue(1, 0).EndsWith(wxT("Alpha")));
	EXPECT_EQ(2, doc->GetNumberRows());   // the header and the group
}

// …AND ITS CAPTION STAYS INSIDE THE DIMENSION AREA. With no dimensions there IS no such area —
// resources and no grouping is one row over everything — so column 0 holds a FIGURE, and writing
// the word "Total" into it would replace the first number with a caption.
TEST(SpreadsheetCompose, GrandTotalWithNoDimensions_WritesFiguresOnly)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Measure(wxT("Amount")), Measure(wxT("Count")) }));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, true), { ibValue(140), ibValue(2) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("140"), doc->GetCellValue(1, 0));
	EXPECT_EQ(wxT("2"),   doc->GetCellValue(1, 1));
}

// A GROUP HEADING CARRIES ITS OWN FIGURES and there is no "Total …" line under it: the heading IS
// the group's total, and repeating it a row below says the same thing twice (Max, 2026-08-22: "you
// already have the resource there — it is not readable"). Only the grand total stands alone.
TEST(SpreadsheetCompose, NoPerGroupTotalLine_TheHeadingCarriesTheFigures)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true),  { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnRow(RowAt(2), { ibValue(),             ibValue(60)  });
	driver.OnRow(RowAt(2), { ibValue(),             ibValue(40)  });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("100"), doc->GetCellValue(1, 1));   // the heading's own figure
	EXPECT_EQ(3, driver.GetRowsWritten());            // heading + two rows, and nothing else
}

// ===========================================================================
//  Closing a heading — the fourth verb, and the one that carries the grand total
// ===========================================================================

namespace {

// A line that stands on a rung AND some way into that rung's own tree. `HeadAt` leaves the indent at
// zero, which is every case the tests had until the two questions were told apart.
ibCompositionLine HeadAt(int level, int indent, ibSelectorNodeKind kind, bool hasChildren) {
	ibCompositionLine line = HeadAt(level, kind, hasChildren, false);
	line.m_indent = indent;
	return line;
}

} // namespace

// ⭐⭐ THE GRAND TOTAL IS WRITTEN WHEN THE ROOT CLOSES, and exactly once. A pre-order walk hands the
// root over FIRST, so the sum of everything arrives before the first group — printed where it
// arrives it would sit above the column titles. It is held and written by the closing event, which
// is the end of the section a reader looks at.
TEST(SpreadsheetCompose, ClosingTheRoot_WritesTheGrandTotalOnce)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, true), { ibValue(), ibValue(100) });
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnRow(RowAt(2), { ibValue(), ibValue(100) });

	const int beforeClose = driver.GetRowsWritten();
	driver.OnGroupEnd(HeadAt(0, ibSelectorNodeKind::Group, true, true), { ibValue(), ibValue(100) });
	EXPECT_EQ(beforeClose + 1, driver.GetRowsWritten());   // the total line, written on the close

	// …and the output ending does not write it a second time: the close cleared the flag the
	// fallback in OnOutputEnd reads.
	const int afterClose = driver.GetRowsWritten();
	driver.OnOutputEnd(true);
	EXPECT_EQ(afterClose, driver.GetRowsWritten());
}

// ⭐⭐ "IS THIS THE ROOT" IS A QUESTION ABOUT THE RUNG, NOT ABOUT WHERE THE NODE IS DRAWN. A rung
// that unfolds a hierarchy recurses within itself, so a folder two steps inside the first rung is
// still rung ZERO and its PAGE is two.
//
// 🛑 THIS IS THE DIVERGENCE THE LINE WAS BROUGHT IN TO END. `OnGroupEnd` took a bare `int`, and the
// two callers filled it differently — the walk passed `Page()`, the RAM composer passed `m_level`.
// They agree wherever the indent is zero, which is everywhere anybody had looked. Handed the whole
// line, the driver asks the question it means.
TEST(SpreadsheetCompose, AnIndentedRootIsStillTheRoot)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, true), { ibValue(), ibValue(70) });
	driver.OnRow(RowAt(1), { ibValue(ibT("Alpha")), ibValue(70) });

	const int before = driver.GetRowsWritten();
	driver.OnGroupEnd(HeadAt(0, /*indent*/2, ibSelectorNodeKind::Group, true), { ibValue(), ibValue(70) });
	EXPECT_EQ(before + 1, driver.GetRowsWritten());   // read by the RUNG, so the indent changes nothing
}

// …and closing anything that is not the root writes nothing: a group's figures are already beside
// its name on the heading, so a line repeating them under it says the same thing twice.
TEST(SpreadsheetCompose, ClosingAGroupBelowTheRoot_WritesNothing)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(40) });
	driver.OnRow(RowAt(2), { ibValue(), ibValue(40) });

	const int before = driver.GetRowsWritten();
	driver.OnGroupEnd(HeadAt(1, ibSelectorNodeKind::Group, true, true), { ibValue(ibT("Alpha")), ibValue(40) });
	EXPECT_EQ(before, driver.GetRowsWritten());
}

// A grouping output has no column axis, so a column event has nowhere across to write and is a
// no-op — which is what keeps an ordinary report unaffected by a walk that reads both ways.
TEST(SpreadsheetCompose, AColumnWithNoTableIsIgnored)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnRow(RowAt(1), { ibValue(ibT("Alpha")), ibValue(10) });

	const int before = driver.GetRowsWritten();
	driver.OnColumn(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(10) });
	EXPECT_EQ(before, driver.GetRowsWritten());
}

// ===========================================================================
//  The cross-table — the same driver, laid out the other way
// ===========================================================================

namespace {

// A table's schema: row headings, column headings, and what stands where they meet. The AXIS is not
// in the schema — it is the OUTPUT INFO's answer, read off `m_rowLevels` — so a cross schema is an
// ordinary schema whose deeper dimensions happen to read across the page.
ibCompositionOutputInfo CrossInfo(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema, size_t rowLevels)
{
	ibCompositionOutputInfo info;
	info.m_kind      = ibCompositionOutputKind::Table;
	info.m_schema    = schema;
	info.m_rowLevels = rowLevels;
	for (const ibQueryLowering::ibQueryOutputColumn& column : info.m_schema)
		info.m_paths.push_back(column.m_name);
	return info;
}

} // namespace

// ⭐⭐ A TABLE IS PRINTED WHEN ITS WIDTH IS KNOWN, and not before. The walk arrives row heading first,
// then the column headings under it; the second row introduces a column key the first never had, and
// the header still has to carry it — which is the whole reason a table cannot stream.
TEST(SpreadsheetCross, AColumnKeySeenLateStillGetsItsColumn)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	// Partner reads down the page (level 0), Warehouse across it (level 1).
	driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) }, 1));

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(30) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(30) });

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Beta")), ibValue(), ibValue(70) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(70) });   // a key nobody saw before

	driver.OnOutputEnd(true);

	// The header names both keys, in the order they were first seen, and closes with the row total.
	EXPECT_EQ(wxT("North"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("South"), doc->GetCellValue(0, 2));
	EXPECT_EQ(wxT("Total"), doc->GetCellValue(0, 3));

	// Alpha bought in the North only; the cell where it meets the South stays EMPTY. A zero there
	// would state a measurement nobody made.
	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(1, 0).Trim(false));
	EXPECT_EQ(wxT("30"), doc->GetCellValue(1, 1));
	EXPECT_EQ(wxT(""),   doc->GetCellValue(1, 2));
	EXPECT_EQ(wxT("30"), doc->GetCellValue(1, 3));   // …and its row total is its own figure

	EXPECT_EQ(wxT(""),   doc->GetCellValue(2, 1));
	EXPECT_EQ(wxT("70"), doc->GetCellValue(2, 2));
	EXPECT_EQ(2, driver.GetRowsWritten());
}

// ⭐⭐ A CELL OF A TABLE STANDS UNDER TWO HEADINGS — its row and its column — and that is the one
// place the ascent forks. Both links, or the breakdown of a figure would quietly drop one of the two
// things that made it: "Alpha, in the North" is what that 30 is, and either half alone is a
// different number.
TEST(SpreadsheetCross, ACellIsLinkedToBothItsHeadings)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) }, 1));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(30) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(30) });
	driver.OnOutputEnd(true);

	ibString name;
	doc->GetCellDetailsParameter(1, 1, name);   // where Alpha meets the North
	ASSERT_FALSE(name.IsEmpty());

	ibValue bound = ibValue(doc->GetParameter(name));
	ibValueSpreadsheetDetails* cell = ibValueSpreadsheetDetails::From(bound);
	ASSERT_TRUE(cell != nullptr);
	EXPECT_EQ(size_t(2), cell->GetParents().size());

	// The context reads as the cell does: this row, in this column.
	std::vector<ibValueSpreadsheetDetails::ibSpreadsheetDetailsField> context;
	cell->CollectContext(context);
	ASSERT_EQ(size_t(2), context.size());
	EXPECT_EQ(wxT("Partner"), context[0].m_path);
	EXPECT_EQ(wxT("Alpha"), context[0].m_value.GetString());
	EXPECT_EQ(wxT("Warehouse"), context[1].m_path);
	EXPECT_EQ(wxT("North"), context[1].m_value.GetString());
}

// ⭐ THE ROW'S TOTAL COSTS NOTHING. The fold already computed the figures at the row heading, so a
// table gets its right-hand column out of what the walk hands over and needs no second pass for it.
TEST(SpreadsheetCross, TheRowHeadingsOwnFiguresAreTheRowTotal)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) }, 1));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(100) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("60"),  doc->GetCellValue(1, 1));
	EXPECT_EQ(wxT("40"),  doc->GetCellValue(1, 2));
	EXPECT_EQ(wxT("100"), doc->GetCellValue(1, 3));
}

// ⭐ THE ROW TOTAL NAMES ITS MEASURES TOO (2026-11-15). With two figures «Total» is merged over two columns and
// promises them underneath; the names stood under the keys' blocks alone, and the last two columns said nothing.
TEST(SpreadsheetCross, TheRowTotalNamesItsMeasures)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1),
		Measure(wxT("Amount")), Measure(wxT("Count")) }, 1));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(100), ibValue(3) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60), ibValue(2) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40), ibValue(1) });
	driver.OnOutputEnd(true);

	// North over columns 1-2, South over 3-4, the row total over 5-6; the measures' names on the line under them.
	EXPECT_EQ(wxT("Total"), doc->GetCellValue(0, 5));
	for (const int block : { 1, 3, 5 }) {
		EXPECT_EQ(wxT("Amount"), doc->GetCellValue(1, block)) << "the block at column " << block;
		EXPECT_EQ(wxT("Count"),  doc->GetCellValue(1, block + 1)) << "the block at column " << block;
	}
	EXPECT_EQ(wxT("100"), doc->GetCellValue(2, 5));
	EXPECT_EQ(wxT("3"),   doc->GetCellValue(2, 6));
}

// ⭐⭐ A DETAIL RECORD IS A LINE OF THE TABLE, WITH CELLS ACROSS IT (Max, 2026-08-26: "its own line,
// cells by the columns").
//
// 🛑 IT USED TO BE DROPPED, on the argument that "a cell holds what was computed, not what it was
// computed from". That answered a question nobody asked: a detail record was never going INTO a
// cell — it is a ROW, and what stands across a row are its columns. What made the argument look
// right was the fold's shape, which put the detail level after the column keys.
TEST(SpreadsheetCross, ADetailRecordIsALineOfTheTableWithItsOwnCells)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	const std::vector<ibQueryLowering::ibQueryOutputColumn> schema =
		{ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")), Detail(wxT("Doc")) };

	driver.OnOutputBegin(CrossInfo(schema, 1));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(30), ibValue() });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(ibT("North")), ibValue(30), ibValue() });
	// The record hangs under the ROW heading and carries a cell of its own — its level is past the
	// last dimension, which is how it is told from a column key.
	driver.OnRow(RowAt(3), { ibValue(), ibValue(), ibValue(30), ibValue(ibT("Inv-7")) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(30), ibValue() });
	driver.OnOutputEnd(true);

	EXPECT_EQ(2, driver.GetRowsWritten());                       // the heading AND the record
	EXPECT_EQ(wxT("Inv-7"), doc->GetCellValue(2, 0).Trim(false));  // what the record says, on the left
	EXPECT_EQ(wxT("30"),    doc->GetCellValue(2, 1));              // …and its figure under its column
}

// ⭐ AN OUTPUT WITH NO COLUMN AXIS IS THE ORDINARY REPORT, printed as it arrives. The table layout is
// not a fallback and not a mode a report can drift into — it is taken only when there is something
// to lay out across the page.
TEST(SpreadsheetCross, WithNoColumnAxisTheStreamingLayoutIsUsed)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info;
	info.m_kind      = ibCompositionOutputKind::Grouping;
	info.m_schema    = { Dim(wxT("Partner"), 0), Measure(wxT("Amount")) };
	info.m_rowLevels = 1;
	HangFlat(info);
	driver.OnOutputBegin(info);

	// The header is written straight away, which is exactly what a table cannot do.
	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnOutputEnd(true);
	EXPECT_EQ(1, driver.GetRowsWritten());
}

// ⭐⭐ THE COLUMN TOTALS ARE THE ROOT'S CELLS, and they land in the bottom row under the columns they
// belong to. They used to cost a SECOND FOLD of the whole output, on the argument that one tree
// could not hold both sets of subtotals — true of one chain, not of a tree where every heading
// carries its own column branch.
//
// The corner is the grand total — one sentence read across and closed at the right, not two rows
// saying the same thing.
TEST(SpreadsheetCross, ColumnTotalsComeFromTheRootAndCloseTheTable)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	const std::vector<ibQueryLowering::ibQueryOutputColumn> schema =
		{ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) };

	driver.OnOutputBegin(CrossInfo(schema, 1));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(), ibValue(100) });          // the grand total
	// ⭐ ITS CELLS COME NEXT — the column totals. The fold hangs the column branch under EVERY
	// heading, and the root is the heading over everything, so what each column adds up to arrives
	// with the rest of the tree instead of costing a second read of the whole output.
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(60) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60) });
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Beta")), ibValue(), ibValue(40) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });

	driver.OnOutputEnd(true);

	// Header, Alpha, Beta, then the bottom line — the root's, in the streaming layout's word (WriteTotalLine).
	EXPECT_EQ(wxT("Grand total"), doc->GetCellValue(3, 0));
	EXPECT_EQ(wxT("60"),    doc->GetCellValue(3, 1));
	EXPECT_EQ(wxT("40"),    doc->GetCellValue(3, 2));
	EXPECT_EQ(wxT("100"),   doc->GetCellValue(3, 3));   // the corner
}

// ⭐ A PRICE LIST ADDS UP TO NOTHING — down or across (ibOutputParameter::ShowGrandTotal, ShowRowTotals): the table ends
// at its last key and at its last row, the names of its two measures with it, and the root still puts its columns in
// order: South, met first by a row, stands where the root met it.
TEST(SpreadsheetCross, NoTotalsAskedFor_TheTableEndsAtItsLastKeyAndRow)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info = CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1),
		Measure(wxT("Amount")), Measure(wxT("Count")) }, 1);
	info.m_showsGrandTotal = false;
	info.m_showsRowTotals  = false;
	driver.OnOutputBegin(info);
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(), ibValue(100), ibValue(3) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60), ibValue(2) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40), ibValue(1) });
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(100), ibValue(3) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40), ibValue(1) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60), ibValue(2) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(5, doc->GetNumberCols());   // the partner, then two measures under each warehouse
	EXPECT_EQ(3, doc->GetNumberRows());   // two lines of header and Alpha
	EXPECT_EQ(wxT("North"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("South"), doc->GetCellValue(0, 3));
	EXPECT_EQ(wxT("Count"), doc->GetCellValue(1, 4));
	EXPECT_EQ(wxT("60"),    doc->GetCellValue(2, 1));
	EXPECT_EQ(wxT("1"),     doc->GetCellValue(2, 4));
}

// ⭐⭐ THE TOTALS SETTLE THE COLUMN ORDER. They are the ROOT's cells, so they arrive before any row
// — and every column key is therefore numbered before a row can ask for it. A row that meets the
// keys in a different order (its own second key first) still lands in the columns the header
// announced, which is the whole reason the table is one width for every line.
TEST(SpreadsheetCross, TheColumnTotalsSettleTheOrderOfTheColumns)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	const std::vector<ibQueryLowering::ibQueryOutputColumn> schema =
		{ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) };

	driver.OnOutputBegin(CrossInfo(schema, 1));
	driver.OnGroupBegin(HeadAt(0, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(), ibValue(100) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60) });   // …the root's cells
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });

	// The only row meets South FIRST — and South is still the second column.
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(100) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(60) });

	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("North"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("South"), doc->GetCellValue(0, 2));
	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(1, 0).Trim(false));
	EXPECT_EQ(wxT("60"),    doc->GetCellValue(1, 1));   // North's figure under North
	EXPECT_EQ(wxT("40"),    doc->GetCellValue(1, 2));   // …and South's under South
}

// ⭐ AN OUTPUT NAMES ITSELF over its own block. The name travelled from the composer to the driver
// and was read by nobody (audit § C8) — so a report of two outputs printed two blocks of figures
// with nothing to say which was which.
TEST(SpreadsheetCompose, AnOutputPrintsItsOwnName)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info;
	info.m_schema      = { Dim(wxT("Partner"), 0), Measure(wxT("Amount")) };
	info.m_rowLevels   = 1;
	info.m_name        = wxT("By partner");
	info.m_outputCount = 2;   // one of two blocks: the name tells them apart
	HangFlat(info);
	driver.OnOutputBegin(info);
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("By partner"), doc->GetCellValue(0, 0));   // the caption, above its header
	EXPECT_EQ(wxT("Partner"),    doc->GetCellValue(1, 0));
}

// …and the ONE output of a report prints no name: there is no other block to tell it from, and the
// report's title already says what it is — a lone `ByWarehouse` over the figures was noise (2026-09-28).
TEST(SpreadsheetCompose, ALoneOutputPrintsNoName)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info;
	info.m_schema    = { Dim(wxT("Partner"), 0), Measure(wxT("Amount")) };
	info.m_rowLevels = 1;
	info.m_name      = wxT("By partner");
	HangFlat(info);
	driver.OnOutputBegin(info);
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(100) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("Partner"), doc->GetCellValue(0, 0));   // the header first — no caption above it
}

// ⭐⭐ A COLUMN AXIS DEEPER THAN ONE LEVEL GETS SUBTOTAL COLUMNS. Warehouse then Month: a figure per
// month, and after the last month of a warehouse, that warehouse's own — which the fold already
// computed at the upper node and which would otherwise be thrown away.
TEST(SpreadsheetCross, AnUpperColumnHeadingGetsItsOwnTotalColumn)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo(
		{ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Dim(wxT("Month"), 2), Measure(wxT("Amount")) }, 1));

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(), ibValue(100) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(ibT("North")), ibValue(), ibValue(70) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Jan")), ibValue(30) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Feb")), ibValue(40) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(ibT("South")), ibValue(), ibValue(30) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Jan")), ibValue(30) });

	driver.OnOutputEnd(true);

	// ⭐ A HEADING'S TOTAL CLOSES IT (Max, 2026-08-26) — the children first, the figure that sums them
	// after, the way a printed report reads down the page:
	// Columns: Jan, Feb, [North total], Jan, [South total], then the row total.
	//   dim=0    1    2        3         4         5              6
	EXPECT_EQ(wxT("70"),  doc->GetCellValue(2, 1)) << "North's own figure, BEFORE its months";
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 2));
	EXPECT_EQ(wxT("40"),  doc->GetCellValue(2, 3));
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 4)) << "South's own figure";
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 5));
	EXPECT_EQ(wxT("100"), doc->GetCellValue(2, 6)) << "and the row total closes the table";

	// ⭐ THE HEADING COVERS ITS WHOLE GROUP — its total and its months — so the page says whose the
	// months are. It is written on the run's first column and merged across the rest (Max: "the
	// grouping has to run to the end").
	EXPECT_EQ(wxT("North"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("Total"), doc->GetCellValue(1, 1)) << "its total is the FIRST column inside it";
	EXPECT_EQ(wxT("Jan"),   doc->GetCellValue(1, 2));
	EXPECT_EQ(wxT("Feb"),   doc->GetCellValue(1, 3));
	EXPECT_EQ(wxT("South"), doc->GetCellValue(0, 4));
}

// ⚠ AND A SINGLE-LEVEL COLUMN AXIS IS LAID OUT EXACTLY AS BEFORE — nothing totals a prefix, so no
// prefix gets a column. The common table must not pay for the deep one.
TEST(SpreadsheetCross, OneColumnLevelGetsNoSubtotalColumns)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) }, 1));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(70) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("North")), ibValue(30) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(ibT("South")), ibValue(40) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(wxT("North"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("South"), doc->GetCellValue(0, 2));
	EXPECT_EQ(wxT("Total"), doc->GetCellValue(0, 3));   // the ROW total, immediately after the keys
	EXPECT_EQ(wxT("30"), doc->GetCellValue(1, 1));
	EXPECT_EQ(wxT("40"), doc->GetCellValue(1, 2));
	EXPECT_EQ(wxT("70"), doc->GetCellValue(1, 3));
}

// ⭐⭐ WIDTHS BELONG TO THE SHEET, NOT TO THE OUTPUT. Two outputs print onto one sheet, so column 0
// is the SAME column for both and has to fit whichever of them puts more there.
//
// 🛑 IT WAS RESET PER OUTPUT (`m_widest.assign(...)` in OnColumns), so a second, narrower report
// re-sized the shared columns to its own text and the first report's values were clipped in place —
// silently, since nothing about a too-narrow column says it is too narrow.
TEST(SpreadsheetCompose, ASecondOutputDoesNotShrinkTheFirstsColumns)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	// First output: a long value in column 0.
	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("A very long partner name indeed")), ibValue(10) });
	driver.OnOutputEnd(true);
	const int afterFirst = doc->GetColSize(0);

	// Second output onto the same sheet: a short value in the same column.
	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("X"), 0), Measure(wxT("N")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("ab")), ibValue(1) });
	driver.OnOutputEnd(true);

	EXPECT_EQ(afterFirst, doc->GetColSize(0))
		<< "the shared column must still fit the widest text any output put in it";
}

// …and a LATER output that needs MORE room gets it: the sheet grows, it does not merely hold.
TEST(SpreadsheetCompose, ASecondOutputWidensAColumnWhenItNeedsMore)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("P"), 0), Measure(wxT("A")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("ab")), ibValue(1) });
	driver.OnOutputEnd(true);
	const int afterFirst = doc->GetColSize(0);

	driver.OnOutputBegin(SchemaInfo({ Dim(wxT("Partner"), 0), Measure(wxT("Amount")) }));
	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("A very long partner name indeed")), ibValue(10) });
	driver.OnOutputEnd(true);

	EXPECT_GT(doc->GetColSize(0), afterFirst);
}

// ⭐⭐ A GROUP'S TOTAL COLUMN IS PRINTED EVEN OVER A SINGLE CHILD, and the reason is the fold: it is
// the group's OWN column — the one thing left on screen when its children are hidden — because a
// column group, unlike a row group, has no heading line of its own to stay behind on.
//
// 🛑 Both other readings were tried on 2026-08-26 and both broke the fold: the total after its
// children ("the order a report reads down the page"), and no total over a single child ("the group
// shows it anyway"). The reference report settles it — a collapsed period shows exactly one column,
// carrying its own figure, single child or not.
TEST(SpreadsheetCross, EveryHeadingGetsItsOwnTotalColumnEvenOverOneChild)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	driver.OnOutputBegin(CrossInfo(
		{ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Dim(wxT("Month"), 2), Measure(wxT("Amount")) }, 1));

	driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(), ibValue(100) });
	// North has TWO months, South has ONE — both get a total column all the same.
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(ibT("North")), ibValue(), ibValue(70) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Jan")), ibValue(30) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Feb")), ibValue(40) });
	driver.OnGroupBegin(HeadAt(2, ibSelectorNodeKind::Group, true, false), { ibValue(), ibValue(ibT("South")), ibValue(), ibValue(30) });
	driver.OnGroupBegin(HeadAt(3, ibSelectorNodeKind::Group, false, false), { ibValue(), ibValue(), ibValue(ibT("Jan")), ibValue(30) });

	driver.OnOutputEnd(true);

	// Columns: [North total], Jan, Feb, [South total], Jan, then the row total.
	//   dim=0        1         2    3        4          5         6
	EXPECT_EQ(wxT("70"),  doc->GetCellValue(2, 1)) << "North opens with what it adds up to";
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 2));
	EXPECT_EQ(wxT("40"),  doc->GetCellValue(2, 3));
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 4)) << "South's total — the same figure as its one child";
	EXPECT_EQ(wxT("30"),  doc->GetCellValue(2, 5));
	EXPECT_EQ(wxT("100"), doc->GetCellValue(2, 6)) << "and the row total closes the table";
}

// ⭐⭐ A COLUMN EVENT IS ROUTED BY THE LINE'S OWN KIND. `OnColumn` used to be handed the kind as a
// separate argument, so the caller decided what the driver was about to be told — and the two
// callers of it filled the level beside it on different scales (`Page()` here, `m_level` from the
// heading road). Handed the line, the driver reads both off one fact.
//
// A heading fed through OnColumn lays out a column of the table exactly as one fed through
// OnGroupBegin does — the two roads meet in OnCrossHeading, which is the point of converging them.
// ⚠ ASSERTED AS AN EQUIVALENCE, not against coordinates. Where a cross-table's cells land is the
// LAYOUT's business and it is pinned by the tests above; what this one is about is that the two
// roads into `OnCrossHeading` agree. Written against absolute cells it asserted the layout a second
// time — and got it wrong, which is a test failing over its own assumption rather than over the
// code (2026-08-30).
TEST(SpreadsheetCross, AColumnHeadingFedThroughOnColumn_LandsWhereOnGroupBeginPutsIt)
{
	const auto compose = [](bool throughOnColumn, ibSpreadsheetObject* into) {
		ibSpreadsheetComposeDriver driver(into);

		// Partner reads down the page (level 0), Warehouse across it (level 1).
		driver.OnOutputBegin(CrossInfo({ Dim(wxT("Partner"), 0), Dim(wxT("Warehouse"), 1), Measure(wxT("Amount")) }, 1));
		driver.OnGroupBegin(HeadAt(1, ibSelectorNodeKind::Group, true, false), { ibValue(ibT("Alpha")), ibValue(), ibValue(50) });

		const ibCompositionLine north = HeadAt(2, ibSelectorNodeKind::Group, false, false);
		const ibCompositionLine south = HeadAt(2, ibSelectorNodeKind::Group, false, false);
		const std::vector<ibValue> northRow{ ibValue(), ibValue(ibT("North")), ibValue(20) };
		const std::vector<ibValue> southRow{ ibValue(), ibValue(ibT("South")), ibValue(30) };

		if (throughOnColumn) {
			driver.OnColumn(north, northRow);
			driver.OnColumn(south, southRow);
		}
		else {
			driver.OnGroupBegin(north, northRow);
			driver.OnGroupBegin(south, southRow);
		}
		driver.OnOutputEnd(true);
	};

	auto viaGroup  = MakeDocument();
	auto viaColumn = MakeDocument();
	compose(false, viaGroup.get());
	compose(true,  viaColumn.get());

	ASSERT_EQ(viaGroup->GetNumberRows(), viaColumn->GetNumberRows());
	ASSERT_EQ(viaGroup->GetNumberCols(), viaColumn->GetNumberCols());

	for (int row = 0; row <= viaGroup->GetNumberRows(); row++)
		for (int col = 0; col <= viaGroup->GetNumberCols(); col++)
			EXPECT_EQ(viaGroup->GetCellValue(row, col), viaColumn->GetCellValue(row, col))
				<< "cell " << row << ',' << col << " differs between the two roads";
}

// ===========================================================================
//  Column groups — the selected fields' groups hung on the sheet as a table hangs them on screen
//  (docs/private/selected-field-groups.md §5.5): a leaf is one sheet column, a band one sheet row.
// ===========================================================================

namespace {

ibCompositionColumnNode Leaf(size_t column) {
	ibCompositionColumnNode leaf;
	leaf.m_column = column;
	return leaf;
}

ibCompositionColumnNode GroupOf(const ibString& title, ibColumnGroupKind placement,
	std::vector<ibCompositionColumnNode> members) {
	ibCompositionColumnNode group;
	group.m_title = title;
	group.m_placement = placement;
	group.m_children = std::move(members);
	return group;
}

} // namespace

// WITH NO GROUP the layout is today's sheet: a column and one band each, every title over the whole header.
TEST(CompositionColumnLayout, NoGroups_AColumnAndABandEach)
{
	ibCompositionColumnLayout layout;
	layout.Rebuild({ Leaf(0), Leaf(1) }, 3, 2);

	EXPECT_EQ(1, layout.GetRowBandCount());
	EXPECT_EQ(2, layout.GetHeaderBandCount());
	EXPECT_EQ(2, layout.GetColumnCount());
	const std::vector<ibCompositionColumnPlacement>& body = layout.GetPlacements();
	ASSERT_EQ(2u, body.size());
	EXPECT_EQ(3, body[0].m_col);
	EXPECT_EQ(4, body[1].m_col);
	EXPECT_EQ(1, body[0].m_bandSpan);
	const std::vector<ibCompositionHeaderCell>& header = layout.GetHeaderCells();
	ASSERT_EQ(2u, header.size());
	EXPECT_EQ(0, header[0].m_band);
	EXPECT_EQ(2, header[0].m_bandSpan);
}

// ⭐ ONE UNDER ANOTHER — a record takes as many sheet rows as the stack is deep, a column beside the stack takes them
// all, and the header has the group's title over a title per member.
TEST(CompositionColumnLayout, Vertical_StacksTheMembersUnderTheTitle)
{
	ibCompositionColumnLayout layout;
	layout.Rebuild({ Leaf(0), GroupOf(wxT("Amounts"), ibColumnGroupVertical, { Leaf(1), Leaf(2) }) }, 0, 1);

	EXPECT_EQ(2, layout.GetRowBandCount());
	EXPECT_EQ(3, layout.GetHeaderBandCount());
	EXPECT_EQ(2, layout.GetColumnCount());

	const std::vector<ibCompositionColumnPlacement>& body = layout.GetPlacements();
	ASSERT_EQ(3u, body.size());
	EXPECT_EQ(0u, body[0].m_column);
	EXPECT_EQ(0, body[0].m_band);
	EXPECT_EQ(2, body[0].m_bandSpan);
	EXPECT_EQ(1u, body[1].m_column);
	EXPECT_EQ(1, body[1].m_col);
	EXPECT_EQ(0, body[1].m_band);
	EXPECT_EQ(2u, body[2].m_column);
	EXPECT_EQ(1, body[2].m_col);
	EXPECT_EQ(1, body[2].m_band);

	const std::vector<ibCompositionHeaderCell>& header = layout.GetHeaderCells();
	ASSERT_EQ(4u, header.size());
	EXPECT_EQ(0u, header[0].m_column);
	EXPECT_EQ(3, header[0].m_bandSpan);
	EXPECT_EQ(ibCompositionColumnNode::npos, header[1].m_column);
	EXPECT_EQ(wxT("Amounts"), header[1].m_title);
	EXPECT_EQ(1, header[1].m_col);
	EXPECT_EQ(0, header[1].m_band);
	EXPECT_EQ(1, header[2].m_band);
	EXPECT_EQ(2, header[3].m_band);
}

// ⭐ IN ONE CELL — side by side with no rule between them, and ONE header cell over them all, none of their own.
TEST(CompositionColumnLayout, InCell_OneHeaderCellAndNoRuleBetween)
{
	ibCompositionColumnLayout layout;
	layout.Rebuild({ GroupOf(wxT(""), ibColumnGroupInCell, { Leaf(0), Leaf(1) }) }, 0, 1);

	EXPECT_EQ(1, layout.GetRowBandCount());
	EXPECT_EQ(1, layout.GetHeaderBandCount());
	const std::vector<ibCompositionColumnPlacement>& body = layout.GetPlacements();
	ASSERT_EQ(2u, body.size());
	EXPECT_TRUE(body[0].m_mergedRight);
	EXPECT_FALSE(body[1].m_mergedRight);
	const std::vector<ibCompositionHeaderCell>& header = layout.GetHeaderCells();
	ASSERT_EQ(1u, header.size());
	EXPECT_EQ(ibCompositionColumnNode::npos, header[0].m_column);
	EXPECT_EQ(0, header[0].m_col);
	EXPECT_EQ(2, header[0].m_colSpan);
}

// SIDE BY SIDE under a title, a stack nested in it: the title spans the group's width, an untitled stack costs the
// header nothing of its own, and the column beside the stack takes the line's whole height.
TEST(CompositionColumnLayout, Horizontal_TitleOverANestedStack)
{
	ibCompositionColumnLayout layout;
	layout.Rebuild({ GroupOf(wxT("Turnover"), ibColumnGroupHorizontal,
		{ Leaf(0), GroupOf(wxT(""), ibColumnGroupVertical, { Leaf(1), Leaf(2) }) }) }, 0, 1);

	EXPECT_EQ(2, layout.GetRowBandCount());
	EXPECT_EQ(3, layout.GetHeaderBandCount());
	EXPECT_EQ(2, layout.GetColumnCount());

	const std::vector<ibCompositionColumnPlacement>& body = layout.GetPlacements();
	ASSERT_EQ(3u, body.size());
	EXPECT_EQ(2, body[0].m_bandSpan);
	EXPECT_EQ(1, body[1].m_col);
	EXPECT_EQ(0, body[1].m_band);
	EXPECT_EQ(1, body[2].m_col);
	EXPECT_EQ(1, body[2].m_band);

	const std::vector<ibCompositionHeaderCell>& header = layout.GetHeaderCells();
	ASSERT_EQ(4u, header.size());
	EXPECT_EQ(wxT("Turnover"), header[0].m_title);
	EXPECT_EQ(2, header[0].m_colSpan);
	EXPECT_EQ(1, header[1].m_band);
	EXPECT_EQ(2, header[1].m_bandSpan);
	EXPECT_EQ(1, header[2].m_band);
	EXPECT_EQ(2, header[3].m_band);
}

// ⭐⭐ ON THE SHEET: a vertical group prints a record over two rows — the plain column beside both, the figures one
// under the other — under a header that names the group over its members.
TEST(SpreadsheetCompose, AVerticalGroupPrintsARecordOverTwoRows)
{
	auto doc = MakeDocument();
	ibSpreadsheetComposeDriver driver(doc.get());

	ibCompositionOutputInfo info = SchemaInfo({ Detail(wxT("Code")), Detail(wxT("Debit")), Detail(wxT("Credit")) });
	info.m_columnTree = { Leaf(0), GroupOf(wxT("Amounts"), ibColumnGroupVertical, { Leaf(1), Leaf(2) }) };
	driver.OnOutputBegin(info);
	driver.OnRow(RowAt(0), { ibValue(ibT("A1")), ibValue(10), ibValue(20) });
	driver.OnOutputEnd(false);

	EXPECT_EQ(wxT("Code"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Amounts"), doc->GetCellValue(0, 1));
	EXPECT_EQ(wxT("Debit"), doc->GetCellValue(1, 1));
	EXPECT_EQ(wxT("Credit"), doc->GetCellValue(2, 1));

	EXPECT_EQ(wxT("A1"), doc->GetCellValue(3, 0));
	EXPECT_EQ(wxT("10"), doc->GetCellValue(3, 1));
	EXPECT_EQ(wxT("20"), doc->GetCellValue(4, 1));
	EXPECT_EQ(1, driver.GetRowsWritten());
}
