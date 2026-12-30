// =============================================================================
// OES Enterprise — the desktop's layout, in its own windows (deskgui; docs/private/deskgui.md, form-layout.md): what a
// form's row or column asks of the room it stands in, what a layout's box keeps round what it holds, and the least a
// table and a sheet ask — the room they ask of their holder, never of what they show. These pin:
//
//   * a row or a column (ibBoxSizer) asks its items' least added up, whatever their proportions, and the room past it
//     goes to the ones short of their share;
//   * between two items the person sizes (ibRESIZABLE) it puts a bar (ibSash), in the gap and in no place of its own; moved,
//     the one gains what the other loses, neither under its least;
//   * a layout (ibStaticBoxSizer<ibBoxSizer>) keeps the room its accent draws — none when it draws nothing — and
//     what it holds stands inside it, in the box's own coordinates;
//   * a table's best is its frame and a few rows' room, whatever it shows and whatever room it was given last;
//   * a grid's best width is its columns', not its rows';
//   * a notebook given its size places its pages in it, frozen or not;
//   * a modal outlives the window it stands over;
//   * a list of one column and no header has it as wide as itself, at any size.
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
#include "deskgui/univ/aui/auibook.h"   // ibAuiNotebook
#include "deskgui/univ/ctrl/listCtrl.h"
#include "deskgui/univ/ctrl/staticBox.h"
#include "deskgui/univ/dataview/dataview.h"   // ibDataViewListCtrl
#include "deskgui/univ/dialog.h"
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

namespace {

// The bars among a window's children, in their order.
std::vector<wxWindow*> Sashes(const wxWindow* parent)
{
	std::vector<wxWindow*> found;
	for (wxWindow* const child : parent->GetChildren()) {
		if (child->GetName() == wxT("sash") && !child->IsBeingDeleted())
			found.push_back(child);
	}
	return found;
}

// The bar taken by its first point and left so far along, as the mouse would. It holds the mouse meanwhile, and on GTK a window that
// is not on the screen takes none (wxWindowGTK::DoCaptureMouse asserts): the test shows its frame first.
void Drag(wxWindow* sash, const wxPoint& distance)
{
	const auto send = [sash](wxEventType type, const wxPoint& at) {
		wxMouseEvent event(type);
		event.SetEventObject(sash);
		event.SetPosition(at);
		sash->GetEventHandler()->ProcessEvent(event);
	};
	send(wxEVT_LEFT_DOWN, wxPoint(0, 0));
	send(wxEVT_MOTION, distance);
	send(wxEVT_LEFT_UP, wxPoint(0, 0));
}

} // namespace

// Two tables one under the other, a button between them and a field over them: a bar in the gap after the first table, the
// row's items as many as were put in.
TEST_F(DeskguiLayout, ABarStandsBetweenTwoItemsThePersonSizes)
{
	ibBoxSizer* const column = new ibBoxSizer(wxVERTICAL);
	m_frame->SetSizer(column);
	const auto put = [this, column](int least, int proportion, int flag) {
		wxWindow* const window = new wxWindow(m_frame, wxID_ANY);
		window->SetMinSize(wxSize(40, least));
		column->Add(window, proportion, wxEXPAND | wxTOP | wxBOTTOM, 5)->SetFlag(wxEXPAND | wxTOP | wxBOTTOM | flag);
	};
	put(20, 0, 0);
	put(50, 1000, ibRESIZABLE);
	put(20, 0, 0);
	put(50, 1000, ibRESIZABLE);

	column->SetDimension(wxPoint(0, 0), wxSize(200, 460));

	ASSERT_EQ(Sashes(m_frame).size(), 1u);
	EXPECT_EQ(column->GetItemCount(), 4u);
	const wxRect first = column->GetItem(size_t(1))->GetRect(), button = column->GetItem(size_t(2))->GetRect();
	EXPECT_EQ(Sashes(m_frame).front()->GetRect(), wxRect(0, first.GetBottom() + 1, 200, button.y - first.GetBottom() - 1));

	// …none when there is one alone to size
	column->Hide(size_t(3));
	column->SetDimension(wxPoint(0, 0), wxSize(200, 460));
	EXPECT_TRUE(Sashes(m_frame).empty());
}

