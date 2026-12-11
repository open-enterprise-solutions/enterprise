// =============================================================================
// QueryResult.Unload() - the rows of a query as a value table.
//
// A script that runs a query usually wants the rows, not a cursor: to count them, index one, sort or
// search them, hand them on. `Table = Query.Execute().Unload()` gives the platform's value table.
//
// Every read that hands a script its rows as a table ends at ONE place - ibQueryRamTable::ToValueTable:
// Unload(), a queryable's ToValueTable(), a register's slices and figures, a LINQ answer each fill the fast
// table and have it loaded. WHAT IS TESTED HERE is that loading, over a fast table filled by hand, so no
// database, session or application is needed:
//
//   1. one table column per column of the fast table, in its order, named as it names them;
//   2. a column's caption is the one it carries, and its name where it carries none;
//   3. every row, in the fast table's order, each cell the value that was put there;
//   4. no rows still gives the table its columns (an empty answer is not an answer without a shape);
//   5. an UNTYPED column keeps what arrives - a number stays a number - where a String column
//      would turn it into text: "the query does not know the type" is not "it is a string";
//   6. the table outlives the fast table it was loaded from.
//
// And the surface on the script side: QueryResult answers `Unload`, and asking a result that was
// already read says so instead of answering an empty table that looks like "found nothing".
//
// Walked by groups (`Unload(QueryResultIteration.ByGroups)`) a result is a tree and unloads as a value tree
// (ibValueQuerySelect::ToTree), over a grouped selection folded by hand:
//
//   7. a row per group of the first level, in fold order, each with its figure; under each, the groups a
//      descent into it finds, with theirs - and nothing under the last level;
//   8. no rows still gives the tree its columns.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/backend_exception.h"
#include "backend/query/dataQueryBuilder.h"   // ibDataQueryBuilder::AggregateItem - the figure a fold rolls up
#include "backend/query/queryColumn.h"        // ibBackendQueryColumn - what a level groups by
#include "backend/query/queryRamTable.h"
#include "backend/query/querySelector.h"      // ibSelector - the grouped walk
#include "backend/system/value/valueTable.h"
#include "backend/system/value/valueTree.h"
#include "backend/system/value/valueQuery.h"

#include <memory>
#include <vector>

