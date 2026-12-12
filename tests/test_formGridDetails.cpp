// =============================================================================
// OES Enterprise — a spreadsheet control's click: what its OnDetailProcessing hands the handler.
//
// A cell of a composed (or code-filled) sheet carries a details parameter, the value it was composed from. The click's
// handler is given that value as Details, beside the cell's row and column (#755). These pin:
//
//   * a cell with a details parameter gives the parameter's value;
//   * a cell with none, or a parameter the sheet holds no value for, gives Undefined;
//   * the event's parameters, in their order: Control, Row, Column, Details, StandardProcessing.
//
// DB-FREE AND UI-FREE: a sheet of its own; the control made by its own ctor, outside any form.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/init.h>

#include "backend/objCtor.h"                          // ibCtorAbstractType — the control made by its own ctor
#include "core/spreadsheet/spreadsheetObject.h"

#include "frmserver/visualView/ctrl/gridBox.h"        // g_controlGridBoxCLSID

TEST(FormGridDetails, ACellGivesTheValueItWasComposedFrom)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	ibSpreadsheetObject sheet;
	sheet.SetCellDetailsParameter(1, 2, ibT("Item"));
	sheet.SetParameter(ibT("Item"), ibVariant(ibString(ibT("Bolt M8"))));
	sheet.SetCellDetailsParameter(3, 0, ibT("Nothing"));   // a parameter with no value held

	ibVariant held;
	ASSERT_TRUE(sheet.GetCellDetails(1, 2, held));
	EXPECT_EQ(held.GetString(), ibString(ibT("Bolt M8")));
	EXPECT_FALSE(sheet.GetCellDetails(0, 0, held));   // a cell with none
	EXPECT_FALSE(sheet.GetCellDetails(3, 0, held));   // a parameter with no value held
}

TEST(FormGridDetails, TheHandlerIsGivenDetailsBeforeStandardProcessing)
{
	wxInitializer wxInit;
	if (!wxInit.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";

	ibCtorAbstractType* const ctor = ibValue::GetAvailableCtor(g_controlGridBoxCLSID);
	ASSERT_NE(ctor, nullptr);
	ibValue made = ctor->CreateObject();
	ibValueGridBox* const grid = dynamic_cast<ibValueGridBox*>(made.GetRef());
	ASSERT_NE(grid, nullptr);
	const ibEvent* const event = grid->GetEvent(ibString(ibT("OnDetailProcessing")));
	ASSERT_NE(event, nullptr);
	const std::vector<ibString> expected{ ibT("Control"), ibT("Row"), ibT("Column"), ibT("Details"), ibT("StandardProcessing") };
	EXPECT_EQ(event->GetArgs(), expected);
}
