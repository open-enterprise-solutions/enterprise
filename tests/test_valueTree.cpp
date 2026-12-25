// =============================================================================
// The value tree: rows that know their parent, over columns of its own.
//
// What these pin down:
//
//   Rows      - a tree's Rows are its top rows, a row's Rows the rows under it; Add puts a row last, Insert(i) at
//               its place among them, Move(row, offset) shifts one among them; Count, Index and a walk read the same rows;
//   Parent    - the row above, nothing at the top; Level - 0 at the top; both, and Rows, are only read;
//   Find      - Find and FindRows look among the rows of their level, as a table's do; the rows under them are not
//               looked at, unless FindRows is asked to go deep - then every match below, a row before the rows under
//               it; Total, UnloadColumn and Sort answer for that level the same way;
//   Delete    - takes the row with every row under it; a row standing elsewhere is refused, and nothing is put
//               under a row that is gone;
//   the view  - a level is the rows under the row opened, and a row with rows under it opens; a walk over the
//               tree itself is every row;
//   AddChild  - the command puts a row under the selected one; Add, beside a row with nothing under it;
//   Copy      - the copy stands after the row, in its level, and the rows under the row stay its own;
//   Clone     - the whole tree again, each row under the copy of its parent, nothing shared;
//   Move      - the row passes the next row of its level, and the rows under it go with it.
//
// Pure RAM: no database, no session, no application.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT - the engine's headers include no wx

#include "backend/backend_exception.h"
#include "backend/system/value/valueArray.h"   // UnloadColumn's answer
#include "backend/system/value/valueTree.h"
#include "core/core.h"

#include <vector>

namespace {

class ValueTree : public ::testing::Test {
protected:
    // 🛑 HEAP AND HELD - see test_valueTableWalk.cpp: a row takes its owner model and a tree on the stack would be
    // deleted through zero.
    void SetUp() override {
        m_tree = new ibValueModelTree();
        m_holder = m_tree;
        ASSERT_NE(m_tree->GetColumnCollection()->AddColumn(wxT("Name"), ibTypeDescription(), wxT("Name")), nullptr);
    }

    // `object.name`, read as a script reads it.
    static ibValue Prop(ibValue object, const ibString& name) {
        ibValue out;
        const long prop = object.FindProp(name);
        EXPECT_GE(prop, 0) << name.ToStdString();
        object.GetPropVal(prop, out);
        return out;
    }

    // `object.name(args)` — a function, or a procedure.
    static ibValue Func(ibValue object, const ibString& name, std::vector<ibValue> args = {}) {
        const long number = object.FindMethod(name);
        EXPECT_GE(number, 0) << name.ToStdString();
        std::vector<ibValue*> pointers;
        for (ibValue& arg : args)
            pointers.push_back(&arg);
        ibValue out;
        object.CallAsFunc(number, out, pointers.data(), static_cast<long>(pointers.size()));
        return out;
    }
    static void Proc(ibValue object, const ibString& name, std::vector<ibValue> args = {}) {
        const long number = object.FindMethod(name);
        EXPECT_GE(number, 0) << name.ToStdString();
        std::vector<ibValue*> pointers;
        for (ibValue& arg : args)
            pointers.push_back(&arg);
        object.CallAsProc(number, pointers.data(), static_cast<long>(pointers.size()));
    }

    // `rows.Add()`, named.
    static ibValue Add(ibValue rows, const ibString& name) {
        ibValue row = Func(rows, wxT("Add"));
        row.SetPropVal(row.FindProp(wxT("Name")), ibValue(name));
        return row;
    }

    // The names of the rows, in the order a walk meets them.
    static ibString Names(ibValue rows) {
        ibString out;
        const std::shared_ptr<ibValueIteratorState> walk = rows.CreateIterator();
        ibValue row;
        while (walk != nullptr && walk->MoveNext(row))
            out += (out.empty() ? ibString() : ibString(wxT(","))) + Prop(row, wxT("Name")).GetString();
        return out;
    }

    ibValue Rows() { return Prop(m_holder, wxT("Rows")); }

    ibValue           m_holder;
    ibValueModelTree* m_tree = nullptr;
};

} // namespace

