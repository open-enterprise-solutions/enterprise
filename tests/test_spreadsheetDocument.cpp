////////////////////////////////////////////////////////////////////////////
//	Description : ibSpreadsheetObject — the SERVER-SIDE spreadsheet
//	              document. No window, no database, no wxApp: the document IS
//	              the result, and a view is a subscriber to it.
//
//	              What is pinned here: cells and their growth, document
//	              parameters and the two fill types that read them, drill-down,
//	              merge, freeze, print breaks, outline groups, the area verbs
//	              (Get / Put / Join) that templates are built from, and the
//	              notifier contract a renderer relies on.
//
//	⚠ THE CRT LEAK DUMP ON EXIT IS EXPECTED AND IS NOT A LEAK — every cell holds
//	  a wxFont and two wxColour members seeded from wxSystemSettings, and those
//	  are released by wxEntryCleanup, which a console test never runs. Diagnosed
//	  2026-08-18 down to a bare ibSpreadsheetDescription on the stack. See the
//	  same note in test_spreadsheetCompose.cpp.
////////////////////////////////////////////////////////////////////////////

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "core/zip/zip.h"   // ibZipReader - a workbook opened to see what is in it
#include "core/spreadsheet/spreadsheetObject.h"
#include "backend/compiler/value.h"   // ibValue — what a test puts into a parameter and reads back
#include "backend/backend_localization.h"
#include "backend/system/value/valueSpreadsheet.h"   // ibValueSpreadsheetDocument — the sheet as a script holds it

namespace {

// ⭐ A COMPUTED CELL IS TEXT. Until 2026-09-21 the parameter and template fills
// came back WRAPPED (`en = '42';`) and a caption came back as written, every
// language at once, so each test translated before comparing — and so did every
// reader, except the printout, which put the wrapped form on paper. The door now
// answers with the text; this helper reads a text written in every language the
// one way the platform reads it, for the tests about that form itself.
ibString Translated(const ibString& raw) {
	return ibBackendLocalization::GetTranslateGetRawLocText(raw);
}

std::shared_ptr<ibSpreadsheetObject> MakeDocument() {
	return std::make_shared<ibSpreadsheetObject>();
}

// A notifier that counts what it was told. The document's whole contract with a
// renderer is these calls, so a test asserts the CALLS rather than any drawing.
class ibCountingNotifier : public ibSpreadsheetNotifier {
public:
	int m_cleared = 0, m_values = 0, m_rowFreeze = -1, m_areasPut = 0;
	bool m_gridLines = true, m_headers = true;

	void ClearSpreadsheet() override { ++m_cleared; }
	void EnableEditing(bool) override {}
	void SetRowSize(int, int) override {}
	void SetColSize(int, int) override {}
	void SetRowFreeze(int row) override { m_rowFreeze = row; }
	void SetColFreeze(int) override {}
	void EnableGridLines(bool enable) override { m_gridLines = enable; }
	void EnableHeaders(bool enable) override { m_headers = enable; }
	void SetLangCode(const ibString&) override {}
	void SetCellBackgroundColour(int, int, const ibColour&) override {}
	void SetCellTextColour(int, int, const ibColour&) override {}
	void SetCellTextOrient(int, int, const int) override {}
	void SetCellFont(int, int, const ibFont&) override {}
	void SetCellAlignment(int, int, const int, const int) override {}
	void SetCellBorderLeft(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderRight(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderTop(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderBottom(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellSize(int, int, int, int) override {}
	void SetCellFitMode(int, int, ibSpreadsheetCellDescription::ibFitMode) override {}
	void SetCellReadOnly(int, int, bool) override {}
	void AddRowBrake(int) override {}
	void AddColBrake(int) override {}
	void DeleteRowBrake(int) override {}
	void DeleteColBrake(int) override {}
	void SetRowBrake(int) override {}
	void SetColBrake(int) override {}
	void SetCellFillType(int, int, ibSpreadsheetFillType) override {}
	void SetCellValue(int, int, const ibString&) override { ++m_values; }
	void SetParameter(const ibString&, const ibVariant&) override {}
	void PutArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override { ++m_areasPut; }
	void JoinArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override {}
};

} // namespace

// ---------------------------------------------------------------------------
//  Cells
// ---------------------------------------------------------------------------

// A fresh document is empty and has no extent — nothing is reserved up front.
TEST(SpreadsheetDocument, Fresh_IsEmpty)
{
	auto doc = MakeDocument();
	EXPECT_TRUE(doc->IsEmptyDocument());
	EXPECT_EQ(0, doc->GetNumberRows());
	EXPECT_EQ(0, doc->GetNumberCols());
}

// THE EXTENT FOLLOWS THE WRITES. Writing one far cell is what makes the document
// that big — there is no separate "resize" step to forget.
TEST(SpreadsheetDocument, Write_GrowsTheExtent)
{
	auto doc = MakeDocument();
	doc->SetCellValue(3, 2, wxT("x"));

	EXPECT_FALSE(doc->IsEmptyDocument());
	EXPECT_EQ(wxT("x"), doc->GetCellValue(3, 2));
	EXPECT_LE(4, doc->GetNumberRows());
	EXPECT_LE(3, doc->GetNumberCols());
}

// A cell nobody wrote reads as empty rather than as an error — the whole grid is
// sparse, and asking about a cell that was never touched is ordinary.
TEST(SpreadsheetDocument, UnwrittenCell_ReadsEmpty)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("x"));

	EXPECT_TRUE(doc->GetCellValue(5, 5).IsEmpty());
	EXPECT_TRUE(doc->IsEmptyCell(5, 5));
	EXPECT_FALSE(doc->IsEmptyCell(0, 0));
}

TEST(SpreadsheetDocument, Clear_EmptiesTheDocument)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("x"));
	doc->SetCellValue(1, 0, wxT("y"));

	doc->ClearSpreadsheet();

	EXPECT_TRUE(doc->IsEmptyDocument());
	EXPECT_TRUE(doc->GetCellValue(0, 0).IsEmpty());
}

// ---------------------------------------------------------------------------
//  Parameters — the document's own named values
// ---------------------------------------------------------------------------

TEST(SpreadsheetDocument, Parameter_RoundTrips)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Partner"), ibValue(ibT("Alpha")));

	ibVariant held;
	EXPECT_TRUE(doc->GetParameter(wxT("Partner"), held));
	EXPECT_EQ(wxT("Alpha"), ibValue(held).GetString());
}

// A MISSING PARAMETER ANSWERS FALSE, not an empty value that reads like a set one.
// Templates rely on the difference: an unknown token renders empty, and the caller
// still knows nobody supplied it.
TEST(SpreadsheetDocument, MissingParameter_AnswersFalse)
{
	auto doc = MakeDocument();
	ibVariant held;
	EXPECT_FALSE(doc->GetParameter(wxT("Nobody"), held));
}

// A NAME IS FOUND WITHOUT CASE — the rule this lookup always had when it walked every name with
// IsSameAs, kept now that it is a find in a map ordered by the same folding (ibCaseFoldLess).
TEST(SpreadsheetDocument, Parameter_IsFoundWithoutCase)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Partner"), ibValue(ibT("Alpha")));

	ibVariant held;
	EXPECT_TRUE(doc->GetParameter(wxT("PARTNER"), held));
	EXPECT_EQ(wxT("Alpha"), ibValue(held).GetString());
	EXPECT_TRUE(doc->GetParameter(wxT("partner"), held));
	EXPECT_EQ(wxT("Alpha"), ibValue(held).GetString());
}

// …and so ONE NAME IN TWO CASES IS ONE PARAMETER: the second write replaces the first rather than
// standing beside it, where a lookup would have found whichever came first.
TEST(SpreadsheetDocument, Parameter_SameNameInAnotherCase_IsTheSameParameter)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Partner"), ibValue(ibT("Alpha")));
	doc->SetParameter(wxT("PARTNER"), ibValue(ibT("Beta")));

	ibVariant held;
	EXPECT_TRUE(doc->GetParameter(wxT("Partner"), held));
	EXPECT_EQ(wxT("Beta"), ibValue(held).GetString());
}

// NAMES WRITTEN OUT OF ORDER ARE STILL FOUND — the write is hinted at the end for a writer that names
// its links in increasing order (a composed table), and a name that belongs elsewhere must still land
// where it belongs.
TEST(SpreadsheetDocument, Parameter_WrittenOutOfOrder_AllFound)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Link_00000002_0001"), ibValue(ibT("second")));
	doc->SetParameter(wxT("Link_00000001_0001"), ibValue(ibT("first")));
	doc->SetParameter(wxT("Link_00000003_0001"), ibValue(ibT("third")));

	EXPECT_EQ(wxT("first"),  ibValue(doc->GetParameter(wxT("Link_00000001_0001"))).GetString());
	EXPECT_EQ(wxT("second"), ibValue(doc->GetParameter(wxT("Link_00000002_0001"))).GetString());
	EXPECT_EQ(wxT("third"),  ibValue(doc->GetParameter(wxT("Link_00000003_0001"))).GetString());
}

// FILL TYPE "PARAMETER": the cell's whole text IS the parameter name.
TEST(SpreadsheetDocument, FillTypeParameter_ResolvesWholeText)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Total"), ibValue(ibT("42")));

	EXPECT_EQ(wxT("42"), doc->ComputeStringValueFromParameters(
		wxT("Total"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter));
	// Nobody supplied it -> empty, never the name itself: a report showing the word
	// "Total" where a number belongs is worse than a blank.
	EXPECT_TRUE(doc->ComputeStringValueFromParameters(
		wxT("Missing"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter).IsEmpty());
}

// FILL TYPE "TEMPLATE": [tokens] inside running text are replaced in place.
TEST(SpreadsheetDocument, FillTypeTemplate_ReplacesBracketedTokens)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Name"), ibValue(ibT("Alpha")));
	doc->SetParameter(wxT("Sum"), ibValue(ibT("10")));

	// A template typed plainly is its own text — it used to translate to NOTHING, and
	// the cell came out blank.
	EXPECT_EQ(wxT("Alpha owes 10"), doc->ComputeStringValueFromParameters(
		wxT("[Name] owes [Sum]"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate));

	// …and one written in every language is filled in the language asked for.
	EXPECT_EQ(wxT("Alpha borhuie 10"), doc->ComputeStringValueFromParameters(
		wxT("en = '[Name] owes [Sum]'; uk = '[Name] borhuie [Sum]';"),
		ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate, wxT("uk")));
}

// #485: the scan for the next [Hole] used to resume at an index computed against the
// PRE-replacement text. A value much shorter than its own bracketed name ("Alpha LLC", 9
// characters, for "[OrganizationDescription]", 25) left that index pointing past the real second
// hole - sometimes into the middle of it - so the second hole was read as literal text instead of
// being substituted, though nothing about it (on its own) was unusual.
TEST(SpreadsheetDocument, FillTypeTemplate_AMuchShorterFirstValue_StillLetsTheSecondHoleSubstitute)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("OrganizationDescription"), ibValue(ibT("Alpha LLC")));
	doc->SetParameter(wxT("OrganizationINN"), ibValue(ibT("7809876543")));

	EXPECT_EQ(wxT("Supplier: Alpha LLC, Tax ID 7809876543"), doc->ComputeStringValueFromParameters(
		wxT("Supplier: [OrganizationDescription], Tax ID [OrganizationINN]"),
		ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate));
}

// ⭐ A CAPTION IS READ IN THE LANGUAGE ASKED FOR, and a language it was not written in reads as the
// first one written — not as the stored form, and not as nothing. This is the answer the printout
// gets: before 2026-09-21 a caption came back exactly as written and was printed so.
TEST(SpreadsheetDocument, FillTypeText_ACaptionIsReadInOneLanguage)
{
	auto doc = MakeDocument();
	const ibString caption = wxT("en = 'Invoice'; uk = 'Rakhunok';");

	EXPECT_EQ(wxT("Rakhunok"), doc->ComputeStringValueFromParameters(
		caption, ibSpreadsheetFillType::ibSpreadsheetFillType_StrText, wxT("uk")));
	EXPECT_EQ(wxT("Rakhunok"), doc->ComputeStringValueFromParameters(
		wxT("uk = 'Rakhunok';"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrText, wxT("de")));

	// The document's own language is what it is read in when none is named.
	doc->SetLangCode(wxT("uk"));
	EXPECT_EQ(wxT("Rakhunok"), doc->ComputeStringValueFromParameters(
		caption, ibSpreadsheetFillType::ibSpreadsheetFillType_StrText));
}

// A PARAMETER'S VALUE WRITTEN IN EVERY LANGUAGE is read in the document's — the same reading as a
// caption, so a value never lands on the sheet in its stored form.
TEST(SpreadsheetDocument, FillTypeParameter_AValueInEveryLanguageIsReadInOne)
{
	auto doc = MakeDocument();
	doc->SetLangCode(wxT("uk"));
	doc->SetParameter(wxT("Title"), ibValue(ibT("en = 'Total'; uk = 'Razom';")));

	EXPECT_EQ(wxT("Razom"), doc->ComputeStringValueFromParameters(
		wxT("Title"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter));
}

// ⭐ AN APOSTROPHE SURVIVES THE ENVELOPE. A computed cell travels as `en = '...';`, and the quote
// that closes the text used to swallow every apostrophe inside it: a surname like O'Brien — and
// every Ukrainian one written with an apostrophe — printed without it (2026-09-10). The writer
// doubles it, the reader reads a doubled quote back as one.
TEST(SpreadsheetDocument, FillTypeParameter_KeepsAnApostrophe)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Name"), ibValue(ibT("O'Brien")));

	EXPECT_EQ(wxT("O'Brien"), doc->ComputeStringValueFromParameters(
		wxT("Name"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter));
	EXPECT_EQ(wxT("the document's movements"), Translated(wxT("en = 'the document''s movements';")));
}

// ⭐ THE LAST LANGUAGE MAY END WITH THE STRING. `;` separates languages; written without one after
// the last, the text was not recognised at all and a tab title read "en = 'June'; ru = ..." in full
// (the payroll demo, 2026-09-10).
//
// ⚠ ASKED IN A LANGUAGE NAMED HERE, not the machine's. What is under test is the FORM, and read in the
// language in force the answer was the machine's: on a Russian one this came back "Iyun" and was the one
// red test of a full run (2026-09-26).
TEST(SpreadsheetDocument, LocalisedText_WithoutTheLastSemicolon)
{
	EXPECT_TRUE(ibLocalization::IsLocalizationString(wxT("en = 'June'; ru = 'Iyun'")));
	EXPECT_EQ(wxT("June"), ibLocalization::GetTranslateGetRawLocText(wxT("en"), wxT("en = 'June'; ru = 'Iyun'")));
	EXPECT_EQ(wxT("Iyun"), ibLocalization::GetTranslateGetRawLocText(wxT("ru"), wxT("en = 'June'; ru = 'Iyun'")));   // the last one is found
	EXPECT_EQ(wxT("June"), ibLocalization::GetTranslateGetRawLocText(wxT("en"), wxT("ru = 'Iyun'; en = 'June'")));   // …whichever it is
	EXPECT_FALSE(ibLocalization::IsLocalizationString(wxT("June")));
	EXPECT_TRUE(ibLocalization::IsLocalizationString(wxT("en = '';")));
	EXPECT_FALSE(ibLocalization::IsLocalizationString(wxT("NFD=2;"))) << "a format: its value is in no quotes";
}

// An unknown token disappears rather than staying on the page as `[Whoever]`.
TEST(SpreadsheetDocument, FillTypeTemplate_UnknownTokenRendersEmpty)
{
	auto doc = MakeDocument();
	const ibString out = doc->ComputeStringValueFromParameters(
		wxT("[Whoever]"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate);
	EXPECT_FALSE(out.Contains(wxT("Whoever")));
}

// Plain text is returned untouched — a caption is read, never filled.
TEST(SpreadsheetDocument, FillTypeText_IsLeftAlone)
{
	auto doc = MakeDocument();
	doc->SetParameter(wxT("Name"), ibValue(ibT("Alpha")));
	EXPECT_EQ(wxT("[Name]"), doc->ComputeStringValueFromParameters(
		wxT("[Name]"), ibSpreadsheetFillType::ibSpreadsheetFillType_StrText));
}

// ---------------------------------------------------------------------------
//  Drill-down, merge, freeze, breaks, sizes
// ---------------------------------------------------------------------------

TEST(SpreadsheetDocument, DetailsParameter_RoundTrips)
{
	auto doc = MakeDocument();
	doc->SetCellValue(1, 1, wxT("Alpha"));
	doc->SetCellDetailsParameter(1, 1, wxT("Cell_1_1"));

	ibString name;
	doc->GetCellDetailsParameter(1, 1, name);
	EXPECT_EQ(wxT("Cell_1_1"), name);
}

TEST(SpreadsheetDocument, CellSize_MergesAcrossColumns)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Title"));
	doc->SetCellSize(0, 0, 1, 3);

	int rows = 0, cols = 0;
	doc->GetCellSize(0, 0, &rows, &cols);
	EXPECT_EQ(1, rows);
	EXPECT_EQ(3, cols);
}

TEST(SpreadsheetDocument, Freeze_IsRememberedPerAxis)
{
	auto doc = MakeDocument();
	doc->SetRowFreeze(2);
	doc->SetColFreeze(1);

	EXPECT_EQ(2, doc->GetRowFreeze());
	EXPECT_EQ(1, doc->GetColFreeze());
}

TEST(SpreadsheetDocument, RowBreak_AddedAndRemoved)
{
	auto doc = MakeDocument();
	doc->SetCellValue(5, 0, wxT("x"));
	doc->AddRowBrake(3);

	EXPECT_TRUE(doc->IsRowBrake(3));
	EXPECT_LE(3, doc->GetMaxRowBrake());

	doc->DeleteRowBrake(3);
	EXPECT_FALSE(doc->IsRowBrake(3));
}

// REGRESSION (2026-08-18). Deleting a break that is not there used to run
// `erase(std::remove(…))` — half the idiom — which erases end() on a miss, i.e.
// undefined behaviour. The verb has to be a no-op instead.
TEST(SpreadsheetDocument, DeletingAMissingBreak_IsANoOp)
{
	auto doc = MakeDocument();
	doc->SetCellValue(5, 0, wxT("x"));
	doc->AddRowBrake(3);

	doc->DeleteRowBrake(999);   // never added
	doc->DeleteColBrake(999);

	EXPECT_TRUE(doc->IsRowBrake(3));   // the real one survived
	doc->DeleteRowBrake(3);
	doc->DeleteRowBrake(3);            // …and deleting it twice is a no-op too
	EXPECT_FALSE(doc->IsRowBrake(3));
}

// REGRESSION (2026-08-18). Same defect on the index accessors: the bound was
// `idx > size()`, so asking for the one-past-the-end index handed back a pointer
// into nothing instead of null. Seven accessors carried it.
TEST(SpreadsheetDocument, IndexAccessors_RefusePastTheEnd)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("x"));
	doc->AddRowBrake(1);

	const ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	EXPECT_NE(nullptr, desc.GetCellByIdx(0));
	EXPECT_EQ(nullptr, desc.GetCellByIdx((size_t)desc.GetCellCount()));
	EXPECT_EQ(nullptr, desc.GetRowAreaByIdx(99));
	EXPECT_EQ(nullptr, desc.GetRowSizeByIdx(99));
}

