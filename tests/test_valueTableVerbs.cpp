// =============================================================================
// The value table's column-and-row verbs: Total, FindRows, and Sort.
//
// Code ported from a table-of-values language leans on them all the time - a column's total, the rows
// that match a filter - and the table had neither (card MIG-61 of the migration board, issue #201): a
// script calling `Total` failed with "field not found".
//
// What these pin down is what makes an answer TRUSTWORTHY rather than merely present:
//
//   Total     - exact (0.1 + 0.2 is 0.3, not a double's neighbour); an empty cell adds nothing; a column that
//               is not there, or a cell that is not a number, RAISES - a wrong total that looks right is the
//               worst answer a sum can give;
//   FindRows  - every term must match, in table order; an empty filter is every row; a filter naming a column
//               that is not there raises instead of "no rows";
//   Sort      - ONE column, the second argument its way; `Sort("A")` with one argument works (it used to read a
//               second that was never given); a column that is not there raises and nothing moves. An order
//               over several keys is not parsed out of the string: that is a query's (`orderby A, B`). Strings
//               come every alphabet in its own order, whatever languages the table holds.
//
// Pure RAM: no database, no session, no application. Columns are untyped (typing one needs metadata).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/backend_exception.h"
#include "backend/system/value/valueTable.h"
#include "backend/system/value/valueType.h"
#include "core/core.h"

#include <string>
#include <vector>

namespace {

class ValueTableVerbs : public ::testing::Test {
protected:
    // 🛑 HEAP AND HELD - see test_valueTableWalk.cpp: a row takes its owner model and a table on the stack
    // would be deleted through zero.
    void SetUp() override {
        m_table = new ibValueModelTable();
        m_holder = m_table;
    }

    ibValueModelTable::ibValueModelColumnCollection::ibValueModelColumnInfo* Column(const ibString& name) {
        auto* column = m_table->GetColumnCollection()->AddColumn(name, ibTypeDescription(), name);
        EXPECT_NE(column, nullptr);
        return column;
    }

    // One row; `cells` is in the order the columns were added. An Undefined ibValue leaves the cell empty.
    void AddRow(const std::vector<ibValue>& cells) {
        const long row = m_table->AppendRow();
        ibValueModel::ibComposerNode* node = m_table->GetViewData<ibValueModel::ibComposerNode>(m_table->GetItem(row));
        ASSERT_NE(node, nullptr);
        for (size_t i = 0; i < cells.size(); ++i)
            node->SetValue(static_cast<ibMetaId>(m_table->GetColumnCollection()->GetColumnInfo(i)->GetColumnId()), cells[i]);
    }

    // A script's call: the method by its name, the arguments as given.
    ibValue Call(const ibString& method, std::vector<ibValue> args) {
        const long number = m_table->FindMethod(method);
        EXPECT_GE(number, 0) << method.ToStdString();
        std::vector<ibValue*> pointers;
        for (ibValue& arg : args)
            pointers.push_back(&arg);
        ibValue result;
        m_table->CallAsFunc(number, result, pointers.data(), static_cast<long>(pointers.size()));
        return result;
    }

    // The cell of a row a script would read: `row.Name`.
    static ibString Cell(ibValue row, const ibString& column) {
        ibValue cell;
        const long prop = row.FindProp(column);
        if (prop >= 0)
            row.GetPropVal(prop, cell);
        return cell.GetString();
    }

    // The whole table, top to bottom, one column.
    std::vector<ibString> ColumnInOrder(const ibString& column) {
        std::vector<ibString> out;
        const std::shared_ptr<ibValueIteratorState> walk = m_table->CreateIterator();
        ibValue row;
        while (walk != nullptr && walk->MoveNext(row))
            out.push_back(Cell(row, column));
        return out;
    }

    ibValue Text(const ibString& text) { return ibValue(text); }

    ibValue            m_holder;
    ibValueModelTable* m_table = nullptr;
};

ibString Joined(const std::vector<ibString>& items)
{
    ibString out;
    for (const ibString& item : items)
        out += (out.empty() ? ibString() : ibString(wxT(","))) + item;
    return out;
}

} // namespace

// ------------------------------------- Delete ---------------------------------------

