// =============================================================================
// OES Enterprise — ibSourceExplorer path-resolution tests
//
// ibSourceExplorer (backend/srcDataObject.h) is the design-time source tree the
// binding walks: each hop is a FindById on the current node's children, so a
// bound path [attr, section, column] resolves node-by-node (the twin of the
// runtime GetValueByMetaId). Its nodes are built from PLAIN VALUES — no
// metaobject, no DB — so the resolver is testable directly, no metadata bring-up.
//
// Guards: the per-hop FindById (hit / miss), the table-section flag that gates a
// sub-table, and the reference variant a node carries — IsReference is read
// straight from the type's clsid (kind byte), no ibMetaData lookup, across the
// scalar / single-reference / composite cases.
// Pure — no DB / appData / metadata.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx
#include <map>
#include <string>
#include <vector>
#include "backend/srcDataObject.h"        // ibSourceExplorer, SyntheticId / SyntheticValue
#include "backend/compiler/value.h"       // g_valueNumber/StringCLSID
#include "core/clsid.h"                // reference_to_clsid / IsReference

// ---------------------------------------------------------------------------
// One hop: FindById resolves a column by id; a miss returns null (so a caller
// tells "found" from "broken binding")
// ---------------------------------------------------------------------------
TEST(SourceExplorer, FindByIdResolvesColumnOrNull) {
    const ibTypeDescription num(g_valueNumberCLSID), str(g_valueStringCLSID);
    ibSourceExplorer root(wxT("Root"), 1, num);
    root.AppendColumn(wxT("Code"), 10, str);
    root.AppendColumn(wxT("Sum"),  11, num);

    EXPECT_EQ(root.GetHelperCount(), 2u);

    const ibSourceExplorer* code = root.FindById(10);
    ASSERT_NE(code, nullptr);
    EXPECT_TRUE(code->GetSourceName() == wxT("Code"));
    EXPECT_TRUE(code->GetTypeDesc().ContainType(g_valueStringCLSID));

    EXPECT_EQ(root.FindById(999), nullptr);   // a miss is null, not a crash
}

// ---------------------------------------------------------------------------
// Multi-hop: a table section is its own sub-tree, gated by IsTableSection —
// the [attr, section, column] path resolves node-by-node
// ---------------------------------------------------------------------------
TEST(SourceExplorer, TableSectionResolvesNestedColumn) {
    const ibTypeDescription num(g_valueNumberCLSID), str(g_valueStringCLSID);
    ibSourceExplorer root(wxT("Doc"), 1, num);
    ibSourceExplorer& lines = root.AppendTable(wxT("Lines"), wxT("Lines"), 20, num);
    lines.AppendColumn(wxT("Item"),  21, str);
    lines.AppendColumn(wxT("Price"), 22, num);

    const ibSourceExplorer* section = root.FindById(20);   // hop 1: attr -> section
    ASSERT_NE(section, nullptr);
    EXPECT_TRUE(section->IsTableSection());
    EXPECT_EQ(section->GetHelperCount(), 2u);

    const ibSourceExplorer* price = section->FindById(22); // hop 2: section -> column
    ASSERT_NE(price, nullptr);
    EXPECT_FALSE(price->IsTableSection());
    EXPECT_TRUE(price->GetTypeDesc().ContainType(g_valueNumberCLSID));

    EXPECT_EQ(section->FindById(10), nullptr);   // a root-level id is not a child of the section
}

