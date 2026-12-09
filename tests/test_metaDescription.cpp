// =============================================================================
// OES Enterprise — ibMetaDescription tests
//
// ibMetaDescription (core/description/typeDescription.h) is a list of application's metaIds (core/appMetaId.h) — the
// metadata-side "allowed types" for the binding descriptions (Owner, Generation,
// RegisterRecord, ChartOfAccounts, ChartOfCharacteristicTypes). metaId, not guid,
// because it lives INSIDE the metadata tree (a guid->id resolve at load would hit
// not-yet-loaded refs). Pure — no DB.
// =============================================================================

#include <gtest/gtest.h>
#include <vector>
#include "core/description/typeDescription.h"   // ibMetaDescription

TEST(MetaDescription, DefaultIsNotOk) {
    ibMetaDescription md;
    EXPECT_FALSE(md.IsOk());
    EXPECT_EQ(md.GetTypeCount(), 0u);
}

TEST(MetaDescription, SingleId) {
    ibMetaDescription md(ibAppMetaId(0, 42));
    EXPECT_TRUE(md.IsOk());
    EXPECT_EQ(md.GetTypeCount(), 1u);
    EXPECT_TRUE(md.ContainMetaType(ibAppMetaId(0, 42)));
    EXPECT_FALSE(md.ContainMetaType(ibAppMetaId(0, 43)));
    EXPECT_EQ(md.GetByIdx(0), ibAppMetaId(0, 42));
}

TEST(MetaDescription, MultipleIds) {
    ibMetaDescription md(std::vector<ibAppMetaId>{ ibAppMetaId(0, 1), ibAppMetaId(0, 2), ibAppMetaId(0, 3) });
    EXPECT_EQ(md.GetTypeCount(), 3u);
    EXPECT_TRUE(md.ContainMetaType(ibAppMetaId(0, 2)));
    EXPECT_FALSE(md.ContainMetaType(ibAppMetaId(0, 9)));
}

TEST(MetaDescription, AppendAndClear) {
    ibMetaDescription md;
    md.AppendMetaType(ibAppMetaId(0, 10));
    md.AppendMetaType(ibAppMetaId(0, 20));
    EXPECT_EQ(md.GetTypeCount(), 2u);
    md.ClearMetaType();
    EXPECT_FALSE(md.IsOk());
}

TEST(MetaDescription, SetDefaultReplaces) {
    ibMetaDescription md(ibAppMetaId(0, 1));
    md.SetDefaultMetaType(ibAppMetaId(0, 99));     // clears, then appends
    EXPECT_EQ(md.GetTypeCount(), 1u);
    EXPECT_TRUE(md.ContainMetaType(ibAppMetaId(0, 99)));
    EXPECT_FALSE(md.ContainMetaType(ibAppMetaId(0, 1)));
}
