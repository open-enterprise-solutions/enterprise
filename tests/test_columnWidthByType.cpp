// =============================================================================
// OES Enterprise — a column's width by its type (docs/private/column-widths-by-type.md).
//
// A column whose width is not set asks for what its type needs, in characters: the server answers
// (ibBackendTypeApplicationFactory::GetWidthFromColumn) and each client turns it into pixels with its own
// font. A simple type is measured — a string, a number, a date, a boolean; a reference, and any other type
// that is not a simple one, takes one width for all; a composite type its widest member; no type, nothing.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/backend_localization.h"   // ibTranslateString — a format as an application keeps it
#include "backend/backend_type.h"
#include "backend/metaCollection/metaObject.h"   // g_metaCatalogCLSID — a reference's metaclass
#include "core/formatString.h"

namespace {

// The width a type is shown in through the format it gives itself — a column with no format of its own.
unsigned int WidthOf(const ibTypeDescription& type)
{
	ibFormatString format;
	ibFormatString::FromTypeDesc(type, format);
	return ibBackendTypeApplicationFactory::GetWidthFromColumn(format, type);
}

ibTypeDescription StringOf(unsigned short length)
{
	return ibTypeDescription(g_valueStringCLSID, ibTypeDescription::ibTypeData(length));
}

// A catalog's reference, by its id alone: no application is needed to say how wide one is.
constexpr ibClassId g_goodsRefCLSID = reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(g_metaCatalogCLSID));

} // namespace

// A string is as wide as its length and one more, its letters wider than the digit a character is counted by: `ДТ-00000217`
// of eleven lost its end. Kept between 3 and 40; one of no length is 30.
TEST(ColumnWidthByType, AStringIsItsLength)
{
	EXPECT_EQ(WidthOf(StringOf(5)), 6u);
	EXPECT_EQ(WidthOf(StringOf(1)), 3u);
	EXPECT_EQ(WidthOf(StringOf(100)), 40u);
	EXPECT_EQ(WidthOf(StringOf(0)), 30u);
}

// A tabular section's line number, Number(6,0) that holds no sign: six digits and the space of their group, as a
// number is presented (`999 999`).
TEST(ColumnWidthByType, ALineNumberIsSixDigits)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(6, 0, true))), 7u);
}

// A number is its widest figure as the format prints it: the sign, the point, the fraction, the group separators.
TEST(ColumnWidthByType, ANumberCountsItsFractionAndSeparators)
{
	const ibTypeDescription type(g_valueNumberCLSID, ibTypeDescription::ibTypeData(15, 2));
	ibFormatString format = ibFormatString::Parse(wxT("NGS= "));
	ibFormatString::FromTypeDesc(type, format);
	const unsigned int width = ibBackendTypeApplicationFactory::GetWidthFromColumn(format, type);
	EXPECT_EQ(width, format.Apply(ibNumber(ibString(wxT("-9999999999999.99")))).length());
	EXPECT_GT(width, 15u + 2u) << "the sign, the point and the group separators count";
}

// An amount with no format of its own counts the digit groups its type gives it: Number(15,2) is `-9 999 999 999 999.99`.
TEST(ColumnWidthByType, AnAmountCountsItsGroups)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(15, 2))), 21u);
}

// A number nobody bounded — an average, a product — asks for twelve.
TEST(ColumnWidthByType, AnUnboundedNumberIsTwelve)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueNumberCLSID, ibTypeDescription::ibTypeData(0, 0))), 12u);
}

// A date is its pattern printed: a date alone, a time alone, both.
TEST(ColumnWidthByType, ADateIsItsPattern)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueDateCLSID, ibTypeDescription::ibTypeData(ibDateFractions_Date))), 10u);
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueDateCLSID, ibTypeDescription::ibTypeData(ibDateFractions_Time))), 8u);
	EXPECT_EQ(WidthOf(ibTypeDescription(g_valueDateCLSID, ibTypeDescription::ibTypeData(ibDateFractions_DateTime))), 19u);
}

// A boolean is the longer of its texts, or a tick box.
TEST(ColumnWidthByType, ABooleanIsItsTexts)
{
	const ibTypeDescription type(g_valueBooleanCLSID);
	EXPECT_EQ(WidthOf(type), 3u);
	EXPECT_EQ(ibBackendTypeApplicationFactory::GetWidthFromColumn(ibFormatString::Parse(wxT("BF=No; BT=Yes")), type), 3u);
	EXPECT_EQ(ibBackendTypeApplicationFactory::GetWidthFromColumn(ibFormatString::Parse(wxT("BF=Disabled; BT=Enabled")), type), 8u);
}

// A reference is not measured: every one takes the width of a text whose length its type does not say.
TEST(ColumnWidthByType, AReferenceIsOneWidthForAll)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(g_goodsRefCLSID)), 30u);
}

// A composite type asks for its widest member.
TEST(ColumnWidthByType, CompositeTakesItsWidest)
{
	EXPECT_EQ(WidthOf(ibTypeDescription(std::vector<ibClassId>{ g_valueStringCLSID, g_goodsRefCLSID }, ibTypeDescription::ibTypeData(5))), 30u);
	EXPECT_EQ(WidthOf(ibTypeDescription(std::vector<ibClassId>{ g_valueStringCLSID, g_valueDateCLSID }, ibTypeDescription::ibTypeData(5))), 10u)
		<< "a date alone, wider than String(5)";
}

// No type: nothing to show by type — the column's caption gives its width.
TEST(ColumnWidthByType, NoTypeGivesZero)
{
	EXPECT_EQ(WidthOf(ibTypeDescription()), 0u);
}

// ⭐ A FORMAT IN QUOTES IS A FORMAT, not a translation into a language called DF (`DF='MMMM yyyy'` is written as
// `uk = 'MMMM yyyy'` is): read in the language in force it lost its code, and the date was shown as its type shows it.
TEST(FormatText, AQuotedFormatKeepsItsCode)
{
	const auto shown = [](const ibString& written) {
		ibString scratch;
		ibFormatString format;
		const bool read = ibFormatString::Parse(
			ibBackendTypeApplicationFactory::GetFormatText(ibTranslateString(written), scratch), format);
		return read ? format.Apply(ibVariant(ibDateTime(2026, 10, 1))) : ibString();
	};
	EXPECT_EQ(shown(ibT("DF=yyyy.MM")), ibString(ibT("2026.10")));
	EXPECT_EQ(shown(ibT("DF='yyyy.MM'")), ibString(ibT("2026.10")));
	EXPECT_EQ(shown(ibT("NFD=2; DF='yyyy.MM'")), ibString(ibT("2026.10"))) << "beside another code";
	EXPECT_EQ(shown(ibT("en = 'DF=yyyy.MM'; uk = 'DF=yyyy.MM'")), ibString(ibT("2026.10"))) << "one written in several languages";
}
