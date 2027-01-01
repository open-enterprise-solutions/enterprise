// =============================================================================
// OES Enterprise — CLSID kind-typing tests
//
// ibClassId = [63:56] code (1 byte) | [55:0] body (56 bits), see clsid.h.
//   * static types: code = the kind, the registrar family; body = ib_clsid_hash(name) & 56-bit.
//   * dynamic metaobject values: code = the kind and the metaclass, one of the kind's block; body = the application's
//     metaId — the package (55:32) above the metaId (31:0), core/appMetaId.h — constructive. With package 0 (most of
//     these tests) the body is the metaId itself.
// string_to_clsid is GONE — every callsite uses a per-kind generator (value_to_clsid, …).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <set>
#include "backend/backend_core.h"
#include "core/clsid.h"

// --- the underlying FNV-1a hash is still deterministic (it is the body source) ---
TEST(ClsidTest, HashIsDeterministic) {
    EXPECT_NE(ib_clsid_hash("VL_NUMB"), 0u);
    EXPECT_EQ(ib_clsid_hash("VL_NUMB"), ib_clsid_hash("VL_NUMB"));
    EXPECT_NE(ib_clsid_hash("A"), ib_clsid_hash("AA"));   // length folded in
}

// --- make_clsid bakes the kind into the high byte; body = masked hash ---
TEST(ClsidTest, MakeClsidPacksKindInHighByte) {
    const ibClassId id = make_clsid("VL_NUMB", ibClassKind_Value);
    EXPECT_EQ(clsid_kind(id), ibClassKind_Value);
    EXPECT_EQ(static_cast<unsigned char>(id >> 56),
              static_cast<unsigned char>(ibClassKind_Value));
    EXPECT_EQ(id & kIbClsidBodyMask, ib_clsid_hash("VL_NUMB") & kIbClsidBodyMask);
}

// --- every per-kind generator stamps its own kind ---
TEST(ClsidTest, PerKindGeneratorsSetKind) {
    EXPECT_EQ(clsid_kind(primitive_to_clsid("X")), ibClassKind_Primitive);
    EXPECT_EQ(clsid_kind(value_to_clsid("X")),     ibClassKind_Value);
    EXPECT_EQ(clsid_kind(control_to_clsid("X")),   ibClassKind_Control);
    EXPECT_EQ(clsid_kind(system_to_clsid("X")),    ibClassKind_System);
    EXPECT_EQ(clsid_kind(enum_to_clsid("X")),      ibClassKind_Enum);
    EXPECT_EQ(clsid_kind(context_to_clsid("X")),   ibClassKind_Context);
    EXPECT_EQ(clsid_kind(metadata_to_clsid("X")),  ibClassKind_Metadata);
    EXPECT_EQ(clsid_kind(picture_to_clsid("X")),   ibClassKind_Picture);
}

// --- stateless Is* helpers read the kind byte — NO metadata lookup ---
TEST(ClsidTest, StatelessKindHelpers) {
    EXPECT_TRUE (IsReference(reference_to_clsid(ibAppMetaId(0, 42))));
    EXPECT_FALSE(IsReference(object_to_clsid(ibAppMetaId(0, 42))));
    EXPECT_FALSE(IsReference(value_to_clsid("VL_X")));
    EXPECT_TRUE (IsObject(object_to_clsid(ibAppMetaId(0, 7))));
    EXPECT_TRUE (IsObject(externalObject_to_clsid(ibAppMetaId(0, 7))));   // external object still IsObject
    EXPECT_TRUE (IsManager(manager_to_clsid(ibAppMetaId(0, 7))));
    EXPECT_TRUE (IsManager(externalManager_to_clsid(ibAppMetaId(0, 7))));
    EXPECT_TRUE (IsTabularSection(tabularSection_to_clsid(ibAppMetaId(0, 7))));
    EXPECT_TRUE (IsEnum(enum_to_clsid("EN_X")));
    EXPECT_TRUE (IsControl(control_to_clsid("CT_X")));
    EXPECT_TRUE (IsMetadata(metadata_to_clsid("MD_X")));
}

