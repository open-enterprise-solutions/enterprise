// =============================================================================
// OES Enterprise — ibTypeDescription tests
//
// ibTypeDescription (core/description/typeDescription.h) is the attribute type model:
// a list of allowed type CLSIDs + number/date/string qualifiers (precision,
// scale, length). Every attribute, query column and DDL column carries one, so
// its predicates (ContainType), qualifiers and value-equality are load-bearing.
// Pure — no DB / appData.
// =============================================================================

#include <gtest/gtest.h>
#include <vector>
#include "core/description/typeDescription.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode - the node a description is kept as

// ---------------------------------------------------------------------------
// Construction + validity
// ---------------------------------------------------------------------------

TEST(TypeDescription, DefaultIsNotOk) {
    ibTypeDescription td;
    EXPECT_FALSE(td.IsOk());
    EXPECT_EQ(td.GetClsidCount(), 0u);
}

// Whether a type holds a class of a kind is asked of the type: of none, of one, among others, of a family.
TEST(TypeDescription, ContainKind) {
    const ibClassId goods = reference_to_clsid(ibAppMetaId(0, 42), clsid_metaclass(metadata_to_clsid("MD_CAT")));
    EXPECT_FALSE(ibTypeDescription().ContainKind(ibClassKind_Reference));
    EXPECT_FALSE(ibTypeDescription(g_valueStringCLSID).ContainKind(ibClassKind_Reference));
    EXPECT_FALSE(ibTypeDescription(object_to_clsid(ibAppMetaId(0, 42))).ContainKind(ibClassKind_Reference)) << "an object is no reference";
    EXPECT_TRUE(ibTypeDescription(goods).ContainKind(ibClassKind_Reference));
    EXPECT_TRUE(ibTypeDescription(clsid_any_of(goods)).ContainKind(ibClassKind_Reference)) << "a family of references is one";
    ibTypeDescription several(g_valueStringCLSID);
    several.AppendMetaType(goods);
    EXPECT_TRUE(several.ContainKind(ibClassKind_Reference));
    EXPECT_TRUE(several.ContainKind(ibClassKind_Primitive)) << "each kind of a composite type answers";
    EXPECT_FALSE(several.ContainKind(ibClassKind_Object));
    EXPECT_TRUE(ibTypeDescription(object_to_clsid(ibAppMetaId(0, 42))).ContainKind(ibClassKind_Object));
}

TEST(TypeDescription, SingleClsidIsOk) {
    ibTypeDescription td(g_valueNumberCLSID);
    EXPECT_TRUE(td.IsOk());
    EXPECT_EQ(td.GetClsidCount(), 1u);
    EXPECT_EQ(td.GetFirstClsid(), g_valueNumberCLSID);
}

TEST(TypeDescription, MultiTypeList) {
    ibTypeDescription td(std::vector<ibClassId>{ g_valueNumberCLSID, g_valueStringCLSID });
    EXPECT_EQ(td.GetClsidCount(), 2u);
    EXPECT_EQ(td.GetByIdx(0), g_valueNumberCLSID);
    EXPECT_TRUE(td.ContainType(g_valueNumberCLSID));
    EXPECT_TRUE(td.ContainType(g_valueStringCLSID));
}

// A date made of its class alone keeps its time: the constructor is AppendMetaType's road. It took the default data's
// date-only, and every moment of a type made so came back at midnight — the journal's Date, a date parameter's output
// (2026-11-17).
TEST(TypeDescription, ADateMadeOfItsClassKeepsItsTime) {
    EXPECT_EQ(ibTypeDescription(g_valueDateCLSID).GetDateFraction(), ibDateFractions::ibDateFractions_DateTime);
    EXPECT_EQ(ibTypeDescription(std::vector<ibClassId>{ g_valueStringCLSID, g_valueDateCLSID }).GetDateFraction(),
        ibDateFractions::ibDateFractions_DateTime);

    ibTypeDescription appended;
    appended.AppendMetaType(g_valueDateCLSID);
    EXPECT_TRUE(ibTypeDescription(g_valueDateCLSID) == appended);
}