TEST_F(ValueTree, RowsAddedUnderARow_StandUnderIt)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Rows(), wxT("B"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));
    const ibValue a11 = Add(Prop(a1, wxT("Rows")), wxT("A11"));

    EXPECT_EQ(Names(Rows()), ibString(wxT("A,B")));
    EXPECT_EQ(Names(Prop(a, wxT("Rows"))), ibString(wxT("A1")));
    EXPECT_EQ(Func(Rows(), wxT("Count")).GetInteger(), 2);
    EXPECT_EQ(Func(Prop(a1, wxT("Rows")), wxT("Count")).GetInteger(), 1);

    EXPECT_EQ(Prop(Prop(a11, wxT("Parent")), wxT("Name")).GetString(), ibString(wxT("A1")));
    EXPECT_TRUE(Prop(a, wxT("Parent")).IsEmpty());
    EXPECT_EQ(Func(a, wxT("Level")).GetInteger(), 0);
    EXPECT_EQ(Func(a11, wxT("Level")).GetInteger(), 2);
}

TEST_F(ValueTree, Insert_PutsTheRowAtItsPlaceAmongItsLevel)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Prop(a, wxT("Rows")), wxT("A1"));   // stored between A and B: the level skips it
    Add(Rows(), wxT("B"));

    ibValue x = Func(Rows(), wxT("Insert"), { ibValue(1u) });
    x.SetPropVal(x.FindProp(wxT("Name")), ibValue(ibString(wxT("X"))));

    EXPECT_EQ(Names(Rows()), ibString(wxT("A,X,B")));
    EXPECT_EQ(Func(Rows(), wxT("Index"), { x }).GetInteger(), 1);
    EXPECT_THROW(Func(Rows(), wxT("Insert"), { ibValue(4u) }), ibBackendException);
}

// The table's Clone: the same columns and rows, each under the copy of its parent, in its order; nothing shared.
TEST_F(ValueTree, Clone_CopiesTheRowsUnderTheirParents)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Prop(a, wxT("Rows")), wxT("A1"));
    Add(Prop(a, wxT("Rows")), wxT("A2"));
    Add(Rows(), wxT("B"));

    const ibValue copy = Func(m_holder, wxT("Clone"));
    ASSERT_FALSE(copy.IsEmpty());
    const ibValue copied = Prop(copy, wxT("Rows"));
    EXPECT_EQ(Names(copied), ibString(wxT("A,B")));
    const ibValue copiedA = Func(copied, wxT("Find"), { ibValue(ibString(wxT("A"))), ibValue(ibString(wxT("Name"))) });
    EXPECT_EQ(Names(Prop(copiedA, wxT("Rows"))), ibString(wxT("A1,A2")));

    Add(copied, wxT("C"));
    EXPECT_EQ(Names(Rows()), ibString(wxT("A,B")));
}

// The table's Move, among the rows of a level: the row given as itself or as its place, the rows under it going with
// it, the rows of another level staying; a place past an end, or a row of another level, is refused.
TEST_F(ValueTree, Move_ShiftsTheRowAmongItsLevel)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));
    Add(Rows(), wxT("B"));
    const ibValue c = Add(Rows(), wxT("C"));

    Proc(Rows(), wxT("Move"), { a, ibValue(2) });
    EXPECT_EQ(Names(Rows()), ibString(wxT("B,C,A")));
    EXPECT_EQ(Names(Prop(a, wxT("Rows"))), ibString(wxT("A1")));

    Proc(Rows(), wxT("Move"), { ibValue(1u), ibValue(-1) });
    EXPECT_EQ(Names(Rows()), ibString(wxT("C,B,A")));
    EXPECT_EQ(Func(Rows(), wxT("Index"), { c }).GetInteger(), 0);

    EXPECT_THROW(Proc(Rows(), wxT("Move"), { c, ibValue(-1) }), ibBackendException);
    EXPECT_THROW(Proc(Rows(), wxT("Move"), { a1, ibValue(1) }), ibBackendException);
    EXPECT_EQ(Names(Rows()), ibString(wxT("C,B,A")));
}

TEST_F(ValueTree, Index_OfARowStandingElsewhere_IsMinusOne)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));

    EXPECT_EQ(Func(Rows(), wxT("Index"), { a1 }).GetInteger(), -1);
    EXPECT_EQ(Func(Prop(a, wxT("Rows")), wxT("Index"), { a1 }).GetInteger(), 0);
}