TEST_F(DeskguiLayout, ABarMovedGivesTheOneWhatTheOtherLoses)
{
	m_frame->Show();
	ibBoxSizer* const row = new ibBoxSizer(wxHORIZONTAL);
	m_frame->SetSizer(row);
	std::vector<wxSizerItem*> items;
	for (int n = 0; n < 3; n++) {
		wxWindow* const window = new wxWindow(m_frame, wxID_ANY);
		window->SetMinSize(wxSize(50, 20));
		items.push_back(row->Add(window, 1000, wxEXPAND));
		items.back()->SetFlag(wxEXPAND | ibRESIZABLE);
	}
	row->SetDimension(wxPoint(0, 0), wxSize(600, 100));
	ASSERT_EQ(Sashes(m_frame).size(), 2u);

	const wxSizer* said = nullptr;
	m_frame->Bind(ibEVT_SASH_DRAGGED, [&said](ibSashEvent& event) { said = event.GetSizer(); });
	Drag(Sashes(m_frame).front(), wxPoint(60, 0));

	EXPECT_EQ(items[0]->GetRect().width, 260);
	EXPECT_EQ(items[1]->GetRect().width, 140);
	EXPECT_EQ(items[2]->GetRect().width, 200) << "what is not beside the bar stays as it is";
	EXPECT_EQ(items[0]->GetProportion() + items[1]->GetProportion(), 2000);
	EXPECT_EQ(said, row);

	// …and no further than the other's least
	Drag(Sashes(m_frame).front(), wxPoint(500, 0));
	EXPECT_EQ(items[1]->GetRect().width, 50);
	EXPECT_EQ(items[0]->GetRect().width, 350);
}

// One of three stands at its least, with more room than its share: the bar beside it moves it and its neighbour alone, the
// shares being the rooms they have from the moment it is taken (2026-12-28: a bar moved by 60 went 33, the third with it).
TEST_F(DeskguiLayout, ABarMovesNothingButTheTwoBesideIt)
{
	m_frame->Show();
	ibBoxSizer* const column = new ibBoxSizer(wxVERTICAL);
	m_frame->SetSizer(column);
	std::vector<wxSizerItem*> items;
	for (const int share : { 1000, 100, 1000 }) {
		wxWindow* const window = new wxWindow(m_frame, wxID_ANY);
		window->SetMinSize(wxSize(20, share == 100 ? 150 : 20));
		items.push_back(column->Add(window, share, wxEXPAND));
		items.back()->SetFlag(wxEXPAND | ibRESIZABLE);
	}
	column->SetDimension(wxPoint(0, 0), wxSize(100, 600));
	ASSERT_EQ(items[1]->GetRect().height, 150);
	const int first = items[0]->GetRect().height, third = items[2]->GetRect().height;

	Drag(Sashes(m_frame).back(), wxPoint(0, 60));

	EXPECT_NEAR(items[0]->GetRect().height, first, 1);
	EXPECT_NEAR(items[1]->GetRect().height, 210, 1);
	EXPECT_NEAR(items[2]->GetRect().height, third - 60, 1);
}

