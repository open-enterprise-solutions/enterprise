// =============================================================================
// OES Enterprise — the layout: one sizer, its Grouping how it lays out, its Accent how it stands out
// (docs/private/form-layout.md).
//
// One control, every property its own whatever the two say, as a field is one (test_formField.cpp). Every check here
// goes through the doors any control has — the frame and the property object. These pin:
//
//   * a layout is born a column standing out not at all;
//   * its grouping, its accent and a grid's columns go out with the form and come back with it;
//   * a grid's columns and the title are the layout's members whatever its grouping, as a script names them;
//   * it takes a control, not a page.
//
// …and THE ROOM EACH CONTROL TAKES IN THE HOLDER IT STANDS IN, decided here once for every client (ibValueFrame::
// GetStretch — what the server writes in its State's Stretch; the thin client and the browser lay it out as it says,
// tests/web/test_layout.py, AStretch):
//
//   * a layout lays out as its Grouping says — a column, a row, a grid's cells no direction;
//   * Auto is the kind's: a table, a sheet and their kin both ways, a line along its own direction, a field, a button,
//     a text their own size; Yes and No are what the control says, whatever its kind;
//   * a layout fills its holder across, and along only where something shown in it takes the room along too — asked
//     along the holder's axis all the way down: a row of columns of texts takes no height of the form; what is hidden,
//     or bound to nothing, gives it nothing;
//   * a grid's cell is a layout's both ways;
//   * its SHARE of the room is the person's to set where it takes the room both ways, a table's or a layout's with one in
//     it: even until the bar beside it is moved, that one after, saved with the form.
//
// DB-FREE AND UI-FREE: a layout made by its own ctor, outside any form, what it holds put in it as a form puts it.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/init.h>

#include "backend/objCtor.h"                         // ibCtorAbstractType — a layout made by its own ctor
#include "backend/propertyManager/property/propertyEnum.h"
#include "core/serialize/dataBuilder.h"

#include "frmserver/visualView/ctrl/field.h"         // g_controlFieldCLSID
#include "frmserver/visualView/ctrl/gridBox.h"       // g_controlGridBoxCLSID
#include "frmserver/visualView/ctrl/layout.h"        // g_controlLayoutCLSID
#include "frmserver/visualView/ctrl/notebook.h"      // g_controlNotebookCLSID, g_controlNotebookPageCLSID
#include "frmserver/visualView/ctrl/static.h"        // g_controlStaticCLSID
#include "frmserver/visualView/ctrl/tableBox.h"      // g_controlTableBoxCLSID
#include "frmserver/visualView/ctrl/textBox.h"       // g_controlTextBoxCLSID
#include "frmserver/visualView/ctrl/widgets.h"       // g_controlButtonCLSID

namespace {

// The axes a control takes the room along, as the server writes them (ibOrientation's bits).
constexpr int kWidth = ibOrientation_Horizontal;
constexpr int kHeight = ibOrientation_Vertical;
constexpr int kBoth = kWidth | kHeight;

ibValue MakeLayout()
{
	ibCtorAbstractType* ctor = ibValue::GetAvailableCtor(g_controlLayoutCLSID);
	return ctor != nullptr ? ctor->CreateObject() : ibValue();
}

// A control of that class made by its own ctor and put in the holder, as a form puts it: the holder holds it.
ibValueFrame* Put(ibValueFrame* holder, ibClassId clsid)
{
	ibCtorAbstractType* const ctor = ibValue::GetAvailableCtor(clsid);
	if (ctor == nullptr)
		return nullptr;
	ibValue made = ctor->CreateObject();
	ibValueFrame* const control = dynamic_cast<ibValueFrame*>(made.GetRef());
	if (control != nullptr) {
		holder->AddChild(control);
		control->SetParent(holder);
	}
	return control;
}

// Through the door the inspector, MCP and a script write through.
bool Set(ibValueFrame* control, const ibChar* name, const ibVariant& value)
{
	return ibPropertyGate::SetValue(nullptr, control->GetProperty(ibString(name)), value);
}

// …a layout of the grouping, put in the holder
ibValueFrame* PutLayout(ibValueFrame* holder, ibLayoutGrouping grouping)
{
	ibValueFrame* const layout = Put(holder, g_controlLayoutCLSID);
	if (layout != nullptr)
		Set(layout, ibT("Grouping"), ibVariant(static_cast<int>(grouping)));
	return layout;
}

// The axes a control takes the room along in the holder it stands in — what the server writes to every client.
int Stretch(const ibValueFrame* control)
{
	const ibValueFrame* const holder = control->GetParent();
	return control->GetStretch(holder != nullptr ? holder->GetOrient() : 0);
}

// A layout asked only through the doors every control has.
struct LayoutUnderTest {
	ibValue m_value;
	ibValueFrame* m_frame = nullptr;

