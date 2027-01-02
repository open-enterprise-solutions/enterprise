// =============================================================================
// OES Enterprise — issue #689: a tabular section and a register's record set answer Total, UnloadColumn and
// FindRows the way a value table does.
//
// All three keep their rows in the same place (ibValueModelStorage), and the value table's verbs were
// written there for that reason - Index and Total already answered on a tabular section. FindRows and
// UnloadColumn stayed on the value table alone, and a record set answered none of the three: a posting
// that totals its movements, or picks the lines of one item, had to copy them into a value table first
// (Unload) to ask.
//
// Built the way a person builds it: an application in memory with a data tool carrying a tabular section
// and an information register, the rows written through the model's own write, and every verb called by
// its name, as a script calls it.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/informationRegister.h"
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/system/value/valueArray.h"
#include "backend/system/value/valueMap.h"
#include "backend/system/value/valueTable.h"

#include <utility>
#include <vector>

namespace {

struct ModelVerbs : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectRecordData* invoice = nullptr;
	ibValueMetaObject*           goods   = nullptr;   // tabular section: Item (string), Qty (number)
	ibValueMetaObjectAttribute*  item    = nullptr;
	ibValueMetaObjectAttribute*  qty     = nullptr;
	ibValueMetaObjectInformationRegister* prices = nullptr;   // Key (string) -> Value (number)
	ibValueMetaObjectDimension*  key     = nullptr;
	ibValueMetaObjectResource*   value   = nullptr;

	ibValuePtr<ibValueRecordDataObject>  object;
	ibValueTabularSectionDataObjectBase* lines = nullptr;
	ibValuePtr<ibValueRecordSetObject>   set;