TEST_F(ValueTree, Find_LooksAmongItsLevel_NotUnderIt)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Prop(a, wxT("Rows")), wxT("P"));   // stored before the top P: the top level skips it
    Add(Prop(a, wxT("Rows")), wxT("Q"));
    Add(Rows(), wxT("P"));

    const ibValue name(ibString(wxT("Name")));
    const ibValue p(ibString(wxT("P")));
    const ibValue q(ibString(wxT("Q")));

    // Find: the P of the level asked — the top one from the tree's Rows, the one under A from A's; Q stands only under A.
    EXPECT_TRUE(Prop(Func(Rows(), wxT("Find"), { p, name }), wxT("Parent")).IsEmpty());
    EXPECT_EQ(Prop(Prop(Func(Prop(a, wxT("Rows")), wxT("Find"), { p, name }), wxT("Parent")), wxT("Name")).GetString(), ibString(wxT("A")));
    EXPECT_TRUE(Func(Rows(), wxT("Find"), { q, name }).IsEmpty());
    EXPECT_EQ(Prop(Func(Prop(a, wxT("Rows")), wxT("Find"), { q, name }), wxT("Name")).GetString(), ibString(wxT("Q")));

    // FindRows: the same — one P on each level.
    ibValueStructure* filter = new ibValueStructure();
    ibValue held;
    held = filter;   // born held
    filter->Insert(name, p);

    ibValue row;
    const ibValue top = Func(Rows(), wxT("FindRows"), { held });
    ibValueArray* const topRows = top.ConvertToType<ibValueArray>();
    ASSERT_NE(topRows, nullptr);
    ASSERT_EQ(topRows->Count(), 1u);
    topRows->GetAt(ibValue(0.0), row);
    EXPECT_TRUE(Prop(row, wxT("Parent")).IsEmpty());

    const ibValue under = Func(Prop(a, wxT("Rows")), wxT("FindRows"), { held });
    ibValueArray* const underRows = under.ConvertToType<ibValueArray>();
    ASSERT_NE(underRows, nullptr);
    ASSERT_EQ(underRows->Count(), 1u);
    underRows->GetAt(ibValue(0.0), row);
    EXPECT_EQ(Prop(Prop(row, wxT("Parent")), wxT("Name")).GetString(), ibString(wxT("A")));
}

// …AND, ASKED TO GO DEEP, EVERY MATCH BELOW THE LEVEL'S ROW, in the order a walk meets them: a row, then the rows under
// it. A report that keeps expense items in a tree looks an item up at any depth before adding it (#976).
TEST_F(ValueTree, FindRows_Deep_FindsEveryMatchBelow_ParentsFirst)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue p1 = Add(Prop(a, wxT("Rows")), wxT("P"));   // stored before the top P
    Add(Prop(p1, wxT("Rows")), wxT("P"));
    Add(Rows(), wxT("P"));

    const ibValue name(ibString(wxT("Name")));
    ibValueStructure* filter = new ibValueStructure();
    ibValue held;
    held = filter;   // born held
    filter->Insert(name, ibValue(ibString(wxT("P"))));

    const auto levels = [&](const ibValue& found) {
        std::vector<int> out;
        ibValueArray* const rows = found.ConvertToType<ibValueArray>();
        if (rows != nullptr)
            for (const ibValue& row : rows->Values())
                out.push_back(Func(row, wxT("Level")).GetInteger());
        return out;
    };

    EXPECT_EQ(levels(Func(Rows(), wxT("FindRows"), { held, ibValue(true) })), (std::vector<int>{ 1, 2, 0 }))
        << "under A first (the walk meets A before the top P), the deeper P after its parent";
    EXPECT_EQ(levels(Func(Prop(a, wxT("Rows")), wxT("FindRows"), { held, ibValue(true) })), (std::vector<int>{ 1, 2 }));
    EXPECT_EQ(levels(Func(Rows(), wxT("FindRows"), { held, ibValue(false) })), (std::vector<int>{ 0 })) << "false - the level only";
}