namespace {

// A fast table of untyped columns, filled row by row the way a read fills it.
ibQueryRamTable Rows(const std::vector<ibString>& names, const std::vector<std::vector<ibValue>>& rows)
{
	ibQueryRamTable table;
	for (size_t i = 0; i < names.size(); ++i)
		table.AddColumn(static_cast<ibMetaId>(i + 1), names[i], ibTypeDescription());
	for (const std::vector<ibValue>& cells : rows) {
		const long at = table.AppendRow();
		for (size_t i = 0; i < cells.size(); ++i)
			table.SetCell(at, static_cast<ibMetaId>(i + 1), cells[i]);
	}
	return table;
}

// HELD, not lent: a caller hands this the table straight out of ToValueTable, a temporary that dies at the end
// of the line — a bare pointer taken from it was a freed table by the next one ("Pure virtual function called"
// on macOS, a SEGFAULT beside it; Windows read the freed memory and passed).
ibValuePtr<ibValueModelTable> TableOf(const ibValue& value)
{
	return ibValuePtr<ibValueModelTable>(value);
}

// The rows as a script reads them: by column name, in order.
std::vector<std::vector<ibValue>> ReadRows(ibValueModelTable* table, const std::vector<ibString>& names)
{
	std::vector<std::vector<ibValue>> out;
	const std::shared_ptr<ibValueIteratorState> walk = table->CreateIterator();
	if (walk == nullptr)
		return out;
	ibValue row;
	while (walk->MoveNext(row)) {
		std::vector<ibValue> cells;
		for (const ibString& name : names) {
			ibValue cell;
			const long prop = row.FindProp(name);
			if (prop >= 0)
				row.GetPropVal(prop, cell);
			cells.push_back(cell);
		}
		out.push_back(cells);
	}
	return out;
}

ibValue Str(const ibString& text) { return ibValue(text); }

// A column a fold reads: a name and a model id, no metaobject behind it (as in test_queryComposer).
class TestCol : public ibBackendQueryColumn {
public:
	TestCol(const ibString& name, ibQueryId id) : m_name(name), m_id(id) {}
	ibString           GetName()         const override { return m_name; }
	ibString           GetPhysicalName() const override { return m_name; }
	ibTypeDescription& GetTypeDesc()     const override { return m_type; }
	ibQueryId          GetColumnId()     const override { return m_id; }
	const ibMetaData*  GetMetaData()     const override { return nullptr; }
private:
	ibString                  m_name;
	ibQueryId                 m_id;
	mutable ibTypeDescription m_type;
};

const ibQueryId kRegion = 11, kProduct = 12, kAmount = 13;

// Sales, grouped by region and then by product, the amounts summed - the walk `Select(QueryResultIteration.ByGroups)`
// hands out over a TOTALS read, as a selection of a script holds it. HELD: a selection is a value with a count.
ibValuePtr<ibValueQuerySelect> GroupedSales(const std::vector<std::vector<ibValue>>& sales)
{
	const auto region  = std::make_shared<TestCol>(wxT("Region"), kRegion);
	const auto product = std::make_shared<TestCol>(wxT("Product"), kProduct);
	const auto amount  = std::make_shared<TestCol>(wxT("Amount"), kAmount);

	ibQueryRamTable rows;
	rows.AddColumn(kRegion, wxT("Region"), ibTypeDescription());
	rows.AddColumn(kProduct, wxT("Product"), ibTypeDescription());
	rows.AddColumn(kAmount, wxT("Amount"), ibTypeDescription());
	for (const std::vector<ibValue>& sale : sales) {
		const long at = rows.AppendRow();
		rows.SetCell(at, kRegion, sale[0]);
		rows.SetCell(at, kProduct, sale[1]);
		rows.SetCell(at, kAmount, sale[2]);
	}

	ibDataQueryBuilder::AggregateItem sum;
	sum.m_fn = ibDataQueryBuilder::AggregateFn::Sum; sum.m_col = amount; sum.m_alias = wxT("total");
	ibSelector grouped(std::move(rows), ibSelectKind::ibSelectKind_ByGroups);
	grouped.ByGroups({ region, product }).Aggregating({ sum });

	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	for (const std::shared_ptr<TestCol>& col : { region, product, amount }) {
		ibQueryLowering::ibQueryOutputColumn oc;
		oc.m_name = col->GetName();
		oc.m_col  = col;
		schema.push_back(oc);
	}
	return ibValuePtr<ibValueQuerySelect>(new ibValueQuerySelect(std::move(grouped), schema));
}

// `object.name`, read as a script reads it.
ibValue Prop(ibValue object, const ibString& name)
{
	ibValue out;
	const long prop = object.FindProp(name);
	EXPECT_GE(prop, 0) << name.ToStdString();
	object.GetPropVal(prop, out);
	return out;
}

// `object.name()`.
ibValue Func(ibValue object, const ibString& name)
{
	ibValue out;
	const long number = object.FindMethod(name);
	EXPECT_GE(number, 0) << name.ToStdString();
	object.CallAsFunc(number, out, nullptr, 0);
	return out;
}

// The rows under a tree or under one of its rows, as `foreach (Row In owner.Rows)` hands them out.
std::vector<ibValue> RowsOf(const ibValue& owner)
{
	std::vector<ibValue> out;
	const std::shared_ptr<ibValueIteratorState> walk = Prop(owner, wxT("Rows")).CreateIterator();
	ibValue row;
	while (walk != nullptr && walk->MoveNext(row))
		out.push_back(row);
	return out;
}

} // namespace

// 1 - the table's columns are the fast table's, in its order and under its names.
TEST(QueryUnload, Columns_FollowTheFastTable_InOrderAndByName)
{
	const ibValue result = Rows({ wxT("Code"), wxT("Name"), wxT("Price") }, {}).ToValueTable();

	const ibValuePtr<ibValueModelTable> table = TableOf(result);
	ASSERT_TRUE(table != nullptr);
	ibValueModelTable::ibValueModelColumnCollection* columns = table->GetColumnCollection();
	ASSERT_EQ(columns->GetColumnCount(), 3u);
	EXPECT_EQ(columns->GetColumnInfo(0)->GetColumnName(), wxT("Code"));
	EXPECT_EQ(columns->GetColumnInfo(1)->GetColumnName(), wxT("Name"));
	EXPECT_EQ(columns->GetColumnInfo(2)->GetColumnName(), wxT("Price"));
}