	ibValueMetaObjectAttribute* Attribute(ibValueMetaObject* owner, const ibString& name, ibValueTypes type) {
		ibValueMetaObjectAttribute* attribute =
			dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, owner, /*runObject*/ false));
		if (attribute != nullptr) {
			attribute->SetName(name);
			attribute->GetTypeDesc().SetDefaultMetaType(type);
		}
		return attribute;
	}

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);

		invoice = dynamic_cast<ibValueMetaObjectRecordData*>(cfg->CreateMetaObject(g_metaDataToolCLSID, root, false));
		ASSERT_NE(invoice, nullptr);
		invoice->SetName(wxT("Invoice"));
		goods = cfg->CreateMetaObject(g_metaTableCLSID, invoice, false);
		ASSERT_NE(goods, nullptr);
		goods->SetName(wxT("Goods"));
		item = Attribute(goods, wxT("Item"), ibValueTypes::TYPE_STRING);
		qty = Attribute(goods, wxT("Qty"), ibValueTypes::TYPE_NUMBER);
		ASSERT_NE(item, nullptr);
		ASSERT_NE(qty, nullptr);

		prices = dynamic_cast<ibValueMetaObjectInformationRegister*>(
			cfg->CreateMetaObject(g_metaInformationRegisterCLSID, root, false));
		ASSERT_NE(prices, nullptr);
		prices->SetName(wxT("Prices"));
		key = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, prices, false));
		value = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, prices, false));
		ASSERT_NE(key, nullptr);
		ASSERT_NE(value, nullptr);
		key->SetName(wxT("Key"));
		value->SetName(wxT("Value"));
		key->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		value->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		object = invoice->CreateRecordDataObjectValue();
		ASSERT_TRUE(object);
		lines = dynamic_cast<ibValueTabularSectionDataObjectBase*>(object->GetTableByMetaId(goods->GetAppMetaId()));
		ASSERT_NE(lines, nullptr);
		set = prices->CreateRecordSetObjectValue(false);
		ASSERT_NE(static_cast<ibValueRecordSetObject*>(set), nullptr);
	}

	void TearDown() override {
		set = ibValuePtr<ibValueRecordSetObject>();
		lines = nullptr;
		object = ibValuePtr<ibValueRecordDataObject>();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// One row of `model`: `name` and `number` into the two columns given, through the model's own write.
	// (A template: a tabular section and a record set each declare their own AppendRow.)
	template <class Model>
	static void AddRow(Model* model, const ibAppMetaId& nameColumn, const ibString& name,
		const ibAppMetaId& numberColumn, double number) {
		const ibDataViewItem row = model->GetItem(model->AppendRow());
		ASSERT_TRUE(row.IsOk());
		ASSERT_TRUE(static_cast<ibValueModel*>(model)->SetValueByMetaId(row, nameColumn, ibValue(name)));
		ASSERT_TRUE(static_cast<ibValueModel*>(model)->SetValueByMetaId(row, numberColumn, ibValue(number)));
	}

	// Paper 2, Ink 5, Paper 3 - into the tabular section and into the record set alike.
	void Fill() {
		AddRow(lines, item->GetAppMetaId(), wxT("Paper"), qty->GetAppMetaId(), 2);
		AddRow(lines, item->GetAppMetaId(), wxT("Ink"), qty->GetAppMetaId(), 5);
		AddRow(lines, item->GetAppMetaId(), wxT("Paper"), qty->GetAppMetaId(), 3);
		AddRow(static_cast<ibValueRecordSetObject*>(set), key->GetAppMetaId(), wxT("Paper"), value->GetAppMetaId(), 2);
		AddRow(static_cast<ibValueRecordSetObject*>(set), key->GetAppMetaId(), wxT("Ink"), value->GetAppMetaId(), 5);
		AddRow(static_cast<ibValueRecordSetObject*>(set), key->GetAppMetaId(), wxT("Paper"), value->GetAppMetaId(), 3);
	}

	// A script's call: the method by its name, the arguments as given.
	static ibValue Call(ibValue target, const ibString& method, std::vector<ibValue> args) {
		const long number = target.FindMethod(method);
		EXPECT_GE(number, 0) << method.ToStdString() << " is not a method here";
		if (number < 0)
			return ibValue();
		std::vector<ibValue*> pointers;
		for (ibValue& arg : args)
			pointers.push_back(&arg);
		ibValue result;
		EXPECT_TRUE(target.CallAsFunc(number, result, pointers.data(), static_cast<long>(pointers.size()))) << method.ToStdString();
		return result;
	}

	// A person's setting over `model`, as "Configure list" leaves it: the rows whose `column` holds `value` are shown.
	static void Show(ibValueModelStorage* model, const ibString& column, const ibValue& value) {
		ibSettingsDescription settings = model->GetModelComposer().GetCurrentSettingsDesc();
		ibFilterNodeDescription line;
		line.m_left.m_path = column;
		line.m_comparison = ibComparisonKind_Equal;
		line.m_right.m_value = ibStoreValue(value);
		settings.m_filter.m_nodes.push_back(line);
		model->GetModelComposer().SetUserSettingsDesc(settings);
		model->RefetchAll();
	}

	// The numbers of `column` in the rows a form is given to show, and in the rows a script's foreach meets.
	static std::vector<int> Shown(const ibValueModel* model, const ibString& column) {
		ibDataViewItemArray rows;
		model->GetFirstFetch(ibDataViewItem(), ibDataViewItem(), 100, rows);
		std::vector<int> out;
		for (const ibDataViewItem& row : rows) {
			ibValue cell;
			model->GetValueByMetaId(row, model->GetColumnIdByName(column), cell);
			out.push_back(cell.GetNumber().ToInt());
		}
		return out;
	}
	static std::vector<int> Walked(ibValue model, const ibString& column) {
		std::vector<int> out;
		const std::shared_ptr<ibValueIteratorState> walk = model.CreateIterator();
		ibValue row;
		while (walk != nullptr && walk->MoveNext(row))
			out.push_back(Field(row, column).GetNumber().ToInt());
		return out;
	}

	static ibValue Filter(const std::vector<std::pair<ibString, ibValue>>& terms) {
		ibValueStructure* filter = new ibValueStructure();
		ibValue holder;
		holder = filter;
		for (const auto& term : terms)
			filter->Insert(ibValue(term.first), term.second);
		return holder;
	}

	static std::vector<ibValue> Items(const ibValue& array) {
		std::vector<ibValue> out;
		ibValueArray* values = array.ConvertToType<ibValueArray>();
		EXPECT_NE(values, nullptr) << "an array";
		if (values == nullptr)
			return out;
		for (unsigned int i = 0; i < values->Count(); ++i) {
			ibValue at;
			values->GetAt(ibValue(static_cast<double>(i)), at);
			out.push_back(at);
		}
		return out;
	}

	static ibValue Field(ibValue row, const ibString& name) {
		ibValue cell;
		const long prop = row.FindProp(name);
		EXPECT_GE(prop, 0) << name.ToStdString();
		if (prop >= 0)
			row.GetPropVal(prop, cell);
		return cell;
	}

	ibValue Lines() const { return ibValue(static_cast<ibValue*>(lines)); }
	ibValue Set() const { return ibValue(static_cast<ibValue*>(static_cast<ibValueRecordSetObject*>(set))); }
};

} // namespace