// …AND WITH NO COLUMN NAMED, IN ANY COLUMN of the level; a name that is not a column raises (#709). A Find that named no
// column looked in a column named "" and found nothing, without a word. (The interpreter hands an argument not given as
// an empty value, so the test passes one.)
TEST_F(ValueTree, Find_WithoutAColumn_LooksInEveryColumn_AnUnknownOneRaises)
{
    ASSERT_NE(m_tree->GetColumnCollection()->AddColumn(wxT("Code"), ibTypeDescription(), wxT("Code")), nullptr);
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Prop(a, wxT("Rows")), wxT("P"));
    ibValue b = Add(Rows(), wxT("B"));
    b.SetPropVal(b.FindProp(wxT("Code")), ibValue(ibString(wxT("P"))));

    const ibValue p(ibString(wxT("P")));
    // At the top P is only B's code; under A it is a row's name.
    EXPECT_EQ(Prop(Func(Rows(), wxT("Find"), { p, ibValue() }), wxT("Name")).GetString(), ibString(wxT("B")));
    EXPECT_EQ(Prop(Func(Prop(a, wxT("Rows")), wxT("Find"), { p, ibValue() }), wxT("Name")).GetString(), ibString(wxT("P")));
    EXPECT_TRUE(Func(Rows(), wxT("Find"), { ibValue(ibString(wxT("Z"))), ibValue() }).IsEmpty());
    EXPECT_THROW(Func(Rows(), wxT("Find"), { p, ibValue(ibString(wxT("Nmae"))) }), ibBackendException)
        << "a typo must not read as \"no such row\"";
}

// ⭐ A LEVEL'S TOTAL, ITS VALUES AND ITS ORDER — the table's Total, UnloadColumn and Sort over the rows of one level: the
// rows under them are neither counted nor moved, and stay under their rows; another level keeps its order (#829, #835).
TEST_F(ValueTree, TotalUnloadColumnAndSort_AnswerForTheirLevel)
{
    ASSERT_NE(m_tree->GetColumnCollection()->AddColumn(wxT("Sum"), ibTypeDescription(), wxT("Sum")), nullptr);
    const auto sum = [](ibValue row, double value) { row.SetPropVal(row.FindProp(wxT("Sum")), ibValue(value)); };
    const ibValue name(ibString(wxT("Name")));

    const ibValue b = Add(Rows(), wxT("B"));
    sum(b, 2);
    sum(Add(Prop(b, wxT("Rows")), wxT("B1")), 100);
    sum(Add(Rows(), wxT("A")), 3);
    const ibValue c = Add(Rows(), wxT("C"));
    sum(c, 1);
    Add(Prop(c, wxT("Rows")), wxT("C2"));
    Add(Prop(c, wxT("Rows")), wxT("C1"));

    EXPECT_EQ(Func(Rows(), wxT("Total"), { ibValue(ibString(wxT("Sum"))) }).GetNumber().ToInt(), 6)
        << "B1's 100 stands under B and is not counted";
    const ibValue names = Func(Rows(), wxT("UnloadColumn"), { name });
    ibValueArray* const values = names.ConvertToType<ibValueArray>();
    ASSERT_NE(values, nullptr);
    ASSERT_EQ(values->Count(), 3u);
    ibValue first;
    values->GetAt(ibValue(0.0), first);
    EXPECT_EQ(first.GetString(), ibString(wxT("B")));

    Proc(Rows(), wxT("Sort"), { name });
    EXPECT_EQ(Names(Rows()), ibString(wxT("A,B,C")));
    EXPECT_EQ(Names(Prop(b, wxT("Rows"))), ibString(wxT("B1"))) << "B1 stays under B";
    EXPECT_EQ(Names(Prop(c, wxT("Rows"))), ibString(wxT("C2,C1"))) << "the level under C is not sorted";

    Proc(Rows(), wxT("Sort"), { name, ibValue(false) });
    EXPECT_EQ(Names(Rows()), ibString(wxT("C,B,A")));
    Proc(Prop(c, wxT("Rows")), wxT("Sort"), { name });
    EXPECT_EQ(Names(Prop(c, wxT("Rows"))), ibString(wxT("C1,C2")));
    EXPECT_EQ(Names(Rows()), ibString(wxT("C,B,A"))) << "the top level keeps its order";

    EXPECT_THROW(Proc(Rows(), wxT("Sort"), { ibValue(ibString(wxT("Nmae"))) }), ibBackendException);
    EXPECT_THROW(Func(Rows(), wxT("Total"), { ibValue(ibString(wxT("Nmae"))) }), ibBackendException);
}