TEST(SpreadsheetDocument, RowAndColSize_RoundTrip)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("x"));
	doc->SetRowSize(0, 40);
	doc->SetColSize(0, 120);

	EXPECT_EQ(40, doc->GetRowSize(0));
	EXPECT_EQ(120, doc->GetColSize(0));
}

// Sizes are found through an index by address (see spreadsheetDescription.h) while the vector
// keeps them in insertion order. This pins the two staying in step: setting the same line twice
// must REPLACE, not append, and reading by position must still see what was written.
TEST(SpreadsheetDocument, RowAndColSize_SetTwiceReplacesRatherThanAppends)
{
	auto doc = MakeDocument();

	doc->SetRowSize(5, 40);
	doc->SetRowSize(2, 30);
	doc->SetRowSize(5, 60);          // the same line again — must not become a second entry

	doc->SetColSize(3, 120);
	doc->SetColSize(3, 90);

	const ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	EXPECT_EQ(2, desc.GetSizeNumberRows());
	EXPECT_EQ(1, desc.GetSizeNumberCols());

	EXPECT_EQ(60, doc->GetRowSize(5));
	EXPECT_EQ(30, doc->GetRowSize(2));
	EXPECT_EQ(90, doc->GetColSize(3));

	// Insertion order, which the serializer reads by position: row 5 was declared first.
	ASSERT_NE(nullptr, desc.GetRowSizeByIdx(0));
	ASSERT_NE(nullptr, desc.GetRowSizeByIdx(1));
	EXPECT_EQ(5u, desc.GetRowSizeByIdx(0)->m_row);
	EXPECT_EQ(60u, desc.GetRowSizeByIdx(0)->m_height);
	EXPECT_EQ(2u, desc.GetRowSizeByIdx(1)->m_row);

	// A line nobody declared answers the default rather than the neighbour's size.
	EXPECT_NE(60, doc->GetRowSize(4));
}

// AUTOMATIC ROW HEIGHT (2026-09-22): a row without a height of its own follows its text, and giving it
// one by hand is what switches that off — so "has a height" and "back to automatic" have to be exact,
// and removing one entry must leave the others findable where the serializer reads them.
TEST(SpreadsheetDocument, RowSize_ResetGivesTheRowBackItsAutomaticHeight)
{
	auto doc = MakeDocument();
	doc->SetRowSize(5, 40);
	doc->SetRowSize(2, 30);
	doc->SetRowSize(7, 50);

	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	EXPECT_TRUE(desc.HasRowSize(2));
	EXPECT_FALSE(desc.HasRowSize(3));

	desc.ResetRowSize(2);
	desc.ResetRowSize(3);   // a row that has no height of its own: nothing to do

	EXPECT_FALSE(desc.HasRowSize(2));
	EXPECT_EQ(s_defaultRowHeight, doc->GetRowSize(2));
	EXPECT_EQ(2, desc.GetSizeNumberRows());
	EXPECT_EQ(40, doc->GetRowSize(5));
	EXPECT_EQ(50, doc->GetRowSize(7));

	// …and the one after the removed entry moved down in the order the serializer reads.
	ASSERT_NE(nullptr, desc.GetRowSizeByIdx(1));
	EXPECT_EQ(7u, desc.GetRowSizeByIdx(1)->m_row);

	doc->SetRowSize(7, 55);   // still found through the index after the move
	EXPECT_EQ(55, doc->GetRowSize(7));
	EXPECT_EQ(2, desc.GetSizeNumberRows());
}

// An area put into a document takes a height only where its row has one. Copying GetRowSize's answer
// for every row wrote the default down as a height of its own, and every line of a composed report came
// out fixed — automatic height gone before anything was shown.
// THE FORMAT OF A TEMPLATE CELL (#730): how a value filled into the cell is written - the number of
// decimals, a date pattern - is the cell's own, in the language of Format(). Before it, a report had to
// format every value in the script before handing it to the area.
TEST(SpreadsheetDocument, CellFormat_WritesTheParameterAsTheCellAsks)
{
	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("Price"));
	area->SetCellFillType(0, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	area->SetCellFormat(0, 0, wxT("NFD=2; NDS=."));
	area->SetParameter(wxT("Price"), ibValue(8.33333));

	EXPECT_EQ(wxT("NFD=2; NDS=."), area->GetCellFormat(0, 0));
	const ibSpreadsheetCellDescription* cell = area->GetSpreadsheetDesc().GetCell(0, 0);
	ASSERT_NE(nullptr, cell);
	EXPECT_EQ(wxT("8.33"), area->ComputeStringValueFromParameters(*cell));

	// The cell that takes the value without a format writes it whole, as before.
	area->SetCellFormat(0, 0, ibString());
	EXPECT_EQ(wxT("8.33333"), area->ComputeStringValueFromParameters(*cell));
}

TEST(SpreadsheetDocument, CellFormat_WritesEveryValueOfATemplate)
{
	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("[Count] x [Price]"));
	area->SetCellFillType(0, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate);
	area->SetCellFormat(0, 0, wxT("NFD=2; NDS=."));
	area->SetParameter(wxT("Count"), ibValue(3.0));
	area->SetParameter(wxT("Price"), ibValue(8.33333));

	const ibSpreadsheetCellDescription* cell = area->GetSpreadsheetDesc().GetCell(0, 0);
	ASSERT_NE(nullptr, cell);
	EXPECT_EQ(wxT("3.00 x 8.33"), area->ComputeStringValueFromParameters(*cell));
}

TEST(SpreadsheetDocument, CellFormat_LandsWithTheArea)
{
	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("Price"));
	area->SetCellFillType(0, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	area->SetCellFormat(0, 0, wxT("NFD=2; NDS=."));
	area->SetParameter(wxT("Price"), ibValue(8.33333));
	// Text is written as typed: a format is for values, and the cell holds none.
	area->SetCellValue(0, 1, wxT("12.5"));
	area->SetCellFormat(0, 1, wxT("NFD=2; NDS=."));

	auto doc = MakeDocument();
	doc->PutArea(area);
	EXPECT_EQ(wxT("8.33"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("12.5"), doc->GetCellValue(0, 1));

	doc->JoinArea(area);
	EXPECT_EQ(wxT("8.33"), doc->GetCellValue(0, 2));
}

// The clipboard and the template's stored bytes keep the format as well as the node form does.
TEST(SpreadsheetDocument, CellFormat_TheBytesFormKeepsIt)
{
	ibSpreadsheetDescription source;
	source.SetCellValue(0, 0, wxT("Price"));
	source.SetCellFormat(0, 0, wxT("NFD=2"));
	source.SetCellValue(1, 0, wxT("plain"));

	ibWriterMemory writer;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::SaveData(writer, source));
	ibReaderMemory reader(writer.buffer());
	ibSpreadsheetDescription read;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::LoadData(reader, read));
	EXPECT_EQ(wxT("NFD=2"), read.GetCellFormat(0, 0));
	EXPECT_TRUE(read.GetCellFormat(1, 0).IsEmpty());
	EXPECT_TRUE(read == source);
}

TEST(SpreadsheetDocument, PutArea_CarriesOnlyTheHeightsThatWereSet)
{
	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("caption"));
	area->SetCellValue(1, 0, wxT("line"));
	area->SetRowSize(0, 40);

	auto doc = MakeDocument();
	doc->PutArea(area);
	doc->PutArea(area);

	const ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	EXPECT_TRUE(desc.HasRowSize(0));
	EXPECT_FALSE(desc.HasRowSize(1));
	EXPECT_TRUE(desc.HasRowSize(2));
	EXPECT_FALSE(desc.HasRowSize(3));
	EXPECT_EQ(40, doc->GetRowSize(2));
}

// A PAGE STARTS AT ITS BREAK, and the list's maximum is the sheet's end (2026-11-26). A script's PutHorizontalPageBreak
// stands the end on the row the next area starts at, and the next put keeps a break there as it moves the end on.
// Added as a break beside the end, it was the maximum: the next area's end was written over it, and the end it had
// been stood beside stayed in the list as a break a row early.
TEST(SpreadsheetDocument, PutArea_KeepsThePageBreakAskedWhereItStarts)
{
	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("caption"));
	area->SetCellValue(1, 0, wxT("line"));

	auto doc = MakeDocument();
	doc->PutArea(area);
	doc->SetRowBrake(doc->GetNumberRows());   // PutHorizontalPageBreak
	doc->PutArea(area);

	EXPECT_TRUE(doc->IsRowBrake(2));      // the second page starts at the second area
	EXPECT_FALSE(doc->IsRowBrake(1));     // the first area's end is not left behind as a break
	EXPECT_EQ(3, doc->GetMaxRowBrake());  // the sheet ends at the second area's last row
	EXPECT_EQ(2, doc->GetSpreadsheetDesc().GetBrakeNumberRows());
}

// ---------------------------------------------------------------------------
//  Across selection — a rule of drawing: the run is GetCellAcrossCols, the cells stay the sheet's own
// ---------------------------------------------------------------------------

namespace {

// A row's piece: `count` cells aligned across selection, `text` written in the one at `at` (none: -1).
std::shared_ptr<ibSpreadsheetObject> SelectionPiece(int count, int at = -1, const ibString& text = ibString())
{
	auto piece = MakeDocument();
	for (int col = 0; col < count; col++) {
		piece->SetCellValue(0, col, col == at ? text : ibString());
		piece->GetSpreadsheetDesc().SetCellAcrossSelection(0, col);
	}
	return piece;
}

// …how many columns the cell at (row, col) goes across.
int SpanCols(const std::shared_ptr<ibSpreadsheetObject>& doc, int row, int col)
{
	int rows = 0, cols = 0;
	doc->GetCellSize(row, col, &rows, &cols);
	return cols;
}

// …and how many after it its text is laid across, to the sheet's end.
int RunCols(const std::shared_ptr<ibSpreadsheetObject>& doc, int row, int col)
{
	return doc->GetSpreadsheetDesc().GetCellAcrossCols(row, col, doc->GetNumberCols());
}

using ibTextWidth = std::function<int(int row, int col)>;

// …how many after it its text runs on over, before `toCol`.
int ColsRight(const std::shared_ptr<ibSpreadsheetObject>& doc, int row, int col, int toCol, const ibTextWidth& textWidth = nullptr)
{
	int cols = 0;
	doc->GetCellOverflowCols(row, col, 0, toCol, nullptr, &cols, textWidth);
	return cols;
}

// …and how many before it, from `fromCol` on.
int ColsLeft(const std::shared_ptr<ibSpreadsheetObject>& doc, int row, int col, int fromCol, const ibTextWidth& textWidth = nullptr)
{
	int cols = 0;
	doc->GetCellOverflowCols(row, col, fromCol, doc->GetNumberCols(), &cols, nullptr, textWidth);
	return cols;
}

// A text at (0, col) aligned as it says, in a sheet of `cols` columns.
std::shared_ptr<ibSpreadsheetObject> AlignedText(int col, int cols, ibSpreadsheetAlignmentHorz align)
{
	auto doc = MakeDocument();
	doc->SetCellValue(1, cols - 1, ibT("100"));
	doc->SetCellValue(0, col, ibT("Aligned"));
	doc->SetCellAlignment(0, col, align, ibAlignmentVert_Top);
	return doc;
}

} // namespace

// ⭐ THE RUN IS THE WHOLE ROW'S, and drawn, not merged. A print puts a heading's first columns, then joins the optional
// ones and the last ones beside them; the heading is written in the first piece's narrow column and centred over all
// of them — the row put has the run, its cells as they were put.
TEST(SpreadsheetDocument, GetCellAcrossCols_ARowJoinedFromPiecesRunsOverItsSelection)
{
	auto first = MakeDocument();
	first->SetCellValue(0, 0, ibT(""));                       // not aligned across selection: not in the run
	first->SetCellValue(0, 1, ibT("Service station"));
	first->SetCellAlignment(0, 1, ibAlignmentHorz_Center, ibAlignmentVert_Top);
	first->GetSpreadsheetDesc().SetCellAcrossSelection(0, 1);

	auto row = MakeDocument();
	row->PutArea(first);
	row->JoinArea(SelectionPiece(2));
	row->JoinArea(SelectionPiece(3));

	auto doc = MakeDocument();
	doc->PutArea(row);

	EXPECT_EQ(5, RunCols(doc, 0, 1));
	EXPECT_EQ(1, SpanCols(doc, 0, 1));                  // drawn across, not merged
	EXPECT_EQ(ibT("Service station"), doc->GetCellValue(0, 1));
	EXPECT_EQ(ibAlignmentHorz_Center, doc->GetSpreadsheetDesc().GetCell(0, 1)->m_style->m_alignHorz);
	EXPECT_TRUE(doc->GetSpreadsheetDesc().IsCellAcrossSelection(0, 6));
	EXPECT_EQ(0, RunCols(doc, 0, 0));
}

// The run goes after the text, to the first cell that holds one or does not say so: a text in the middle has the
// cells after it, and an empty cell before it has no run.
TEST(SpreadsheetDocument, GetCellAcrossCols_TheRunGoesAfterTheTextToTheNextOne)
{
	auto doc = MakeDocument();
	doc->PutArea(SelectionPiece(5, 2, ibT("Title")));
	EXPECT_EQ(2, RunCols(doc, 0, 2));
	EXPECT_EQ(0, RunCols(doc, 0, 0));

	auto two = SelectionPiece(7, 0, ibT("Left"));
	two->SetCellValue(0, 5, ibT("Right"));
	EXPECT_EQ(4, RunCols(two, 0, 0));                   // up to the second text
	EXPECT_EQ(1, RunCols(two, 0, 5));
}

// ⭐ WHATEVER ITS ALIGNMENT AND ITS FIT, its run is its own (Excel's Center Across Selection); a flagged cell with
// none is an ordinary one.
TEST(SpreadsheetDocument, GetCellAcrossCols_ARunWhateverTheAlignmentAndAFlaggedCellAloneIsOrdinary)
{
	auto run = SelectionPiece(4, 0, ibT("Total"));
	run->SetCellAlignment(0, 0, ibAlignmentHorz_Right, ibAlignmentVert_Top);
	run->SetCellFitMode(0, 0, ibSpreadsheetCellDescription::Mode_Clip);
	EXPECT_EQ(3, RunCols(run, 0, 0));

	auto alone = SelectionPiece(1, 0, ibT("Alone"));
	alone->SetCellValue(0, 3, ibString());              // empty columns after it, not across selection
	alone->SetCellAlignment(0, 0, ibAlignmentHorz_Center, ibAlignmentVert_Top);
	EXPECT_EQ(0, RunCols(alone, 0, 0));
}

// …and its lines break at the run's width where its row follows its text: left aligned over an empty cell, an
// ordinary cell runs on and does not break.
TEST(SpreadsheetDocument, IsCellWrapped_ACellAcrossSelectionBreaksAtItsRun)
{
	auto doc = SelectionPiece(3, 0, ibT("Heading"));
	EXPECT_TRUE(doc->IsCellWrapped(0, 0));

	doc->GetSpreadsheetDesc().SetCellAcrossSelection(0, 0, false);
	EXPECT_FALSE(doc->IsCellWrapped(0, 0));
}

// ⭐ PUT, A RUN STAYS THE CELLS IT WAS: nothing is merged, the flag goes with every cell, and the area keeps what its
// author wrote.
TEST(SpreadsheetDocument, PutArea_LeavesTheCellsOfARunAsTheyAre)
{
	auto piece = SelectionPiece(4, 0, ibT("Heading"));

	auto doc = MakeDocument();
	doc->PutArea(piece);

	for (int col = 0; col < 4; col++) {
		EXPECT_EQ(1, SpanCols(doc, 0, col));
		EXPECT_TRUE(doc->GetSpreadsheetDesc().IsCellAcrossSelection(0, col));
	}
	EXPECT_EQ(3, RunCols(doc, 0, 0));
	EXPECT_EQ(3, RunCols(piece, 0, 0));
}

// ONE VERB PLACES A PAGE (Max, 2026-11-26: "that is not obvious"). On a sheet with no breaks the first one added
// became the sheet's end and started no page, so every caller stood the end itself first. AddRowBrake does it now;
// and a break is there or not: added twice — the grid hands back the one the document told it — it is one.
TEST(SpreadsheetDocument, AddRowBrake_StandsTheSheetsEndFirst)
{
	auto doc = MakeDocument();
	doc->SetCellValue(5, 0, wxT("x"));
	doc->AddRowBrake(3);
	doc->AddRowBrake(3);

	EXPECT_TRUE(doc->IsRowBrake(3));
	EXPECT_EQ(5, doc->GetMaxRowBrake());   // the end, on the last row
	EXPECT_EQ(2, doc->GetSpreadsheetDesc().GetBrakeNumberRows());
	doc->DeleteRowBrake(3);
	EXPECT_FALSE(doc->IsRowBrake(3));
	EXPECT_EQ(5, doc->GetMaxRowBrake());
}

// THE AUTOMATIC PLACEMENT (2026-11-26): a text runs on over the empty cells beside it, and where it has no room to,
// breaks into lines in a row of automatic height — a report's column takes a long name onto a second line. One answer
// for the grid, the printout, the PDF and the row's height, so each case is pinned here.
TEST(SpreadsheetDocument, IsCellWrapped_AutoRunsOnOverAnEmptyCellAfterIt)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than its column"));

	EXPECT_FALSE(doc->IsCellWrapped(0, 0));
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoBreaksWhereTheCellAfterItIsTaken)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than its column"));
	doc->SetCellValue(0, 1, wxT("100"));

	EXPECT_TRUE(doc->IsCellWrapped(0, 0));
	EXPECT_FALSE(doc->IsCellWrapped(0, 1));   // nothing after it
}