	LayoutUnderTest() : m_value(MakeLayout()), m_frame(dynamic_cast<ibValueFrame*>(m_value.GetRef())) {}

	bool IsOk() const { return m_frame != nullptr; }

	ibPropertyEnumBase* EnumProperty(const ibChar* name) const {
		return dynamic_cast<ibPropertyEnumBase*>(m_frame->GetProperty(ibString(name)));
	}

	int EnumValue(const ibChar* name) const {
		const ibPropertyEnumBase* property = EnumProperty(name);
		return property != nullptr ? (int)property->GetValueAsInteger() : -1;
	}

	// Through the door the inspector, MCP and a script write through.
	bool SetEnum(const ibChar* name, int value) {
		return ibPropertyGate::SetValue(nullptr, EnumProperty(name), ibVariant(value));
	}
};

} // namespace

TEST(FormLayout, ALayoutIsBornAColumnStandingOutNotAtAll)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest layout;
	ASSERT_TRUE(layout.IsOk());
	EXPECT_EQ(layout.EnumValue(ibT("Grouping")), (int)ibLayoutGrouping_Vertical);
	EXPECT_EQ(layout.EnumValue(ibT("Accent")), (int)ibLayoutAccent_None);
	EXPECT_EQ(layout.m_frame->GetProperty(ibString(ibT("View"))), nullptr);     // what a layout was before them
	EXPECT_EQ(layout.m_frame->GetProperty(ibString(ibT("Orient"))), nullptr);
}

TEST(FormLayout, SavedAndLoadedKeepsItsGroupingAccentAndColumns)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest written;
	ASSERT_TRUE(written.IsOk());
	ASSERT_TRUE(written.SetEnum(ibT("Grouping"), ibLayoutGrouping_Grid));
	ASSERT_TRUE(written.SetEnum(ibT("Accent"), ibLayoutAccent_Strong));
	ibProperty* const cols = written.m_frame->GetProperty(ibString(ibT("Cols")));
	ASSERT_NE(cols, nullptr);
	ASSERT_TRUE(ibPropertyGate::SetValue(nullptr, cols, ibVariant(3)));

	ibDataNode node;
	ASSERT_TRUE(written.m_frame->WriteData(node));

	LayoutUnderTest read;
	ASSERT_TRUE(read.IsOk());
	ASSERT_TRUE(read.m_frame->ReadData(node));
	EXPECT_EQ(read.EnumValue(ibT("Grouping")), (int)ibLayoutGrouping_Grid);
	EXPECT_EQ(read.EnumValue(ibT("Accent")), (int)ibLayoutAccent_Strong);
	EXPECT_EQ(read.m_frame->GetProperty(ibString(ibT("Cols")))->GetValue().GetInteger(), 3);
}

// …a grid's columns are there for a column too: a change of grouping loses none of what the layout was given.
TEST(FormLayout, ItsPropertiesAreItsMembersWhateverItsGrouping)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest layout;
	ASSERT_TRUE(layout.IsOk());
	EXPECT_NE(layout.m_frame->FindProp(ibString(ibT("Title"))), ibNOT_FOUND);
	const long cols = layout.m_frame->FindProp(ibString(ibT("Cols")));
	ASSERT_NE(cols, ibNOT_FOUND);
	ibValue value;
	ASSERT_TRUE(layout.m_frame->GetPropVal(cols, value));
	EXPECT_EQ(value.GetInteger(), 2);
}