// ⭐ A ROW IS OUT OF THE TABLE WHEN IT IS SAID TO BE (2026-12-28): whoever hears of it counts the rows left - a form's caption
// "Goods (2)" stood over the one line there was. The row itself is whole meanwhile, its fields read.
TEST_F(ValueTableVerbs, Delete_IsSaidOnceTheRowIsOut)
{
    struct Heard : public ibDataViewModelNotifier {
        explicit Heard(ibValueModelTable* table) : m_table(table) {}
        bool ItemInserted(const ibDataViewItem&, const ibDataViewItem&) override { return true; }
        bool ItemDeleted(const ibDataViewItem&, const ibDataViewItem& item) override {
            m_left = m_table->GetRowCount();
            m_place = m_table->GetRow(item);
            m_row = Cell(ibValue(m_table->GetRowAt(item)), wxT("Name"));
            return true;
        }
        bool ItemChanged(const ibDataViewItem&) override { return true; }
        bool ValueChanged(const ibDataViewItem&, ibModelId) override { return true; }
        bool Cleared() override { return true; }
        void Resort() override {}
        ibValueModelTable* m_table;
        long m_left = -1, m_place = 0;
        ibString m_row;
    };
    Column(wxT("Name"));
    AddRow({ Text(wxT("x")) });
    AddRow({ Text(wxT("y")) });
    const long rows = m_table->GetRowCount();
    ASSERT_EQ(rows, 2);
    const ibString first = ColumnInOrder(wxT("Name")).front();
    Heard* const heard = new Heard(m_table);   // the model's from here
    m_table->GetDataViewModel()->AddNotifier(heard);
    m_table->DeleteValue(m_table->GetItem(0));
    EXPECT_EQ(heard->m_left, rows - 1);
    EXPECT_EQ(heard->m_place, ibNOT_FOUND) << "a row taken out has no place";
    EXPECT_EQ(heard->m_row, first);
    EXPECT_EQ(m_table->GetRowCount(), rows - 1);
    m_table->GetDataViewModel()->RemoveNotifier(heard);
}

// ------------------------------------- Sort -----------------------------------------

TEST_F(ValueTableVerbs, SortWithOneArgument_DoesNotReadASecond)
{
    Column(wxT("N")); Column(wxT("Name"));
    AddRow({ ibValue(3.0), Text(wxT("z")) });
    AddRow({ ibValue(1.0), Text(wxT("x")) });
    AddRow({ ibValue(2.0), Text(wxT("y")) });

    Call(wxT("Sort"), { Text(wxT("N")) });   // ONE argument: the way is not given

    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("x,y,z"));
}

TEST_F(ValueTableVerbs, SortSecondArgument_IsTheWay)
{
    Column(wxT("N")); Column(wxT("Name"));
    AddRow({ ibValue(1.0), Text(wxT("x")) });
    AddRow({ ibValue(3.0), Text(wxT("z")) });
    AddRow({ ibValue(2.0), Text(wxT("y")) });

    Call(wxT("Sort"), { Text(wxT("N")), ibValue(false) });

    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("z,y,x"));
}

TEST_F(ValueTableVerbs, SortNamingAMissingColumn_RaisesAndMovesNothing)
{
    Column(wxT("N")); Column(wxT("Name"));
    AddRow({ ibValue(2.0), Text(wxT("b")) });
    AddRow({ ibValue(1.0), Text(wxT("a")) });

    EXPECT_THROW(Call(wxT("Sort"), { Text(wxT("NoSuchColumn")) }), ibBackendException);
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("b,a")) << "nothing moves";

    // Nor is a list of keys read out of the string: an order over several is a query's -
    // `from r in t orderby r.N, r.Name`.
    EXPECT_THROW(Call(wxT("Sort"), { Text(wxT("N, Name Desc")) }), ibBackendException);
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("b,a"));
}

// The strings in the order a sort puts words (ibString::Cmp), whatever languages one table holds: every
// alphabet in its own order, a capital beside its small letter - not the characters' numbers, which put "Banana" before
// "apple", Yo (0401) before a (0430) and ghe with upturn (0491) after ya (044F).
TEST_F(ValueTableVerbs, SortPutsEveryAlphabetInItsOwnOrder)
{
    const ibString apple(wxT("apple"));
    const ibString banana(wxT("Banana"));
    const ibString melon = ibString(ibT("\u0430\u0440\u0431\u0443\u0437"));                          // арбуз
    const ibString porch = ibString(ibT("\u0491\u0430\u043D\u043E\u043A"));                          // ґанок
    const ibString hedgehog = ibString(ibT("\u0401\u0436"));                                        // Ёж
    const ibString appleRu = ibString(ibT("\u044F\u0431\u043B\u043E\u043A\u043E"));                  // яблоко
    const ibString chinese = ibString(ibT("\u4E2D\u6587"));                                          // 中文
    Column(wxT("Name"));
    for (const ibString& name : { appleRu, chinese, banana, porch, hedgehog, apple, melon })
        AddRow({ Text(name) });

    Call(wxT("Sort"), { Text(wxT("Name")) });
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), Joined({ apple, banana, melon, porch, hedgehog, appleRu, chinese }));

    Call(wxT("Sort"), { Text(wxT("Name")), ibValue(false) });
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), Joined({ chinese, appleRu, hedgehog, porch, melon, banana, apple }));
}

// ------------------------------------- Total ----------------------------------------