// --------------------------------- tabular section ---------------------------------

TEST_F(ModelVerbs, TabularSection_UnloadColumn_IsTheColumnInRowOrder)
{
	Fill();
	const std::vector<ibValue> values = Items(Call(Lines(), wxT("UnloadColumn"), { ibValue(ibString(wxT("Item"))) }));
	ASSERT_EQ(values.size(), 3u);
	EXPECT_EQ(values[0].GetString(), wxT("Paper"));
	EXPECT_EQ(values[1].GetString(), wxT("Ink"));
	EXPECT_EQ(values[2].GetString(), wxT("Paper"));
}

// A column that is not there raises, as Total and FindRows do: an empty array would read a typo as "no values" (#709).
TEST_F(ModelVerbs, TabularSection_UnloadColumn_OfAColumnThatIsNotThere_Raises)
{
	Fill();
	EXPECT_THROW(Call(Lines(), wxT("UnloadColumn"), { ibValue(ibString(wxT("Colour"))) }), ibBackendException);
}

TEST_F(ModelVerbs, TabularSection_FindRows_AreTheSectionsOwnRows)
{
	Fill();
	const std::vector<ibValue> rows =
		Items(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("Item"), ibValue(ibString(wxT("Paper"))) } }) }));
	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(Field(rows[0], wxT("Qty")).GetNumber().ToInt(), 2);
	EXPECT_EQ(Field(rows[1], wxT("Qty")).GetNumber().ToInt(), 3);

	// Changing a row found changes the section.
	ibValue row = rows[1];
	const long prop = row.FindProp(wxT("Qty"));
	ASSERT_GE(prop, 0);
	ASSERT_TRUE(row.SetPropVal(prop, ibValue(7.0)));
	ibValue cell;
	ASSERT_TRUE(lines->GetValueByMetaId(lines->GetItem(2), qty->GetAppMetaId(), cell));
	EXPECT_EQ(cell.GetNumber().ToInt(), 7);
}

// The line number is a field of every line and no column of the section: a verb that names it reads the line's place, as
// Row.LineNumber does; a Find with no column named does not take a number of a line for a value in it (#916).
TEST_F(ModelVerbs, TabularSection_TheLineNumber_IsNamedAsAColumnIs)
{
	Fill();   // Paper 2, Ink 5, Paper 3
	const ibValue number(ibString(wxT("LineNumber")));
	const std::vector<ibValue> second = Items(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("LineNumber"), ibValue(2.0) } }) }));
	ASSERT_EQ(second.size(), 1u);
	EXPECT_EQ(Field(second[0], wxT("Item")).GetString(), wxT("Ink"));
	const std::vector<ibValue> both = Items(Call(Lines(), wxT("FindRows"),
		{ Filter({ { wxT("Item"), ibValue(ibString(wxT("Paper"))) }, { wxT("LineNumber"), ibValue(3.0) } }) }));
	ASSERT_EQ(both.size(), 1u) << "beside a column of the section";
	EXPECT_EQ(Field(both[0], wxT("Qty")).GetNumber().ToInt(), 3);
	EXPECT_TRUE(Items(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("LineNumber"), ibValue(4.0) } }) })).empty());

	EXPECT_EQ(Field(Call(Lines(), wxT("Find"), { ibValue(3.0), number }), wxT("Qty")).GetNumber().ToInt(), 3);
	EXPECT_TRUE(Call(Lines(), wxT("Find"), { ibValue(1.0), ibValue() }).IsEmpty()) << "no column holds 1";
	EXPECT_EQ(Call(Lines(), wxT("Total"), { number }).GetNumber().ToInt(), 6);
	const std::vector<ibValue> numbers = Items(Call(Lines(), wxT("UnloadColumn"), { number }));
	ASSERT_EQ(numbers.size(), 3u);
	EXPECT_EQ(numbers[2].GetNumber().ToInt(), 3);
}