// A row that wraps breaks where the next does not fit, its gaps between its items and its lines and none at an edge, as a
// grid's: a border round each stood for them, and the row never stood level with the ones round it (2026-12-26).
TEST(DeskguiSizer, AWrappedRowKeepsItsGapsBetween)
{
	ibWrapSizer row(wxHORIZONTAL);
	row.SetHGap(20);
	row.SetVGap(8);
	wxSizerItem* const first = row.Add(60, 20);
	wxSizerItem* const second = row.Add(60, 30);
	wxSizerItem* const third = row.Add(60, 20);

	// told no room yet, it can be as narrow as one item; told one, it is as long and as high as its lines there
	EXPECT_EQ(row.CalcMin(), wxSize(60, 30));
	EXPECT_EQ(row.CalcMinSizeFromKnownDirection(wxHORIZONTAL, 150, -1), wxSize(140, 58));
	EXPECT_EQ(row.CalcMinSizeFromKnownDirection(wxHORIZONTAL, 220, -1), wxSize(220, 30));

	row.SetDimension(wxPoint(5, 5), wxSize(150, 58));
	EXPECT_EQ(first->GetPosition(), wxPoint(5, 5));
	EXPECT_EQ(second->GetPosition(), wxPoint(85, 5));
	EXPECT_EQ(third->GetPosition(), wxPoint(5, 43));

	// …and told a height, as in a row of its own: the shortest whose lines fit it
	EXPECT_EQ(row.CalcMinSizeFromKnownDirection(wxVERTICAL, 58, -1), wxSize(140, 58));
	EXPECT_EQ(row.CalcMinSizeFromKnownDirection(wxVERTICAL, 30, -1), wxSize(220, 30));
}

// One that stretches takes what is left of its line; a hidden one leaves no gap; its items stay its own.
TEST_F(DeskguiLayout, AWrappedRowSharesOutWhatIsLeftOfALine)
{
	ibWrapSizer row(wxHORIZONTAL);
	row.SetHGap(10);
	wxWindow* const hidden = new wxWindow(m_frame, wxID_ANY, wxDefaultPosition, wxSize(50, 20));
	wxWindow* const button = new wxWindow(m_frame, wxID_ANY, wxDefaultPosition, wxSize(50, 20));
	wxWindow* const field = new wxWindow(m_frame, wxID_ANY, wxDefaultPosition, wxSize(50, 20));
	hidden->Hide();
	row.Add(hidden);
	row.Add(button);
	row.Add(field, 1);

	row.SetDimension(wxPoint(0, 0), wxSize(200, 20));

	EXPECT_EQ(button->GetPosition().x, 0);
	EXPECT_EQ(field->GetPosition().x, 60);
	EXPECT_EQ(field->GetSize().x, 140);
	EXPECT_EQ(row.GetItemCount(), 3u);
	EXPECT_EQ(field->GetContainingSizer(), &row);
	row.Clear(true);
}