// Centred it runs both ways, and to the right back over the cells before it: in the first column there are none.
TEST(SpreadsheetDocument, IsCellWrapped_AutoCentredInTheFirstColumnBreaks)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Centred"));
	doc->SetCellAlignment(0, 0, ibAlignmentHorz_Center, ibAlignmentVert_Top);

	EXPECT_TRUE(doc->IsCellWrapped(0, 0));
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoAlignedRightRunsOnOverAnEmptyCellBeforeIt)
{
	auto doc = AlignedText(2, 4, ibAlignmentHorz_Right);
	EXPECT_FALSE(doc->IsCellWrapped(0, 2));

	doc->SetCellValue(0, 3, wxT("100"));      // after it: not where it runs
	EXPECT_FALSE(doc->IsCellWrapped(0, 2));
	doc->SetCellValue(0, 1, wxT("100"));
	EXPECT_TRUE(doc->IsCellWrapped(0, 2));
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoCentredBreaksWithEitherCellBesideItTaken)
{
	auto before = AlignedText(2, 5, ibAlignmentHorz_Center);
	EXPECT_FALSE(before->IsCellWrapped(0, 2));
	before->SetCellValue(0, 1, wxT("100"));
	EXPECT_TRUE(before->IsCellWrapped(0, 2));

	auto after = AlignedText(2, 5, ibAlignmentHorz_Center);
	after->SetCellValue(0, 3, wxT("100"));
	EXPECT_TRUE(after->IsCellWrapped(0, 2));
}

// The first column is the sheet's end for a text that runs back; stopped sooner by a column taken, it is cut there.
TEST(SpreadsheetDocument, IsCellWrapped_AutoStillWiderAtTheFirstColumnBreaks)
{
	auto doc = AlignedText(2, 4, ibAlignmentHorz_Right);
	const int room = doc->GetColSize(0) + doc->GetColSize(1) + doc->GetColSize(2);
	EXPECT_FALSE(doc->IsCellWrapped(0, 2, [&](int, int) { return room; }));
	EXPECT_TRUE(doc->IsCellWrapped(0, 2, [&](int, int) { return room + 1; }));

	doc->SetCellValue(0, 0, wxT("1"));
	EXPECT_FALSE(doc->IsCellWrapped(0, 2, [&](int, int col) { return col == 2 ? 100000 : 1; }));
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoInARowOfItsOwnHeightIsCut)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than its column"));
	doc->SetCellValue(0, 1, wxT("100"));
	doc->SetRowSize(0, 15);

	EXPECT_FALSE(doc->IsCellWrapped(0, 0));
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoOverSeveralRowsOrOnItsSideDoesNotBreak)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A block over two rows"));
	doc->SetCellSize(0, 0, 2, 1);
	doc->SetCellValue(0, 1, wxT("100"));
	doc->SetCellValue(3, 0, wxT("On its side"));
	doc->SetCellTextOrient(3, 0, ibOrient_Vertical);
	doc->SetCellValue(3, 1, wxT("100"));

	EXPECT_FALSE(doc->IsCellWrapped(0, 0));
	EXPECT_FALSE(doc->IsCellWrapped(3, 0));
}

TEST(SpreadsheetDocument, IsCellWrapped_TheCellAfterABlockIsTheOneAfterItsLastColumn)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Across two columns"));
	doc->SetCellSize(0, 0, 1, 2);
	doc->SetCellValue(0, 2, wxT("100"));

	EXPECT_TRUE(doc->IsCellWrapped(0, 0));
}

// The cell after it lies in a block from a row above: the block's owner says whether it is empty, as the grid asks it.
TEST(SpreadsheetDocument, IsCellWrapped_TheCellAfterItInABlockIsAnsweredByTheBlocksOwner)
{
	auto doc = MakeDocument();
	doc->SetCellSize(0, 1, 2, 1);
	doc->SetCellValue(1, 0, wxT("A name beside an empty block"));
	EXPECT_FALSE(doc->IsCellWrapped(1, 0));

	doc->SetCellValue(0, 1, wxT("Taken"));
	EXPECT_TRUE(doc->IsCellWrapped(1, 0));
}

TEST(SpreadsheetDocument, IsCellWrapped_WrapAlwaysAndClipNever)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Wrapped"));
	doc->SetCellFitMode(0, 0, ibSpreadsheetCellDescription::Mode_Wrap);
	doc->SetRowSize(0, 15);
	doc->SetCellValue(1, 0, wxT("Clipped"));
	doc->SetCellFitMode(1, 0, ibSpreadsheetCellDescription::Mode_Clip);
	doc->SetCellValue(1, 1, wxT("100"));

	EXPECT_TRUE(doc->IsCellWrapped(0, 0));
	EXPECT_FALSE(doc->IsCellWrapped(1, 0));
}

// …AND AT THE SHEET'S END (2026-11-26): Auto that runs on to it and is still wider than the room there breaks — there
// is no paper past the last column. The width is the caller's to measure, and it is asked only of a text that gets there.
TEST(SpreadsheetDocument, IsCellWrapped_AutoStillWiderAtTheSheetsEndBreaks)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than the sheet"));
	doc->SetCellValue(1, 2, wxT("100"));   // the sheet is three columns wide
	const int room = doc->GetColSize(0) + doc->GetColSize(1) + doc->GetColSize(2);

	EXPECT_TRUE(doc->IsCellWrapped(0, 0, [&](int, int) { return room + 1; }));
	EXPECT_FALSE(doc->IsCellWrapped(0, 0, [&](int, int) { return room; }));
	EXPECT_FALSE(doc->IsCellWrapped(0, 0));   // unmeasured, as a workbook's wrapText asks it
}

TEST(SpreadsheetDocument, IsCellWrapped_AutoStoppedByAColumnTakenIsNotMeasured)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than its run"));
	doc->SetCellValue(0, 2, wxT("100"));
	bool asked = false;

	EXPECT_FALSE(doc->IsCellWrapped(0, 0, [&](int, int) { asked = true; return 100000; }));
	EXPECT_FALSE(asked);
}

TEST(SpreadsheetDocument, IsCellWrapped_AtTheSheetsEndARowOfItsOwnHeightStillCuts)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than the sheet"));
	doc->SetRowSize(0, 15);

	EXPECT_FALSE(doc->IsCellWrapped(0, 0, [](int, int) { return 100000; }));
}

// HOW FAR A TEXT RUNS ON (2026-11-26): Auto that does not break, over the empty columns on the side its alignment
// leaves free, within the page's band. The printout and the PDF let it out that far.
TEST(SpreadsheetDocument, GetCellOverflowCols_AutoRunsOverTheEmptyColumnsAfterItToTheBandsEnd)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A heading longer than its column"));

	EXPECT_EQ(3, ColsRight(doc, 0, 0, 4));
	EXPECT_EQ(0, ColsRight(doc, 0, 0, 1));   // the band ends with the cell
	EXPECT_EQ(0, ColsRight(doc, 0, 1, 4));   // an empty cell runs nothing on
}

TEST(SpreadsheetDocument, GetCellOverflowCols_StopsAtTheFirstColumnTaken)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A heading longer than its column"));
	doc->SetCellValue(0, 3, wxT("100"));

	EXPECT_EQ(2, ColsRight(doc, 0, 0, 6));
}

// Aligned right it runs back over the columns before it, to the band's first; centred both ways, each side as far as it
// is empty.
TEST(SpreadsheetDocument, GetCellOverflowCols_RunsToTheSideTheAlignmentLeavesFree)
{
	auto right = AlignedText(3, 6, ibAlignmentHorz_Right);
	EXPECT_EQ(3, ColsLeft(right, 0, 3, 0));
	EXPECT_EQ(1, ColsLeft(right, 0, 3, 2));   // the band starts a column before it
	EXPECT_EQ(0, ColsRight(right, 0, 3, 6));

	auto centred = AlignedText(3, 6, ibAlignmentHorz_Center);
	centred->SetCellValue(0, 0, wxT("1"));
	EXPECT_EQ(2, ColsLeft(centred, 0, 3, 0));
	EXPECT_EQ(2, ColsRight(centred, 0, 3, 6));
}

// In a row of its own height nothing breaks: a centred text runs on over the one side it has.
TEST(SpreadsheetDocument, GetCellOverflowCols_CentredInARowOfItsOwnHeightRunsOverTheSideItHas)
{
	auto doc = MakeDocument();
	doc->SetRowSize(0, 15);
	doc->SetCellValue(0, 0, wxT("Centred"));
	doc->SetCellAlignment(0, 0, ibAlignmentHorz_Center, ibAlignmentVert_Top);

	EXPECT_EQ(0, ColsLeft(doc, 0, 0, 0));
	EXPECT_EQ(3, ColsRight(doc, 0, 0, 4));
}

// Two texts over the same empty columns: the left one has those it reaches, the one running back the rest — and none
// left beside it, it breaks.
TEST(SpreadsheetDocument, GetCellOverflowCols_WhereTwoTextsMeetTheLeftOneGoesFirst)
{
	auto doc = AlignedText(4, 5, ibAlignmentHorz_Right);
	doc->SetCellValue(0, 0, wxT("Left"));
	const int size = doc->GetColSize(0);
	const auto widths = [&](int left) {
		return [size, left](int, int col) { return col == 0 ? left : size * 2; };
	};

	EXPECT_EQ(3, ColsLeft(doc, 0, 4, 0, widths(size)));           // it fits its cell
	EXPECT_EQ(2, ColsLeft(doc, 0, 4, 0, widths(size + 1)));       // a pixel into the next column takes it
	EXPECT_EQ(1, ColsLeft(doc, 0, 4, 0, widths(size * 3)));
	EXPECT_FALSE(doc->IsCellWrapped(0, 4, widths(size * 3)));
	EXPECT_TRUE(doc->IsCellWrapped(0, 4, widths(size * 4)));
	EXPECT_EQ(0, ColsLeft(doc, 0, 4, 0, widths(size * 4)));
}

TEST(SpreadsheetDocument, GetCellOverflowCols_NotAutoRunsNothingOn)
{
	auto doc = MakeDocument();
	doc->SetCellValue(1, 0, wxT("Wrapped"));
	doc->SetCellFitMode(1, 0, ibSpreadsheetCellDescription::Mode_Wrap);
	doc->SetCellValue(2, 0, wxT("Masked"));
	doc->SetCellFitMode(2, 0, ibSpreadsheetCellDescription::Mode_Mask);

	EXPECT_EQ(0, ColsRight(doc, 1, 0, 4));
	EXPECT_EQ(0, ColsRight(doc, 2, 0, 4));
}

TEST(SpreadsheetDocument, GetCellOverflowCols_ABlockRunsOnWhereEveryRowOfItIsEmpty)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A block over two rows"));
	doc->SetCellSize(0, 0, 2, 1);
	doc->SetCellValue(1, 2, wxT("100"));

	EXPECT_EQ(1, ColsRight(doc, 0, 0, 4));
}

// The column after it lies in a block from a row above: the block's owner says whether it is empty.
TEST(SpreadsheetDocument, GetCellOverflowCols_ACellUnderABlockIsAnsweredByTheBlocksOwner)
{
	auto doc = MakeDocument();
	doc->SetCellSize(0, 2, 2, 1);
	doc->SetCellValue(1, 0, wxT("A name beside a block"));
	EXPECT_EQ(3, ColsRight(doc, 1, 0, 4));

	doc->SetCellValue(0, 2, wxT("Taken"));
	EXPECT_EQ(1, ColsRight(doc, 1, 0, 4));
}

// A text that breaks at the sheet's end keeps its lines in its cell: the printout and the PDF let none of it out.
TEST(SpreadsheetDocument, GetCellOverflowCols_ATextBrokenAtTheSheetsEndRunsNothingOn)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("A name longer than the sheet"));
	doc->SetCellValue(1, 2, wxT("100"));

	EXPECT_EQ(2, ColsRight(doc, 0, 0, 3, [](int, int) { return 1; }));
	EXPECT_EQ(0, ColsRight(doc, 0, 0, 3, [](int, int) { return 100000; }));
}

// ---------------------------------------------------------------------------
//  Outline groups — what makes a composed report fold
// ---------------------------------------------------------------------------

// A group spans from the row count at Begin to the row count at End. The pair is a
// STACK, so nesting is expressed by nesting the calls rather than by arithmetic.
TEST(SpreadsheetDocument, RowGroup_SpansTheRowsBetweenBeginAndEnd)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("head"));

	doc->BeginRowGroup();
	doc->SetCellValue(1, 0, wxT("a"));
	doc->SetCellValue(2, 0, wxT("b"));
	doc->EndRowGroup();

	const ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	ASSERT_EQ(1, desc.GetGroupNumberRows());
	const ibSpreadsheetGroupDescription* group = desc.GetRowGroupByIdx(0);
	ASSERT_NE(nullptr, group);
	EXPECT_LE(group->m_start, group->m_end);
}

TEST(SpreadsheetDocument, NestedRowGroups_BothRecorded)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("head"));

	doc->BeginRowGroup();
	doc->SetCellValue(1, 0, wxT("outer"));
	doc->BeginRowGroup();
	doc->SetCellValue(2, 0, wxT("inner"));
	doc->EndRowGroup();
	doc->EndRowGroup();

	EXPECT_EQ(2, doc->GetSpreadsheetDesc().GetGroupNumberRows());
}

// ---------------------------------------------------------------------------
//  Areas — the template mechanism
// ---------------------------------------------------------------------------

// GetArea lifts a rectangle out and RE-ORIGINS it at (0,0) — an area is a document
// in its own right, not a view onto its parent.
TEST(SpreadsheetDocument, GetArea_ReOriginsTheRectangle)
{
	auto doc = MakeDocument();
	doc->SetCellValue(1, 1, wxT("inside"));
	doc->SetCellValue(0, 0, wxT("outside"));

	const ibSpreadsheetDescription area = doc->GetArea(1, 2, 1, 2);
	EXPECT_EQ(wxT("inside"), area.GetCellValue(0, 0));
}

// PutArea APPENDS BELOW: the area lands starting at the current row count, so the
// caller composes by repeating "put" rather than by tracking coordinates.
TEST(SpreadsheetDocument, PutArea_AppendsBelow)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("header"));
	const int before = doc->GetNumberRows();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("row"));

	doc->PutArea(area);

	EXPECT_LT(before, doc->GetNumberRows());
	EXPECT_EQ(wxT("row"), doc->GetCellValue(before, 0));
	EXPECT_EQ(wxT("header"), doc->GetCellValue(0, 0));   // what was there stays
}

// A TEMPLATE CELL IS RESOLVED AS IT LANDS, against the AREA's parameters — which is
// what makes a template a template: fill the area's parameters, put it, repeat.
TEST(SpreadsheetDocument, PutArea_ResolvesTemplateCellsFromTheAreaParameters)
{
	auto doc = MakeDocument();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("[Name]"));
	area->SetCellFillType(0, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate);
	area->SetParameter(wxT("Name"), ibValue(ibT("Alpha")));

	doc->PutArea(area);

	EXPECT_EQ(wxT("Alpha"), doc->GetCellValue(0, 0));
	// …and it lands as TEXT: resolving it twice would look for parameters the
	// receiving document does not have.
	EXPECT_EQ(ibSpreadsheetFillType::ibSpreadsheetFillType_StrText, doc->GetCellFillType(0, 0));
}

// ⭐⭐ A CAPTION LANDS AS TEXT, IN THE LANGUAGE OF THE DOCUMENT IT LANDS IN. The template keeps
// every language; the printed document keeps what they came to. Until 2026-09-21 a caption landed
// exactly as written — `en = '…'; uk = '…';` — and the printout put that on the paper.
TEST(SpreadsheetDocument, PutArea_ACaptionLandsAsTextInTheDocumentsLanguage)
{
	auto doc = MakeDocument();
	doc->SetLangCode(wxT("uk"));

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("en = 'Invoice'; uk = 'Rakhunok';"));

	doc->PutArea(area);
	doc->JoinArea(area);

	EXPECT_EQ(wxT("Rakhunok"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Rakhunok"), doc->GetCellValue(0, 1));
	EXPECT_EQ(ibSpreadsheetFillType::ibSpreadsheetFillType_StrText, doc->GetCellFillType(0, 0));
}

// …AND A DOCUMENT THAT NAMES NO LANGUAGE READS IT IN ITS READER'S, the language the caller says — the
// session's (#680). It read in none, and every user got the language written first.
TEST(SpreadsheetDocument, PutArea_WithoutTheDocumentsLanguage_ReadsInTheReaders)
{
	auto doc = MakeDocument();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("en = 'Invoice'; uk = 'Rakhunok';"));

	doc->PutArea(area, 0, wxT("uk"));
	doc->JoinArea(area, 0, wxT("uk"));

	EXPECT_EQ(wxT("Rakhunok"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("Rakhunok"), doc->GetCellValue(0, 1));

	// the document's own, named, still comes first…
	auto named = MakeDocument();
	named->SetLangCode(wxT("en"));
	named->PutArea(area, 0, wxT("uk"));
	EXPECT_EQ(wxT("Invoice"), named->GetCellValue(0, 0));

	// …and then the area's own (Area.LanguageCode), before the reader's
	auto unnamed = MakeDocument();
	area->SetLangCode(wxT("en"));
	unnamed->PutArea(area, 0, wxT("uk"));
	EXPECT_EQ(wxT("Invoice"), unnamed->GetCellValue(0, 0));
}

// ⭐ A SHEET WRITTEN A WHOLE CELL AT A TIME HOLDS EACH LOOK ONCE — a report's hundred thousand cells look a dozen ways — and
// a cell changed after that changes alone.
TEST(SpreadsheetDocument, SetCell_CellsOfOneLookShareIt)
{
	ibSpreadsheetDescription sheet;
	for (int row = 0; row < 40; ++row)
		for (int col = 0; col < 3; ++col) {
			ibSpreadsheetCellDescription cell(0, 0);
			cell.m_value = ibString::Format(ibT("%d:%d"), row, col);
			cell.m_style.Edit().m_alignHorz = col == 0 ? ibAlignmentHorz_Left : ibAlignmentHorz_Right;
			cell.m_style.Edit().m_backgroundColour = ibColour(10, 20, 30);
			sheet.SetCell(row, col, cell);
		}

	EXPECT_EQ(&*sheet.GetCell(0, 1)->m_style, &*sheet.GetCell(39, 2)->m_style);
	EXPECT_NE(&*sheet.GetCell(0, 0)->m_style, &*sheet.GetCell(0, 1)->m_style);

	sheet.SetCellBackgroundColour(5, 1, ibColour(1, 2, 3));
	EXPECT_EQ(ibColour(1, 2, 3), sheet.GetCellBackgroundColour(5, 1));
	EXPECT_EQ(ibColour(10, 20, 30), sheet.GetCellBackgroundColour(6, 1));
	EXPECT_EQ(ibAlignmentHorz_Right, sheet.GetCell(5, 1)->m_style->m_alignHorz) << "…and keeps the rest of its look";
}

// …and every cell is found where it was put, whatever the order they came in, in a sheet copied as well.
TEST(SpreadsheetDocument, GetCell_FindsEveryCellHoweverTheyCame)
{
	ibSpreadsheetDescription sheet;
	for (int step = 0; step < 5000; ++step) {
		const int row = (step * 7919) % 5000, col = step % 13;
		sheet.SetCellValue(row, col, ibString::Format(ibT("%d"), step));
	}
	const ibSpreadsheetDescription copy = sheet;
	for (int step = 0; step < 5000; ++step) {
		const int row = (step * 7919) % 5000, col = step % 13;
		ASSERT_EQ(ibString::Format(ibT("%d"), step), copy.GetCellValue(row, col));
	}
	EXPECT_EQ(5000, copy.GetCellCount());
	EXPECT_EQ(nullptr, copy.GetCell(0, 12));
	EXPECT_EQ(nullptr, copy.GetCell(100000, 1));

	sheet.ClearSpreadsheet();
	EXPECT_EQ(nullptr, sheet.GetCell(0, 0));
	sheet.SetCellValue(0, 0, ibT("again"));
	EXPECT_EQ(ibString(ibT("again")), sheet.GetCellValue(0, 0));
}

// The same area put TWICE keeps both copies' drill-down: each cell holds the value its
// parameter had when it was put.
TEST(SpreadsheetDocument, PutAreaTwice_KeepsBothDrillDowns)
{
	auto doc = MakeDocument();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("row"));
	area->SetCellDetailsParameter(0, 0, wxT("Ref"));
	area->SetParameter(wxT("Ref"), ibValue(ibT("first")));

	doc->PutArea(area);
	const int secondRow = doc->GetNumberRows();

	area->SetParameter(wxT("Ref"), ibValue(ibT("second")));
	doc->PutArea(area);

	ibVariant first, second;
	ASSERT_TRUE(doc->GetCellDetails(0, 0, first));
	ASSERT_TRUE(doc->GetCellDetails(secondRow, 0, second));
	EXPECT_EQ(wxT("first"), ibValue(first).GetString());
	EXPECT_EQ(wxT("second"), ibValue(second).GetString());
	EXPECT_EQ(wxT("Ref"), area->GetSpreadsheetDesc().GetCellDetailsParameter(0, 0)) << "the template still names its parameter";
}