// --- dynamic body is CONSTRUCTIVE (the metaId itself), zero collision possibility ---
TEST(ClsidTest, DynamicBodyIsConstructiveMetaId) {
    const ibClassId id = reference_to_clsid(ibAppMetaId(0, 12345));
    EXPECT_EQ(clsid_kind(id), ibClassKind_Reference);
    EXPECT_EQ(id & kIbClsidBodyMask, 12345u);             // body == metaId, no hash
    EXPECT_NE(reference_to_clsid(ibAppMetaId(0, 1)), reference_to_clsid(ibAppMetaId(0, 2)));
    // the O_/EO_ and M_/EM_ collision the External kinds resolve: same metaId, distinct ids.
    EXPECT_NE(object_to_clsid(ibAppMetaId(0, 7)),  externalObject_to_clsid(ibAppMetaId(0, 7)));
    EXPECT_NE(manager_to_clsid(ibAppMetaId(0, 7)), externalManager_to_clsid(ibAppMetaId(0, 7)));
    // a reference and an object of the SAME metaId never collide (different kind).
    EXPECT_NE(reference_to_clsid(ibAppMetaId(0, 7)), object_to_clsid(ibAppMetaId(0, 7)));
}

// --- a package's number is its own: two packages' catalogs 1005 are two classes, one family ---
TEST(ClsidTest, PackageBitsSplitOneNumber) {
    const ibClassMetaclass catalog = clsid_metaclass(metadata_to_clsid("MD_CAT"));
    const ibClassId application = reference_to_clsid(ibAppMetaId(0, 1005), catalog);
    const ibClassId package = reference_to_clsid(ibAppMetaId(1, 1005), catalog);
    EXPECT_NE(application, package);
    EXPECT_EQ(clsid_appMetaId(package).GetPackage(), 1);
    EXPECT_EQ(clsid_appMetaId(package).GetMetaId(), 1005);
    EXPECT_EQ(clsid_metaclass(package), catalog);
    EXPECT_EQ(clsid_any_of(application), clsid_any_of(package));   // CatalogRef over both
}

// --- one byte names the kind and the metaclass: every metaclass a kind lists reads back off its value, the widest
//     package and metaId beside it, and the kind's ANY admits it while its neighbour's does not ---
TEST(ClsidTest, CodeNamesKindAndMetaclass) {
    const ibAppMetaId widest(ibAppMetaId::kPackageIdEnd - 1, -1);
    for (const ibClsidBlock& block : kIbClsidBlocks) {
        const ibClassId any = make_clsid_dynamic(kIbClsidAnyMetaId, block.m_kind);
        for (std::size_t i = 0; i < block.m_count; ++i) {
            const ibClassMetaclass metaclass = metadata_to_metaclass(block.m_metaclasses[i]);
            const ibClassId value = make_clsid_dynamic(widest, block.m_kind, metaclass);
            EXPECT_EQ(clsid_kind(value), block.m_kind) << block.m_metaclasses[i];
            EXPECT_EQ(clsid_metaclass(value), metaclass) << block.m_metaclasses[i];
            EXPECT_EQ(clsid_appMetaId(value), widest) << block.m_metaclasses[i];
            EXPECT_TRUE(clsid_admits(any, value)) << block.m_metaclasses[i];
            EXPECT_TRUE(clsid_admits(clsid_any_of(value), value)) << block.m_metaclasses[i];
        }
        const ibClassId plugin = make_clsid_dynamic(widest, block.m_kind, metadata_to_metaclass("SomePlugin.Ledger"));
        EXPECT_EQ(clsid_metaclass(plugin), metadata_to_metaclass("SomePlugin.Ledger"));
        EXPECT_TRUE(clsid_admits(any, plugin));
    }
    EXPECT_FALSE(clsid_admits(make_clsid_dynamic(kIbClsidAnyMetaId, ibClassKind_Reference),
        object_to_clsid(ibAppMetaId(0, 42), metadata_to_metaclass("MD_CAT"))));
}

// --- a package's number is folded from its guid: the same in every base and on every platform, so pinned to the
//     number, and always one a package may hold — from 1 up, below 2^21 ---
TEST(ClsidTest, APackageNumberIsFoldedFromItsGuid) {
    EXPECT_EQ(make_packageId(ibGuid(std::array<unsigned char, 16>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 })), 580714);
    EXPECT_EQ(make_packageId(ibGuid(std::array<unsigned char, 16>{})), 2045814);
    for (int count = 0; count < 1000; ++count) {
        const ibPackageId number = make_packageId(ibNewUniqueGuid);
        EXPECT_GE(number, 1);
        EXPECT_LT(number, ibAppMetaId::kPackageIdEnd);
    }
}