TEST(FormLayout, TakesAControlNotAPage)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest layout;
	ASSERT_TRUE(layout.IsOk());
	EXPECT_TRUE(layout.m_frame->FilterChild(g_controlFieldCLSID));
	EXPECT_TRUE(layout.m_frame->FilterChild(g_controlLayoutCLSID));
	EXPECT_FALSE(layout.m_frame->FilterChild(g_controlNotebookPageCLSID));
}

TEST(FormLayout, LaysOutAsItsGroupingSays)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const std::pair<ibLayoutGrouping, int> groupings[] = { { ibLayoutGrouping_Vertical, kHeight },
		{ ibLayoutGrouping_Horizontal, kWidth }, { ibLayoutGrouping_HorizontalWrap, kWidth }, { ibLayoutGrouping_Grid, 0 } };
	for (const auto& [grouping, orient] : groupings) {
		LayoutUnderTest layout;
		ASSERT_TRUE(layout.IsOk());
		ASSERT_TRUE(layout.SetEnum(ibT("Grouping"), grouping));
		EXPECT_EQ(static_cast<int>(layout.m_frame->GetOrient()), orient) << grouping;
	}
	// …a field lays out nothing
	LayoutUnderTest column;
	ASSERT_TRUE(column.IsOk());
	const ibValueFrame* const field = Put(column.m_frame, g_controlFieldCLSID);
	ASSERT_NE(field, nullptr);
	EXPECT_EQ(static_cast<int>(field->GetOrient()), 0);
}

TEST(FormLayout, ATableASheetAndTheirKinTakeTheRoomBothWays)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	const ibClassId kin[] = { g_controlTableBoxCLSID, g_controlGridBoxCLSID, g_controlTextBoxCLSID,
		control_to_clsid("CT_HTML"), control_to_clsid("CT_CHRB"), g_controlNotebookCLSID };
	for (const ibLayoutGrouping grouping : { ibLayoutGrouping_Vertical, ibLayoutGrouping_Horizontal }) {
		LayoutUnderTest holder;
		ASSERT_TRUE(holder.IsOk());
		ASSERT_TRUE(holder.SetEnum(ibT("Grouping"), grouping));
		for (const ibClassId clsid : kin) {
			const ibValueFrame* const control = Put(holder.m_frame, clsid);
			ASSERT_NE(control, nullptr) << clsid;
			EXPECT_EQ(Stretch(control), kBoth) << clsid << " in " << grouping;
		}
	}
}

TEST(FormLayout, AFieldAButtonAndATextKeepTheirOwnSize)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest column;
	ASSERT_TRUE(column.IsOk());
	for (const ibClassId clsid : { g_controlFieldCLSID, g_controlButtonCLSID, g_controlStaticCLSID }) {
		const ibValueFrame* const control = Put(column.m_frame, clsid);
		ASSERT_NE(control, nullptr) << clsid;
		EXPECT_EQ(Stretch(control), 0) << clsid;
	}
}

TEST(FormLayout, ALineTakesTheRoomAlongItsOwnDirection)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest column;
	ASSERT_TRUE(column.IsOk());
	ibValueFrame* const across = Put(column.m_frame, g_controlStaticCLSID);
	ibValueFrame* const down = Put(column.m_frame, g_controlStaticCLSID);
	ASSERT_TRUE(across != nullptr && down != nullptr);
	ASSERT_TRUE(Set(across, ibT("View"), ibVariant(static_cast<int>(ibStaticView_Line))));
	ASSERT_TRUE(Set(down, ibT("View"), ibVariant(static_cast<int>(ibStaticView_Line))));
	ASSERT_TRUE(Set(down, ibT("Orient"), ibVariant(static_cast<int>(ibOrientation_Vertical))));

	EXPECT_EQ(Stretch(across), kWidth);   // a line is born across
	EXPECT_EQ(Stretch(down), kHeight);
}

