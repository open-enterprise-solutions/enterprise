// =============================================================================
// OES Enterprise — the desktop's layout, in its own windows (deskgui; docs/private/deskgui.md, form-layout.md): what a
// form's row or column asks of the room it stands in, what a layout's box keeps round what it holds, and the least a
// table and a sheet ask — the room they ask of their holder, never of what they show. These pin:
//
//   * a row or a column (ibBoxSizer) asks its items' least added up, whatever their proportions, and the room past it
//     goes to the ones short of their share;
//   * a layout (ibStaticBoxSizer<ibBoxSizer>) keeps the room its accent draws — none when it draws nothing — and
//     what it holds stands inside it, in the box's own coordinates;
//   * a table's best is its frame and a few rows' room, whatever it shows and whatever room it was given last;
//   * a grid's best width is its columns', not its rows'.
//
// A GUI PROGRAM OF ITS OWN (main below): the windows are made under a frame, the theme set as wx starts
// (ibThemeModule). On Linux it needs a display — CI runs it under Xvfb.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/app.h>
#include <wx/debug.h>   // wxSetAssertHandler — an assert fails the test, no modal
#include <wx/frame.h>
#include <wx/vector.h>

#include "core/fstring.h"
#include "core/variant.h"   // ibVariant — a table's cell
#include "deskgui/univ/ctrl/staticBox.h"
#include "deskgui/univ/dataview/dataview.h"   // ibDataViewListCtrl
#include "deskgui/univ/grid/gridext.h"
#include "deskgui/univ/sizer.h"

namespace {

// The frame each test makes its windows under — gone with the test.
class DeskguiLayout : public testing::Test {
protected:
	void SetUp() override { m_frame = new wxFrame(nullptr, wxID_ANY, wxT("deskgui")); }
	void TearDown() override { m_frame->Destroy(); }

	wxFrame* m_frame = nullptr;
};

} // namespace

// A form's column: a table over a notebook, both stretching down, and a field — what the column asks is theirs added
// up. wx's box sizer gave each that stretches the greediest one's least per share: 300 each, the table as tall as the
// notebook, growing as fields went on its page (2026-12-04).
TEST(DeskguiSizer, AColumnsLeastIsItsItemsLeastAddedUp)
{
	ibBoxSizer column(wxVERTICAL);
	column.Add(40, 100, 1);   // the table
	column.Add(60, 300, 1);   // the notebook
	column.Add(20, 25);       // a field

	EXPECT_EQ(column.CalcMin(), wxSize(60, 425));
}

TEST(DeskguiSizer, TheRoomPastTheLeastGoesToTheOnesShortOfTheirShare)
{
	ibBoxSizer column(wxVERTICAL);
	wxSizerItem* const table = column.Add(40, 100, 1);
	wxSizerItem* const notebook = column.Add(60, 300, 1);

	column.SetDimension(wxPoint(0, 0), wxSize(60, 500));

	// 250 a share: the notebook keeps its least, the table has what is left
	EXPECT_EQ(notebook->GetRect().height, 300);
	EXPECT_EQ(table->GetRect().height, 200);
}

TEST_F(DeskguiLayout, ALayoutDrawingNothingRoundWhatItHoldsKeepsNoRoom)
{
	ibStaticBox* const box = new ibStaticBox(m_frame, wxID_ANY, wxString());
	box->SetAccent(ibStaticBoxAccent::None);
	ibStaticBoxSizer<ibBoxSizer> layout(box, wxVERTICAL);
	layout.Add(80, 30);
	layout.Add(120, 30);

	EXPECT_EQ(layout.CalcMin(), wxSize(120, 60));
}

// A title plain or over a line keeps room above alone; a frame and a ground keep it round every side.
TEST_F(DeskguiLayout, ALayoutKeepsTheRoomItsAccentDraws)
{
	const auto least = [this](ibStaticBoxAccent accent) {
		ibStaticBox* const box = new ibStaticBox(m_frame, wxID_ANY, wxT("Goods"));
		box->SetAccent(accent);
		ibStaticBoxSizer<ibBoxSizer> layout(box, wxVERTICAL);
		layout.Add(200, 30);
		return layout.CalcMin();
	};
	const wxSize none = least(ibStaticBoxAccent::None);
	const wxSize weak = least(ibStaticBoxAccent::Weak);

	EXPECT_EQ(none.x, 200);
	EXPECT_GT(none.y, 30);
	EXPECT_EQ(weak.x, 200);
	EXPECT_GT(weak.y, none.y);   // the line under the title
	EXPECT_GT(least(ibStaticBoxAccent::Strong).x, 200);
	EXPECT_GT(least(ibStaticBoxAccent::Fill).x, 200);
}

TEST_F(DeskguiLayout, WhatALayoutHoldsStandsInsideItsBox)
{
	ibStaticBox* const box = new ibStaticBox(m_frame, wxID_ANY, wxT("Goods"));
	box->SetAccent(ibStaticBoxAccent::Strong);
	ibStaticBoxSizer<ibBoxSizer> layout(box, wxVERTICAL);
	wxWindow* const field = new wxWindow(box, wxID_ANY, wxDefaultPosition, wxSize(100, 20));
	layout.Add(field, 0, wxEXPAND);

	layout.SetDimension(wxPoint(10, 10), wxSize(300, 200));

	int top = 0, other = 0;
	box->GetBordersForSizer(&top, &other);
	EXPECT_EQ(box->GetRect(), wxRect(10, 10, 300, 200));
	EXPECT_EQ(field->GetPosition(), wxPoint(other, top));   // the box's own coordinates, inside its borders
	EXPECT_EQ(field->GetSize().x, 300 - 2 * other);
}