TEST_F(ValueTableVerbs, Total_IsExact_NotADoubleNeighbour)
{
    Column(wxT("Sum"));
    ibNumber tenth, fifth;
    tenth.FromString(wxT("0.1"));
    fifth.FromString(wxT("0.2"));
    AddRow({ ibValue(tenth) });
    AddRow({ ibValue(fifth) });

    const ibValue total = Call(wxT("Total"), { Text(wxT("Sum")) });
    EXPECT_EQ(total.GetNumber().ToString(), wxT("0.3")) << "money is added in exact decimal";
}

TEST_F(ValueTableVerbs, Total_EmptyCellsAddNothing_AndAnEmptyTableIsZero)
{
    Column(wxT("Sum"));
    EXPECT_EQ(Call(wxT("Total"), { Text(wxT("Sum")) }).GetNumber().ToString(), wxT("0"));

    AddRow({ ibValue(5.0) });
    AddRow({ ibValue() });          // an empty cell
    AddRow({ ibValue(7.0) });
    EXPECT_EQ(Call(wxT("Total"), { Text(wxT("Sum")) }).GetNumber().ToString(), wxT("12"));
}

TEST_F(ValueTableVerbs, Total_OfAColumnThatIsNotThere_Raises)
{
    Column(wxT("Sum"));
    EXPECT_THROW(Call(wxT("Total"), { Text(wxT("Typo")) }), ibBackendException);
}

TEST_F(ValueTableVerbs, Total_OverACellThatIsNotANumber_RaisesNamingTheRow)
{
    Column(wxT("Sum"));
    AddRow({ ibValue(1.0) });
    AddRow({ Text(wxT("twelve")) });
    try {
        Call(wxT("Total"), { Text(wxT("Sum")) });
        FAIL() << "a text cell must not be skipped or guessed at";
    }
    catch (const ibBackendException& err) {
        EXPECT_NE(err.GetErrorDescription().Find(wxT("row 2")), wxNOT_FOUND) << err.GetErrorDescription().ToStdString();
        EXPECT_NE(err.GetErrorDescription().Find(wxT("Sum")), wxNOT_FOUND);
    }
}

// ----------------------------------- FindRows ---------------------------------------

namespace {
ibValue MakeFilter(const std::vector<std::pair<ibString, ibValue>>& terms)
{
    ibValueStructure* filter = new ibValueStructure();
    ibValue holder;
    holder = filter;
    for (const auto& term : terms)
        filter->Insert(ibValue(term.first), term.second);
    return holder;
}
}

TEST_F(ValueTableVerbs, FindRows_EveryTermMustMatch_InTableOrder)
{
    Column(wxT("Priority")); Column(wxT("Level")); Column(wxT("Name"));
    AddRow({ ibValue(1.0), ibValue(1.0), Text(wxT("a")) });
    AddRow({ ibValue(1.0), ibValue(2.0), Text(wxT("b")) });
    AddRow({ ibValue(2.0), ibValue(1.0), Text(wxT("c")) });
    AddRow({ ibValue(1.0), ibValue(1.0), Text(wxT("d")) });

    const ibValue found = Call(wxT("FindRows"), { MakeFilter({ { wxT("Priority"), ibValue(1.0) }, { wxT("Level"), ibValue(1.0) } }) });
    ibValueArray* rows = found.ConvertToType<ibValueArray>();
    ASSERT_NE(rows, nullptr);
    ASSERT_EQ(rows->Count(), 2u);

    ibValue first, second;
    rows->GetAt(ibValue(0.0), first);
    rows->GetAt(ibValue(1.0), second);
    EXPECT_EQ(Cell(first, wxT("Name")), wxT("a"));
    EXPECT_EQ(Cell(second, wxT("Name")), wxT("d"));
}

TEST_F(ValueTableVerbs, FindRows_NoMatch_IsAnEmptyArray)
{
    Column(wxT("Code")); AddRow({ Text(wxT("A")) });
    const ibValue found = Call(wxT("FindRows"), { MakeFilter({ { wxT("Code"), Text(wxT("Z")) } }) });
    ibValueArray* rows = found.ConvertToType<ibValueArray>();
    ASSERT_NE(rows, nullptr);
    EXPECT_EQ(rows->Count(), 0u);
}

TEST_F(ValueTableVerbs, FindRows_EmptyFilter_IsEveryRow)
{
    Column(wxT("Code"));
    AddRow({ Text(wxT("A")) });
    AddRow({ Text(wxT("B")) });
    const ibValue found = Call(wxT("FindRows"), { MakeFilter({}) });
    ibValueArray* rows = found.ConvertToType<ibValueArray>();
    ASSERT_NE(rows, nullptr);
    EXPECT_EQ(rows->Count(), 2u);
}