// A group level on the put wraps exactly the rows that landed.
TEST(SpreadsheetDocument, PutArea_WithGroupLevel_RecordsAGroup)
{
	auto doc = MakeDocument();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("a"));
	area->SetCellValue(1, 0, wxT("b"));

	doc->PutArea(area, /*groupLevel*/1);

	EXPECT_EQ(1, doc->GetSpreadsheetDesc().GetGroupNumberRows());
}

// JoinArea appends to the RIGHT — the other axis of the same verb.
TEST(SpreadsheetDocument, JoinArea_AppendsToTheRight)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("left"));
	const int before = doc->GetNumberCols();

	auto area = MakeDocument();
	area->SetCellValue(0, 0, wxT("right"));

	doc->JoinArea(area);

	EXPECT_LT(before, doc->GetNumberCols());
	EXPECT_EQ(wxT("left"), doc->GetCellValue(0, 0));
	EXPECT_EQ(wxT("right"), doc->GetCellValue(0, before));
}

// …OF THE LINE LAST PUT: joined always from the first row and past the widest line, an area joined to the second line
// stood beside the first.
TEST(SpreadsheetDocument, JoinArea_GoesOnWithTheLineLastPut)
{
	const auto piece = [](const wxString& text, int cols) {
		auto area = MakeDocument();
		for (int col = 0; col < cols; ++col)
			area->SetCellValue(0, col, wxString::Format(wxT("%s%d"), text, col));
		return area;
	};
	auto doc = MakeDocument();
	doc->PutArea(piece(wxT("title"), 5));   // the widest line, and not the one joined to
	for (const wxString& line : { wxString(wxT("a")), wxString(wxT("b")) }) {
		doc->PutArea(piece(line, 2));
		doc->JoinArea(piece(line + wxT("x"), 1));
		doc->JoinArea(piece(line + wxT("y"), 1));
	}

	EXPECT_EQ(3, doc->GetNumberRows());
	EXPECT_EQ(5, doc->GetNumberCols()) << "no line is longer than the title";
	EXPECT_EQ(wxT("a1"), doc->GetCellValue(1, 1));
	EXPECT_EQ(wxT("ax0"), doc->GetCellValue(1, 2));
	EXPECT_EQ(wxT("ay0"), doc->GetCellValue(1, 3));
	EXPECT_EQ(wxT("bx0"), doc->GetCellValue(2, 2));
	EXPECT_EQ(wxT("by0"), doc->GetCellValue(2, 3));
	EXPECT_EQ(wxT("title2"), doc->GetCellValue(0, 2)) << "the first line keeps its own";
}

// ---------------------------------------------------------------------------
//  Notifiers — the contract a renderer subscribes to
// ---------------------------------------------------------------------------

// EVERY MUTATION IS ANNOUNCED. This is what lets the grid be a reader of the
// document rather than a second copy of it.
TEST(SpreadsheetDocument, Notifier_HearsWritesAndClears)
{
	auto doc = MakeDocument();
	auto notifier = doc->AddNotifier<ibCountingNotifier>();
	ibCountingNotifier* counter = static_cast<ibCountingNotifier*>(notifier.get());

	doc->SetCellValue(0, 0, wxT("x"));
	doc->SetRowFreeze(1);
	doc->EnableGridLines(false);
	doc->EnableHeaders(false);
	doc->ClearSpreadsheet();

	EXPECT_EQ(1, counter->m_values);
	EXPECT_EQ(1, counter->m_rowFreeze);
	EXPECT_FALSE(counter->m_gridLines);
	EXPECT_FALSE(counter->m_headers);
	EXPECT_EQ(1, counter->m_cleared);
}

// A removed notifier hears nothing more — a view that closed must not keep being
// told about a document that outlives it.
TEST(SpreadsheetDocument, RemovedNotifier_HearsNothingMore)
{
	auto doc = MakeDocument();
	auto notifier = doc->AddNotifier<ibCountingNotifier>();
	ibCountingNotifier* counter = static_cast<ibCountingNotifier*>(notifier.get());

	doc->SetCellValue(0, 0, wxT("x"));
	doc->RemoveNotifier(notifier);
	doc->SetCellValue(1, 0, wxT("y"));

	EXPECT_EQ(1, counter->m_values);
}

// REGRESSION (2026-08-18). Removing a notifier twice — a view closing after it was
// already detached — used to erase end(). It must be a no-op, and the OTHER
// subscribers must be untouched by it.
TEST(SpreadsheetDocument, RemovingANotifierTwice_IsANoOp)
{
	auto doc = MakeDocument();
	auto first = doc->AddNotifier<ibCountingNotifier>();
	auto second = doc->AddNotifier<ibCountingNotifier>();

	doc->RemoveNotifier(first);
	doc->RemoveNotifier(first);   // already gone

	doc->SetCellValue(0, 0, wxT("x"));

	EXPECT_EQ(0, static_cast<ibCountingNotifier*>(first.get())->m_values);
	EXPECT_EQ(1, static_cast<ibCountingNotifier*>(second.get())->m_values);
}

// Two views on one document both hear it — the reason the notifier list is a list.
TEST(SpreadsheetDocument, TwoNotifiers_BothHear)
{
	auto doc = MakeDocument();
	auto first = doc->AddNotifier<ibCountingNotifier>();
	auto second = doc->AddNotifier<ibCountingNotifier>();

	doc->SetCellValue(0, 0, wxT("x"));

	EXPECT_EQ(1, static_cast<ibCountingNotifier*>(first.get())->m_values);
	EXPECT_EQ(1, static_cast<ibCountingNotifier*>(second.get())->m_values);
}

// ---------------------------------------------------------------------------
//  Identity
// ---------------------------------------------------------------------------

// Each document is born with its own guid — two documents are never the same one.
TEST(SpreadsheetDocument, EachDocument_HasItsOwnGuid)
{
	auto first = MakeDocument();
	auto second = MakeDocument();
	EXPECT_NE(first->GetDocGuid(), second->GetDocGuid());
}

// ---------------------------------------------------------------------------
//  Taking an area — HOW WIDE IT IS
//
//  ⭐ THE FREE SIDE OF A HALF-SPECIFIED AREA IS BOUNDED BY THE CONTENT, never by
//  the page breaks. Both doors below (by name, by coordinates) used to ask
//  GetMaxColBrake() / GetMaxRowBrake() for it — the position of the last PAGE
//  BREAK, which is 0 on a sheet that declares none. A break says where the PAPER
//  ends and knows nothing about how many columns were written, so a template
//  authored without one yielded areas exactly ONE column wide; and since every
//  cell of a printed form lives to the right of column 0, the area came back
//  structurally correct — the right number of rows — and completely empty.
//
//  The receiving side already measured the other way (PutArea walks
//  GetNumberCols()), so one width had two roads that disagreed at the ends of a
//  single operation. (2026-08-31, an empty print form.)
//
//  ⚠ THE TWO DOORS DISAGREE ON ONE THING, DELIBERATELY: GetAreaByName's declared
//  band INCLUDES both ends, GetArea's range is EXCLUSIVE on the right
//  (`row < rowRight`). Rows 1..10 is `AddRowArea(name, 1, 10)` there and
//  `GetArea(1, 11)` here. Each test below respects its own convention.
// ---------------------------------------------------------------------------

namespace {

ibString CellText(int row, int col) {
	return ibString::Format(wxT("r%dc%d"), row, col);
}

// A print form the way a real one is built: a margin row and a margin column
// nobody writes into, content in rows 1..10 across columns 1..12, and NO page
// break declared anywhere — a template is authored by placing cells, not by
// saying where the paper ends. Extent: 11 rows, 13 columns.
std::shared_ptr<ibSpreadsheetObject> MakePrintForm() {
	auto doc = MakeDocument();
	for (int row = 1; row <= 10; row++)
		for (int col = 1; col <= 12; col++)
			doc->SetCellValue(row, col, CellText(row, col));
	return doc;
}

// Ten written rows in column 0 — a known extent for the break verbs to clamp against.
std::shared_ptr<ibSpreadsheetObject> MakeSheetOfRows(int count) {
	auto doc = MakeDocument();
	for (int row = 0; row < count; row++)
		doc->SetCellValue(row, 0, CellText(row, 0));
	return doc;
}

} // namespace

// THE ASSERTION THE DEFECT NEEDED: the cells, at named coordinates — not just a
// fragment with the right number of rows.
TEST(SpreadsheetDocument, GetAreaByName_RowAreaWithNoPageBreak_CarriesEveryColumn)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);

	const ibSpreadsheetDescription area = doc->GetAreaByName(wxT("Detail"));

	// Ten rows tall — the declaration includes both ends…
	EXPECT_EQ(10, area.GetNumberRows());
	// …and as wide as what is WRITTEN: thirteen columns, 0..12.
	EXPECT_EQ(13, doc->GetNumberCols());
	EXPECT_EQ(13, area.GetNumberCols());

	EXPECT_EQ(10 * 13, area.GetCellCount());
	EXPECT_EQ(CellText(1, 1),   area.GetCellValue(0, 1));
	EXPECT_EQ(CellText(1, 12),  area.GetCellValue(0, 12));
	EXPECT_EQ(CellText(10, 1),  area.GetCellValue(9, 1));
	EXPECT_EQ(CellText(10, 12), area.GetCellValue(9, 12));

	// Column 0 is the form's left margin — nobody wrote there, and lifting the
	// area must not invent content for it either.
	EXPECT_TRUE(area.GetCellValue(0, 0).IsEmpty());

	EXPECT_FALSE(area.IsEmptySpreadsheet());
}

// The fragment marks ITS OWN edges, re-origined at (0,0). Passing the source's
// through put the column mark at 0 on a sheet that declared no break — a page
// break drawn before the first column.
TEST(SpreadsheetDocument, GetAreaByName_RowArea_MarksItsOwnEdgesNotTheSources)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);

	const ibSpreadsheetDescription area = doc->GetAreaByName(wxT("Detail"));

	EXPECT_LE(0, area.GetMaxRowBrake());
	EXPECT_LE(0, area.GetMaxColBrake());
	EXPECT_EQ(area.GetNumberRows() - 1, area.GetMaxRowBrake());
	EXPECT_EQ(area.GetNumberCols() - 1, area.GetMaxColBrake());
}

// …AND A DECLARED BREAK MUST NOT BECOME AUTHORITATIVE AGAIN. A sheet with a page
// break yields exactly the area the same sheet without one does.
TEST(SpreadsheetDocument, GetAreaByName_WithAColumnBreakDeclared_TakesTheSameFullWidth)
{
	auto plain = MakePrintForm();
	plain->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);

	auto broken = MakePrintForm();
	broken->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);
	broken->AddColBrake(4);                       // the PAPER ends after column 4…

	const ibSpreadsheetDescription plainArea  = plain->GetAreaByName(wxT("Detail"));
	const ibSpreadsheetDescription brokenArea = broken->GetAreaByName(wxT("Detail"));

	// …and the AREA does not: a break is about paper, a width is about content.
	EXPECT_EQ(13, brokenArea.GetNumberCols());
	EXPECT_EQ(10 * 13, brokenArea.GetCellCount());
	EXPECT_EQ(CellText(1, 12), brokenArea.GetCellValue(0, 12));

	// The source's break is not carried either — the fragment marks its own edge.
	EXPECT_FALSE(brokenArea.IsColBrake(4));
	EXPECT_EQ(12, brokenArea.GetMaxColBrake());

	// Declaring a break changed nothing at all about what the area IS.
	EXPECT_TRUE(brokenArea == plainArea);
}

// The other axis of the same rule: a COLUMN area is as tall as the content.
TEST(SpreadsheetDocument, GetAreaByName_ColumnArea_IsAsTallAsTheContent)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddColArea(wxT("Money"), 2, 5);

	// The row name is left empty — no row area answers to it, so only the column
	// side is narrowed.
	const ibSpreadsheetDescription area = doc->GetAreaByName(wxT(""), wxT("Money"));

	EXPECT_EQ(11, area.GetNumberRows());   // rows 0..10 — the sheet's own height
	EXPECT_EQ(4, area.GetNumberCols());    // columns 2..5, re-origined at 0
	EXPECT_EQ(CellText(1, 2),  area.GetCellValue(1, 0));
	EXPECT_EQ(CellText(10, 5), area.GetCellValue(10, 3));

	EXPECT_EQ(area.GetNumberRows() - 1, area.GetMaxRowBrake());
	EXPECT_EQ(area.GetNumberCols() - 1, area.GetMaxColBrake());
}

// Both axes named: the rectangle, and nothing free to be got wrong.
TEST(SpreadsheetDocument, GetAreaByName_BothAxesNamed_TakesTheRectangle)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);
	doc->GetSpreadsheetDesc().AddColArea(wxT("Money"), 2, 5);

	const ibSpreadsheetDescription area = doc->GetAreaByName(wxT("Detail"), wxT("Money"));

	EXPECT_EQ(10, area.GetNumberRows());
	EXPECT_EQ(4, area.GetNumberCols());
	EXPECT_EQ(CellText(1, 2),  area.GetCellValue(0, 0));
	EXPECT_EQ(CellText(10, 5), area.GetCellValue(9, 3));
	EXPECT_EQ(9, area.GetMaxRowBrake());
	EXPECT_EQ(3, area.GetMaxColBrake());
}

// A name nobody declared yields nothing at all — not a one-column ghost.
TEST(SpreadsheetDocument, GetAreaByName_UnknownName_YieldsAnEmptyFragment)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);

	const ibSpreadsheetDescription area = doc->GetAreaByName(wxT("Nobody"));

	EXPECT_TRUE(area.IsEmptySpreadsheet());
	EXPECT_EQ(0, area.GetCellCount());
	EXPECT_EQ(0, area.GetNumberRows());
	EXPECT_EQ(0, area.GetNumberCols());
}

// ---------------------------------------------------------------------------
//  …and the coordinate-taking twin, which carried the same defects
// ---------------------------------------------------------------------------

TEST(SpreadsheetDocument, GetArea_RowsOnly_TakesTheFullWidthWithContent)
{
	auto doc = MakePrintForm();

	// EXCLUSIVE on the right — rows 1..10 is written `1, 11` here.
	const ibSpreadsheetDescription area = doc->GetArea(1, 11, -1, -1);

	EXPECT_EQ(10, area.GetNumberRows());
	EXPECT_EQ(13, area.GetNumberCols());
	EXPECT_EQ(10 * 13, area.GetCellCount());

	// ⚠ The origin on this branch is 0, NOT `-colTop`. colTop is the ABSENCE
	// marker (-1) here, and subtracting it shifted every cell one column right —
	// a sentinel used as an origin.
	EXPECT_EQ(CellText(1, 1),   area.GetCellValue(0, 1));
	EXPECT_EQ(CellText(10, 12), area.GetCellValue(9, 12));
	EXPECT_TRUE(area.GetCellValue(0, 0).IsEmpty());
}

TEST(SpreadsheetDocument, GetArea_ColumnsOnly_TakesTheFullHeightWithContent)
{
	auto doc = MakePrintForm();

	const ibSpreadsheetDescription area = doc->GetArea(-1, -1, 1, 5);

	EXPECT_EQ(11, area.GetNumberRows());   // rows 0..10 — the sheet's own height
	EXPECT_EQ(4, area.GetNumberCols());    // columns 1..4, exclusive right

	// rowLeft is the absence marker on this branch — the same trap, other axis.
	EXPECT_EQ(CellText(1, 1),  area.GetCellValue(1, 0));
	EXPECT_EQ(CellText(10, 4), area.GetCellValue(10, 3));

	EXPECT_EQ(area.GetNumberRows() - 1, area.GetMaxRowBrake());
	EXPECT_EQ(area.GetNumberCols() - 1, area.GetMaxColBrake());
}

// ⚠ THE FRAGMENT'S MARK IS AN INDEX INTO THE FRAGMENT, and therefore never
// negative. It used to be computed the other way round (`rowLeft - rowRight`),
// so a three-row fragment shipped with a stored break at −3: inert for
// pagination (no loop counter matches a negative), but GetMaxRowBrake() answered
// a negative number, IsEmptySpreadsheet() could never be true for such a
// fragment, and the value was serialised.
TEST(SpreadsheetDocument, GetArea_FullyBounded_MarksANonNegativeEdgeOfItsOwn)
{
	auto doc = MakePrintForm();

	const ibSpreadsheetDescription area = doc->GetArea(1, 4, 1, 5);

	EXPECT_EQ(3, area.GetNumberRows());
	EXPECT_EQ(4, area.GetNumberCols());
	EXPECT_EQ(CellText(1, 1), area.GetCellValue(0, 0));
	EXPECT_EQ(CellText(3, 4), area.GetCellValue(2, 3));

	EXPECT_LE(0, area.GetMaxRowBrake());
	EXPECT_LE(0, area.GetMaxColBrake());
	EXPECT_EQ(area.GetNumberRows() - 1, area.GetMaxRowBrake());
	EXPECT_EQ(area.GetNumberCols() - 1, area.GetMaxColBrake());
}