TEST_F(ValueTree, Delete_TakesTheRowWithEveryRowUnderIt)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));
    Add(Prop(a1, wxT("Rows")), wxT("A11"));
    Add(Rows(), wxT("B"));

    // A row of another level is not deleted from here.
    EXPECT_THROW(Proc(Rows(), wxT("Delete"), { a1 }), ibBackendException);

    Proc(Rows(), wxT("Delete"), { a });
    EXPECT_EQ(Names(Rows()), ibString(wxT("B")));
    EXPECT_EQ(m_tree->GetRowCount(), 1);

    // …and nothing is put under a row that is gone.
    EXPECT_THROW(Func(Prop(a1, wxT("Rows")), wxT("Add")), ibBackendException);
}

TEST_F(ValueTree, RowsAndParentAreRead_TheColumnsWritten)
{
    const ibValue a = Add(Rows(), wxT("A"));

    EXPECT_FALSE(a.IsPropWritable(a.FindProp(wxT("Rows"))));
    EXPECT_FALSE(a.IsPropWritable(a.FindProp(wxT("Parent"))));
    EXPECT_TRUE(a.IsPropWritable(a.FindProp(wxT("Name"))));
}

TEST_F(ValueTree, TheView_OpensALevelAtATime_AWalkIsEveryRow)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Rows(), wxT("B"));
    Add(Prop(a, wxT("Rows")), wxT("A1"));

    ibDataViewItemArray top;
    m_tree->GetFirstFetch(ibDataViewItem(), ibDataViewItem(), 50, top);
    ASSERT_EQ(top.GetCount(), 2u);
    EXPECT_TRUE(m_tree->GetViewData<ibValueModel::ibComposerNode>(top[0])->IsContainer());    // A
    EXPECT_FALSE(m_tree->GetViewData<ibValueModel::ibComposerNode>(top[1])->IsContainer());   // B

    ibDataViewItemArray under;
    m_tree->GetFirstFetch(top[0], ibDataViewItem(), 50, under);
    ASSERT_EQ(under.GetCount(), 1u);
    ibValue cell;
    m_tree->GetValueByMetaId(under[0], m_tree->GetColumnCollection()->GetColumnInfo(0)->GetColumnId(), cell);
    EXPECT_EQ(cell.GetString(), ibString(wxT("A1")));

    EXPECT_EQ(Names(m_holder), ibString(wxT("A,B,A1")));
}

TEST_F(ValueTree, AddChild_PutsARowUnderTheSelectedOne_AddBesideIt)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Rows(), wxT("B"));

    ibDataViewItemArray top;
    m_tree->GetFirstFetch(ibDataViewItem(), ibDataViewItem(), 50, top);
    ASSERT_EQ(top.GetCount(), 2u);

    // A has no rows under it: Add stands beside it, Add child goes under it.
    ibDataViewCommandContext ctx;
    ctx.m_selection = top[0];
    m_tree->CallAsCommand(ibValueModelTree::eAddChild, ctx, nullptr);
    EXPECT_EQ(Func(Prop(a, wxT("Rows")), wxT("Count")).GetInteger(), 1);
    EXPECT_EQ(Func(Rows(), wxT("Count")).GetInteger(), 2);

    ctx.m_anchor = ibDataViewItem();   // the front's anchor for a row with nothing under it: its parent, the top
    m_tree->CallAsCommand(ibValueModelTree::eAddValue, ctx, nullptr);
    EXPECT_EQ(Func(Rows(), wxT("Count")).GetInteger(), 3);
}

TEST_F(ValueTree, Copy_StandsAfterTheRow_ItsRowsStayWithTheOriginal)
{
    const ibValue a = Add(Rows(), wxT("A"));
    Add(Prop(a, wxT("Rows")), wxT("A1"));
    Add(Rows(), wxT("B"));

    ibDataViewItemArray top;
    m_tree->GetFirstFetch(ibDataViewItem(), ibDataViewItem(), 50, top);
    ASSERT_EQ(top.GetCount(), 2u);

    ibDataViewCommandContext ctx;
    ctx.m_selection = top[0];
    m_tree->CallAsCommand(ibValueModelTree::eCopyValue, ctx, nullptr);

    EXPECT_EQ(Names(Rows()), ibString(wxT("A,A,B")));
    const std::vector<ibDataViewItem>* const level = m_tree->GetChildRows(ibDataViewItem());
    ASSERT_NE(level, nullptr);
    ASSERT_EQ(level->size(), 3u);
    const std::vector<ibDataViewItem>* const underOriginal = m_tree->GetChildRows((*level)[0]);
    ASSERT_NE(underOriginal, nullptr);
    EXPECT_EQ(underOriginal->size(), 1u);
    EXPECT_EQ(m_tree->GetChildRows((*level)[1]), nullptr);   // the copy: nothing under it
}