// Find with no column named looks in every column, as a value table's does; a column that is not there raises (#709).
// (The interpreter hands an argument not given as an empty value, so the test passes one.)
TEST_F(ModelVerbs, TabularSection_Find_WithoutAColumn_LooksInEveryColumn)
{
	Fill();
	EXPECT_EQ(Field(Call(Lines(), wxT("Find"), { ibValue(5.0), ibValue() }), wxT("Item")).GetString(), wxT("Ink"));
	EXPECT_EQ(Field(Call(Lines(), wxT("Find"), { ibValue(ibString(wxT("Paper"))), ibValue(ibString(wxT("Item"))) }),
		wxT("Qty")).GetNumber().ToInt(), 2) << "the column named, the first row";
	EXPECT_TRUE(Call(Lines(), wxT("Find"), { ibValue(ibString(wxT("Glue"))), ibValue() }).IsEmpty());
	EXPECT_THROW(Call(Lines(), wxT("Find"), { ibValue(ibString(wxT("Paper"))), ibValue(ibString(wxT("Itme"))) }),
		ibBackendException) << "a typo must not read as \"no such row\"";
}

// A line is put at its place and moved among the lines, as a value list's item is; its number is its place, so it
// follows. A place past the ends, a line of no section and a value that is neither raise, and nothing moves (#713).
TEST_F(ModelVerbs, TabularSection_InsertAndMove_PutTheLineWhereTheyAreTold)
{
	Fill();   // Paper 2, Ink 5, Paper 3
	const auto items = [this] {
		ibString out;
		for (const ibValue& one : Items(Call(Lines(), wxT("UnloadColumn"), { ibValue(ibString(wxT("Item"))) })))
			out += (out.empty() ? ibString() : ibString(wxT(","))) + one.GetString();
		return out;
	};

	ibValue glue = Call(Lines(), wxT("Insert"), { ibValue(1.0) });
	glue.SetPropVal(glue.FindProp(wxT("Item")), ibValue(ibString(wxT("Glue"))));
	EXPECT_EQ(items(), ibString(wxT("Paper,Glue,Ink,Paper")));
	EXPECT_EQ(Field(glue, wxT("LineNumber")).GetNumber().ToInt(), 2);
	Call(Lines(), wxT("Insert"), { ibValue(4.0) });
	EXPECT_EQ(items(), ibString(wxT("Paper,Glue,Ink,Paper,"))) << "Count() is after the last";

	Call(Lines(), wxT("Move"), { glue, ibValue(2.0) });
	EXPECT_EQ(items(), ibString(wxT("Paper,Ink,Paper,Glue,")));
	EXPECT_EQ(Field(glue, wxT("LineNumber")).GetNumber().ToInt(), 4) << "the number is the place";
	Call(Lines(), wxT("Move"), { ibValue(3.0), ibValue(-3.0) });
	EXPECT_EQ(items(), ibString(wxT("Glue,Paper,Ink,Paper,"))) << "a line given by its place";

	EXPECT_THROW(Call(Lines(), wxT("Move"), { glue, ibValue(-1.0) }), ibBackendException);
	EXPECT_THROW(Call(Lines(), wxT("Move"), { ibValue(ibString(wxT("Glue"))), ibValue(1.0) }), ibBackendException)
		<< "a string read as a place moved the first line";
	EXPECT_THROW(Call(Lines(), wxT("Insert"), { ibValue(6.0) }), ibBackendException);
	EXPECT_EQ(items(), ibString(wxT("Glue,Paper,Ink,Paper,"))) << "nothing moved, nothing was made";
}