TEST_F(ValueTableVerbs, FindRows_NamingAColumnThatIsNotThere_Raises_NotNoRows)
{
    Column(wxT("Code")); AddRow({ Text(wxT("A")) });
    EXPECT_THROW(Call(wxT("FindRows"), { MakeFilter({ { wxT("Kode"), Text(wxT("A")) } }) }), ibBackendException)
        << "a typo in a filter must not read as \"no such rows\"";
}

TEST_F(ValueTableVerbs, FindRows_WithoutAStructure_Raises)
{
    Column(wxT("Code")); AddRow({ Text(wxT("A")) });
    EXPECT_THROW(Call(wxT("FindRows"), { Text(wxT("Code")) }), ibBackendException);
}

// The rows come back as the table's OWN rows: changing one changes the table.
TEST_F(ValueTableVerbs, FindRows_ReturnsTheTablesOwnRows)
{
    Column(wxT("Code")); Column(wxT("Note"));
    AddRow({ Text(wxT("A")), Text(wxT("old")) });
    AddRow({ Text(wxT("B")), Text(wxT("old")) });

    const ibValue found = Call(wxT("FindRows"), { MakeFilter({ { wxT("Code"), Text(wxT("B")) } }) });
    ibValueArray* rows = found.ConvertToType<ibValueArray>();
    ASSERT_NE(rows, nullptr);
    ASSERT_EQ(rows->Count(), 1u);
    ibValue row;
    rows->GetAt(ibValue(0.0), row);
    const long prop = row.FindProp(wxT("Note"));
    ASSERT_GE(prop, 0);
    row.SetPropVal(prop, Text(wxT("new")));

    EXPECT_EQ(Joined(ColumnInOrder(wxT("Note"))), wxT("old,new"));
}

// A term on an INDEXED column is answered by that column's index, as Find is - and the answer is the scan's:
// the same rows in table order, the other terms still thinning them.
TEST_F(ValueTableVerbs, FindRows_OnAnIndexedColumn_AnswersAsTheScanDoes)
{
    auto* priority = Column(wxT("Priority")); Column(wxT("Level")); Column(wxT("Name"));
    AddRow({ ibValue(1.0), ibValue(1.0), Text(wxT("a")) });
    AddRow({ ibValue(1.0), ibValue(2.0), Text(wxT("b")) });
    AddRow({ ibValue(2.0), ibValue(1.0), Text(wxT("c")) });
    AddRow({ ibValue(1.0), ibValue(1.0), Text(wxT("d")) });

    const ibValue filter = MakeFilter({ { wxT("Priority"), ibValue(1.0) }, { wxT("Level"), ibValue(1.0) } });
    const auto namesFound = [&]() {
        std::vector<ibString> names;
        const ibValue found = Call(wxT("FindRows"), { filter });
        ibValueArray* const rows = found.ConvertToType<ibValueArray>();
        if (rows == nullptr)
            return names;
        for (unsigned int i = 0; i < rows->Count(); ++i) {
            ibValue row;
            rows->GetAt(ibValue(static_cast<double>(i)), row);
            names.push_back(Cell(row, wxT("Name")));
        }
        return names;
    };

    const std::vector<ibString> scanned = namesFound();
    priority->SetColumnIndexed(true);
    const std::vector<ibString> indexed = namesFound();

    EXPECT_EQ(Joined(scanned), wxT("a,d"));
    EXPECT_EQ(Joined(indexed), Joined(scanned)) << "the index answers what the scan answered";
}

// ------------------------------------- Find -----------------------------------------

// No column named is every column, as FillValues takes none: the first row, in row order, that holds the value in any
// of them. A Find that named no column looked in a column named "" and found nothing, without a word, and a walk that
// adds every neighbour Find does not report never ended (#709). (The interpreter hands an argument not given as an empty
// value, so the test passes one.)
TEST_F(ValueTableVerbs, Find_WithoutAColumn_LooksInEveryColumn)
{
    Column(wxT("Code")); Column(wxT("Name"));
    AddRow({ Text(wxT("A")), Text(wxT("one")) });
    AddRow({ Text(wxT("B")), Text(wxT("A")) });

    EXPECT_EQ(Cell(Call(wxT("Find"), { Text(wxT("A")), ibValue() }), wxT("Name")), wxT("one")) << "the first row that holds it";
    EXPECT_EQ(Cell(Call(wxT("Find"), { Text(wxT("A")), Text(wxT("Name")) }), wxT("Code")), wxT("B")) << "the column named";
    EXPECT_TRUE(Call(wxT("Find"), { Text(wxT("Z")), ibValue() }).IsEmpty());
}

TEST_F(ValueTableVerbs, Find_NamingAColumnThatIsNotThere_Raises_NotNoRow)
{
    Column(wxT("Code"));
    AddRow({ Text(wxT("A")) });
    EXPECT_THROW(Call(wxT("Find"), { Text(wxT("A")), Text(wxT("Kode")) }), ibBackendException)
        << "a typo must not read as \"no such row\"";
}