// ⭐ ONE BAND, TWO DOORS, ONE ANSWER. The halves of the file disagreed once; this
// is the assertion that says they may not again.
TEST(SpreadsheetDocument, GetArea_AndGetAreaByName_DescribeTheSameBandIdentically)
{
	auto doc = MakePrintForm();
	doc->GetSpreadsheetDesc().AddRowArea(wxT("Detail"), 1, 10);

	const ibSpreadsheetDescription byName   = doc->GetAreaByName(wxT("Detail"));
	const ibSpreadsheetDescription byCoords = doc->GetArea(1, 11, -1, -1);   // exclusive right

	EXPECT_EQ(byName.GetNumberRows(),  byCoords.GetNumberRows());
	EXPECT_EQ(byName.GetNumberCols(),  byCoords.GetNumberCols());
	EXPECT_EQ(byName.GetCellCount(),   byCoords.GetCellCount());
	EXPECT_EQ(byName.GetMaxRowBrake(), byCoords.GetMaxRowBrake());
	EXPECT_EQ(byName.GetMaxColBrake(), byCoords.GetMaxColBrake());
	EXPECT_EQ(byName.GetCellValue(0, 1), byCoords.GetCellValue(0, 1));

	EXPECT_TRUE(byName == byCoords);
}

// ---------------------------------------------------------------------------
//  Print breaks — Add and Set are DIFFERENT VERBS
//
//  🛑 THESE TESTS STATE WHAT THE CODE DOES, not what the names suggest. A change
//  made on a reading of the name alone nearly shipped on 2026-08-31, so the
//  behaviour is written down plainly. SetRowBrake moves the sheet's END — the
//  list's maximum, overwritten (appended when the list is empty), clamped to the
//  sheet's last line and raised by the argument; GetArea / GetAreaByName stamp a
//  fragment's own edge with it. AddRowBrake starts a PAGE at a line (2026-11-26):
//  it stands the end on the sheet's last line first, and adds the line only
//  above the end. Until 2026-11-26 Set clamped by the list's LAST entry, not its
//  maximum, and wiped out a break a person had placed.
// ---------------------------------------------------------------------------

TEST(SpreadsheetDescription, SetRowBrake_OnAnEmptyList_AppendsTheGivenRow)
{
	auto doc = MakeSheetOfRows(10);
	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();

	desc.SetRowBrake(4);

	EXPECT_EQ(1, desc.GetBrakeNumberRows());
	EXPECT_TRUE(desc.IsRowBrake(4));
	EXPECT_EQ(4, desc.GetMaxRowBrake());
}

TEST(SpreadsheetDescription, SetRowBrake_OnANonEmptyList_OverwritesTheMaximumInsteadOfAppending)
{
	auto doc = MakeSheetOfRows(10);
	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();

	desc.SetRowBrake(2);
	desc.SetRowBrake(6);

	EXPECT_EQ(1, desc.GetBrakeNumberRows());   // still ONE entry, not two
	EXPECT_FALSE(desc.IsRowBrake(2));          // the previous one is gone
	EXPECT_TRUE(desc.IsRowBrake(6));
}

TEST(SpreadsheetDescription, AddRowBrake_AndSetRowBrake_AreDifferentVerbs)
{
	auto doc = MakeSheetOfRows(10);
	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();

	desc.AddRowBrake(2);
	desc.AddRowBrake(6);
	EXPECT_EQ(3, desc.GetBrakeNumberRows());   // Add PLACES a page — and stood the end first
	EXPECT_EQ(9, desc.GetMaxRowBrake());       // …on the last written line

	desc.SetRowBrake(8);
	EXPECT_EQ(3, desc.GetBrakeNumberRows());   // Set never places one

	EXPECT_TRUE(desc.IsRowBrake(2));           // the pages are untouched…
	EXPECT_TRUE(desc.IsRowBrake(6));
	EXPECT_EQ(9, desc.GetMaxRowBrake());       // …and the end, raised by 8, stays on the last line
}

// A BREAK A PERSON PLACED SURVIVES THE END MOVING (2026-11-26). Set clamped the value from the list's LAST entry
// and wrote it over the MAXIMUM: with a page at 8 added before one at 3, it wrote 3 over the 8 — the page was gone.
TEST(SpreadsheetDescription, SetRowBrake_MovesTheEndAndLeavesThePagesAlone)
{
	auto doc = MakeSheetOfRows(10);
	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();

	desc.AddRowBrake(8);
	desc.AddRowBrake(3);

	desc.SetRowBrake(1);

	EXPECT_EQ(3, desc.GetBrakeNumberRows());
	EXPECT_TRUE(desc.IsRowBrake(8));    // the page a person put at row 8 — still there
	EXPECT_TRUE(desc.IsRowBrake(3));
	EXPECT_FALSE(desc.IsRowBrake(1));   // the end is raised by the argument, never lowered by it
	EXPECT_EQ(9, desc.GetMaxRowBrake());
}

// No page starts at the end or past it: there is the end. And an end stood past the content (PutHorizontalPageBreak
// stands it on the row the next area starts at) is pulled back to the last written line when it moves.
TEST(SpreadsheetDescription, AddRowBrake_AtOrPastTheEnd_StartsNoPage)
{
	auto doc = MakeSheetOfRows(5);
	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	ASSERT_EQ(5, desc.GetNumberRows());

	desc.AddRowBrake(9);      // beyond anything written
	desc.AddRowBrake(4);      // the last written line

	EXPECT_EQ(1, desc.GetBrakeNumberRows());
	EXPECT_FALSE(desc.IsRowBrake(9));
	EXPECT_EQ(4, desc.GetMaxRowBrake());   // only the end, stood on the last line

	desc.SetRowBrake(7);
	EXPECT_EQ(7, desc.GetMaxRowBrake());
	desc.SetRowBrake(0);
	EXPECT_EQ(4, desc.GetMaxRowBrake());   // clamped back to the last written line
}

// The column twin, same shape and the same facts in one go.
TEST(SpreadsheetDescription, SetColBrake_OverwritesTheMaximumAndClampsToTheContent)
{
	auto doc = MakeDocument();
	for (int col = 0; col < 5; col++)
		doc->SetCellValue(0, col, CellText(0, col));

	ibSpreadsheetDescription& desc = doc->GetSpreadsheetDesc();
	ASSERT_EQ(5, desc.GetNumberCols());

	desc.SetColBrake(2);
	EXPECT_EQ(1, desc.GetBrakeNumberCols());
	EXPECT_TRUE(desc.IsColBrake(2));

	desc.AddColBrake(1);   // a page: the end is stood on the last column first
	desc.AddColBrake(9);   // past the end: nothing
	desc.SetColBrake(0);

	EXPECT_EQ(2, desc.GetBrakeNumberCols());
	EXPECT_TRUE(desc.IsColBrake(1));
	EXPECT_FALSE(desc.IsColBrake(2));   // the end moved off it
	EXPECT_FALSE(desc.IsColBrake(9));
	EXPECT_EQ(4, desc.GetMaxColBrake());
}

// The cells live in blocks that grow (16, 32, 64, 128, then 256 at a time), and a pointer handed out
// by GetOrCreateCell must stay good however many cells come after it — the crash the store exists to
// rule out. Written across every block boundary, then read back by address and by position, copied
// and compared.
TEST(SpreadsheetDescription, Cells_KeepTheirAddressesAcrossEveryBlockBoundary)
{
	ibSpreadsheetDescription desc;
	ibSpreadsheetCellDescription* first = desc.GetOrCreateCell(0, 0);
	ASSERT_NE(first, nullptr);
	first->m_value = wxT("first");

	const int rows = 1000;                      // past 240 (the growing blocks) and several 256-blocks
	for (int row = 1; row < rows; ++row)
		desc.GetOrCreateCell(row, 0)->m_value = ibString::Format(wxT("r%d"), row);

	EXPECT_EQ(first, desc.GetOrCreateCell(0, 0));   // the same cell, found — not a new one
	EXPECT_EQ(first->m_value, wxT("first"));        // …and still where it was
	EXPECT_EQ(rows, desc.GetCellCount());
	for (int row : { 15, 16, 47, 48, 111, 112, 239, 240, 495, 496, 999 })
		EXPECT_EQ(desc.GetCellByIdx(static_cast<size_t>(row))->m_value, ibString::Format(wxT("r%d"), row));

	const ibSpreadsheetDescription copy = desc;     // a copy owns cells of its own, equal to these
	EXPECT_TRUE(copy == desc);
	EXPECT_NE(copy.GetCell(500, 0), desc.GetCell(500, 0));

	desc.ClearSpreadsheet();
	EXPECT_EQ(0, desc.GetCellCount());
	EXPECT_EQ(copy.GetCellByIdx(999)->m_value, wxT("r999"));   // the copy outlives the original's cells
}

// ---------------------------------------------------------------------------
//  How the sheet is shown on its own
// ---------------------------------------------------------------------------

// A script that composes a page says so on the document — GridLines and Headers, both shown until it says otherwise —
// and what it says is the document's, where Show() reads it and its views are told, not the value's that holds it.
TEST(SpreadsheetDocument, GridLinesAndHeaders_AScriptSaysThemOnTheDocument)
{
	ibValue sheet = ibValue::CreateObject(wxT("SpreadsheetDocument"));
	ibValueSpreadsheetDocument* const document = sheet.ConvertToType<ibValueSpreadsheetDocument>();
	ASSERT_NE(nullptr, document);
	auto doc = MakeDocument();
	document->SetSpreadsheetDocument(doc);
	auto notifier = doc->AddNotifier<ibCountingNotifier>();
	ibCountingNotifier* counter = static_cast<ibCountingNotifier*>(notifier.get());

	const long gridLines = sheet.FindProp(wxT("GridLines")), headers = sheet.FindProp(wxT("Headers"));
	ASSERT_NE(ibNOT_FOUND, gridLines);
	ASSERT_NE(ibNOT_FOUND, headers);

	ibValue read;
	ASSERT_TRUE(sheet.GetPropVal(gridLines, read));
	EXPECT_TRUE(read.GetBoolean());
	ASSERT_TRUE(sheet.GetPropVal(headers, read));
	EXPECT_TRUE(read.GetBoolean());

	ASSERT_TRUE(sheet.SetPropVal(gridLines, ibValue(false)));
	EXPECT_FALSE(doc->GridLinesEnabled());
	EXPECT_FALSE(counter->m_gridLines);
	EXPECT_TRUE(doc->HeadersEnabled());   // one question, one property

	ASSERT_TRUE(sheet.SetPropVal(headers, ibValue(false)));
	EXPECT_FALSE(doc->HeadersEnabled());
	EXPECT_FALSE(counter->m_headers);
	ASSERT_TRUE(sheet.GetPropVal(gridLines, read));
	EXPECT_FALSE(read.GetBoolean());
	ASSERT_TRUE(sheet.GetPropVal(headers, read));
	EXPECT_FALSE(read.GetBoolean());
}

// Clear empties the sheet of what it holds, not of how it is shown: a script that says it first and fills it after
// keeps what it said.
TEST(SpreadsheetDocument, Clear_KeepsHowTheSheetIsShown)
{
	auto doc = MakeDocument();
	doc->EnableGridLines(false);
	doc->EnableHeaders(false);
	doc->SetCellValue(0, 0, wxT("x"));

	doc->ClearSpreadsheet();
	EXPECT_EQ(0, doc->GetSpreadsheetDesc().GetCellCount());
	EXPECT_FALSE(doc->GridLinesEnabled());
	EXPECT_FALSE(doc->HeadersEnabled());
}

#include "core/core_exception.h"   // ibCoreException — a value the document refuses

// A script that composes a sheet for paper says how it goes on paper on the document — A4 upright, 10 mm, as it is,
// until it says otherwise — and what it says is the document's, where the printout and the PDF read it, kept through a
// Clear and not carried by the sheet's cells.
TEST(SpreadsheetDocument, PrintParameters_AScriptSaysThemOnTheDocument)
{
	ibValue sheet = ibValue::CreateObject(wxT("SpreadsheetDocument"));
	ibValueSpreadsheetDocument* const document = sheet.ConvertToType<ibValueSpreadsheetDocument>();
	ASSERT_NE(nullptr, document);
	auto doc = MakeDocument();
	document->SetSpreadsheetDocument(doc);

	const long printScale = sheet.FindProp(wxT("PrintScale"));
	const long percent = sheet.FindProp(wxT("PrintScalePercent"));
	const long orientation = sheet.FindProp(wxT("PageOrientation"));
	const long pageSize = sheet.FindProp(wxT("PageSize"));
	const long pageWidth = sheet.FindProp(wxT("PageWidth"));
	const long pageHeight = sheet.FindProp(wxT("PageHeight"));
	const long leftMargin = sheet.FindProp(wxT("LeftMargin"));
	ASSERT_NE(ibNOT_FOUND, printScale);
	ASSERT_NE(ibNOT_FOUND, percent);
	ASSERT_NE(ibNOT_FOUND, orientation);
	ASSERT_NE(ibNOT_FOUND, pageSize);
	ASSERT_NE(ibNOT_FOUND, pageWidth);
	ASSERT_NE(ibNOT_FOUND, pageHeight);
	ASSERT_NE(ibNOT_FOUND, leftMargin);
	EXPECT_NE(ibNOT_FOUND, sheet.FindProp(wxT("TopMargin")));
	EXPECT_NE(ibNOT_FOUND, sheet.FindProp(wxT("RightMargin")));
	EXPECT_NE(ibNOT_FOUND, sheet.FindProp(wxT("BottomMargin")));

	ibValue read;
	ASSERT_TRUE(sheet.GetPropVal(printScale, read));
	EXPECT_EQ(ibPrintScale_Actual, read.ConvertToEnumValue<ibPrintScale>());
	ASSERT_TRUE(sheet.GetPropVal(leftMargin, read));
	EXPECT_EQ(10, read.GetInteger());
	ASSERT_TRUE(sheet.GetPropVal(pageSize, read));
	EXPECT_EQ(ibString(ibT("A4")), read.GetString());

	ASSERT_TRUE(sheet.SetPropVal(printScale, ibValue::CreateEnumObject<ibValueEnumSpreadsheetPrintScale>(ibPrintScale_FitWidth)));
	ASSERT_TRUE(sheet.SetPropVal(orientation, ibValue::CreateEnumObject<ibValueEnumSpreadsheetPageOrientation>(ibPageOrientation_Landscape)));
	ASSERT_TRUE(sheet.SetPropVal(pageSize, ibValue(ibString(ibT("a3")))));
	ASSERT_TRUE(sheet.SetPropVal(leftMargin, ibValue(25)));
	ASSERT_TRUE(sheet.SetPropVal(percent, ibValue(80)));
	EXPECT_EQ(ibPrintScale_FitWidth, doc->GetPrintParameters().m_scale);
	EXPECT_EQ(ibPageOrientation_Landscape, doc->GetPrintParameters().m_orientation);
	EXPECT_EQ(297, doc->GetPrintParameters().m_pageWidth);
	EXPECT_EQ(420, doc->GetPrintParameters().m_pageHeight);
	ASSERT_TRUE(sheet.GetPropVal(pageSize, read));
	EXPECT_EQ(ibString(ibT("A3")), read.GetString()) << "the name as the table spells it";
	EXPECT_EQ(25, doc->GetPrintParameters().m_marginLeft);
	EXPECT_EQ(80, doc->GetPrintParameters().m_scalePercent);
	EXPECT_EQ(420, doc->GetPrintParameters().GetPaperWidth()) << "A3 turned";
	EXPECT_TRUE(doc->GridLinesEnabled());   // one question, one property
	ASSERT_TRUE(sheet.GetPropVal(printScale, read));
	EXPECT_EQ(ibPrintScale_FitWidth, read.ConvertToEnumValue<ibPrintScale>());

	// A percent no printout takes, a margin below the paper's edge, a paper nobody named and a side of nothing are
	// refused — the document keeps what it had.
	EXPECT_THROW(sheet.SetPropVal(percent, ibValue(5)), ibCoreException);
	EXPECT_THROW(sheet.SetPropVal(leftMargin, ibValue(-1)), ibCoreException);
	EXPECT_THROW(sheet.SetPropVal(pageSize, ibValue(ibString(ibT("Napkin")))), ibCoreException);
	EXPECT_THROW(sheet.SetPropVal(pageWidth, ibValue(0)), ibCoreException);
	EXPECT_EQ(80, doc->GetPrintParameters().m_scalePercent);
	EXPECT_EQ(25, doc->GetPrintParameters().m_marginLeft);
	EXPECT_EQ(297, doc->GetPrintParameters().m_pageWidth);

	// A till roll: Custom keeps the size, the numbers say it, and the name follows the numbers.
	ASSERT_TRUE(sheet.SetPropVal(pageSize, ibValue(ibString(ibT("Custom")))));
	EXPECT_EQ(297, doc->GetPrintParameters().m_pageWidth);
	ASSERT_TRUE(sheet.SetPropVal(pageWidth, ibValue(80)));
	ASSERT_TRUE(sheet.SetPropVal(pageHeight, ibValue(200)));
	ASSERT_TRUE(sheet.GetPropVal(pageSize, read));
	EXPECT_EQ(ibString(ibT("Custom")), read.GetString());
	EXPECT_EQ(200, doc->GetPrintParameters().GetPaperWidth()) << "the roll turned";
	ASSERT_TRUE(sheet.SetPropVal(pageWidth, ibValue(148)));
	ASSERT_TRUE(sheet.SetPropVal(pageHeight, ibValue(210)));
	ASSERT_TRUE(sheet.GetPropVal(pageSize, read));
	EXPECT_EQ(ibString(ibT("A5")), read.GetString()) << "numbers a paper has are that paper";

	doc->SetCellValue(0, 0, wxT("x"));
	doc->ClearSpreadsheet();
	EXPECT_EQ(ibPrintScale_FitWidth, doc->GetPrintParameters().m_scale);

	doc->SetCellValue(0, 0, wxT("x"));
	auto copy = MakeDocument();
	copy->GetSpreadsheetDesc() = doc->GetSpreadsheetDesc();
	EXPECT_TRUE(copy->GetPrintParameters() == ibPrintParameters()) << "the sheet's cells do not carry it";
}

#include "core/serialize/dataBuilder.h"   // ibDataValue — the description's node