TEST_F(ModelVerbs, TabularSection_FindRows_NamingAColumnThatIsNotThere_Raises)
{
	Fill();
	EXPECT_THROW(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("Itme"), ibValue(ibString(wxT("Paper"))) } }) }),
		ibBackendException) << "a typo in a filter must not read as \"no such rows\"";
	EXPECT_THROW(Call(Lines(), wxT("FindRows"), { ibValue(ibString(wxT("Item"))) }), ibBackendException)
		<< "a filter is a Structure";
}

// Unload is a value table of EVERY column of the section but the row number. A `- 1` there stood for the row number,
// which the column collection leaves out already, so the section's LAST attribute never came out (2026-12-02).
TEST_F(ModelVerbs, TabularSection_Unload_HasEveryColumnButTheRowNumber)
{
	Fill();
	const ibValue unloaded = Call(Lines(), wxT("Unload"), {});
	ibValueModel* const table = unloaded.ConvertToType<ibValueModel>();
	ASSERT_NE(table, nullptr) << "a value table";
	ibValueModel::ibValueModelColumnCollection* const columns = table->GetColumnCollection();
	ASSERT_NE(columns, nullptr);
	EXPECT_NE(columns->GetColumnByName(ibString(wxT("Item"))), nullptr);
	EXPECT_NE(columns->GetColumnByName(ibString(wxT("Qty"))), nullptr) << "the last attribute comes out too";
	EXPECT_EQ(columns->GetColumnByName(ibString(wxT("LineNumber"))), nullptr) << "the row number is the section's own";
	EXPECT_EQ(table->GetRowCount(), 3);
	EXPECT_EQ(Call(unloaded, wxT("Total"), { ibValue(ibString(wxT("Qty"))) }).GetNumber().ToInt(), 10);
}

// ------------------------- what a form shows, and what the code sees -------------------------

// A person's filter says which rows a form shows. The object's code holds the same section, and walks, counts, finds and
// unloads every row of it: a document written under a filter added up the shown rows alone (#1071).
TEST_F(ModelVerbs, TabularSection_UnderAPersonsFilter_TheCodeSeesEveryRow)
{
	Fill();   // Paper 2, Ink 5, Paper 3
	Show(lines, wxT("Qty"), ibValue(5.0));
	const ibString qtyName = wxT("Qty");
	ASSERT_EQ(Shown(lines, qtyName), (std::vector<int>{ 5 })) << "the form shows the filtered rows";

	EXPECT_EQ(Walked(Lines(), qtyName), (std::vector<int>{ 2, 5, 3 }));
	EXPECT_EQ(Call(Lines(), wxT("Count"), {}).GetNumber().ToInt(), 3);
	EXPECT_EQ(Call(Lines(), wxT("Total"), { ibValue(qtyName) }).GetNumber().ToInt(), 10);
	EXPECT_EQ(Items(Call(Lines(), wxT("UnloadColumn"), { ibValue(qtyName) })).size(), 3u);
	EXPECT_EQ(Walked(Call(Lines(), wxT("Unload"), {}), qtyName), (std::vector<int>{ 2, 5, 3 }));
	EXPECT_EQ(Items(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("Item"), ibValue(ibString(wxT("Paper"))) } }) })).size(), 2u);
	ibValue first;
	ASSERT_TRUE(lines->GetAt(ibValue(0.0), first));
	EXPECT_EQ(Field(first, qtyName).GetNumber().ToInt(), 2) << "the place is the section's";

	Call(Lines(), wxT("Delete"), { first });
	EXPECT_EQ(Walked(Lines(), qtyName), (std::vector<int>{ 5, 3 })) << "the row given, hidden or not";
	EXPECT_EQ(Shown(lines, qtyName), (std::vector<int>{ 5 }));
}