// ---------------------------------------------------------------------------
// A node carries its reference variant, classified from the clsid ALONE
// (no metaData): scalar -> not a reference, single -> one target, composite ->
// several targets, all references
// ---------------------------------------------------------------------------
TEST(SourceExplorer, ReferenceVariantClassifiedFromClsid) {
    const ibTypeDescription str(g_valueStringCLSID);
    const ibClassId refA = reference_to_clsid(ibAppMetaId(0, 1001));
    const ibClassId refB = reference_to_clsid(ibAppMetaId(0, 1002));

    ibSourceExplorer root(wxT("Root"), 1, str);
    root.AppendColumn(wxT("Name"),  30, str);                                              // scalar
    root.AppendColumn(wxT("Owner"), 31, ibTypeDescription(refA));                          // single reference
    root.AppendColumn(wxT("AnyOf"), 32, ibTypeDescription(std::vector<ibClassId>{ refA, refB })); // composite

    const ibSourceExplorer* name = root.FindById(30);
    ASSERT_NE(name, nullptr);
    ASSERT_FALSE(name->GetClsidList().empty());
    EXPECT_FALSE(IsReference(name->GetClsidList().front()));

    const ibSourceExplorer* owner = root.FindById(31);
    ASSERT_NE(owner, nullptr);
    ASSERT_EQ(owner->GetClsidList().size(), 1u);
    EXPECT_TRUE(IsReference(owner->GetClsidList().front()));

    const ibSourceExplorer* anyOf = root.FindById(32);
    ASSERT_NE(anyOf, nullptr);
    EXPECT_EQ(anyOf->GetClsidList().size(), 2u);
    for (const ibClassId& c : anyOf->GetClsidList())
        EXPECT_TRUE(IsReference(c));
}

namespace {

// A mock source whose explorer we populate BY HAND — simulating a "specific type
// with attributes" materialised in the explorer, so the REAL design-time dot-walk
// resolver (ibSourceDataObject::WalkColumns) can step a path through it with no
// metadata. WalkColumns descends a node-with-children (a section) into the SAME
// explorer, which is exactly the metadata-free branch we exercise here. The section
// carries a total after its columns, as a real one does: a field, not a column.
class MockSource : public ibSourceDataObject {
    ibSourceExplorer m_explorer;
public:
    MockSource() {
        const ibTypeDescription num(g_valueNumberCLSID), str(g_valueStringCLSID);
        ibSourceExplorer& line = m_explorer.AppendTable(wxT("Line"), wxT("Line"), 20, num);
        line.AppendColumn(wxT("Item"),  21, str);
        line.AppendColumn(wxT("Price"), 22, num);
        line.AppendField(wxT("TotalPrice"), wxT("TotalPrice"), SyntheticId(ibSyntheticKind::Total, 22), num);
    }
    const ibSourceExplorer* GetSourceExplorer() const override { return &m_explorer; }

    // Rest of the source interface — trivial; a section-only WalkColumns never touches these.
    void SourceIncrRef() override {}
    void SourceDecrRef() override {}
    bool IsEmpty() const override { return false; }
    const ibUniqueKey& GetSourceGuid() const override { static const ibUniqueKey none; return none; }
    const ibMetaData* GetSourceMetaData() const override { return nullptr; }
    ibClassId GetSourceClassType() const override { return 0; }
    ibString GetSourceCaption() const override { return wxEmptyString; }
};

} // namespace

// ---------------------------------------------------------------------------
// The REAL dot-walk resolver: WalkColumns steps an ibSourceDescription path
// [Line, Price] hop-by-hop through the explorer, building the dotted name;
// a broken hop (at any depth) returns false
// ---------------------------------------------------------------------------
TEST(SourceExplorer, WalkColumnsStepsDotPath) {
    MockSource src;
    const ibBackendSourceColumn* leaf = nullptr;
    ibString text;

    EXPECT_TRUE(src.WalkColumns(std::vector<ibSourceHop>{ {20}, {22} }, 0, leaf, &text));
    EXPECT_TRUE(text == wxT(".Line.Price"));

    text.clear();
    EXPECT_FALSE(src.WalkColumns(std::vector<ibSourceHop>{ {20}, {999} }, 0, leaf, &text));   // no such field in the type

    text.clear();
    EXPECT_FALSE(src.WalkColumns(std::vector<ibSourceHop>{ {999}, {22} }, 0, leaf, &text));   // no such type at the root
}