// ---------------------------------- Insert, Move -------------------------------------

// A row is put at its place and moved among the rows, as a value list's item is: Insert(0) is the first, Insert(Count())
// after the last; Move takes the row or its place. A place past the ends, a row of another table and a value that is
// neither raise, and nothing moves (#713).
TEST_F(ValueTableVerbs, InsertAndMove_PutTheRowWhereTheyAreTold)
{
    Column(wxT("Name"));
    AddRow({ Text(wxT("a")) });
    AddRow({ Text(wxT("b")) });

    ibValue first = Call(wxT("Insert"), { ibValue(0.0) });
    first.SetPropVal(first.FindProp(wxT("Name")), Text(wxT("x")));
    ibValue last = Call(wxT("Insert"), { ibValue(3.0) });
    last.SetPropVal(last.FindProp(wxT("Name")), Text(wxT("y")));
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("x,a,b,y"));

    Call(wxT("Move"), { first, ibValue(2.0) });
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("a,b,x,y"));
    Call(wxT("Move"), { ibValue(3.0), ibValue(-3.0) });
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("y,a,b,x")) << "a row given by its place";

    ibValueModelTable* const other = new ibValueModelTable();
    const ibValue otherHolder = other;
    other->GetColumnCollection()->AddColumn(wxT("Name"), ibTypeDescription(), wxT("Name"));
    const ibValue stranger = other->GetRowAt(other->AppendRow());

    EXPECT_THROW(Call(wxT("Move"), { first, ibValue(1.0) }), ibBackendException) << "past the last";
    EXPECT_THROW(Call(wxT("Move"), { stranger, ibValue(1.0) }), ibBackendException);
    EXPECT_THROW(Call(wxT("Move"), { Text(wxT("x")), ibValue(1.0) }), ibBackendException)
        << "a string read as a place moved the first row";
    EXPECT_THROW(Call(wxT("Insert"), { ibValue(5.0) }), ibBackendException);
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("y,a,b,x")) << "nothing moved, nothing was made";
}

// The surface a script and the syntax helper see.
TEST_F(ValueTableVerbs, TheTable_ExposesTheNewVerbs)
{
    EXPECT_GE(m_table->FindMethod(wxT("Total")), 0);
    EXPECT_GE(m_table->FindMethod(wxT("FindRows")), 0);
    EXPECT_GE(m_table->FindMethod(wxT("Sort")), 0);
}

// ------------------------------------- Clone ----------------------------------------

// A copy is the same columns and the same rows, and NOTHING shared. Clone answered with an EMPTY table
// whose column collection was the original's own, so a column added to the copy appeared in the
// original (2026-09-21).
TEST_F(ValueTableVerbs, Clone_CopiesColumnsAndRows_AndSharesNothing)
{
    Column(wxT("Code")); Column(wxT("Name"));
    AddRow({ Text(wxT("A")), Text(wxT("one")) });
    AddRow({ Text(wxT("B")), Text(wxT("two")) });

    const ibValue copyValue = Call(wxT("Clone"), {});
    ibValueModelTable* const copy = copyValue.ConvertToType<ibValueModelTable>();
    ASSERT_NE(copy, nullptr);
    ASSERT_EQ(copy->GetRowCount(), 2);
    ASSERT_EQ(copy->GetColumnCollection()->GetColumnCount(), 2u);

    ibValue row;
    ASSERT_TRUE(copy->GetAt(ibValue(1), row));
    EXPECT_EQ(Cell(row, wxT("Code")), wxT("B"));
    EXPECT_EQ(Cell(row, wxT("Name")), wxT("two"));

    // Changing the copy does not change the original: a cell, a new row, a new column.
    const long prop = row.FindProp(wxT("Name"));
    ASSERT_GE(prop, 0);
    row.SetPropVal(prop, Text(wxT("changed")));
    copy->AppendRow();
    copy->GetColumnCollection()->AddColumn(wxT("Extra"), ibTypeDescription(), wxT("Extra"));

    EXPECT_EQ(Joined(ColumnInOrder(wxT("Name"))), wxT("one,two"));
    EXPECT_EQ(m_table->GetRowCount(), 2);
    EXPECT_EQ(m_table->GetColumnCollection()->GetColumnCount(), 2u);
}