// What the description writes into a node is what it reads back — and only what differs from the default is written.
TEST(SpreadsheetDocument, PrintParameters_ANodeCarriesThemWhole)
{
	ibDataValue ordinary;
	ASSERT_TRUE(ibPrintParametersMemory::WriteNode(ordinary, ibPrintParameters()));
	ASSERT_TRUE(ordinary.AsChild().has_value());
	EXPECT_FALSE(ordinary.AsChild()->FindField(ibT("marginLeft")).has_value());
	EXPECT_FALSE(ordinary.AsChild()->FindField(ibT("scale")).has_value());

	ibPrintParameters paper;
	paper.m_pageWidth = 80;
	paper.m_pageHeight = 200;
	paper.m_orientation = ibPageOrientation_Landscape;
	paper.m_marginLeft = 0;
	paper.m_marginTop = 15;
	paper.m_marginRight = 20;
	paper.m_marginBottom = 5;
	paper.m_scale = ibPrintScale_Percent;
	paper.m_scalePercent = 150;
	ibDataValue written;
	ASSERT_TRUE(ibPrintParametersMemory::WriteNode(written, paper));
	ibPrintParameters read;
	ASSERT_TRUE(ibPrintParametersMemory::ReadNode(written, read));
	EXPECT_TRUE(read == paper);
}

// ---------------------------------------------------------------------------
//  Write — the sheet into a file, in the format its name says (#802)
// ---------------------------------------------------------------------------

#include "backend/backend_exception.h"     // ibBackendRuntimeException — a name no format writes
#include "core/fileSystem.h"               // ibTextOf
#include "core/spreadsheet/sheetFormat.h"  // ibSheetFormatFor — the file read back as the client reads it

#include <filesystem>
#include <fstream>
#include <random>

namespace {

// A file of the test's own in the system's temporary folder, under the extension asked, removed with the holder.
struct WrittenFile {
	explicit WrittenFile(const char* extension) {
		static std::mt19937 engine{ std::random_device{}() };
		m_path = std::filesystem::temp_directory_path()
			/ ("oes-sheet-write-" + std::to_string(engine()) + "." + extension);
	}
	~WrittenFile() { std::error_code ignored; std::filesystem::remove(m_path, ignored); }
	ibString Name() const { return ibTextOf(m_path); }
	std::filesystem::path m_path;
};

// The script's sheet over `doc`, and its Write called as the interpreter calls a procedure.
void Write(const std::shared_ptr<ibSpreadsheetObject>& doc, const ibString& fileName)
{
	ibValue sheet = ibValue::CreateObject(wxT("SpreadsheetDocument"));
	ibValueSpreadsheetDocument* const document = sheet.ConvertToType<ibValueSpreadsheetDocument>();
	ASSERT_NE(nullptr, document);
	document->SetSpreadsheetDocument(doc);
	const long method = sheet.FindMethod(wxT("Write"));
	ASSERT_NE(ibNOT_FOUND, method);
	ASSERT_FALSE(sheet.HasRetVal(method)) << "Write is a procedure";
	ibValue name(fileName);
	ibValue* params[] = { &name };
	ASSERT_TRUE(sheet.CallAsProc(method, params, 1));
}

} // namespace

// THE FILE HOLDS WHAT THE SHEET SHOWS: a parameter cell by its value, a template filled in — not the names a template
// area carries, which is what the stored description holds until the area is put.
TEST(SpreadsheetDocument, Write_AnXlsxHoldsTheSheetAsItIsShown)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Invoice"));
	doc->SetCellValue(1, 0, wxT("Total"));
	doc->SetCellFillType(1, 0, ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter);
	doc->SetCellValue(1, 1, wxT("No. [Number] of [Date]"));
	doc->SetCellFillType(1, 1, ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate);
	doc->SetParameter(wxT("Total"), ibValue(ibT("paid in full")));
	doc->SetParameter(wxT("Number"), ibValue(ibT("15")));
	doc->SetParameter(wxT("Date"), ibValue(ibT("08.12.2026")));

	const WrittenFile file("xlsx");
	Write(doc, file.Name());

	const ibSheetFormat* const format = ibSheetFormatFor(file.Name());
	ASSERT_NE(nullptr, format);
	ibSpreadsheetDescription read;
	ASSERT_TRUE(format->ReadFile(file.Name(), read));
	EXPECT_EQ(wxT("Invoice"), read.GetCellValue(0, 0));
	EXPECT_EQ(wxT("paid in full"), read.GetCellValue(1, 0));
	EXPECT_EQ(wxT("No. 15 of 08.12.2026"), read.GetCellValue(1, 1));

	// …and the document written keeps what it holds: the template is not filled in by being written.
	EXPECT_EQ(ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter, doc->GetCellFillType(1, 0));
	EXPECT_EQ(wxT("Total"), doc->GetCellValue(1, 0));
}

TEST(SpreadsheetDocument, Write_TheExtensionChoosesTheFormat)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Tea"));

	const WrittenFile xlsx("XLSX"), oxl("oxl"), docx("docx");
	Write(doc, xlsx.Name());
	Write(doc, oxl.Name());
	Write(doc, docx.Name());

	// A zip for the two office formats; our own back as the sheet.
	for (const WrittenFile* office : { &xlsx, &docx }) {
		std::ifstream in(office->m_path, std::ios::binary);
		char head[2] = {};
		in.read(head, 2);
		EXPECT_EQ('P', head[0]);
		EXPECT_EQ('K', head[1]);
	}
	ibSpreadsheetDescription read;
	ASSERT_TRUE(ibSheetFormatFor(oxl.Name())->ReadFile(oxl.Name(), read));
	EXPECT_EQ(wxT("Tea"), read.GetCellValue(0, 0));
}

// A NAME NO FORMAT WRITES IS REFUSED, naming the file — not a quiet nothing a script would mail as an attachment.
TEST(SpreadsheetDocument, Write_ANameNoFormatWritesIsRefusedByName)
{
	auto doc = MakeDocument();
	doc->SetCellValue(0, 0, wxT("Tea"));
	const WrittenFile file("txt");
	try {
		Write(doc, file.Name());
		FAIL() << "a .txt was written as a sheet";
	}
	catch (const ibBackendRuntimeException& e) {
		EXPECT_NE(ibString::npos, e.GetErrorDescription().find(file.Name()));
	}
	EXPECT_FALSE(std::filesystem::exists(file.m_path));
}

////////////////////////////////////////////////////////////////////////////
// DRAWINGS OVER THE CELLS — a box held by two corners, showing what its type says (a picture), stored with the sheet,
// taken out with an area and put with it.
////////////////////////////////////////////////////////////////////////////

#include "core/memory/memoryStream.h"     // ibWriterMemory / ibReaderMemory — the clipboard's form
#include "core/serialize/dataBuilder.h"   // ibDataValue — the sheet's node

#include <sstream>

namespace {

// A drawing of its own size, 4 x 2 — a picture with sides to keep.
ibPicture TestPicture()
{
	return ibPicture::FromSvg(ibT("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"4\" height=\"2\">")
		ibT("<rect width=\"4\" height=\"2\" fill=\"red\"/></svg>"));
}

ibSpreadsheetDrawingDescription DrawingAt(int fromRow, int fromCol, int toRow, int toCol, const ibString& name = ibString())
{
	ibSpreadsheetDrawingDescription drawing;
	drawing.m_name = name;
	drawing.m_picture.m_picture = TestPicture();
	drawing.m_from.m_row = fromRow, drawing.m_from.m_col = fromCol, drawing.m_from.m_rowOffset = 3, drawing.m_from.m_colOffset = 5;
	drawing.m_to.m_row = toRow, drawing.m_to.m_col = toCol, drawing.m_to.m_rowOffset = 7;
	drawing.m_picture.m_size = ibPictureSize_Proportional;
	return drawing;
}

// Told of the drawings and of nothing else.
struct DrawingCounting : ibSpreadsheetNotifier {
	explicit DrawingCounting(int* told) : m_told(told) {}
	void ClearSpreadsheet() override {}
	void EnableEditing(bool) override {}
	void EnableGridLines(bool) override {}
	void EnableHeaders(bool) override {}
	void SetLangCode(const ibString&) override {}
	void SetRowSize(int, int) override {}
	void SetColSize(int, int) override {}
	void SetRowFreeze(int) override {}
	void SetColFreeze(int) override {}
	void SetCellBackgroundColour(int, int, const ibColour&) override {}
	void SetCellTextColour(int, int, const ibColour&) override {}
	void SetCellTextOrient(int, int, const int) override {}
	void SetCellFont(int, int, const ibFont&) override {}
	void SetCellAlignment(int, int, const int, const int) override {}
	void SetCellBorderLeft(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderRight(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderTop(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellBorderBottom(int, int, const ibSpreadsheetBorderDescription&) override {}
	void SetCellSize(int, int, int, int) override {}
	void SetCellFitMode(int, int, ibSpreadsheetCellDescription::ibFitMode) override {}
	void SetCellReadOnly(int, int, bool) override {}
	void AddRowBrake(int) override {}
	void AddColBrake(int) override {}
	void DeleteRowBrake(int) override {}
	void DeleteColBrake(int) override {}
	void SetRowBrake(int) override {}
	void SetColBrake(int) override {}
	void SetCellFillType(int, int, ibSpreadsheetFillType) override {}
	void SetCellValue(int, int, const ibString&) override {}
	void SetParameter(const ibString&, const ibVariant&) override {}
	void PutArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override {}
	void JoinArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override {}
	void DrawingsChanged() override { ++*m_told; }
	int* m_told;
};

} // namespace

TEST(SpreadsheetDocument, Drawing_TheNodeKeepsItsCornersItsFillItsNameAndItsBytes)
{
	ibSpreadsheetDescription source;
	source.SetCellValue(0, 0, wxT("Body diagram"));
	source.AddDrawing(DrawingAt(1, 2, 6, 8, wxT("Diagram")));

	ibDataValue node;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(node, source));
	ibSpreadsheetDescription read;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(node, read));

	ASSERT_EQ(1, read.GetDrawingCount());
	EXPECT_TRUE(*read.GetDrawingByIdx(0) == *source.GetDrawingByIdx(0));
	EXPECT_TRUE(read == source) << "a sheet with a drawing compares by it";
	EXPECT_FALSE(read.IsEmptySpreadsheet());

	read.ClearSpreadsheet();
	EXPECT_EQ(0, read.GetDrawingCount()) << "a cleared sheet has no drawings";
}

TEST(SpreadsheetDocument, Drawing_TheClipboardsFormKeepsItToo)
{
	ibSpreadsheetDescription source;
	source.SetCellValue(0, 0, wxT("x"));
	source.AddDrawing(DrawingAt(0, 0, 2, 2, wxT("Logo")));

	ibWriterMemory writer;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::SaveData(writer, source));
	ibReaderMemory reader(writer.buffer());
	ibSpreadsheetDescription read;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::LoadData(reader, read));
	EXPECT_TRUE(read == source);
}

// ⭐ ONE PUT WITH NO NAME IS NAMED D AND THE FIRST NUMBER FREE — the case not minded, a name given kept, a number freed
// taken again.
TEST(SpreadsheetDocument, Drawing_OneWithNoNameIsNamedDAndTheFirstNumberFree)
{
	ibSpreadsheetDescription sheet;
	sheet.AddDrawing(DrawingAt(0, 0, 1, 1));
	sheet.AddDrawing(DrawingAt(0, 0, 1, 1, wxT("d2")));
	sheet.AddDrawing(DrawingAt(0, 0, 1, 1));
	ASSERT_EQ(3, sheet.GetDrawingCount());
	EXPECT_EQ(wxT("D1"), sheet.GetDrawingByIdx(0)->m_name);
	EXPECT_EQ(wxT("d2"), sheet.GetDrawingByIdx(1)->m_name) << "a name given is kept";
	EXPECT_EQ(wxT("D3"), sheet.GetDrawingByIdx(2)->m_name) << "d2 is D2's, whatever its case";

	sheet.DeleteDrawing(0);
	sheet.AddDrawing(DrawingAt(0, 0, 1, 1));
	EXPECT_EQ(wxT("D1"), sheet.GetDrawingByIdx(2)->m_name) << "the number freed is taken again";
}

// ⭐ A LINE AND A RECTANGLE (#813) — their pen the box's, a rectangle's ground, the way a line goes: kept in both forms, one
// put with a type drawn from the first.
TEST(SpreadsheetDocument, Drawing_AShapeKeepsItsPenItsGroundAndItsWay)
{
	ibSpreadsheetDescription source;
	source.SetCellValue(0, 0, wxT("x"));
	ibSpreadsheetDrawingDescription line(ibDrawingType_Line), frame(ibDrawingType_Rectangle);
	EXPECT_EQ(ibPenStyle_Solid, line.m_border.m_style) << "with no pen it is nothing to see";
	EXPECT_EQ(ibPenStyle_Transparent, ibSpreadsheetDrawingDescription(ibDrawingType_Picture).m_border.m_style);
	line.m_to = ibSpreadsheetAnchor{ 0, 3, 0, 10 };
	line.m_shape.m_rising = true;
	line.m_border.m_width = 2;
	frame.m_from = ibSpreadsheetAnchor{ 1, 0, 0, 5 }, frame.m_to = ibSpreadsheetAnchor{ 4, 2, 0, 0 };
	frame.m_shape.m_backgroundColour = ibColour(255, 235, 156);
	source.AddDrawing(line);
	source.AddDrawing(frame);
	source.AddDrawing(ibSpreadsheetDrawingDescription(ibDrawingType_Rectangle));

	ibWriterMemory writer;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::SaveData(writer, source));
	ibReaderMemory reader(writer.buffer());
	ibSpreadsheetDescription fromData;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::LoadData(reader, fromData));
	EXPECT_TRUE(fromData == source) << "the clipboard's form";

	ibDataValue node;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(node, source));
	ibSpreadsheetDescription fromNode;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(node, fromNode));
	EXPECT_TRUE(fromNode == source) << "the node";
	ASSERT_EQ(3, fromNode.GetDrawingCount());
	EXPECT_FALSE(fromNode.GetDrawingByIdx(2)->m_shape.m_backgroundColour.IsOk()) << "no ground stays none, not black";
}

// ⭐ A TYPE A BUILD DOES NOT KNOW IS STEPPED OVER, in both forms — its content behind its length in the clipboard's, its
// own child in the node — and the drawings after it read as they were: a type added later (a chart) asks no new format.
TEST(SpreadsheetDocument, Drawing_ATypeItDoesNotKnowIsSteppedOver)
{
	ibSpreadsheetDescription source;
	source.SetCellValue(0, 0, wxT("x"));
	ibSpreadsheetDrawingDescription later = DrawingAt(0, 0, 1, 1, wxT("Chart"));
	later.m_type = static_cast<ibSpreadsheetDrawingType>(7);
	source.AddDrawing(later);
	source.AddDrawing(DrawingAt(2, 0, 4, 2, wxT("Logo")));

	ibWriterMemory writer;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::SaveData(writer, source));
	ibReaderMemory reader(writer.buffer());
	ibSpreadsheetDescription fromData;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::LoadData(reader, fromData));
	ASSERT_EQ(1, fromData.GetDrawingCount());
	EXPECT_TRUE(*fromData.GetDrawingByIdx(0) == *source.GetDrawingByIdx(1)) << "the clipboard's form";

	ibDataValue node;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(node, source));
	ibSpreadsheetDescription fromNode;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(node, fromNode));
	ASSERT_EQ(1, fromNode.GetDrawingCount());
	EXPECT_TRUE(*fromNode.GetDrawingByIdx(0) == *source.GetDrawingByIdx(1)) << "the node";
}

TEST(SpreadsheetDocument, Drawing_APartOfTheRowsCarriesTheDrawingsThatStartInIt)
{
	ibSpreadsheetDescription source;
	for (int row = 0; row < 10; row++)
		source.SetCellValue(row, 0, wxT("line"));
	source.AddDrawing(DrawingAt(2, 0, 4, 1, wxT("early")));
	source.AddDrawing(DrawingAt(7, 0, 12, 1, wxT("late")));   // runs on past the sheet's last row

	ibDataValue first, second;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(first, source, 0, 5));
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(second, source, 5, 5));

	ibSpreadsheetDescription read;
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(first, read, 0, 5));
	ASSERT_EQ(1, read.GetDrawingCount());
	EXPECT_EQ(wxT("early"), read.GetDrawingByIdx(0)->m_name);
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(second, read, 5, 5));
	ASSERT_EQ(2, read.GetDrawingCount());

	// …and the first part read again takes the place of what stood in its rows: one drawing there, not two
	ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(first, read, 0, 5));
	EXPECT_EQ(2, read.GetDrawingCount());
}

// ⭐ THE TEMPLATE'S WAY: an area taken out takes the drawings whose top left corner stands in it, moved to the area's
// origin; put below and joined to the right, they move with its cells.
TEST(SpreadsheetDocument, Drawing_AnAreaTakesTheDrawingsStartingInItAndPutsThemWithItsCells)
{
	auto templateDoc = MakeDocument();
	for (int row = 0; row < 8; row++)
		templateDoc->SetCellValue(row, 0, wxT("t"));
	templateDoc->GetSpreadsheetDesc().AddRowArea(wxT("Diagram"), 3, 5);
	templateDoc->AddDrawing(DrawingAt(4, 1, 9, 3, wxT("inside")));    // runs on below the area
	templateDoc->AddDrawing(DrawingAt(1, 1, 2, 2, wxT("outside")));

	auto area = std::make_shared<ibSpreadsheetObject>(templateDoc->GetAreaByName(wxT("Diagram"), wxEmptyString));
	ASSERT_EQ(1, area->GetSpreadsheetDesc().GetDrawingCount());
	const ibSpreadsheetDrawingDescription taken = *area->GetSpreadsheetDesc().GetDrawingByIdx(0);
	EXPECT_EQ(wxT("inside"), taken.m_name);
	EXPECT_EQ(1, taken.m_from.m_row) << "row 4 of the template is row 1 of an area starting at row 3";
	EXPECT_EQ(6, taken.m_to.m_row);
	EXPECT_EQ(3, taken.m_from.m_rowOffset) << "the offsets stay";

	auto result = MakeDocument();
	result->PutArea(area);
	result->PutArea(area);
	ASSERT_EQ(2, result->GetSpreadsheetDesc().GetDrawingCount());
	EXPECT_EQ(1, result->GetSpreadsheetDesc().GetDrawingByIdx(0)->m_from.m_row);
	EXPECT_EQ(4, result->GetSpreadsheetDesc().GetDrawingByIdx(1)->m_from.m_row) << "the second copy three rows down";

	const int colsBefore = result->GetNumberCols();
	result->JoinArea(area);
	ASSERT_EQ(3, result->GetSpreadsheetDesc().GetDrawingCount());
	EXPECT_EQ(1 + colsBefore, result->GetSpreadsheetDesc().GetDrawingByIdx(2)->m_from.m_col) << "joined to the right";

	// …and by coordinates the same: the rectangle's rows and columns
	const ibSpreadsheetDescription byPlace = templateDoc->GetArea(4, 5, 1, 2);
	ASSERT_EQ(1, byPlace.GetDrawingCount());
	EXPECT_EQ(0, byPlace.GetDrawingByIdx(0)->m_from.m_row);
	EXPECT_EQ(0, byPlace.GetDrawingByIdx(0)->m_from.m_col);
}