// The number of a line is its place in the section, the one it is written under; a line outside the filter had none.
TEST_F(ModelVerbs, TabularSection_UnderAPersonsFilter_ALineKeepsItsNumber)
{
	Fill();
	const ibString number = wxT("LineNumber");
	Show(lines, wxT("Qty"), ibValue(3.0));
	EXPECT_EQ(Walked(Lines(), number), (std::vector<int>{ 1, 2, 3 }));
	const std::vector<ibValue> third = Items(Call(Lines(), wxT("FindRows"), { Filter({ { number, ibValue(3.0) } }) }));
	ASSERT_EQ(third.size(), 1u);
	EXPECT_EQ(Field(third[0], wxT("Qty")).GetNumber().ToInt(), 3);

	// What a person reads is the line's place among those shown, as before.
	EXPECT_EQ(lines->DisplayNumberOf(lines->GetItem(2)), 1);
	EXPECT_EQ(lines->DisplayNumberOf(lines->GetItem(0)), 0) << "shown nowhere";
}

// A person's order and grouping are the form's too: the code meets the rows as they are stored.
TEST_F(ModelVerbs, TabularSection_UnderAPersonsSortOrGrouping_TheCodeWalksTheStoredOrder)
{
	Fill();
	const ibString qtyName = wxT("Qty");
	lines->GetModelComposer().Sort(qtyName, false);
	lines->RefetchAll();
	ASSERT_EQ(Shown(lines, qtyName), (std::vector<int>{ 5, 3, 2 }));
	EXPECT_EQ(Walked(Lines(), qtyName), (std::vector<int>{ 2, 5, 3 }));
	EXPECT_EQ(Walked(Lines(), wxT("LineNumber")), (std::vector<int>{ 1, 2, 3 }));

	ibSettingsDescription settings;
	ibGroupLineDescription rung;
	rung.m_path = wxT("Item");
	settings.m_group.m_lines.push_back(rung);
	lines->GetModelComposer().SetUserSettingsDesc(settings);
	lines->RefetchAll();
	ASSERT_TRUE(lines->IsGroupedModel());
	EXPECT_EQ(Walked(Lines(), qtyName), (std::vector<int>{ 2, 5, 3 })) << "a grouping left nothing to walk";
}

// Sort(column) puts every row in the order, the hidden ones too; they came to rest after the shown.
TEST_F(ModelVerbs, TabularSection_SortUnderAPersonsFilter_OrdersEveryRow)
{
	Fill();
	const ibString qtyName = wxT("Qty");
	Show(lines, qtyName, ibValue(5.0));
	Call(Lines(), wxT("Sort"), { ibValue(qtyName), ibValue(true) });
	EXPECT_EQ(Walked(Lines(), qtyName), (std::vector<int>{ 2, 3, 5 }));
	EXPECT_EQ(Shown(lines, qtyName), (std::vector<int>{ 5 })) << "the filter stands";
}

TEST_F(ModelVerbs, RecordSet_UnderAPersonsFilter_TheCodeSeesEveryRow)
{
	Fill();
	ibValueRecordSetObject* const records = set;
	Show(records, wxT("Value"), ibValue(5.0));
	ASSERT_EQ(Shown(records, wxT("Value")), (std::vector<int>{ 5 }));
	EXPECT_EQ(Walked(Set(), wxT("Value")), (std::vector<int>{ 2, 5, 3 }));
	EXPECT_EQ(Call(Set(), wxT("Count"), {}).GetNumber().ToInt(), 3);
}

// A table of values on a form holds its rows as a section does.
TEST_F(ModelVerbs, ValueTable_UnderAPersonsFilter_TheCodeSeesEveryRow)
{
	Fill();
	const ibString qtyName = wxT("Qty");
	const ibValue unloaded = Call(Lines(), wxT("Unload"), {});
	ibValueModelTable* const table = unloaded.ConvertToType<ibValueModelTable>();
	ASSERT_NE(table, nullptr);
	Show(table, qtyName, ibValue(5.0));
	ASSERT_EQ(Shown(table, qtyName), (std::vector<int>{ 5 }));
	EXPECT_EQ(Walked(unloaded, qtyName), (std::vector<int>{ 2, 5, 3 }));
	EXPECT_EQ(Call(unloaded, wxT("Count"), {}).GetNumber().ToInt(), 3);
	Call(unloaded, wxT("Sort"), { ibValue(qtyName), ibValue(false) });
	EXPECT_EQ(Walked(unloaded, qtyName), (std::vector<int>{ 5, 3, 2 }));
	EXPECT_EQ(Shown(table, qtyName), (std::vector<int>{ 5 }));
}