// --- the platform's metaclasses are numbered apart, a name it does not number goes to the upper half ---
TEST(ClsidTest, MetaclassesNumberedByTheTable) {
    std::set<ibClassMetaclass> numbers;
    for (const char* name : kIbClsidMetaclassNames)
        numbers.insert(metadata_to_metaclass(name));
    EXPECT_EQ(numbers.size(), std::size(kIbClsidMetaclassNames));
    EXPECT_EQ(numbers.count(ibClassMetaclass_None), 0u);
    EXPECT_LT(*numbers.rbegin(), kIbClsidMetaclassPlugin);
    EXPECT_GE(metadata_to_metaclass("SomePlugin.Ledger"), kIbClsidMetaclassPlugin);
    // a name at run time is numbered as the same literal is
    EXPECT_EQ(metadata_to_clsid(wxT("MD_DOC")), metadata_to_clsid("MD_DOC"));
}

// --- cross-kind never collides; same name, different kind -> different id ---
TEST(ClsidTest, SameNameDifferentKindDiffers) {
    EXPECT_NE(value_to_clsid("X"),    system_to_clsid("X"));
    EXPECT_NE(metadata_to_clsid("X"), control_to_clsid("X"));
    EXPECT_NE(enum_to_clsid("X"),     value_to_clsid("X"));
}

// --- within ONE kind the known names stay unique (56-bit body) ---
TEST(ClsidTest, WithinKindUniqueness) {
    const ibClassId known[] = { primitive_to_clsid("VL_UNDF"), primitive_to_clsid("VL_BOOL"), primitive_to_clsid("VL_NUMB"),
                                primitive_to_clsid("VL_DATE"), primitive_to_clsid("VL_STRI"), primitive_to_clsid("VL_NULL") };
    const std::set<ibClassId> ids(std::begin(known), std::end(known));
    EXPECT_EQ(ids.size(), std::size(known));
}

// --- the None kind leaves the top byte zero (pure body — synthetic / unregistered ids) ---
TEST(ClsidTest, NoneKindLeavesTopByteZero) {
    const ibClassId id = make_clsid("UI_X", ibClassKind_None);
    EXPECT_EQ(clsid_kind(id), ibClassKind_None);
    EXPECT_EQ(static_cast<unsigned char>(id >> 56), 0u);
}

// --- clsid_to_string stays a debug hex of the id (no inverse) ---
TEST(ClsidTest, ClsidToStringIsHex) {
    const ibClassId id = value_to_clsid("VL_NUMB");
    EXPECT_EQ(clsid_to_string(id),
              ibString::Format(wxT("0x%016llX"), static_cast<uint64_t>(id)));
    EXPECT_EQ(clsid_to_string(0), wxEmptyString);
}

// =============================================================================
// ⭐⭐ THE NUMBERS AN ID CARRIES ARE STORED — in every value's clsid, in a base's _RTRef / _TYPE columns and in every
// application's types: a static kind's code, the metaclasses' numbers (their place in kIbClsidMetaclassNames, from 1)
// and each dynamic kind's codes (its block's first and size, a metaclass's place in its block's list). What was
// numbered when the format froze stays where it is; a new one goes AFTER it (docs/private/format-freeze.md). Failing to
// compile here = a stored number moved: put the name back where it was and add the new one at the end.
// =============================================================================
namespace {

template <std::size_t N, std::size_t M>
constexpr bool StartsWith(const char* const (&table)[N], const char* const (&frozen)[M])
{
    if (N < M)
        return false;
    for (std::size_t i = 0; i < M; ++i)
        if (!ib_clsid_same(table[i], frozen[i]))
            return false;
    return true;
}

constexpr const char* kFrozenMetaclasses[] = {
    "MD_ACCR", "MD_ACKD", "MD_ADKD", "MD_AREG", "MD_ATTR", "MD_CAT", "MD_CHCL", "MD_CHOA", "MD_CHRC", "MD_CMDGR",
    "MD_CONS", "MD_CREG", "MD_DATT", "MD_DJRN", "MD_DMNT", "MD_DOC", "MD_DSTB", "MD_DTL", "MD_EDTL", "MD_EHND",
    "MD_ENM", "MD_ENUM", "MD_ERPT", "MD_FOPT", "MD_FRM", "MD_HTTPM", "MD_HTTPS", "MD_HTTPT", "MD_INFR", "MD_LANG",
    "MD_MNGR", "MD_MOD", "MD_MTD", "MD_OCMD", "MD_PICTR", "MD_PJOB", "MD_RESS", "MD_ROLE", "MD_RPT", "MD_SATC",
    "MD_SATT", "MD_SCMD", "MD_SEQN", "MD_SFRM", "MD_SJOB", "MD_SKTB", "MD_SMOD", "MD_SPRM", "MD_SSYST", "MD_STMP",
    "MD_TBL", "MD_TBLR", "MD_TMPL", "ConstantColumn", "AccumulationRegisterTotals", "MD_SCEN",
};
constexpr const char* kFrozenReferenceOf[] = { "MD_CAT", "MD_DOC", "MD_ENM", "MD_CHRC", "MD_CHOA", "MD_CHCL" };
constexpr const char* kFrozenObjectOf[] = { "MD_CAT", "MD_DOC", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_DTL", "MD_RPT",
    "MD_EDTL", "MD_ERPT", "MD_CONS", "MD_FOPT", "ConstantColumn" };
constexpr const char* kFrozenManagerOf[] = { "MD_CAT", "MD_DOC", "MD_ENM", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_DTL",
    "MD_RPT", "MD_EDTL", "MD_ERPT", "MD_CONS", "MD_FOPT", "MD_INFR", "MD_ACCR", "MD_AREG", "MD_CREG", "MD_DJRN", "MD_SEQN",
    "MD_PJOB", "AccumulationRegisterTotals", "ConstantColumn" };
constexpr const char* kFrozenSelectionOf[] = { "MD_CAT", "MD_DOC", "MD_CHRC", "MD_CHOA", "MD_CHCL", "MD_INFR",
    "MD_ACCR", "MD_AREG", "MD_CREG", "MD_DJRN", "MD_SEQN", "MD_PJOB" };
constexpr const char* kFrozenTableOf[] = { "MD_TBL", "MD_TBLR", "MD_SKTB", "MD_DSTB" };
constexpr const char* kFrozenCharacteristicOf[] = { "MD_CHRC" };
constexpr const char* kFrozenRegisterOf[] = { "MD_INFR", "MD_ACCR", "MD_AREG", "MD_CREG", "MD_SEQN", "MD_PJOB",
    "AccumulationRegisterTotals" };
constexpr const char* kFrozenExternalOf[] = { "MD_EDTL", "MD_ERPT", "MD_DTL", "MD_RPT" };

// A block's place: its kind, its first code and how many codes it keeps — a block does not grow without moving the next.
constexpr bool BlockIs(std::size_t i, ibClassKind kind, unsigned first, unsigned size)
{
    return kIbClsidBlocks[i].m_kind == kind && kIbClsidBlocks[i].m_first == first && kIbClsidBlocks[i].m_size == size;
}

} // namespace