TEST(FormLayout, WhatAControlSaysIsWhatItTakesWhateverItsKind)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest column;
	ASSERT_TRUE(column.IsOk());
	ibValueFrame* const field = Put(column.m_frame, g_controlFieldCLSID);
	ibValueFrame* const table = Put(column.m_frame, g_controlTableBoxCLSID);
	ibValueFrame* const button = Put(column.m_frame, g_controlButtonCLSID);
	ASSERT_TRUE(field != nullptr && table != nullptr && button != nullptr);
	ASSERT_TRUE(Set(field, ibT("HorizontalStretch"), ibVariant(static_cast<int>(ibStretch_Yes))));
	ASSERT_TRUE(Set(table, ibT("VerticalStretch"), ibVariant(static_cast<int>(ibStretch_No))));
	ASSERT_TRUE(Set(button, ibT("HorizontalStretch"), ibVariant(static_cast<int>(ibStretch_Yes))));
	ASSERT_TRUE(Set(button, ibT("VerticalStretch"), ibVariant(static_cast<int>(ibStretch_Yes))));

	EXPECT_EQ(Stretch(field), kWidth);
	EXPECT_EQ(Stretch(table), kWidth);
	EXPECT_EQ(Stretch(button), kBoth);
}

TEST(FormLayout, FillsItsHolderAcrossAndAlongOnlyWhereWhatItHoldsDoes)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest form;
	ASSERT_TRUE(form.IsOk());
	ibValueFrame* const texts = PutLayout(form.m_frame, ibLayoutGrouping_Vertical);
	ibValueFrame* const box = PutLayout(form.m_frame, ibLayoutGrouping_Vertical);
	ASSERT_TRUE(texts != nullptr && box != nullptr);
	ASSERT_NE(Put(texts, g_controlStaticCLSID), nullptr);
	ASSERT_NE(Put(box, g_controlStaticCLSID), nullptr);
	ASSERT_NE(Put(box, g_controlTextBoxCLSID), nullptr);

	EXPECT_EQ(Stretch(texts), kWidth);   // across the form, none of its height
	EXPECT_EQ(Stretch(box), kBoth);      // …its text area takes the height there is
}

// A row of two columns of texts: each column fills the row across, which is no room the row takes down the form. Before
// (2026-12-03), each column answered with the height it fills in the row, and the form's box sizer gave the row a
// notebook's height, growing as buttons went on its page.
TEST(FormLayout, ARowOfColumnsTakesNoHeightOfTheForm)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest form;
	ASSERT_TRUE(form.IsOk());
	ibValueFrame* const row = PutLayout(form.m_frame, ibLayoutGrouping_Horizontal);
	ASSERT_NE(row, nullptr);
	ibValueFrame* const left = PutLayout(row, ibLayoutGrouping_Vertical);
	ibValueFrame* const right = PutLayout(row, ibLayoutGrouping_Vertical);
	ASSERT_TRUE(left != nullptr && right != nullptr);
	ASSERT_NE(Put(left, g_controlStaticCLSID), nullptr);
	ASSERT_NE(Put(right, g_controlStaticCLSID), nullptr);

	EXPECT_EQ(Stretch(left), kHeight);   // the row's height, across it
	EXPECT_EQ(Stretch(row), kWidth);
}

TEST(FormLayout, ARowTakesTheHeightThereIsWhereAControlInItDoes)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest form;
	ASSERT_TRUE(form.IsOk());
	ibValueFrame* const row = PutLayout(form.m_frame, ibLayoutGrouping_Horizontal);
	ASSERT_NE(row, nullptr);
	ibValueFrame* const left = PutLayout(row, ibLayoutGrouping_Vertical);
	ibValueFrame* const right = PutLayout(row, ibLayoutGrouping_Vertical);
	ASSERT_TRUE(left != nullptr && right != nullptr);
	ibValueFrame* const tall = Put(left, g_controlStaticCLSID);
	ASSERT_NE(tall, nullptr);
	ASSERT_TRUE(Set(tall, ibT("VerticalStretch"), ibVariant(static_cast<int>(ibStretch_Yes))));
	ASSERT_NE(Put(right, g_controlStaticCLSID), nullptr);

	EXPECT_EQ(Stretch(row), kBoth);
}