// …AND A COLUMN ADDED AFTER THE ROWS IS A CELL OF EVERY ROW (#688): written, read, and carried by Clone. The rows made
// before it refused every write to it, and Clone then asked them for a cell they did not have.
TEST_F(ValueTableVerbs, AColumnAddedAfterTheRows_IsWrittenAndCloned)
{
    Column(wxT("Code"));
    AddRow({ Text(wxT("A")) });
    AddRow({ Text(wxT("B")) });
    Column(wxT("Name"));

    ibValue row;
    ASSERT_TRUE(m_table->GetAt(ibValue(1), row));
    const long prop = row.FindProp(wxT("Name"));
    ASSERT_GE(prop, 0);
    EXPECT_TRUE(row.SetPropVal(prop, Text(wxT("two"))));
    EXPECT_EQ(ColumnInOrder(wxT("Name")), (std::vector<ibString>{ ibString(), ibString(wxT("two")) }));

    const ibValue copyValue = Call(wxT("Clone"), {});
    ibValueModelTable* const copy = copyValue.ConvertToType<ibValueModelTable>();
    ASSERT_NE(copy, nullptr);
    ibValue copied;
    ASSERT_TRUE(copy->GetAt(ibValue(1), copied));
    EXPECT_EQ(Cell(copied, wxT("Code")), wxT("B"));
    EXPECT_EQ(Cell(copied, wxT("Name")), wxT("two"));
}

// A column added with no type keeps a string of ANY length. It used to be a string column, and before
// that the studio's ten-character default, so a cell kept the first ten of whatever was written
// (2026-09-21). Text written into an untyped column is still that text.
TEST_F(ValueTableVerbs, AColumnAddedWithoutAType_KeepsTextOfAnyLength)
{
    ibValueModelTable::ibValueModelColumnCollection* const columns = m_table->GetColumnCollection();
    const long add = columns->FindMethod(wxT("AddColumn"));
    ASSERT_GE(add, 0);
    ibValue name = Text(wxT("Note")), made;
    ibValue* args[] = { &name };
    ASSERT_TRUE(columns->CallAsFunc(add, made, args, 1));

    ibValue row = Call(wxT("Add"), {});
    const long prop = row.FindProp(wxT("Note"));
    ASSERT_GE(prop, 0);
    const ibString text = wxT("abcdefghijklmnopqrstuvwxyz");
    row.SetPropVal(prop, Text(text));
    EXPECT_EQ(Cell(row, wxT("Note")), text);
}

// THE COLUMNS OUTLIVE THE TABLE. `t.Columns` is a value, and whoever holds it keeps the collection and
// its columns after the table is gone - the code editor's completion held `Total.Columns` so (crash dump
// 2026-09-27). A column that dies after its table must not reach back into it: each named the table as
// its attach owner, and it asked the freed table to forget it.
TEST(ValueTableColumns, OutliveTheTableThatMadeThem)
{
    ibValue held;
    {
        ibValueModelTable* const table = new ibValueModelTable();
        const ibValue holder(table);
        table->GetColumnCollection()->AddColumn(wxT("Code"), ibTypeDescription(), wxT("Code"));
        table->GetColumnCollection()->AddColumn(wxT("Name"), ibTypeDescription(), wxT("Name"));
        held = ibValue(table->GetColumnCollection());
    }   // the table is gone here; the collection is held

    const auto* const columns = held.ConvertToType<ibValueModelTable::ibValueModelColumnCollection>();
    ASSERT_NE(columns, nullptr);
    EXPECT_EQ(columns->GetColumnCount(), 2u) << "the collection still answers for its own columns";
    held = ibValue();   // the collection and its columns go now - after the table, without touching it
}

// What a script reads back from a cell.
static ibValue CellValue(ibValue row, const ibString& column)
{
    ibValue cell;
    const long prop = row.FindProp(column);
    EXPECT_GE(prop, 0);
    if (prop >= 0)
        row.GetPropVal(prop, cell);
    return cell;
}

// `Columns.AddColumn("A")` named a string, so a number written there came back as text. An omitted
// type makes the column Any, and the cell keeps the value.
TEST_F(ValueTableVerbs, AColumnAddedWithoutAType_KeepsANumberAsANumber)
{
    ibValueModelTable::ibValueModelColumnCollection* const columns = m_table->GetColumnCollection();
    const long add = columns->FindMethod(wxT("AddColumn"));
    ASSERT_GE(add, 0);
    ibValue name = Text(wxT("A")), made;
    ibValue* args[] = { &name };
    ASSERT_TRUE(columns->CallAsFunc(add, made, args, 1));
    EXPECT_EQ(columns->GetColumnCount(), 1u);
    // Any — the type that lists nothing.
    EXPECT_EQ(0u, columns->GetColumnInfo(0)->GetColumnType().GetClsidCount());

    ibValue row = Call(wxT("Add"), {});
    const long prop = row.FindProp(wxT("A"));
    ASSERT_GE(prop, 0);
    ASSERT_TRUE(row.SetPropVal(prop, ibValue(5)));
    const ibValue cell = CellValue(row, wxT("A"));
    EXPECT_EQ(cell.GetType(), ibValueTypes::TYPE_NUMBER);
    EXPECT_EQ(cell.GetInteger(), 5);
}