// 2 - a register's figure is shown by the caption its column carries (`<resource> Balance`), not by its name.
TEST(QueryUnload, Caption_IsTheColumns_OrItsName)
{
	ibQueryRamTable rows;
	rows.AddColumn(1, wxT("AmountBalance"), ibTypeDescription(), wxT("Amount Balance"));
	rows.AddColumn(2, wxT("Code"), ibTypeDescription());

	const ibValuePtr<ibValueModelTable> table = TableOf(rows.ToValueTable());
	ASSERT_TRUE(table != nullptr);
	ibValueModelTable::ibValueModelColumnCollection* columns = table->GetColumnCollection();
	ASSERT_EQ(columns->GetColumnCount(), 2u);
	EXPECT_EQ(columns->GetColumnInfo(0)->GetColumnCaption(), wxT("Amount Balance"));
	EXPECT_EQ(columns->GetColumnInfo(1)->GetColumnCaption(), wxT("Code"));
}

// 3 - every row, in the fast table's order, each cell the value that was put there.
TEST(QueryUnload, Rows_AreLoadedInOrder)
{
	const ibValue result = Rows({ wxT("Code"), wxT("Name") }, {
		{ Str(wxT("A-1")), Str(wxT("Bolt")) },
		{ Str(wxT("A-2")), Str(wxT("Nut")) },
		{ Str(wxT("A-3")), Str(wxT("Washer")) },
	}).ToValueTable();

	const ibValuePtr<ibValueModelTable> table = TableOf(result);
	ASSERT_TRUE(table != nullptr);
	EXPECT_EQ(table->Count(), 3u);

	const auto read = ReadRows(table, { wxT("Code"), wxT("Name") });
	ASSERT_EQ(read.size(), 3u);
	EXPECT_EQ(read[0][0].GetString(), wxT("A-1"));
	EXPECT_EQ(read[0][1].GetString(), wxT("Bolt"));
	EXPECT_EQ(read[1][0].GetString(), wxT("A-2"));
	EXPECT_EQ(read[2][1].GetString(), wxT("Washer"));
}

// 4 - a query that found nothing still answers with its shape.
TEST(QueryUnload, NoRows_StillHasTheColumns)
{
	const ibValuePtr<ibValueModelTable> table = TableOf(Rows({ wxT("Code"), wxT("Name") }, {}).ToValueTable());
	ASSERT_TRUE(table != nullptr);
	EXPECT_EQ(table->Count(), 0u);
	EXPECT_EQ(table->GetColumnCollection()->GetColumnCount(), 2u);
}

// 5 - an untyped column keeps a number a number. (A DECLARED column type converts what it is given - that is
// what a type is for - which is exactly why "the query does not know the type" must not be given one; creating a
// typed column needs the application's metadata, which a headless test does not have.)
TEST(QueryUnload, UntypedColumn_KeepsTheValueItReceives)
{
	const ibValue result = Rows({ wxT("Sum") }, { { ibValue(12.5) }, { Str(wxT("text")) } }).ToValueTable();

	const auto read = ReadRows(TableOf(result), { wxT("Sum") });
	ASSERT_EQ(read.size(), 2u);
	EXPECT_EQ(read[0][0].GetType(), ibValueTypes::TYPE_NUMBER)
		<< "an untyped column must not turn a number into text";
	EXPECT_DOUBLE_EQ(read[0][0].GetDouble(), 12.5);
	EXPECT_EQ(read[1][0].GetType(), ibValueTypes::TYPE_STRING) << "and it holds a value of another kind as it is";
	EXPECT_EQ(read[1][0].GetString(), wxT("text"));
}

// 6 - the returned table is alive and complete after the fast table it came from is gone.
TEST(QueryUnload, TheTable_OutlivesTheFastTable)
{
	ibValue kept;
	{
		std::vector<std::vector<ibValue>> cells;
		for (int i = 0; i < 200; ++i)
			cells.push_back({ ibValue(static_cast<double>(i)) });
		kept = Rows({ wxT("N") }, cells).ToValueTable();
	}   // the fast table is gone; only the value table remains

	const ibValuePtr<ibValueModelTable> table = TableOf(kept);
	ASSERT_TRUE(table != nullptr);
	EXPECT_EQ(table->Count(), 200u);
	const auto read = ReadRows(table, { wxT("N") });
	ASSERT_EQ(read.size(), 200u);
	EXPECT_DOUBLE_EQ(read[0][0].GetDouble(), 0.0);
	EXPECT_DOUBLE_EQ(read[199][0].GetDouble(), 199.0);
}