// ----------------------------------- record set -----------------------------------

TEST_F(ModelVerbs, RecordSet_Total_AddsTheColumn)
{
	Fill();
	EXPECT_EQ(Call(Set(), wxT("Total"), { ibValue(ibString(wxT("Value"))) }).GetNumber().ToInt(), 10);
	EXPECT_THROW(Call(Set(), wxT("Total"), { ibValue(ibString(wxT("Price"))) }), ibBackendException)
		<< "a column that is not there raises, as on a value table";
}

TEST_F(ModelVerbs, RecordSet_UnloadColumn_IsTheColumnInRowOrder)
{
	Fill();
	const std::vector<ibValue> values = Items(Call(Set(), wxT("UnloadColumn"), { ibValue(ibString(wxT("Value"))) }));
	ASSERT_EQ(values.size(), 3u);
	EXPECT_EQ(values[0].GetNumber().ToInt(), 2);
	EXPECT_EQ(values[1].GetNumber().ToInt(), 5);
	EXPECT_EQ(values[2].GetNumber().ToInt(), 3);
}

TEST_F(ModelVerbs, RecordSet_FindRows_AreTheSetsOwnRows)
{
	Fill();
	const std::vector<ibValue> rows =
		Items(Call(Set(), wxT("FindRows"), { Filter({ { wxT("Key"), ibValue(ibString(wxT("Paper"))) } }) }));
	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(Field(rows[0], wxT("Value")).GetNumber().ToInt(), 2);
	EXPECT_EQ(Field(rows[1], wxT("Value")).GetNumber().ToInt(), 3);
}

// Unload is a value table of EVERY column of the set, and Load reads EVERY column of the table it is handed: a `- 1` in
// each dropped one — the set's column with the highest id, the table's last (2026-12-02).
TEST_F(ModelVerbs, RecordSet_UnloadAndLoad_CarryEveryColumn)
{
	Fill();
	const ibValue unloaded = Call(Set(), wxT("Unload"), {});
	ibValueModel* const table = unloaded.ConvertToType<ibValueModel>();
	ASSERT_NE(table, nullptr) << "a value table";
	ibValueModel::ibValueModelColumnCollection* const columns = table->GetColumnCollection();
	ASSERT_NE(columns, nullptr);
	EXPECT_NE(columns->GetColumnByName(ibString(wxT("Key"))), nullptr);
	EXPECT_NE(columns->GetColumnByName(ibString(wxT("Value"))), nullptr) << "the resource comes out too";
	EXPECT_EQ(Call(unloaded, wxT("Total"), { ibValue(ibString(wxT("Value"))) }).GetNumber().ToInt(), 10);

	const ibValuePtr<ibValueRecordSetObject> fresh = prices->CreateRecordSetObjectValue(false);
	ASSERT_NE(static_cast<ibValueRecordSetObject*>(fresh), nullptr);
	const ibValue loaded(static_cast<ibValue*>(static_cast<ibValueRecordSetObject*>(fresh)));
	Call(loaded, wxT("Load"), { unloaded });
	EXPECT_EQ(Call(loaded, wxT("Count"), {}).GetNumber().ToInt(), 3);
	EXPECT_EQ(Call(loaded, wxT("Total"), { ibValue(ibString(wxT("Value"))) }).GetNumber().ToInt(), 10)
		<< "the table's last column is read too";
}