// ⭐ WHERE A PICTURE COMES FROM AND THE LINE ROUND ITS BOX GO WITH IT — the engine's by its id, the application's by its
// guid, a file's with its bytes — through the node a sheet travels in and the clipboard's form alike.
TEST(SpreadsheetDocument, Drawing_ItsPicturesSourceAndItsLineTravelInBothForms)
{
	ibPictureDescription file;
	file.m_type = ibPictureType::eFromFile;
	file.m_img_data.m_img_name = "logo.svg";
	const ibPictureDescription sources[] = { ibPictureDescription(ibPictureId(42)), ibPictureDescription(ibGuid(ibGuid::newGuid())), file };
	for (const ibPictureDescription& source : sources) {
		ibSpreadsheetDescription sheet;
		sheet.SetCellValue(0, 0, wxT("x"));
		ibSpreadsheetDrawingDescription drawing = DrawingAt(0, 0, 2, 2, wxT("Logo"));
		drawing.m_picture.SetPicture(source, TestPicture());
		drawing.m_border.m_style = ibPenStyle_Dot;
		drawing.m_border.m_width = 2;
		drawing.m_border.m_colour = ibColour(255, 0, 0);
		sheet.AddDrawing(drawing);

		ibDataValue node;
		ASSERT_TRUE(ibSpreadsheetDescriptionMemory::WriteNode(node, sheet));
		ibSpreadsheetDescription fromNode;
		ASSERT_TRUE(ibSpreadsheetDescriptionMemory::ReadNode(node, fromNode));
		ASSERT_EQ(1, fromNode.GetDrawingCount());
		EXPECT_TRUE(*fromNode.GetDrawingByIdx(0) == drawing) << "the node, a source of type " << source.m_type;

		ibWriterMemory writer;
		ASSERT_TRUE(ibSpreadsheetDescriptionMemory::SaveData(writer, sheet));
		ibReaderMemory reader(writer.buffer());
		ibSpreadsheetDescription fromData;
		ASSERT_TRUE(ibSpreadsheetDescriptionMemory::LoadData(reader, fromData));
		ASSERT_EQ(1, fromData.GetDrawingCount());
		EXPECT_TRUE(*fromData.GetDrawingByIdx(0) == drawing) << "the clipboard's form, a source of type " << source.m_type;
	}
}

// …A FILE'S SOURCE CARRIES THE PICTURE'S BYTES AND ITS SIZE, set with it: what it says and what is drawn are one.
TEST(SpreadsheetDocument, Picture_AFilesSourceIsThePictureItself)
{
	ibPictureDescription source;
	source.m_type = ibPictureType::eFromFile;
	source.m_img_data.m_img_name = "logo.svg";
	ibSpreadsheetPictureDescription picture;
	picture.SetPicture(source, TestPicture());

	const ibMemoryBuffer& bytes = picture.m_picture.GetData();
	EXPECT_EQ(std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen()), picture.m_pictureDesc.m_img_data.m_img_buffer);
	EXPECT_EQ(4u, picture.m_pictureDesc.m_img_data.m_width);
	EXPECT_EQ(2u, picture.m_pictureDesc.m_img_data.m_height);
	EXPECT_EQ("logo.svg", picture.m_pictureDesc.m_img_data.m_img_name);

	// …and the engine's names it alone: the bytes are what it was read as
	picture.SetPicture(ibPictureDescription(ibPictureId(42)), TestPicture());
	EXPECT_TRUE(picture.m_pictureDesc.m_img_data.m_img_buffer.empty());
	EXPECT_EQ(ibPictureId(42), picture.m_pictureDesc.m_class_identifier);
}

TEST(SpreadsheetDocument, Drawing_AVerbTellsWhatShowsTheSheet)
{
	int told = 0;
	auto doc = MakeDocument();
	auto notifier = doc->AddNotifier<DrawingCounting>(&told);
	doc->AddDrawing(DrawingAt(0, 0, 1, 1));
	doc->SetDrawing(0, DrawingAt(0, 0, 2, 2));
	doc->DeleteDrawing(0);
	doc->DeleteDrawing(0);   // nothing there: nothing told
	EXPECT_EQ(3, told);
	EXPECT_EQ(0, doc->GetSpreadsheetDesc().GetDrawingCount());
}

TEST(SpreadsheetDocument, Picture_ItFillsItsBoxAsItsSizeSays)
{
	ibSpreadsheetPictureDescription picture = DrawingAt(0, 0, 1, 1).m_picture;   // 4 x 2
	ibRect drawn;

	picture.m_size = ibPictureSize_Stretch;
	ASSERT_TRUE(picture.GetDrawRect(ibSize(100, 100), drawn));
	EXPECT_TRUE(drawn == ibRect(0, 0, 100, 100));

	picture.m_size = ibPictureSize_Proportional;
	ASSERT_TRUE(picture.GetDrawRect(ibSize(100, 100), drawn));
	EXPECT_TRUE(drawn == ibRect(0, 25, 100, 50)) << "its sides kept, in the middle";

	picture.m_size = ibPictureSize_Natural;
	ASSERT_TRUE(picture.GetDrawRect(ibSize(100, 100), drawn));
	EXPECT_TRUE(drawn == ibRect(0, 0, 4, 2)) << "its own size, from the corner";

	EXPECT_FALSE(picture.GetDrawRect(ibSize(0, 10), drawn)) << "no place, nothing to draw";
	picture.m_picture = ibPicture();
	EXPECT_FALSE(picture.GetDrawRect(ibSize(10, 10), drawn)) << "no picture, nothing to draw";
}

// AN OFFSET LARGER THAN ITS CELL RUNS ON INTO THE NEXT ONES — the point is where the sum ends, a hidden row passed over,
// and the sheet is shown on to it: a drawing there is printed whole, not cut at the row its corner names.
TEST(SpreadsheetDocument, Drawing_AnOffsetPastItsCellRunsOnIntoTheNextOnes)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, wxT("Body diagram"));
	sheet.SetRowSize(7, 0);   // hidden
	ibSpreadsheetDrawingDescription drawing = DrawingAt(1, 0, 5, 1);
	drawing.m_to.m_rowOffset = 100;   // rows of the default height from row 5 on: six of them and 10 into the next
	drawing.m_to.m_colOffset = s_defaultColWidth + 5;
	sheet.AddDrawing(drawing);

	const ibSpreadsheetAnchor point = sheet.GetAnchorPoint(drawing.m_to);
	EXPECT_EQ(12, point.m_row) << "rows 5, 6, 8, 9, 10, 11 passed, the hidden 7 among them";
	EXPECT_EQ(10, point.m_rowOffset);
	EXPECT_EQ(2, point.m_col);
	EXPECT_EQ(5, point.m_colOffset);

	EXPECT_EQ(13, sheet.GetShownRows()) << "on to the row the corner ends inside";
	EXPECT_EQ(3, sheet.GetShownCols());
}

namespace {

// A part of a workbook, by its name in it; empty when there is none.
std::string ZipEntry(const std::string& workbook, const ibString& wanted)
{
	std::istringstream in(workbook, std::ios::binary);
	ibZipReader zip(in);
	for (ibString name; zip.GetNextEntry(name); ) {
		ibMemoryBuffer bytes;
		if (name == wanted && zip.ReadEntry(bytes))
			return std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
	}
	return std::string();
}

} // namespace

TEST(SpreadsheetDocument, Write_AnXlsxCarriesAPictureAsTheSheetsDrawing)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, wxT("Body diagram"));
	sheet.AddDrawing(DrawingAt(1, 0, 6, 4, wxT("Diagram")));

	const ibSheetFormat* const format = ibSheetFormatFor(wxT("sheet.xlsx"));
	ASSERT_NE(nullptr, format);
	std::ostringstream out(std::ios::binary);
	ASSERT_TRUE(format->Write(out, sheet));
	const std::string bytes = out.str();
	EXPECT_NE(std::string::npos, bytes.find("xl/drawings/drawing1.xml"));
	EXPECT_NE(std::string::npos, bytes.find("xl/media/image1.png")) << "a drawing goes as the PNG it draws";

	// …and read back, the cells are still the cells
	std::istringstream in(bytes, std::ios::binary);
	ibSpreadsheetDescription read;
	ASSERT_TRUE(format->Read(in, read));
	EXPECT_EQ(wxT("Body diagram"), read.GetCellValue(0, 0));
}

// …and a line and a rectangle as a workbook's own shapes: a line turned over when it rises, a ground where there is one.
TEST(SpreadsheetDocument, Write_AnXlsxCarriesALineAndARectangle)
{
	ibSpreadsheetDescription sheet;
	sheet.SetCellValue(0, 0, wxT("Signed"));
	ibSpreadsheetDrawingDescription line(ibDrawingType_Line), frame(ibDrawingType_Rectangle);
	line.m_from = ibSpreadsheetAnchor{ 1, 0, 0, 0 }, line.m_to = ibSpreadsheetAnchor{ 3, 2, 0, 0 };
	line.m_shape.m_rising = true;
	frame.m_to = ibSpreadsheetAnchor{ 5, 3, 0, 0 };
	frame.m_border.m_style = ibPenStyle_Transparent;
	frame.m_shape.m_backgroundColour = ibColour(255, 235, 156);
	sheet.AddDrawing(line);
	sheet.AddDrawing(frame);

	const ibSheetFormat* const format = ibSheetFormatFor(wxT("sheet.xlsx"));
	ASSERT_NE(nullptr, format);
	std::ostringstream out(std::ios::binary);
	ASSERT_TRUE(format->Write(out, sheet));
	const std::string drawn = ZipEntry(out.str(), wxT("xl/drawings/drawing1.xml"));
	EXPECT_NE(std::string::npos, drawn.find("<a:xfrm flipV=\"1\">")) << drawn;
	EXPECT_NE(std::string::npos, drawn.find("prst=\"line\"")) << drawn;
	EXPECT_NE(std::string::npos, drawn.find("prst=\"rect\"><a:avLst/></a:prstGeom><a:solidFill><a:srgbClr val=\"FFEB9C\"/>")) << drawn;
}

////////////////////////////////////////////////////////////////////////////
// A SCRIPT'S DRAWINGS (SpreadsheetDocument.Drawings) — added, placed over cells, found by number or name, filled by
// their type's own members and taken away, each change going into the sheet itself.
////////////////////////////////////////////////////////////////////////////

#include "backend/system/value/valueBinaryData.h"   // …and the bytes one is made from
#include "backend/system/value/valueColour.h"       // a rectangle's ground
#include "backend/system/value/valuePicture.h"   // ibValuePicture — a drawing's picture as a script gives it

namespace {

ibValue Number(int number) { return ibValue(ibNumber(number)); }
ibValue Text(const ibString& text) { return ibValue(text); }

// A member of the sheet's runtime, read and written and called the way a script's statement reaches it.
ibValue Member(const ibValue& owner, const ibString& name)
{
	ibValue answer;
	ibValue* const held = owner.GetRef();
	EXPECT_TRUE(held->GetPropVal(held->FindProp(name), answer)) << name;
	return answer;
}

void SetMember(const ibValue& owner, const ibString& name, const ibValue& value)
{
	ibValue* const held = owner.GetRef();
	EXPECT_TRUE(held->SetPropVal(held->FindProp(name), value)) << name;
}

ibValue Called(const ibValue& owner, const ibString& name, std::vector<ibValue> args)
{
	std::vector<ibValue*> params;
	for (ibValue& arg : args)
		params.push_back(&arg);
	ibValue answer;
	ibValue* const held = owner.GetRef();
	EXPECT_TRUE(held->CallAsFunc(held->FindMethod(name), answer, params.data(), static_cast<long>(params.size()))) << name;
	return answer;
}

void Did(const ibValue& owner, const ibString& name, std::vector<ibValue> args)
{
	std::vector<ibValue*> params;
	for (ibValue& arg : args)
		params.push_back(&arg);
	ibValue* const held = owner.GetRef();
	EXPECT_TRUE(held->CallAsProc(held->FindMethod(name), params.data(), static_cast<long>(params.size()))) << name;
}

ibValue PictureType() { return ibValue::CreateEnumObject<ibValueEnumSpreadsheetDrawingType>(ibDrawingType_Picture); }

} // namespace

TEST(SpreadsheetDocument, Drawing_AScriptAddsOneNamedDAndPlacesItOverTheCellsItNames)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	const ibValue logo = Called(drawings, wxT("Add"), { PictureType() });

	const ibSpreadsheetDescription& sheet = document->GetSpreadsheetDesc();
	ASSERT_EQ(1, sheet.GetDrawingCount());
	EXPECT_EQ(wxT("D1"), sheet.GetDrawingByIdx(0)->m_name) << "named as one inserted in the editor is";
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_to == (ibSpreadsheetAnchor{ 1, 1, 0, 0 })) << "on the first cell till placed";
	EXPECT_EQ(wxT("D1"), Member(logo, wxT("Name")).GetString());
	EXPECT_EQ(ibDrawingType_Picture, Member(logo, wxT("Type")).ConvertToEnumValue<ibSpreadsheetDrawingType>());

	// …over rows 1 to 4 and columns 2 and 3, both ends included: its bottom right corner is the one after the last cell
	Did(logo, wxT("Place"), { Number(1), Number(2), Number(4), Number(3) });
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_from == (ibSpreadsheetAnchor{ 1, 2, 0, 0 }));
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_to == (ibSpreadsheetAnchor{ 5, 4, 0, 0 }));
	EXPECT_EQ(1, Called(drawings, wxT("Count"), {}).GetInteger());

	EXPECT_THROW(Did(logo, wxT("Place"), { Number(-1), Number(0), Number(1), Number(1) }), ibBackendRuntimeException);
	EXPECT_THROW(Did(logo, wxT("Place"), { Number(3), Number(0), Number(2), Number(1) }), ibBackendRuntimeException)
		<< "the last cell before the first";
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_from == (ibSpreadsheetAnchor{ 1, 2, 0, 0 })) << "a refused place changes nothing";
}

// ⭐ GetArea REFUSES A NAME THE TEMPLATE DOES NOT HAVE, IN EITHER HALF (#729): a missing row area answered Undefined,
// and a missing column block the whole row band — a legal area, so a routine trying a block printed the row twice.
TEST(SpreadsheetDocument, GetArea_RefusesANameTheTemplateDoesNotHave)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	document->GetSpreadsheetDesc().AddRowArea(wxT("Header"), 0, 1);
	document->GetSpreadsheetDesc().AddColArea(wxT("Money"), 2, 3);
	const ibValue sheet(document);

	EXPECT_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("NoSuchRows")) }), ibBackendRuntimeException);
	EXPECT_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("Header|NoSuchCols")) }), ibBackendRuntimeException);
	EXPECT_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("Header")), Text(wxT("NoSuchCols")) }), ibBackendRuntimeException);

	EXPECT_NO_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("Header")) }));
	EXPECT_NO_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("Header|Money")) }));
	EXPECT_NO_THROW(Called(sheet, wxT("GetArea"), { Text(wxT("|Money")) })) << "a column block alone is an area";
}

// ⭐ WHAT A DRAWING SHOWS IS ITS TYPE'S — a picture has Picture and PictureSize, and a file's picture is kept at its own
// size: through the server's picture door it came out at an icon's 16 x 16.
TEST(SpreadsheetDocument, Drawing_APictureTakesItsPictureAtItsOwnSizeAndHowItFillsItsBox)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue logo = Called(Member(ibValue(document), wxT("Drawings")), wxT("Add"), { PictureType() });
	ASSERT_NE(ibNOT_FOUND, logo.GetRef()->FindProp(wxT("Picture")));
	ASSERT_NE(ibNOT_FOUND, logo.GetRef()->FindProp(wxT("PictureSize")));

	ibPictureDescription file;
	file.m_type = ibPictureType::eFromFile;
	file.m_img_data.m_img_name = "logo.svg";
	const ibPicture picture = TestPicture();
	const ibMemoryBuffer& bytes = picture.GetData();
	file.m_img_data.m_img_buffer.assign(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
	// …and its sides, as a file read gives them (ibBackendPicture::LoadFromFile): a file's picture with none is no picture
	file.m_img_data.m_width = static_cast<unsigned int>(picture.GetSize().m_width);
	file.m_img_data.m_height = static_cast<unsigned int>(picture.GetSize().m_height);
	SetMember(logo, wxT("Picture"), ibValue::CreateObjectValue<ibValuePicture>(file));
	SetMember(logo, wxT("PictureSize"), ibValue::CreateEnumObject<ibValueEnumSpreadsheetPictureSize>(ibPictureSize_Natural));
	SetMember(logo, wxT("Name"), Text(wxT("Logo")));

	const ibSpreadsheetDrawingDescription& drawn = *document->GetSpreadsheetDesc().GetDrawingByIdx(0);
	EXPECT_EQ(wxT("Logo"), drawn.m_name);
	EXPECT_EQ(wxT("Logo"), logo.GetString()) << "String(drawing) is its name";
	EXPECT_EQ(ibPictureSize_Natural, drawn.m_picture.m_size);
	EXPECT_EQ(4, drawn.m_picture.m_picture.GetSize().m_width) << "the file's picture at its own size";
	EXPECT_EQ(2, drawn.m_picture.m_picture.GetSize().m_height);
	EXPECT_EQ(ibPictureType::eFromFile, drawn.m_picture.m_pictureDesc.m_type);

	// Held: the picture a property hands out lives as long as the value holding it — a temporary's is gone at the `;`.
	const ibValue held = Member(logo, wxT("Picture"));
	const ibValuePicture* const read = held.ConvertToType<ibValuePicture>();
	ASSERT_NE(nullptr, read);
	EXPECT_EQ("logo.svg", read->GetPictureDesc().m_img_data.m_img_name);
	EXPECT_EQ(ibPictureSize_Natural, Member(logo, wxT("PictureSize")).ConvertToEnumValue<ibSpreadsheetPictureSize>());
}