TEST(FormLayout, WhatIsHiddenOrBoundToNothingGivesALayoutNothing)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest form;
	ASSERT_TRUE(form.IsOk());
	ibValueFrame* const hidden = PutLayout(form.m_frame, ibLayoutGrouping_Vertical);
	ibValueFrame* const unbound = PutLayout(form.m_frame, ibLayoutGrouping_Vertical);
	ibValueFrame* const outer = PutLayout(form.m_frame, ibLayoutGrouping_Vertical);
	ASSERT_TRUE(hidden != nullptr && unbound != nullptr && outer != nullptr);
	ibValueFrame* const text = Put(hidden, g_controlTextBoxCLSID);
	ASSERT_NE(text, nullptr);
	ASSERT_TRUE(Set(text, ibT("Visible"), ibVariant(false)));
	ASSERT_NE(Put(unbound, g_controlTableBoxCLSID), nullptr);   // no source picked: never shown
	// …nor does a layout with nothing shown in it
	ibValueFrame* const inner = PutLayout(outer, ibLayoutGrouping_Vertical);
	ASSERT_NE(inner, nullptr);
	ibValueFrame* const innerText = Put(inner, g_controlTextBoxCLSID);
	ASSERT_NE(innerText, nullptr);
	ASSERT_TRUE(Set(innerText, ibT("Visible"), ibVariant(false)));

	EXPECT_EQ(Stretch(hidden), kWidth);
	EXPECT_EQ(Stretch(unbound), kWidth);
	EXPECT_EQ(Stretch(outer), kWidth);
}

// What stands beside another that takes the room both ways has a bar between the two (2026-12-28): a table, a layout with
// one in it - not a column of fields, which fills its row across and is no pane.
TEST(FormLayout, AShareIsWhatTakesTheRoomBothWaysHas)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest row;
	ASSERT_TRUE(row.IsOk());
	ASSERT_TRUE(row.SetEnum(ibT("Grouping"), ibLayoutGrouping_Horizontal));
	ibValueFrame* const fields = PutLayout(row.m_frame, ibLayoutGrouping_Vertical);
	ibValueFrame* const pane = PutLayout(row.m_frame, ibLayoutGrouping_Vertical);
	ASSERT_TRUE(fields != nullptr && pane != nullptr);
	ibValueFrame* const field = Put(fields, g_controlFieldCLSID);
	ibValueFrame* const text = Put(pane, g_controlTextBoxCLSID);
	ASSERT_TRUE(field != nullptr && text != nullptr);
	ASSERT_TRUE(Set(field, ibT("HorizontalStretch"), ibVariant(static_cast<int>(ibStretch_Yes))));

	EXPECT_EQ(field->GetSizerItem()->GetShare(), 0);
	EXPECT_EQ(fields->GetSizerItem()->GetShare(), 0);
	EXPECT_EQ(text->GetSizerItem()->GetShare(), ibProtocol::ibForm::ibState::kShareEven);   // even until the bar is moved
	EXPECT_EQ(pane->GetSizerItem()->GetShare(), ibProtocol::ibForm::ibState::kShareEven);

	// …moved, its own, which is written to every client and saved with the form
	ASSERT_TRUE(Set(pane, ibT("Share"), ibVariant(1500)));
	ibDataNode state;
	pane->OnUpdate(state, nullptr);
	EXPECT_EQ(state.GetValue<std::int32_t>(ibProtocol::ibForm::ibState::Share), 1500);
	ibDataNode saved;
	ASSERT_TRUE(pane->WriteData(saved));
	LayoutUnderTest loaded;
	ASSERT_TRUE(loaded.IsOk());
	ASSERT_TRUE(loaded.m_frame->ReadData(saved));
	EXPECT_EQ(loaded.m_frame->GetProperty(ibString(ibT("Share")))->GetValue().GetUInteger(), 1500u);
	ibDataNode none;
	fields->OnUpdate(none, nullptr);
	EXPECT_FALSE(none.Has(ibProtocol::ibForm::ibState::Share));
}

TEST(FormLayout, AGridsCellIsALayoutsBothWays)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	LayoutUnderTest grid;
	ASSERT_TRUE(grid.IsOk());
	ASSERT_TRUE(grid.SetEnum(ibT("Grouping"), ibLayoutGrouping_Grid));
	ibValueFrame* const cell = PutLayout(grid.m_frame, ibLayoutGrouping_Vertical);
	ASSERT_NE(cell, nullptr);
	ASSERT_NE(Put(cell, g_controlStaticCLSID), nullptr);

	EXPECT_EQ(Stretch(cell), kBoth);
}