// In a box with a frame the lines are broken at the room inside it.
TEST_F(DeskguiLayout, AWrappedRowInAFrameBreaksAtTheRoomInsideIt)
{
	ibStaticBox* const box = new ibStaticBox(m_frame, wxID_ANY, wxT("Goods"));
	box->SetAccent(ibStaticBoxAccent::Strong);
	ibStaticBoxSizer<ibWrapSizer> layout(box, wxHORIZONTAL);
	layout.Add(100, 30);
	layout.Add(100, 30);

	int top = 0, other = 0;
	box->GetBordersForSizer(&top, &other);
	EXPECT_EQ(layout.CalcMinSizeFromKnownDirection(wxHORIZONTAL, 200 + 2 * other, -1), wxSize(200 + 2 * other, 30 + top + other));
	EXPECT_EQ(layout.CalcMinSizeFromKnownDirection(wxHORIZONTAL, 199 + 2 * other, -1).y, 60 + top + other);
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

// AN APOSTROPHE IS A LETTER: one text's opened a quotation that stood for every text after it, and the breaks of the next
// were not seen until another apostrophe came - a Ukrainian blank was drawn wrong at every second showing (2026-12-30).
TEST(DeskguiSheetText, TheLinesOfATextAreItsBreaksWhateverStandsInIt)
{
	const auto lines = [](const char* text) {
		wxArrayString cut;
		ibGrid::ParseLines(wxString::FromUTF8(text), cut);
		std::vector<std::string> said;
		for (const wxString& line : cut)
			said.push_back(line.utf8_string());
		return said;
	};
	const std::vector<std::string> two = { "Appendix 1", "to the order" };
	EXPECT_EQ(lines("Appendix 1\nto the order"), two);
	EXPECT_EQ(lines("the owner's name").size(), 1u);
	EXPECT_EQ(lines("Appendix 1\nto the order"), two) << "after a text with an apostrophe";
	EXPECT_EQ(lines("it's\nhere"), (std::vector<std::string>{ "it's", "here" }));
	EXPECT_EQ(lines("one\n\nthree\n"), (std::vector<std::string>{ "one", "", "three" })) << "a break at the end opens no line";
	EXPECT_TRUE(lines("").empty());
}

// The fork counted every row in a grid's width too (gridext.cpp, until 2026-12-04): a sheet of a few hundred rows asked
// a width of tens of thousands of pixels, and the studio stood still selecting it.
// The one column of a list with no header is nobody's to drag. Each window reckoned it by hand, and the type picker, which
// did not, stood in wx's columns-to-the-right mode and went off to the side (2026-12-28).
TEST_F(DeskguiLayout, TheOneColumnWithNoHeaderIsTheListsWidth)
{
	ibListCtrl* const names = new ibListCtrl(m_frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_NO_HEADER);
	names->AppendColumn(wxT("name"));
	names->InsertItem(0, wxT("Warehouses"));
	for (const int width : { 300, 180 }) {
		names->SetSize(width, 200);
		names->SendSizeEvent();
		EXPECT_EQ(names->GetColumnWidth(0), names->GetClientSize().x);
	}

	// One a person can drag keeps the width it was given.
	ibListCtrl* const table = new ibListCtrl(m_frame, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT);
	table->AppendColumn(wxT("name"), wxLIST_FORMAT_LEFT, 80);
	table->SetSize(300, 200);
	table->SendSizeEvent();
	EXPECT_EQ(table->GetColumnWidth(0), 80);
}

// A message box is an object on the stack: the form under it closed by its code while it was asked, it was deleted as the
// form's child and broke the heap (2026-12-26). It goes on over the next window that stays - of a form over a form too.
TEST_F(DeskguiLayout, AModalOutlivesTheWindowItStandsOver)
{
	m_frame->Show();
	ibDialog* const outer = new ibDialog(m_frame, wxID_ANY, wxT("a form"));
	ibDialog* const inner = new ibDialog(outer, wxID_ANY, wxT("a form over it"));
	outer->Show();
	inner->Show();

	ibDialog message(inner, wxID_ANY, wxT("a question"));
	wxWindow* over = nullptr;
	message.CallAfter([&] {
		delete outer;   // the one over it with it
		over = message.GetParent();
		message.EndModal(wxID_YES);
	});
	EXPECT_EQ(message.ShowModal(), wxID_YES) << "it is answered all the same";
	EXPECT_EQ(over, m_frame);
}

// A form is built frozen, and what stands on its pages is measured before it is thawed (the fields' titles lined up): the
// pages stood where they were made till then, and the titles on them a frame's width off (2026-12-26).
TEST_F(DeskguiLayout, ANotebookSizedFrozenPlacesItsPages)
{
	ibAuiNotebook* const notebook = new ibAuiNotebook(m_frame, wxID_ANY, wxDefaultPosition, wxSize(100, 100));
	wxWindow* const first = new wxWindow(notebook, wxID_ANY);
	wxWindow* const second = new wxWindow(notebook, wxID_ANY);
	m_frame->Freeze();
	notebook->AddPage(first, wxT("Goods"));
	notebook->AddPage(second, wxT("Delivery"));
	notebook->SetSize(0, 0, 400, 300);
	const wxRect frozen = first->GetRect(), behind = second->GetRect();
	m_frame->Thaw();

	EXPECT_GT(frozen.width, 300) << "it has the notebook's width, not the one it was made with";
	EXPECT_GT(frozen.y, 0) << "...under the tabs";
	EXPECT_EQ(frozen, behind) << "the one behind its tab has the same place";
	EXPECT_EQ(frozen, first->GetRect()) << "thawed, it stands where it stood";
}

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
