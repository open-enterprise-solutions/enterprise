// A FRAME READ AS A PERSON READS THE WINDOW (frmserver/client/clientOutline.h) — by the protocol alone: every frame below
// is drawn by hand, its types named in `types` as the server names them for a client, and no control of the server's
// takes part. The truth is the test's own: what stands on the window, and what a control of it takes.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <vector>

#include "core/serialize/dataBuilder.h"

#include "frmserver/client/clientOutline.h"
#include "protocol/protocol.h"

namespace {

namespace form = ibProtocol::ibForm;
using ibKind = ibProtocol::ibEvent::ibKind;

// The types of this test's controls, by numbers of its own: only their names say what they are.
enum : ibClassId { Form = 101, Field, Button, Table, Column, Pages, Page, Sheet };

void NameTypes(ibDataNode& frame)
{
	ibDataNode& types = frame.Child(ibProtocol::ibRpc::Types);
	const auto name = [&types](ibClassId type, const char* word) {
		types.SetValue(ibString::Format(ibT("%llu"), static_cast<unsigned long long>(type)), ibString::FromUTF8(word));
	};
	name(Form, form::ibType::ClientForm);
	name(Field, form::ibType::Field);
	name(Button, form::ibType::Button);
	name(Table, form::ibType::Table);
	name(Column, form::ibType::TableColumn);
	name(Pages, form::ibType::Pages);
	name(Page, form::ibType::Page);
	name(Sheet, form::ibType::Spreadsheet);
}

ibDataNode& Control(ibDataNode& parent, ibClassId type, std::int64_t id, const ibString& name, const ibString& caption)
{
	ibDataNode& control = parent.AddChild(type, id);
	control.SetValue(form::ControlId, id);
	control.SetValue(form::Name, name);
	control.Child(form::ibState::State).SetValue(form::ibState::Caption, caption);
	return control;
}

// An order: a field, a hidden one, a button, and on a page a table of two rows.
ibDataNode Order()
{
	ibDataNode frame;
	NameTypes(frame);
	frame.SetValue(ibProtocol::ibFrame::Title, ibString(wxT("Trade")));
	frame.SetValue(ibProtocol::ibFrame::ActiveTab, 2);
	frame.Child(ibProtocol::ibFrame::Tabs).AddChild(0, 1).SetValue(ibProtocol::ibFrame::ibTab::Title, ibString(wxT("Home")));
	frame.Child(ibProtocol::ibFrame::Tabs).AddChild(0, 2).SetValue(ibProtocol::ibFrame::ibTab::Title, ibString(wxT("Order 7")));

	ibDataNode& view = frame.Child(ibProtocol::ibFrame::View);
	view.SetClsid(Form);
	view.SetValue(form::ControlId, 1);
	view.SetValue(form::Name, ibString(wxT("Form")));
	view.SetValue(form::Key, ibString(wxT("k-1")));

	ibDataNode& customer = Control(view, Field, 5, ibT("Customer"), ibT("Customer"));
	customer.Child(form::ibState::State).SetValue(form::ibState::Text, ibString(wxT("Romashka")));
	Control(view, Field, 6, ibT("Secret"), ibT("Margin")).Child(form::ibState::State).SetValue(form::ibState::Visible, false);
	Control(view, Button, 7, ibT("Post"), ibT("Post it")).Child(form::ibState::State).SetValue(form::ibState::Enabled, false);

	ibDataNode& pages = Control(view, Pages, 8, ibT("Parts"), ibString());
	pages.Child(form::ibState::State).SetValue(form::ibNotebook::ActivePage, 9);
	ibDataNode& goods = Control(Control(pages, Page, 9, ibT("GoodsPage"), ibT("Goods")), Table, 10, ibT("Goods"), ibString());
	Control(goods, Column, 11, ibT("Item"), ibT("Item"));
	Control(goods, Column, 12, ibT("Sum"), ibT("Sum"));
	ibDataNode& state = goods.Child(form::ibState::State);
	state.SetValue(form::ibTable::CurrentRow, 32);
	ibDataNode& rows = state.Child(form::ibTable::Rows);
	const auto row = [&rows](std::int64_t handle, const ibString& item, const ibString& sum) {
		ibDataNode& line = rows.AddChild(0, handle);
		line.AddChild(0, 11).SetValue(form::ibTable::Text, item);
		line.AddChild(0, 12).SetValue(form::ibTable::Text, sum);
	};
	row(31, ibT("Tea"), ibT("10.00"));
	row(32, ibT("Coffee"), ibT("20.00"));
	return frame;
}

} // namespace