// The set's own level sits between the module and the register's verbs: the register's still answer, and so does
// the set's property.
// A set is an object: filled with no rows, with rows added in code and never read, and once cleared (#712). It said
// empty until it was read, so ValueIsFilled gave a posting's set with rows the default in its place.
TEST_F(ModelVerbs, RecordSet_IsFilledWhateverItsRows)
{
	EXPECT_FALSE(Set().IsEmpty()) << "a new set, no rows";
	Fill();
	EXPECT_FALSE(Set().IsEmpty()) << "rows added in code, never read";
	Call(Set(), wxT("Clear"), {});
	EXPECT_FALSE(Set().IsEmpty()) << "cleared";
}

// A row says what it is a row of (#701): Owner() answers the section or the set, whichever model handed the row out.
TEST_F(ModelVerbs, Rows_AnswerTheirOwner)
{
	Fill();
	const std::vector<ibValue> lineRows =
		Items(Call(Lines(), wxT("FindRows"), { Filter({ { wxT("Item"), ibValue(ibString(wxT("Paper"))) } }) }));
	ASSERT_FALSE(lineRows.empty());
	EXPECT_EQ(Call(lineRows[0], wxT("Owner"), {}).ConvertToType<ibValueModel>(), Lines().ConvertToType<ibValueModel>());

	const std::vector<ibValue> setRows =
		Items(Call(Set(), wxT("FindRows"), { Filter({ { wxT("Key"), ibValue(ibString(wxT("Ink"))) } }) }));
	ASSERT_FALSE(setRows.empty());
	EXPECT_EQ(Call(setRows[0], wxT("Owner"), {}).ConvertToType<ibValueModel>(), Set().ConvertToType<ibValueModel>());
}

// One record out of the set before it is written (#710), given as the record or its place, as a value table's row is.
// A record of another set, a place past the end and a value that is neither raise: read as a place, each was the first.
TEST_F(ModelVerbs, RecordSet_Delete_TakesOneRecordOut)
{
	Fill();
	const std::vector<ibValue> ink =
		Items(Call(Set(), wxT("FindRows"), { Filter({ { wxT("Key"), ibValue(ibString(wxT("Ink"))) } }) }));
	ASSERT_EQ(ink.size(), 1u);
	Call(Set(), wxT("Delete"), { ink[0] });
	EXPECT_EQ(Call(Set(), wxT("Count"), {}).GetNumber().ToInt(), 2);
	EXPECT_EQ(Call(Set(), wxT("Total"), { ibValue(ibString(wxT("Value"))) }).GetNumber().ToInt(), 5) << "Ink's 5 is gone";

	Call(Set(), wxT("Delete"), { ibValue(0.0) });
	const std::vector<ibValue> left = Items(Call(Set(), wxT("UnloadColumn"), { ibValue(ibString(wxT("Value"))) }));
	ASSERT_EQ(left.size(), 1u);
	EXPECT_EQ(left[0].GetNumber().ToInt(), 3) << "the first record went";

	const ibValuePtr<ibValueRecordSetObject> other = prices->CreateRecordSetObjectValue(false);
	ASSERT_NE(static_cast<ibValueRecordSetObject*>(other), nullptr);
	const ibValue stranger = Call(ibValue(static_cast<ibValue*>(static_cast<ibValueRecordSetObject*>(other))), wxT("Add"), {});
	EXPECT_THROW(Call(Set(), wxT("Delete"), { stranger }), ibBackendException) << "a record of another set";
	EXPECT_THROW(Call(Set(), wxT("Delete"), { ibValue(1.0) }), ibBackendException) << "past the end";
	EXPECT_THROW(Call(Set(), wxT("Delete"), { ibValue(ibString(wxT("Paper"))) }), ibBackendException) << "not a record";
	EXPECT_EQ(Call(Set(), wxT("Count"), {}).GetNumber().ToInt(), 1) << "a refusal takes nothing out";
}

TEST_F(ModelVerbs, RecordSet_TheRegistersOwnVerbsStillAnswer)
{
	Fill();
	EXPECT_EQ(Call(Set(), wxT("Count"), {}).GetNumber().ToInt(), 3);
	EXPECT_GE(Set().FindProp(wxT("LockForUpdate")), 0);
}