TEST_F(ValueTree, Move_PassesARowOfItsLevel_TheRowsUnderItGoWithIt)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));   // stored between A and B: the move skips it
    Add(Rows(), wxT("B"));
    Add(Rows(), wxT("C"));

    ibDataViewItemArray top;
    m_tree->GetFirstFetch(ibDataViewItem(), ibDataViewItem(), 50, top);
    ASSERT_EQ(top.GetCount(), 3u);

    ibDataViewCommandContext ctx;
    ctx.m_selection = top[0];
    m_tree->CallAsCommand(ibValueModelTree::eMoveDownValue, ctx, nullptr);
    EXPECT_EQ(Names(Rows()), ibString(wxT("B,A,C")));
    EXPECT_EQ(Names(Prop(a, wxT("Rows"))), ibString(wxT("A1")));
    EXPECT_EQ(Prop(Prop(a1, wxT("Parent")), wxT("Name")).GetString(), ibString(wxT("A")));

    // The first of its level goes no higher; the only row under A has no row to pass.
    ctx.m_selection = top[1];   // B
    m_tree->CallAsCommand(ibValueModelTree::eMoveUpValue, ctx, nullptr);
    EXPECT_EQ(Names(Rows()), ibString(wxT("B,A,C")));

    ibDataViewItemArray under;
    m_tree->GetFirstFetch(top[0], ibDataViewItem(), 50, under);
    ASSERT_EQ(under.GetCount(), 1u);
    ctx.m_selection = under[0];
    m_tree->CallAsCommand(ibValueModelTree::eMoveDownValue, ctx, nullptr);
    EXPECT_EQ(Names(Prop(a, wxT("Rows"))), ibString(wxT("A1")));
    EXPECT_EQ(Names(Rows()), ibString(wxT("B,A,C")));
}


// A COLUMN ADDED AFTER THE ROWS IS A CELL OF EVERY ROW (#688), at the top and under a row. Adding it wrote the cell with a
// verb that writes only a cell the row already has, so the rows made before the column refused every write to it: the
// assignment was lost without a word, and the cell read back empty. A report adds its balance columns to a tree a query
// unloaded by groups this way.
TEST_F(ValueTree, AColumnAddedAfterTheRows_IsWrittenInEveryRow)
{
    const ibValue a = Add(Rows(), wxT("A"));
    const ibValue a1 = Add(Prop(a, wxT("Rows")), wxT("A1"));
    Func(Prop(m_holder, wxT("Columns")), wxT("AddColumn"), { ibValue(ibString(wxT("Balance"))) });

    for (const auto& [row, written] : { std::pair<ibValue, int>{ a, 5 }, std::pair<ibValue, int>{ a1, 7 } }) {
        ibValue line = row;
        const long prop = line.FindProp(wxT("Balance"));
        ASSERT_GE(prop, 0);
        EXPECT_TRUE(Prop(line, wxT("Balance")).IsEmpty());
        EXPECT_TRUE(line.SetPropVal(prop, ibValue(ibNumber(written))));
    }
    // …read back through the tree, not through the row objects that wrote it.
    ibValue top;
    const std::shared_ptr<ibValueIteratorState> walk = Rows().CreateIterator();
    ASSERT_TRUE(walk != nullptr && walk->MoveNext(top));
    EXPECT_EQ(Prop(top, wxT("Balance")).GetString(), ibString(wxT("5")));
    ibValue under;
    const std::shared_ptr<ibValueIteratorState> below = Prop(top, wxT("Rows")).CreateIterator();
    ASSERT_TRUE(below != nullptr && below->MoveNext(under));
    EXPECT_EQ(Prop(under, wxT("Balance")).GetString(), ibString(wxT("7")));
}