TEST(ClientFrameOutline, SaysWhatTheWindowShows)
{
	const ibString window = ibClientFrameOutline(Order());
	const auto says = [&window](const ibString& line) { return window.Find(line) != ibNOT_FOUND; };
	EXPECT_TRUE(says(ibT("tab 2* Order 7\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("ClientForm 1 Form (form k-1)\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("  Field 5 Customer \"Customer\" = Romashka\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("  Field 6 Secret \"Margin\" [hidden]\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("  Button 7 Post \"Post it\" [off]\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("Page 9 GoodsPage \"Goods\" [active]\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("columns: 11 Item | 12 Sum\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("row 31 | Tea | 10.00\n"))) << window.ToUtf8();
	EXPECT_TRUE(says(ibT("row 32* | Coffee | 20.00\n"))) << "the current one is marked\n" << window.ToUtf8();
}

// Rows not carried are said to be missing: a table read as empty is a wrong answer.
TEST(ClientFrameOutline, ATableWithNoRowsInTheFrameSaysSo)
{
	ibDataNode frame = Order();
	const auto table = ibClientFrameFindControl(frame, ibString(), 10);
	ASSERT_TRUE(table);
	EXPECT_EQ(ibT("Goods"), table->GetValue<ibString>(form::Name));

	ibDataNode bare;
	NameTypes(bare);
	ibDataNode& view = bare.Child(ibProtocol::ibFrame::View);
	view.SetClsid(Form);
	view.SetValue(form::ControlId, 1);
	Control(view, Table, 10, ibT("Goods"), ibString());
	EXPECT_NE(ibNOT_FOUND, ibClientFrameOutline(bare).Find(ibT("rows: not in this frame"))) << ibClientFrameOutline(bare).ToUtf8();
}

// …and read as a client reads them, where the reader is given a way: the rows handed out so far — none yet, the first
// ones — by the control and the form it is in.
TEST(ClientFrameOutline, ATablesRowsLeftOutAreFetched)
{
	ibDataNode bare;
	NameTypes(bare);
	ibDataNode& view = bare.Child(ibProtocol::ibFrame::View);
	view.SetClsid(Form);
	view.SetValue(form::ControlId, 1);
	view.SetValue(form::Key, ibString(wxT("k-1")));
	Control(Control(view, Table, 10, ibT("Goods"), ibString()), Column, 11, ibT("Item"), ibT("Item"));

	std::vector<int> directions;
	const ibString window = ibClientFrameOutline(bare, [&directions](const ibDataNode& params, ibDataNode& fetched) {
		EXPECT_EQ(10, params.GetValue<std::int64_t>(ibProtocol::ibFetch::Control));
		EXPECT_EQ(ibT("k-1"), params.GetValue<ibString>(ibProtocol::ibFetch::Form));
		const int direction = params.FindChild(ibProtocol::ibFetch::Request)->GetValue<std::int32_t>(form::ibTable::Direction);
		directions.push_back(direction);
		if (direction == static_cast<int>(form::ibTable::ibDirection::Reset))
			fetched.AddChild(0, 7).AddChild(0, 11).SetValue(form::ibTable::Text, ibString(wxT("Tea")));
		return true;
	});
	EXPECT_NE(ibNOT_FOUND, window.Find(ibT("row 7 | Tea\n"))) << window.ToUtf8();
	EXPECT_EQ((std::vector<int>{ static_cast<int>(form::ibTable::ibDirection::Shown), static_cast<int>(form::ibTable::ibDirection::Reset) }), directions);
}

// A report still being composed says so: its sheet, fetched apart, is the one before it - or none. So does one refused, and why.
TEST(ClientFrameOutline, AReportBeingComposedSaysSo)
{
	using ibComposeState = form::ibSpreadsheet::ibComposeState;
	for (const ibComposeState composeState : { ibComposeState::Composed, ibComposeState::Composing, ibComposeState::Outdated,
		ibComposeState::Refused }) {
		ibDataNode frame = Order();
		ibDataNode& state = Control(frame.Child(ibProtocol::ibFrame::View), Sheet, 30, ibT("Report"), ibString())
			.Child(form::ibState::State);
		state.SetValue(form::ibSpreadsheet::ComposeState, static_cast<std::int32_t>(composeState));
		if (composeState == ibComposeState::Refused)
			state.SetValue(form::ibSpreadsheet::Error, ibString(ibT("no goods\nat all")));
		const ibString window = ibClientFrameOutline(frame, [](const ibDataNode&, ibDataNode& fetched) {
			fetched.SetValue(form::ibSpreadsheet::Rows, 0);
			return true;
		});
		EXPECT_NE(ibNOT_FOUND, window.Find(ibT("an empty sheet\n"))) << window.ToUtf8();
		EXPECT_EQ(composeState == ibComposeState::Composing, window.Find(ibT("is being composed")) != ibNOT_FOUND) << window.ToUtf8();
		EXPECT_EQ(composeState == ibComposeState::Outdated, window.Find(ibT("compose it again")) != ibNOT_FOUND) << window.ToUtf8();
		EXPECT_EQ(composeState == ibComposeState::Refused, window.Find(ibT("was not composed, the sheet above is the one before it: no goods")) != ibNOT_FOUND) << window.ToUtf8();
	}
}

// A button is said pressed, or not at all: `[ ]` is a field's tick, off.
TEST(ClientFrameOutline, AButtonNotPressedSaysNothing)
{
	for (const bool pressed : { false, true }) {
		ibDataNode frame = Order();
		Control(frame.Child(ibProtocol::ibFrame::View), Button, 20, ibT("Bold"), ibT("Bold"))
			.Child(form::ibState::State).SetValue(form::ibState::Checked, pressed);
		const ibString window = ibClientFrameOutline(frame);
		EXPECT_NE(ibNOT_FOUND, window.Find(pressed ? ibT("Button 20 Bold \"Bold\" = [x]\n") : ibT("Button 20 Bold \"Bold\"\n"))) << window.ToUtf8();
	}
}

// ⭐ WHO SEES THE WINDOW FOR THE FIRST TIME KNOWS HOW TO PRESS: every kind on it, by the words the call takes.
TEST(ClientFrameOutline, SaysWhatCanBeDoneInIt)
{
	const ibString calls = ibClientFrameCalls(Order());
	for (const ibString& said : { ibString(ibT("Field: Change {Text}")), ibString(ibT("Button: Press")), ibString(ibT("Table: Row {Row}")),
			ibString(ibT("Pages: Page {Page}")) })
		EXPECT_NE(ibNOT_FOUND, calls.Find(said)) << said.ToUtf8() << "\n" << calls.ToUtf8();
	EXPECT_EQ(ibNOT_FOUND, calls.Find(ibT("Spreadsheet"))) << "none on this window";
}

// Asked something, the person answers it first — and that is all that is said.
TEST(ClientFrameOutline, AQuestionComesFirst)
{
	ibDataNode frame = Order();
	ibDataNode& request = frame.Child(ibProtocol::ibFrame::Request);
	request.SetValue(ibProtocol::ibRequest::Id, ibString(wxT("r5")));
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::Message));
	request.SetValue(ibProtocol::ibRequest::ibMessage::Text, ibString(wxT("Save the changes?")));

	EXPECT_NE(ibNOT_FOUND, ibClientFrameOutline(frame).Find(ibT("QUESTION r5 (Kind 1):  - Save the changes?")))
		<< ibClientFrameOutline(frame).ToUtf8();
	const ibString calls = ibClientFrameCalls(frame);
	EXPECT_NE(ibNOT_FOUND, calls.Find(ibT("respond {Client, Id: \"r5\", Response: {Button: 2 Yes"))) << calls.ToUtf8();
	EXPECT_EQ(ibNOT_FOUND, calls.Find(ibT("Press"))) << calls.ToUtf8();
}

// The word and the number of an event are one event, both ways.
TEST(ClientFrameOutline, AnEventByItsWord)
{
	for (int event = static_cast<int>(ibKind::Focus); event <= static_cast<int>(ibKind::AutoComplete); ++event) {
		const char* const word = ibProtocol::ibEvent::KindName(static_cast<ibKind>(event));
		ASSERT_STRNE("", word) << event;
		EXPECT_EQ(event, static_cast<int>(ibProtocol::ibEvent::KindFromName(word))) << word;
	}
	EXPECT_EQ(0, static_cast<int>(ibProtocol::ibEvent::KindFromName("Click")));
}
