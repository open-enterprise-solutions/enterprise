// =============================================================================
// OES Enterprise — ibPhysicalFieldName: "fld<id>", spelled without a format string
//
// Every metadata column is stored under the name its metaId spells, and every cell
// of every read is found by it. The name used to be printed through "fld%i"; it is
// now counted and laid down by hand (metaAttributeObject.h), which is exactly the
// kind of code that is right for the ids anyone tries and wrong at the edges — so
// the edges are pinned: zero, one digit, a carry, the top of the int range, and the
// ids an int reads as negative.
//
// A metaId is an UNSIGNED 32-bit number: an int that reads negative is the upper
// half of that range and is spelled as the std::uint32_t it is — there is no minus in a
// field name (Max, 2026-09-12: "-23456 -> fld + u32"). The name is the application's metaId's
// (core/appMetaId.h, ibAppMetaId): the application's own, package 0, spelled as it always was,
// a package's with its id in the high half. Pure.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/metaCollection/attribute/metaAttributeObject.h"

TEST(PhysicalFieldName, SpellsTheIdAfterThePrefix) {
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 1461)), wxT("fld1461"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 7)),    wxT("fld7"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 10)),   wxT("fld10"));   // a carry into a second digit
}

TEST(PhysicalFieldName, ZeroIsOneDigit) {
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 0)), wxT("fld0"));
}

TEST(PhysicalFieldName, TheTopOfTheIntRangeFits) {
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 2147483647)), wxT("fld2147483647"));
}

// Read as negative, spelled as the std::uint32_t it is: ten digits at most, and never a sign.
TEST(PhysicalFieldName, ANegativeIntIsSpelledAsItsUnsignedValue) {
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, -23456)),          wxT("fld4294943840"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, -1)),              wxT("fld4294967295"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, -2147483647 - 1)), wxT("fld2147483648"));
}

// A package's column carries its package after its metaId: package 1's metaId 1005 is fld1005_1, and the root's 1005
// stays fld1005 — two columns, never one.
TEST(PhysicalFieldName, APackagesNumberGoesAfterTheMetaId) {
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(1, 1005)), wxT("fld1005_1"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(0, 1005)), wxT("fld1005"));
    EXPECT_EQ(ibPhysicalFieldName(ibAppMetaId(ibAppMetaId::kPackageIdEnd - 1, -1)), wxT("fld4294967295_2097151"));
}

// The same spelling after any prefix — a table's class, a tabular section's, an index's.
TEST(PhysicalFieldName, AnyPrefixSpellsTheIdTheSameWay) {
    EXPECT_EQ(ibPhysicalName(wxT("Catalog"), ibAppMetaId(0, 1460)), wxT("Catalog1460"));
    EXPECT_EQ(ibPhysicalName(wxT("Catalog1460_VT"), ibAppMetaId(23, 1001)), wxT("Catalog1460_VT1001_23"));
    EXPECT_EQ(ibPhysicalName(ibString(), ibAppMetaId(0, 0)), wxT("0"));
    ibString longPrefix;   // past the room the name is laid down in at once
    for (int at = 0; at < 200; ++at)
        longPrefix += ibT('P');
    EXPECT_EQ(ibPhysicalName(longPrefix, ibAppMetaId(5, 7)), longPrefix + ibT("7_5"));
}