// The script side: a query result answers `Unload`, beside `Select`.
TEST(QueryUnload, QueryResult_Exposes_Unload)
{
	ibValueQueryResult res;   // empty / AST-less
	EXPECT_GE(res.FindMethod(wxT("Unload")), 0);
	EXPECT_GE(res.FindMethod(wxT("Select")), 0);
	EXPECT_NE(res.FindMethod(wxT("Unload")), res.FindMethod(wxT("Select")));
}

// A result whose cursor is already spent does not answer an empty table: that would read as "the query
// found nothing". It says it was read.
TEST(QueryUnload, ARead_Result_RefusesASecondUnload_Aloud)
{
	ibValueQueryResult res;   // an empty result has no cursor - the state of one already consumed
	const long unload = res.FindMethod(wxT("Unload"));
	ASSERT_GE(unload, 0);

	ibValue out;
	try {
		res.CallAsFunc(unload, out, nullptr, 0);
		FAIL() << "unloading a result with no cursor left must raise, not return an empty table";
	}
	catch (const ibBackendException& err) {
		EXPECT_NE(err.GetErrorDescription().Find(wxT("already been read")), wxNOT_FOUND) << err.GetErrorDescription().ToStdString();
	}
}

// 7 - walked by groups, a result is a tree: North (3 + 5) arrived first and South second, each over its products.
TEST(QueryUnload, ByGroups_IsATree_EachGroupOverWhatStandsUnderIt)
{
	ibValuePtr<ibValueQuerySelect> selection = GroupedSales({
		{ Str(wxT("North")), Str(wxT("Apple")), ibValue(3.0) },
		{ Str(wxT("South")), Str(wxT("Pear")),  ibValue(10.0) },
		{ Str(wxT("North")), Str(wxT("Pear")),  ibValue(5.0) },
	});
	const ibValue tree = selection->ToTree();
	ASSERT_TRUE(ibValuePtr<ibValueModelTree>(tree) != nullptr) << "a grouped walk unloads as a value tree";
	EXPECT_EQ(ibValuePtr<ibValueModelTree>(tree)->GetColumnCollection()->GetColumnCount(), 3u);

	const std::vector<ibValue> top = RowsOf(tree);
	ASSERT_EQ(top.size(), 2u);
	EXPECT_EQ(Prop(top[0], wxT("Region")).GetString(), wxT("North"));
	EXPECT_DOUBLE_EQ(Prop(top[0], wxT("Amount")).GetDouble(), 8.0);
	EXPECT_EQ(Prop(top[1], wxT("Region")).GetString(), wxT("South"));
	EXPECT_DOUBLE_EQ(Prop(top[1], wxT("Amount")).GetDouble(), 10.0);
	EXPECT_EQ(Func(top[0], wxT("Level")).GetInteger(), 0);

	const std::vector<ibValue> north = RowsOf(top[0]);
	ASSERT_EQ(north.size(), 2u);
	EXPECT_EQ(Prop(north[0], wxT("Product")).GetString(), wxT("Apple"));
	EXPECT_DOUBLE_EQ(Prop(north[0], wxT("Amount")).GetDouble(), 3.0);
	EXPECT_EQ(Prop(north[1], wxT("Product")).GetString(), wxT("Pear"));
	EXPECT_DOUBLE_EQ(Prop(north[1], wxT("Amount")).GetDouble(), 5.0);
	EXPECT_EQ(Func(north[0], wxT("Level")).GetInteger(), 1);
	EXPECT_EQ(Prop(Prop(north[0], wxT("Parent")), wxT("Region")).GetString(), wxT("North"));
	EXPECT_TRUE(RowsOf(north[0]).empty()) << "a product is the last level: nothing stands under it";

	const std::vector<ibValue> south = RowsOf(top[1]);
	ASSERT_EQ(south.size(), 1u);
	EXPECT_EQ(Prop(south[0], wxT("Product")).GetString(), wxT("Pear"));
	EXPECT_DOUBLE_EQ(Prop(south[0], wxT("Amount")).GetDouble(), 10.0);
}

// 8 - a grouped result that found nothing still answers with its shape: the columns, and no row.
TEST(QueryUnload, ByGroups_NoRows_StillHasTheColumns)
{
	ibValuePtr<ibValueQuerySelect> selection = GroupedSales({});
	const ibValue tree = selection->ToTree();
	ASSERT_TRUE(ibValuePtr<ibValueModelTree>(tree) != nullptr);
	EXPECT_EQ(ibValuePtr<ibValueModelTree>(tree)->GetColumnCollection()->GetColumnCount(), 3u);
	EXPECT_TRUE(RowsOf(tree).empty());
}