// What a table shows scrolls: its best is its frame and a few rows' room, the rest the room its holder gives (Max,
// 2026-12-04: "without a minimum — it stays -1 — and they behave"). wx's best was every column's width and the extent
// of its children — the size it was given last, so a layout that widened it widened what it asked next.
TEST_F(DeskguiLayout, ATableAsksNoRoomOfWhatItShows)
{
	ibDataViewListCtrl* const table = new ibDataViewListCtrl(m_frame, wxID_ANY);
	const wxSize empty = table->GetBestSize();
	EXPECT_GE(empty.y, 3 * table->GetRowHeight());

	for (int column = 0; column < 8; column++)
		table->AppendTextColumn(wxString::Format(wxT("Column %d"), column), wxDATAVIEW_CELL_INERT, 150);
	for (int row = 0; row < 200; row++) {
		wxVector<ibVariant> values;
		values.assign(8, ibVariant(ibString("cell")));
		table->AppendItem(values);
	}
	table->InvalidateBestSize();
	EXPECT_EQ(table->GetBestSize(), empty);

	table->SetSize(1200, 900);
	table->InvalidateBestSize();
	EXPECT_EQ(table->GetBestSize(), empty);
}

// Two sizes where wx's window has one: its least the frame, its best the frame and three rows — a side the form sets is
// its own either way.
TEST_F(DeskguiLayout, ATablesLeastIsItsFrameItsBestTheRowsToo)
{
	ibDataViewListCtrl* const table = new ibDataViewListCtrl(m_frame, wxID_ANY);
	EXPECT_EQ(table->GetBestSize().y - table->GetEffectiveMinSize().y, 3 * table->GetRowHeight());
	EXPECT_EQ(table->GetEffectiveMinSize().x, table->GetBestSize().x);

	table->SetMinSize(wxSize(-1, 400));
	EXPECT_EQ(table->GetEffectiveMinSize().y, 400);
}

// A column's best walks what it holds at their best — its least has a table's frame alone.
TEST_F(DeskguiLayout, AColumnsBestHasItsTablesRows)
{
	ibDataViewListCtrl* const table = new ibDataViewListCtrl(m_frame, wxID_ANY);
	ibBoxSizer column(wxVERTICAL);
	column.Add(table, wxSizerFlags(1).Expand().Border(wxALL, 5));
	const wxSize best = ibBestSizeOf(column);
	EXPECT_EQ(best, table->GetBestSize() + wxSize(10, 10));
	EXPECT_EQ(best.y - column.CalcMin().y, 3 * table->GetRowHeight());
	column.Detach(table);
}

// The fork counted every row in a grid's width too (gridext.cpp, until 2026-12-04): a sheet of a few hundred rows asked
// a width of tens of thousands of pixels, and the studio stood still selecting it.
TEST_F(DeskguiLayout, AGridsBestWidthIsItsColumnsNotItsRows)
{
	ibGrid* const grid = new ibGrid(m_frame, wxID_ANY);
	grid->CreateGrid(2, 3);
	const int narrow = grid->GetBestSize().x;

	grid->AppendRows(500);
	grid->InvalidateBestSize();
	EXPECT_EQ(grid->GetBestSize().x, narrow);

	grid->AppendCols(2);
	grid->InvalidateBestSize();
	EXPECT_EQ(grid->GetBestSize().x, narrow + 2 * grid->GetDefaultColSize(grid->GetGridZoom()));
}

// -----------------------------------------------------------------------------
// The program — wx's GUI application, the tests run where its main loop would.
// -----------------------------------------------------------------------------

class DeskguiTestApp : public wxApp {
public:
	bool OnInit() override {
		// A WX ASSERT IS THE TEST'S FAILURE, said where it is: wx's own handler shows a modal, and on GTK the run stood
		// under it until its time ran out — a table asking its font's height before it was a window (2026-12-04).
		wxSetAssertHandler([](const wxString& file, int line, const wxString& func, const wxString& cond, const wxString& msg) {
			ADD_FAILURE_AT(file.utf8_str().data(), line) << func.utf8_str().data() << ": " << cond.utf8_str().data()
				<< " " << msg.utf8_str().data();
		});
		return true;   // no command line of wx's: gtest took its own
	}
	int OnRun() override { return RUN_ALL_TESTS(); }
};

wxIMPLEMENT_APP_NO_MAIN(DeskguiTestApp);

int main(int argc, char** argv)
{
	testing::InitGoogleTest(&argc, argv);
	// Listing them (gtest_discover_tests, as the build ends) asks no display: the machine that builds may have none.
	if (GTEST_FLAG_GET(list_tests))
		return RUN_ALL_TESTS();
	return wxEntry(argc, argv);
}