static_assert(ibClassKind_None == 0x00 && ibClassKind_Primitive == 0x01 && ibClassKind_Value == 0x02
    && ibClassKind_Control == 0x03 && ibClassKind_System == 0x04 && ibClassKind_Enum == 0x05
    && ibClassKind_Context == 0x06 && ibClassKind_Metadata == 0x07 && ibClassKind_Picture == 0x08,
    "a static kind is the code of its ids");
static_assert(StartsWith(kIbClsidMetaclassNames, kFrozenMetaclasses), "a metaclass's number is its place: none moves");
static_assert(StartsWith(kIbClsidReferenceOf, kFrozenReferenceOf) && StartsWith(kIbClsidObjectOf, kFrozenObjectOf)
    && StartsWith(kIbClsidManagerOf, kFrozenManagerOf) && StartsWith(kIbClsidSelectionOf, kFrozenSelectionOf)
    && StartsWith(kIbClsidTableOf, kFrozenTableOf) && StartsWith(kIbClsidCharacteristicOf, kFrozenCharacteristicOf)
    && StartsWith(kIbClsidRegisterOf, kFrozenRegisterOf) && StartsWith(kIbClsidExternalOf, kFrozenExternalOf),
    "a metaclass's code in a kind is its place in the kind's list: none moves");
static_assert(std::size(kIbClsidBlocks) >= 13
    && BlockIs(0, ibClassKind_Reference, 0x10, 16) && BlockIs(1, ibClassKind_Object, 0x20, 32)
    && BlockIs(2, ibClassKind_Manager, 0x40, 40) && BlockIs(3, ibClassKind_Selection, 0x68, 24)
    && BlockIs(4, ibClassKind_TabularSection, 0x80, 12) && BlockIs(5, ibClassKind_TabularSectionString, 0x8C, 12)
    && BlockIs(6, ibClassKind_Characteristic, 0x98, 8) && BlockIs(7, ibClassKind_RecordSet, 0xA0, 16)
    && BlockIs(8, ibClassKind_RecordSetString, 0xB0, 16) && BlockIs(9, ibClassKind_RecordKey, 0xC0, 16)
    && BlockIs(10, ibClassKind_RecordManager, 0xD0, 16) && BlockIs(11, ibClassKind_ExternalObject, 0xE0, 12)
    && BlockIs(12, ibClassKind_ExternalManager, 0xEC, 12),
    "a kind's block of codes stays where it is");