// `AddColumn("U", Undefined)` refused the call. Undefined is the same as leaving the type out.
TEST_F(ValueTableVerbs, AColumnAddedWithUndefined_KeepsANumberAsANumber)
{
    ibValueModelTable::ibValueModelColumnCollection* const columns = m_table->GetColumnCollection();
    const long add = columns->FindMethod(wxT("AddColumn"));
    ASSERT_GE(add, 0);
    ibValue name = Text(wxT("U")), omitted, made;
    ibValue* args[] = { &name, &omitted };
    ASSERT_TRUE(columns->CallAsFunc(add, made, args, 2));

    ibValue row = Call(wxT("Add"), {});
    const long prop = row.FindProp(wxT("U"));
    ASSERT_GE(prop, 0);
    ASSERT_TRUE(row.SetPropVal(prop, ibValue(5)));
    const ibValue cell = CellValue(row, wxT("U"));
    EXPECT_EQ(cell.GetType(), ibValueTypes::TYPE_NUMBER);
    EXPECT_EQ(cell.GetInteger(), 5);
}

// A caller who still wants text comparison says so. A number written into that column comes back text.
TEST_F(ValueTableVerbs, AStringColumn_NarrowsANumberToText)
{
    ibValueModelTable::ibValueModelColumnCollection* const columns = m_table->GetColumnCollection();
    const long add = columns->FindMethod(wxT("AddColumn"));
    ASSERT_GE(add, 0);
    ibValue name = Text(wxT("Note"));
    ibValueTypeDescription text(std::vector<ibClassId>{ g_valueStringCLSID });
    ibValue made;
    ibValue* args[] = { &name, &text };
    ASSERT_TRUE(columns->CallAsFunc(add, made, args, 2));
    EXPECT_TRUE(columns->GetColumnInfo(0)->GetColumnType().ContainType(g_valueStringCLSID));

    ibValue row = Call(wxT("Add"), {});
    const long prop = row.FindProp(wxT("Note"));
    ASSERT_GE(prop, 0);
    ASSERT_TRUE(row.SetPropVal(prop, ibValue(5)));
    const ibValue cell = CellValue(row, wxT("Note"));
    EXPECT_EQ(cell.GetType(), ibValueTypes::TYPE_STRING);
    EXPECT_EQ(cell.GetString(), wxT("5"));
}

// `New TypeDescription("Number, String")` was one constructor name and failed to initialise.
TEST(TypeDescriptionList, ACommaSeparatedStringNamesEachType)
{
    ibValueTypeDescription described;
    ibValue names(ibT("Number, String"));
    ibValue* args[] = { &names };
    ASSERT_TRUE(described.Init(args, 1));
    EXPECT_EQ(described.GetTypeDesc().GetClsidCount(), 2u);
    EXPECT_TRUE(described.GetTypeDesc().ContainType(g_valueNumberCLSID));
    EXPECT_TRUE(described.GetTypeDesc().ContainType(g_valueStringCLSID));
}

// One name, with the qualifier that belongs to it, is the same description it was.
TEST(TypeDescriptionList, ASingleNameStillTakesItsQualifier)
{
    ibValueTypeDescription described;
    ibValue name(ibT("Number"));
    ibValueQualifierNumber qualifier(15, 2);
    ibValue* args[] = { &name, &qualifier };
    ASSERT_TRUE(described.Init(args, 2));
    EXPECT_EQ(described.GetTypeDesc().GetClsidCount(), 1u);
    EXPECT_TRUE(described.GetTypeDesc().ContainType(g_valueNumberCLSID));
    EXPECT_EQ(described.GetTypeDesc().GetPrecision(), 15);
    EXPECT_EQ(described.GetTypeDesc().GetScale(), 2);
}

TEST(TypeDescriptionList, AnUnknownNameDoesNotInitialise)
{
    ibValueTypeDescription described;
    ibValue name(ibT("Number, NotAType"));
    ibValue* args[] = { &name };
    EXPECT_FALSE(described.Init(args, 1));
    EXPECT_EQ(described.GetTypeDesc().GetClsidCount(), 0u);

    ibValueTypeDescription alone;
    ibValue unknown(ibT("NotAType"));
    ibValue* one[] = { &unknown };
    EXPECT_FALSE(alone.Init(one, 1));
}

// ------------------------------------- Index ------------------------------------------

// The RAM base's - a tabular section answers it the same way. A value that is not one of the rows is -1.
TEST_F(ValueTableVerbs, Index_IsTheRowsPosition)
{
    Column(wxT("A"));
    Call(wxT("Add"), {});
    const ibValue second = Call(wxT("Add"), {});
    EXPECT_EQ(Call(wxT("Index"), { second }).GetInteger(), 1);
    EXPECT_EQ(Call(wxT("Index"), { ibValue(5) }).GetInteger(), -1);
}

// ------------------------------------- GroupBy ----------------------------------------