// ---------------------------------------------------------------------------
// ContainType
// ---------------------------------------------------------------------------

TEST(TypeDescription, ContainTypeByValType) {
    ibTypeDescription td(g_valueNumberCLSID);
    EXPECT_TRUE(td.ContainType(ibValueTypes::TYPE_NUMBER));
    EXPECT_FALSE(td.ContainType(ibValueTypes::TYPE_STRING));
}

TEST(TypeDescription, ContainTypeByClsid) {
    ibTypeDescription td(g_valueStringCLSID);
    EXPECT_TRUE(td.ContainType(g_valueStringCLSID));
    EXPECT_FALSE(td.ContainType(g_valueNumberCLSID));
}

// ---------------------------------------------------------------------------
// Qualifiers (precision / scale / length)
// ---------------------------------------------------------------------------

TEST(TypeDescription, NumberQualifier) {
    ibTypeDescription td(g_valueNumberCLSID);
    td.SetNumber(18, 2);
    EXPECT_EQ((int)td.GetPrecision(), 18);
    EXPECT_EQ((int)td.GetScale(), 2);
}

TEST(TypeDescription, StringQualifier) {
    ibTypeDescription td(g_valueStringCLSID);
    td.SetString(50);
    EXPECT_EQ((int)td.GetLength(), 50);
}

TEST(TypeDescription, SetNumberAddsTheType) {
    ibTypeDescription td;            // empty
    td.SetNumber(10, 0);
    EXPECT_TRUE(td.ContainType(ibValueTypes::TYPE_NUMBER));
    EXPECT_TRUE(td.IsOk());
}

// ---------------------------------------------------------------------------
// Equality — type list AND qualifiers must match
// ---------------------------------------------------------------------------

TEST(TypeDescription, EqualSameTypeAndQualifier) {
    ibTypeDescription a(g_valueNumberCLSID); a.SetNumber(18, 2);
    ibTypeDescription b(g_valueNumberCLSID); b.SetNumber(18, 2);
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a != b);
}

TEST(TypeDescription, UnequalOnDifferentScale) {
    ibTypeDescription a(g_valueNumberCLSID); a.SetNumber(18, 2);
    ibTypeDescription b(g_valueNumberCLSID); b.SetNumber(18, 4);
    EXPECT_TRUE(a != b);
}

TEST(TypeDescription, UnequalOnDifferentType) {
    ibTypeDescription a(g_valueNumberCLSID);
    ibTypeDescription b(g_valueStringCLSID);
    EXPECT_TRUE(a != b);
}

// ---------------------------------------------------------------------------
// Clear
// ---------------------------------------------------------------------------

TEST(TypeDescription, ClearMakesEmpty) {
    ibTypeDescription td(g_valueNumberCLSID);
    ASSERT_TRUE(td.IsOk());
    td.ClearMetaType();
    EXPECT_FALSE(td.IsOk());
    EXPECT_EQ(td.GetClsidCount(), 0u);
}

// ---------------------------------------------------------------------------
// The node it is kept as
// ---------------------------------------------------------------------------

// A node with no list of types says nothing of the type: what was held stays. An empty list does - no type chosen.
TEST(TypeDescription, ANodeWithoutTheListOfTypesLeavesTheTypeStanding) {
    ibTypeDescription held(g_valueStringCLSID);
    const auto other = std::make_shared<ibDataNode>();
    other->SetValue(ibT("types"), ibString(ibT("String")));
    other->SetValue(ibT("length"), 0);
    EXPECT_TRUE(ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(other), held));
    EXPECT_EQ(held.GetFirstClsid(), g_valueStringCLSID);
    EXPECT_EQ(held.GetLength(), 10);

    ibDataValue none;
    ASSERT_TRUE(ibTypeDescriptionMemory::WriteNode(none, ibTypeDescription()));
    EXPECT_TRUE(ibTypeDescriptionMemory::ReadNode(none, held));
    EXPECT_EQ(held.GetClsidCount(), 0u);
}