// ---------------------------------------------------------------------------
// A total under a table is a FIELD, not a column of its rows: the walk says a
// column's container is a table (bindable only into it), and a total's is not
// (one value, bound on the form as any field is)
// ---------------------------------------------------------------------------
TEST(SourceExplorer, TotalUnderTableIsAFieldNotAColumn) {
    MockSource src;
    const ibBackendSourceColumn* leaf = nullptr;
    ibString text;
    bool containerIsTable = false;

    EXPECT_TRUE(src.WalkColumns(std::vector<ibSourceHop>{ {20}, {22} }, 0, leaf, nullptr, nullptr, &containerIsTable));
    EXPECT_TRUE(containerIsTable);

    const ibSourceId total = SyntheticId(ibSyntheticKind::Total, 22);
    EXPECT_TRUE(src.WalkColumns(std::vector<ibSourceHop>{ {20}, {total} }, 0, leaf, &text, nullptr, &containerIsTable));
    EXPECT_FALSE(containerIsTable);
    EXPECT_TRUE(text == wxT(".Line.TotalPrice"));

    const ibSourceExplorer* line = src.GetSourceExplorer()->FindById(20);
    ASSERT_NE(line, nullptr);
    ASSERT_NE(line->FindById(total), nullptr);
    EXPECT_TRUE(line->FindById(total)->IsField());
    EXPECT_FALSE(line->FindById(22)->IsField());
}

// ---------------------------------------------------------------------------
// SyntheticId — THE ID A FIELD MADE OF A COLUMN GOES BY (a column's total). It
// is read back to its kind and its column, whatever the column's sign; it is
// negative, so never a declared column's; it is never a negative multiple of 8,
// so never one of a source's own tables (g_settingsFilterId…); and no two kinds
// or columns share one — a hop names exactly one field
// ---------------------------------------------------------------------------
TEST(SourceSyntheticId, RoundTripsKindAndColumn) {
    const ibSyntheticKind kinds[] = { ibSyntheticKind::Total, ibSyntheticKind::Field, ibSyntheticKind::Other };
    std::map<ibSourceId, std::string> seen;

    for (const ibSyntheticKind kind : kinds) {
        for (ibSourceId column = -3000; column <= 3000; ++column) {
            const std::string who = "kind " + std::to_string(static_cast<ibSourceId>(kind)) + "(" + std::to_string(column) + ")";
            const ibSourceId id = SyntheticId(kind, column);
            EXPECT_LT(id, 0) << who;
            EXPECT_NE(-id % 8, 0) << who << " is a table's id: " << id;

            ibSourceId back = 0;
            EXPECT_TRUE(SyntheticValue(kind, id, back)) << who;
            EXPECT_EQ(back, column) << who;
            for (const ibSyntheticKind other : kinds) {
                ibSourceId none = 0;
                if (other != kind)
                    EXPECT_FALSE(SyntheticValue(other, id, none)) << who << " reads as kind " << static_cast<ibSourceId>(other);
            }

            const auto [it, fresh] = seen.emplace(id, who);
            EXPECT_TRUE(fresh) << "id " << id << ": " << who << " == " << it->second;
        }
    }
}

// What is not one stays none: a declared column (0 or above) and a source's own table (a negative multiple of 8).
TEST(SourceSyntheticId, DeclaredIdsAndTablesAreNone) {
    const ibSyntheticKind kinds[] = { ibSyntheticKind::Total, ibSyntheticKind::Field, ibSyntheticKind::Other };
    for (const ibSourceId id : { 0, 1, 21, 22, 100000, -8, -16, -24 }) {
        for (const ibSyntheticKind kind : kinds) {
            ibSourceId value = 0;
            EXPECT_FALSE(SyntheticValue(kind, id, value)) << id << " reads as kind " << static_cast<ibSourceId>(kind);
        }
    }
}