// …its picture made from its bytes too (#815): a logo read out of a record, a code the script has drawn.
TEST(SpreadsheetDocument, Drawing_APictureIsMadeFromItsBytes)
{
	const ibPicture picture = TestPicture();
	ibValue bytes(static_cast<ibValue*>(new ibValueBinaryData(picture.GetData())));
	ibValue* params[] = { &bytes };
	const ibValuePtr<ibValuePicture> made(new ibValuePicture());
	ASSERT_TRUE(made->Init(params, 1));

	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue logo = Called(Member(ibValue(document), wxT("Drawings")), wxT("Add"), { PictureType() });
	SetMember(logo, wxT("Picture"), ibValue(static_cast<ibValue*>(static_cast<ibValuePicture*>(made))));
	const ibPicture& held = document->GetSpreadsheetDesc().GetDrawingByIdx(0)->m_picture.m_picture;
	EXPECT_TRUE(held.IsOk());
	EXPECT_EQ(picture.GetSize().m_width, held.GetSize().m_width);

	const char text[] = "no picture";
	ibValue other(static_cast<ibValue*>(new ibValueBinaryData(text, sizeof(text))));
	ibValue* wrong[] = { &other };
	EXPECT_FALSE(ibValuePtr<ibValuePicture>(new ibValuePicture())->Init(wrong, 1)) << "bytes that are none are refused, as a file is";
}

// A line and a rectangle, each with its type's own members and none of a picture's.
TEST(SpreadsheetDocument, Drawing_AScriptPutsALineAndARectangle)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	const auto add = [&drawings](ibSpreadsheetDrawingType type) {
		return Called(drawings, wxT("Add"), { ibValue::CreateEnumObject<ibValueEnumSpreadsheetDrawingType>(type) }); };
	const ibValue line = add(ibDrawingType_Line), frame = add(ibDrawingType_Rectangle);
	EXPECT_EQ(ibNOT_FOUND, line.GetRef()->FindProp(wxT("Picture")));
	EXPECT_EQ(ibNOT_FOUND, line.GetRef()->FindProp(wxT("BackgroundColour")));
	SetMember(line, wxT("Rising"), ibValue(true));
	EXPECT_TRUE(Member(line, wxT("Rising")).GetBoolean());

	EXPECT_TRUE(Member(frame, wxT("BackgroundColour")).IsEmpty());
	SetMember(frame, wxT("BackgroundColour"), ibValue(static_cast<ibValue*>(new ibValueColour(ibColour(1, 2, 3)))));
	const ibSpreadsheetDrawingDescription* const held = document->GetSpreadsheetDesc().GetDrawingByIdx(1);
	EXPECT_TRUE(held->m_shape.m_backgroundColour == ibColour(1, 2, 3));
	SetMember(frame, wxT("BackgroundColour"), ibValue());
	EXPECT_FALSE(document->GetSpreadsheetDesc().GetDrawingByIdx(1)->m_shape.m_backgroundColour.IsOk()) << "Undefined takes it away";
}

TEST(SpreadsheetDocument, Drawing_AScriptFindsOneByItsNumberOrItsNameAndTakesItAway)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	const ibValue logo = Called(drawings, wxT("Add"), { PictureType() });
	SetMember(logo, wxT("Name"), Text(wxT("Logo")));
	Called(drawings, wxT("Add"), { PictureType() });   // D1: no other is called so now

	EXPECT_EQ(wxT("D1"), Member(Called(drawings, wxT("Get"), { Number(1) }), wxT("Name")).GetString());
	EXPECT_EQ(wxT("Logo"), Member(Called(drawings, wxT("Get"), { Text(wxT("LOGO")) }), wxT("Name")).GetString()) << "case aside";
	EXPECT_EQ(ibValueTypes::TYPE_EMPTY, Called(drawings, wxT("Get"), { Text(wxT("Seal")) }).GetType()) << "none such: Undefined";
	EXPECT_EQ(ibValueTypes::TYPE_EMPTY, Called(drawings, wxT("Get"), { Number(2) }).GetType());
	EXPECT_THROW(Called(drawings, wxT("Get"), { ibValue(true) }), ibBackendRuntimeException) << "neither a number nor a name";

	Did(drawings, wxT("Delete"), { Text(wxT("Seal")) });   // none such: nothing taken away
	const ibValuePtr<ibValueSpreadsheetDocument> other(new ibValueSpreadsheetDocument());
	Did(drawings, wxT("Delete"), { Called(Member(ibValue(other), wxT("Drawings")), wxT("Add"), { PictureType() }) });   // another sheet's
	EXPECT_EQ(2, Called(drawings, wxT("Count"), {}).GetInteger());

	Did(drawings, wxT("Delete"), { logo });   // …the drawing itself
	ASSERT_EQ(1, document->GetSpreadsheetDesc().GetDrawingCount());
	EXPECT_EQ(wxT("D1"), document->GetSpreadsheetDesc().GetDrawingByIdx(0)->m_name);
	Did(drawings, wxT("Delete"), { Number(0) });
	EXPECT_EQ(0, document->GetSpreadsheetDesc().GetDrawingCount());

	EXPECT_THROW(Member(logo, wxT("Name")), ibBackendRuntimeException) << "one the sheet has no more";
}

// ⭐ A DRAWING A SCRIPT HOLDS STAYS THAT DRAWING — held by the key its sheet gave it, not by its number: one before it
// taken away, it is still itself, and one added in its place after it went is not it.
TEST(SpreadsheetDocument, Drawing_OneAScriptHoldsStaysItselfWhenOneBeforeItIsTakenAway)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	const ibValue first = Called(drawings, wxT("Add"), { PictureType() });
	const ibValue logo = Called(drawings, wxT("Add"), { PictureType() });
	SetMember(logo, wxT("Name"), Text(wxT("Logo")));

	Did(drawings, wxT("Delete"), { first });
	EXPECT_EQ(wxT("Logo"), Member(logo, wxT("Name")).GetString()) << "its number moved, it did not";
	EXPECT_EQ(0, Called(drawings, wxT("Index"), { logo }).GetInteger());
	SetMember(logo, wxT("Left"), Number(10));   // …and a change keeps it the same drawing
	EXPECT_EQ(10, document->GetSpreadsheetDesc().GetDrawingByIdx(0)->m_from.m_colOffset);
	EXPECT_EQ(wxT("Logo"), Member(logo, wxT("Name")).GetString());

	Did(drawings, wxT("Delete"), { logo });
	Called(drawings, wxT("Add"), { PictureType() });   // in its place, at the number it had
	EXPECT_THROW(Member(logo, wxT("Name")), ibBackendRuntimeException) << "one added since is not it";
	EXPECT_THROW(Member(first, wxT("Name")), ibBackendRuntimeException);
}

// ⭐ AT A POSITION — Left, Top, Width and Height in the sheet's units (rows 15 high and columns 70 wide unless set), read
// from the cells it stands over; set, each corner is anchored anew in the cell its point falls in.
TEST(SpreadsheetDocument, Drawing_AScriptReadsAndSetsItsPlaceInTheSheetsUnits)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue logo = Called(Member(ibValue(document), wxT("Drawings")), wxT("Add"), { PictureType() });
	Did(logo, wxT("Place"), { Number(1), Number(2), Number(4), Number(3) });   // rows 1 to 4, columns 2 and 3
	EXPECT_EQ(140, Member(logo, wxT("Left")).GetInteger());
	EXPECT_EQ(15, Member(logo, wxT("Top")).GetInteger());
	EXPECT_EQ(140, Member(logo, wxT("Width")).GetInteger());
	EXPECT_EQ(60, Member(logo, wxT("Height")).GetInteger());

	// …moved, its size kept: 5 into column 1 and 10 into row 6, the far corner as far on
	SetMember(logo, wxT("Left"), Number(75));
	SetMember(logo, wxT("Top"), Number(100));
	const ibSpreadsheetDescription& sheet = document->GetSpreadsheetDesc();
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_from == (ibSpreadsheetAnchor{ 6, 1, 10, 5 }));
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_to == (ibSpreadsheetAnchor{ 10, 3, 10, 5 }));
	EXPECT_EQ(140, Member(logo, wxT("Width")).GetInteger());
	EXPECT_EQ(60, Member(logo, wxT("Height")).GetInteger());

	// …sized from that corner, which stays
	SetMember(logo, wxT("Width"), Number(35));
	SetMember(logo, wxT("Height"), Number(5));
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_from == (ibSpreadsheetAnchor{ 6, 1, 10, 5 }));
	EXPECT_TRUE(sheet.GetDrawingByIdx(0)->m_to == (ibSpreadsheetAnchor{ 7, 1, 0, 40 }));

	EXPECT_THROW(SetMember(logo, wxT("Left"), Number(-1)), ibBackendRuntimeException);
	EXPECT_EQ(75, Member(logo, wxT("Left")).GetInteger()) << "a refused place changes nothing";
}

// ⭐ THE DRAWINGS AS A COLLECTION — For Each walks them in the drawing order, [number] takes one from 0, and a named one is
// a property by its name, answered from the sheet when asked: renamed through the drawing itself, it is reached through
// the collection taken before at once.
TEST(SpreadsheetDocument, Drawing_AScriptWalksTheDrawingsAndTakesOneByNumberOrAsAPropertyByItsName)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	Called(drawings, wxT("Add"), { PictureType() });   // D1
	const ibValue logo = Called(drawings, wxT("Add"), { PictureType() });
	SetMember(logo, wxT("Name"), Text(wxT("Logo")));

	EXPECT_EQ(wxT("Logo"), Member(Member(drawings, wxT("Logo")), wxT("Name")).GetString()) << "renamed since";
	EXPECT_EQ(wxT("Logo"), Member(Member(drawings, wxT("LOGO")), wxT("Name")).GetString()) << "case aside";
	EXPECT_EQ(ibNOT_FOUND, drawings.GetRef()->FindProp(wxT("Seal")));

	std::vector<ibString> walked;
	const std::shared_ptr<ibValueIteratorState> state = drawings.GetRef()->CreateIterator();
	ASSERT_NE(nullptr, state);
	EXPECT_EQ(2, state->Remaining());
	for (ibValue drawing; state->MoveNext(drawing);)
		walked.push_back(Member(drawing, wxT("Name")).GetString());
	EXPECT_TRUE((std::vector<ibString>{ wxT("D1"), wxT("Logo") }) == walked) << "in the drawing order";

	ibValue taken;
	ASSERT_TRUE(drawings.GetRef()->GetAt(Number(1), taken));
	EXPECT_EQ(wxT("Logo"), Member(taken, wxT("Name")).GetString());
	EXPECT_THROW(drawings.GetRef()->GetAt(Number(2), taken), ibBackendRuntimeException) << "none past the last";

	EXPECT_EQ(1, Called(drawings, wxT("Index"), { logo }).GetInteger());
	const ibValuePtr<ibValueSpreadsheetDocument> other(new ibValueSpreadsheetDocument());
	EXPECT_EQ(-1, Called(drawings, wxT("Index"), { Called(Member(ibValue(other), wxT("Drawings")), wxT("Add"), { PictureType() }) }).GetInteger())
		<< "another sheet's";

	Did(drawings, wxT("Clear"), {});
	EXPECT_EQ(0, document->GetSpreadsheetDesc().GetDrawingCount());
	EXPECT_EQ(ibNOT_FOUND, drawings.GetRef()->FindProp(wxT("Logo"))) << "taken away: no property by its name";
}

// ⭐ A SHEET'S NAMED PLACES HOLD ITS NAMED DRAWINGS — a print form's logo is reached by name as its header is; a name an
// area has stays the area's.
TEST(SpreadsheetDocument, Drawing_TheSheetsAreasHoldItsNamedDrawingsAnAreasNameStayingTheAreas)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	document->GetSpreadsheetDesc().AddRowArea(wxT("Header"), 0, 2);
	const ibValue drawings = Member(ibValue(document), wxT("Drawings"));
	SetMember(Called(drawings, wxT("Add"), { PictureType() }), wxT("Name"), Text(wxT("Logo")));
	SetMember(Called(drawings, wxT("Add"), { PictureType() }), wxT("Name"), Text(wxT("Header")));

	const ibValue areas = Member(ibValue(document), wxT("Areas"));
	const ibValue logo = Member(areas, wxT("Logo"));
	EXPECT_EQ(wxT("SpreadsheetDrawing"), logo.GetClassName());
	EXPECT_EQ(wxT("Logo"), Member(logo, wxT("Name")).GetString());
	EXPECT_EQ(wxT("SpreadsheetAreaRange"), Member(areas, wxT("Header")).GetClassName()) << "the area's name stays the area's";
}

////////////////////////////////////////////////////////////////////////////
// A SCRIPT'S CELLS (SpreadsheetDocument.Area) — one cell or a rectangle of them, by their numbers from 0 or by a name: a
// named area, a drawing, an address in R1C1 counted from 1.
////////////////////////////////////////////////////////////////////////////

namespace {

ibString ValueAt(const ibValuePtr<ibValueSpreadsheetDocument>& document, int row, int col)
{
	return Member(Called(ibValue(document), wxT("Area"), { Number(row), Number(col) }), wxT("Value")).GetString();
}

} // namespace

// ⭐ A RECTANGLE — what is written goes into each of its cells and a border along its outer edge; it reads as its first.
TEST(SpreadsheetDocument, Area_ARectangleTakesAValueInEachCellAndABorderAlongItsOuterEdge)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	const ibValue area = Called(ibValue(document), wxT("Area"), { Number(1), Number(1), Number(2), Number(3) });
	SetMember(area, wxT("Value"), Text(wxT("x")));
	for (int row = 0; row <= 3; row++) {
		for (int col = 0; col <= 4; col++)
			EXPECT_EQ(row >= 1 && row <= 2 && col >= 1 && col <= 3 ? wxT("x") : wxT(""), ValueAt(document, row, col)) << row << ", " << col;
	}
	EXPECT_EQ(wxT("x"), Member(area, wxT("Value")).GetString());

	const ibValuePtr<ibValueSpreadsheetDocumentBorder> line(new ibValueSpreadsheetDocumentBorder(ibPenStyle_Solid));
	SetMember(area, wxT("BorderLeft"), line);
	SetMember(area, wxT("BorderBottom"), line);
	const ibSpreadsheetDescription& sheet = document->GetSpreadsheetDesc();
	EXPECT_EQ(ibPenStyle_Solid, sheet.GetCellBorderLeft(1, 1).m_style);
	EXPECT_EQ(ibPenStyle_Solid, sheet.GetCellBorderLeft(2, 1).m_style);
	EXPECT_EQ(ibPenStyle_Transparent, sheet.GetCellBorderLeft(1, 2).m_style) << "inside: no line";
	EXPECT_EQ(ibPenStyle_Solid, sheet.GetCellBorderBottom(2, 3).m_style);
	EXPECT_EQ(ibPenStyle_Transparent, sheet.GetCellBorderBottom(1, 3).m_style);

	// …and an enumeration's own member, as a script names it: the setter cast it to the enumeration's base and refused
	SetMember(area, wxT("AlignHorizontal"),
		ibValue::CreateEnumObject<ibValueEnumSpreadsheetHorizontalAlignment>(ibAlignmentHorz_Center));
	EXPECT_EQ(ibAlignmentHorz_Center, Member(Called(ibValue(document), wxT("Area"), { Number(2), Number(3) }), wxT("AlignHorizontal"))
		.ConvertToEnumValue<ibSpreadsheetAlignmentHorz>());

	EXPECT_THROW(Called(ibValue(document), wxT("Area"), { Number(2), Number(0), Number(1), Number(0) }), ibBackendRuntimeException)
		<< "the last before the first";
}

// ⭐ BY A NAME — a named area (of rows, the whole width; "Rows|Columns" where two cross), a drawing, else an address in
// R1C1: "R3C2", "R4C1:R4C2", whole rows and columns; none of these is refused.
TEST(SpreadsheetDocument, Area_ByANameIsANamedAreaADrawingOrAnAddressInR1C1)
{
	const ibValuePtr<ibValueSpreadsheetDocument> document(new ibValueSpreadsheetDocument());
	document->GetSpreadsheetDesc().AddRowArea(wxT("Header"), 0, 1);
	document->GetSpreadsheetDesc().AddColArea(wxT("Amount"), 2, 2);
	SetMember(Called(ibValue(document), wxT("Area"), { Number(4), Number(3) }), wxT("Value"), Text(wxT("end")));   // 5 rows, 4 columns

	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("Header")) }), wxT("Value"), Text(wxT("h")));
	EXPECT_EQ(wxT("h"), ValueAt(document, 1, 3)) << "the whole width";
	EXPECT_EQ(wxT(""), ValueAt(document, 2, 0));
	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("Header|Amount")) }), wxT("Value"), Text(wxT("i")));
	EXPECT_EQ(wxT("i"), ValueAt(document, 0, 2));
	EXPECT_EQ(wxT("i"), ValueAt(document, 1, 2));
	EXPECT_EQ(wxT("h"), ValueAt(document, 0, 1));
	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("Header|")) }), wxT("Value"), Text(wxT("w")));
	EXPECT_EQ(wxT("w"), ValueAt(document, 1, 2)) << "\"Rows|\": the rows, the whole width, as GetArea takes it";

	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("R3C2")) }), wxT("Value"), Text(wxT("a")));
	EXPECT_EQ(wxT("a"), ValueAt(document, 2, 1)) << "counted from 1 as R1C1 is written";
	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("r4c1:R4C2")) }), wxT("Value"), Text(wxT("b")));
	EXPECT_EQ(wxT("b"), ValueAt(document, 3, 0));
	EXPECT_EQ(wxT("b"), ValueAt(document, 3, 1));
	EXPECT_EQ(wxT(""), ValueAt(document, 3, 2));
	SetMember(Called(ibValue(document), wxT("Area"), { Text(wxT("C4")) }), wxT("Value"), Text(wxT("c")));
	EXPECT_EQ(wxT("c"), ValueAt(document, 0, 3)) << "the whole height";
	EXPECT_EQ(wxT("c"), ValueAt(document, 4, 3));

	const ibValue logo = Called(Member(ibValue(document), wxT("Drawings")), wxT("Add"), { PictureType() });
	SetMember(logo, wxT("Name"), Text(wxT("Logo")));
	const ibValue drawn = Called(ibValue(document), wxT("Area"), { Text(wxT("logo")) });
	EXPECT_EQ(wxT("SpreadsheetDrawing"), drawn.GetClassName());
	EXPECT_EQ(wxT("Logo"), Member(drawn, wxT("Name")).GetString());

	for (const ibString& wrong : { ibString(wxT("Seal")), ibString(wxT("Header|Seal")), ibString(wxT("R0C1")), ibString(wxT("R2:C4")),
			ibString(wxT("R3C5:R2C2")), ibString(wxT("R2C")) })
		EXPECT_THROW(Called(ibValue(document), wxT("Area"), { Text(wrong) }), ibBackendRuntimeException) << wrong;
}