// Equal group cells become one row, sum columns are added up, other columns go; first-met order.
TEST_F(ValueTableVerbs, GroupBy_FoldsEqualRows_SumsAndDropsTheRest)
{
    Column(wxT("Item")); Column(wxT("Qty")); Column(wxT("Note"));
    AddRow({ Text(wxT("b")), ibValue(2), Text(wxT("x")) });
    AddRow({ Text(wxT("a")), ibValue(1), Text(wxT("y")) });
    AddRow({ Text(wxT("b")), ibValue(3), Text(wxT("z")) });
    Call(wxT("GroupBy"), { Text(wxT("Item")), Text(wxT("Qty")) });
    EXPECT_EQ(m_table->GetRowCount(), 2);
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Item"))), wxT("b,a"));
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Qty"))), wxT("5,1"));
    EXPECT_EQ(m_table->GetColumnCollection()->GetColumnByName(wxT("Note")), nullptr);
}

TEST_F(ValueTableVerbs, GroupBy_WithoutSums_KeepsTheDistinctGroups)
{
    Column(wxT("Item")); Column(wxT("Qty"));
    AddRow({ Text(wxT("a")), ibValue(1) });
    AddRow({ Text(wxT("a")), ibValue(2) });
    Call(wxT("GroupBy"), { Text(wxT(" Item ")) });
    EXPECT_EQ(m_table->GetRowCount(), 1);
    EXPECT_EQ(m_table->GetColumnCollection()->GetColumnByName(wxT("Qty")), nullptr);
}

TEST_F(ValueTableVerbs, GroupBy_NamingAMissingColumn_Raises)
{
    Column(wxT("Item"));
    AddRow({ Text(wxT("a")) });
    EXPECT_ANY_THROW(Call(wxT("GroupBy"), { Text(wxT("Item")), Text(wxT("Nope")) }));
    EXPECT_EQ(m_table->GetRowCount(), 1);
}

// A script's `T.GroupBy("Item", "Qty")` is compiled as the LINQ verb; with string arguments it is the table's own.
TEST_F(ValueTableVerbs, GroupBy_AsTheScriptCompilesIt_IsTheTablesOwn)
{
    Column(wxT("Item")); Column(wxT("Qty"));
    AddRow({ Text(wxT("a")), ibValue(1) });
    AddRow({ Text(wxT("a")), ibValue(2) });
    ibValue group = Text(wxT("Item")), sums = Text(wxT("Qty")), ret;
    ibValue* args[] = { &group, &sums };
    m_table->DispatchLinqMethod(ibValue::ibLinqMethod::GroupBy, ret, args, 2);
    EXPECT_EQ(m_table->GetRowCount(), 1);
    EXPECT_EQ(Joined(ColumnInOrder(wxT("Qty"))), wxT("3"));
}

// ------------------------------------- FillValues -------------------------------------

TEST_F(ValueTableVerbs, FillValues_FillsOnlyTheListedColumns)
{
    Column(wxT("A")); Column(wxT("B")); Column(wxT("C"));
    AddRow({ ibValue(ibT("a1")), ibValue(ibT("b1")), ibValue(ibT("c1")) });
    AddRow({ ibValue(ibT("a2")), ibValue(ibT("b2")), ibValue(ibT("c2")) });
    Call(wxT("FillValues"), { ibValue(ibT("x")), ibValue(ibT(" A , C")) });
    EXPECT_EQ(ColumnInOrder(wxT("A")), (std::vector<ibString>{ wxT("x"), wxT("x") }));
    EXPECT_EQ(ColumnInOrder(wxT("B")), (std::vector<ibString>{ wxT("b1"), wxT("b2") }));
    EXPECT_EQ(ColumnInOrder(wxT("C")), (std::vector<ibString>{ wxT("x"), wxT("x") }));
}

TEST_F(ValueTableVerbs, FillValues_WithoutColumns_FillsEveryColumn)
{
    Column(wxT("A")); Column(wxT("B"));
    AddRow({ ibValue(ibT("a1")), ibValue(ibT("b1")) });
    Call(wxT("FillValues"), { ibValue(ibT("y")) });
    EXPECT_EQ(ColumnInOrder(wxT("A")), (std::vector<ibString>{ wxT("y") }));
    EXPECT_EQ(ColumnInOrder(wxT("B")), (std::vector<ibString>{ wxT("y") }));
}

TEST_F(ValueTableVerbs, FillValues_UnknownColumn_RaisesAndWritesNothing)
{
    Column(wxT("A"));
    AddRow({ ibValue(ibT("a1")) });
    EXPECT_ANY_THROW(Call(wxT("FillValues"), { ibValue(ibT("z")), ibValue(ibT("A, Missing")) }));
    EXPECT_EQ(ColumnInOrder(wxT("A")), (std::vector<ibString>{ wxT("a1") }));
}
