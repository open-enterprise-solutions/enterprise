// =============================================================================
// Accountant's examples — catalogs.
//
// The expected membership and the folder totals come from tools/oracle/acceptance.py
// (tests/fixtures/acceptance/catalogs.json). This file only asks the engine who sits
// under a folder, and adds the oracle's own quantities for those codes.
//
// A deletion mark stays in the tree. The choice a person is offered leaves the marked
// item out, and a contract is offered only for its owner. Both of those are asked
// through the engine. Where the engine still disagrees, the test is a known gap (#234)
// and turns on when the engine matches the oracle.
// =============================================================================

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include <nlohmann/json.hpp>

#include "backend/appData.h"
#include "backend/backend_composition.h"
#include "backend/composition/dataComposer.h"
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/partial/selector/objectSelector.h"   // a manager's Select() - the selection it hands code
#include "backend/propertyManager/property/propertyOwner.h"
#include "backend/query/columnLayout.h"
#include "backend/query/provider/database/columnCodec.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryHierarchy.h"
#include "backend/query/provider/queryComposer.h"
#include "backend/query/queryRamTable.h"
#include "backend/query/querySelector.h"      // ibSelector::FoldedTree — the tree a composer's read is folded into
#include "backend/query/queryable.h"          // ibSourceMetaDataScope — the application a query resolves its sources in
#include "backend/query/queryableFactory.h"   // ibQueryableSourceDescriptor — the journal, found by its name
#include "backend/query/queryConstructorModel.h"   // ibQueryConstructorModel::GetReferenceBranches — the field tree's [+]
#include "backend/moduleManager/moduleManager.h"   // ibValueModuleManager::ibValueDataUnit — Data.Platform.Journal.Events
#include "backend/session/session.h"                 // ibSessionScope - a list read as a person reads it
#include "backend/system/value/valueDynamicList.h" // ibValueDynamicList — a list over the catalog, read a level at a time
#include "backend/system/value/composition/valueCompositionSettings.h"
#include "backend/system/value/valueMap.h"         // ibValueStructure — the fields a Select narrows by
#include "backend/system/value/valueQuery.h"       // ibValueQueryExec — a query's text, run as a script runs it
#include "backend/system/value/valueQueryable.h"   // ibValueQueryable — what it hands out
#include "backend/system/value/valueTree.h"        // ibValueModelTree — a result of totals, unloaded by groups
#include "backend/objCtor.h"   // ibCtorMetaValueType — a catalog's reference class
#include "core/description/choiceLinkDescription.h"
#include "core/description/typeDescription.h"
#include "core/serialize/dataBuilder.h"
#include "core/core_exception.h"   // ibCoreException — the journal's refusal of a period that is no date
#include "core/clsid.h"
#include "queryRoad.h"   // MeasureSent — what a page sent the database

namespace {

nlohmann::json LoadFixture(const ibString& fileName)
{
	wxFileName here(ibString::FromUTF8(__FILE__));
	here.SetFullName(wxEmptyString);
	here.AppendDir(wxT("fixtures"));
	here.AppendDir(wxT("acceptance"));
	here.SetFullName(fileName);
	std::ifstream in(std::string(here.GetFullPath().utf8_str()));
	EXPECT_TRUE(in.good()) << here.GetFullPath();
	return nlohmann::json::parse(in);
}

ibString AsWx(const nlohmann::json& node)
{
	return ibString::FromUTF8(node.get<std::string>());
}

std::set<ibString> AsSet(const nlohmann::json& array)
{
	std::set<ibString> out;
	for (const auto& item : array)
		out.insert(AsWx(item));
	return out;
}

ibString SqliteTypeOf(const ibString& field)
{
	if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
	if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
	if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
	return wxT(" INTEGER");
}

struct AcceptanceCatalogs : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES
	// (test_compiler.cpp), so TearDown puts it back, as StyleGuard does.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog* goods = nullptr;
	ibValueMetaObjectCatalog* parties = nullptr;
	ibValueMetaObjectCatalog* contracts = nullptr;
	// …and what names both: a counterparty, and a contract chosen within it
	ibValueMetaObjectRecordData* invoice = nullptr;
	ibValueMetaObjectAttribute* invoiceParty = nullptr;
	ibValueMetaObjectAttribute* invoiceContract = nullptr;
	nlohmann::json fixture;
	std::map<ibString, ibValue> goodsRef;
	std::map<ibString, ibValue> partyRef;
	std::map<ibString, ibValue> contractRef;
	bool ready = false;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		// A file, not :memory:. The choice list is sorted by each row's presentation, and that
		// read checks a second connection out of the pool while the scan still holds the first.
		// A clone of :memory: is a different database, so the presentation read would not see
		// the rows this test just wrote.
		dbPath = wxFileName::CreateTempFileName(wxT("oesacc"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		fixture = LoadFixture(wxT("catalogs.json"));
		cfg = std::make_unique<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);

		goods = dynamic_cast<ibValueMetaObjectCatalog*>(
			cfg->CreateMetaObject(g_metaCatalogCLSID, root, /*runObject*/ false));
		parties = dynamic_cast<ibValueMetaObjectCatalog*>(
			cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		contracts = dynamic_cast<ibValueMetaObjectCatalog*>(
			cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		ASSERT_NE(goods, nullptr);
		ASSERT_NE(parties, nullptr);
		ASSERT_NE(contracts, nullptr);
		goods->SetName(wxT("Goods"));
		parties->SetName(wxT("Counterparties"));
		contracts->SetName(wxT("Contracts"));
		// Counterparties and contracts are flat lists. Goods keeps the default: folders and items.
		parties->SetHierarchyType(ibHierarchyType::eNone);
		contracts->SetHierarchyType(ibHierarchyType::eNone);

		// List owner, before the application runs. The value itself does not notify: the
		// resolve pass reads it and types the Owner column from the reference constructor,
		// which the register pass has just published. That constructor's class is what a
		// stored reference carries, so a later Owner = comparison can match the row.
		auto* listOwner = dynamic_cast<ibPropertyOwner*>(contracts->GetProperty(ibT("ListOwner")));
		ASSERT_NE(listOwner, nullptr);
		listOwner->SetValue(ibMetaDescription(parties->GetAppMetaId()));

		invoice = dynamic_cast<ibValueMetaObjectRecordData*>(cfg->CreateMetaObject(g_metaDataToolCLSID, root, false));
		ASSERT_NE(invoice, nullptr);
		invoice->SetName(wxT("Invoice"));
		const auto attribute = [this](const wchar_t* name, const ibValueMetaObject* catalog) {
			auto* const made = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, invoice, false));
			made->SetName(name);
			made->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(catalog->GetAppMetaId(), clsid_metaclass(catalog->GetClassType())));
			return made;
		};
		invoiceParty = attribute(L"Counterparty", parties);
		invoiceContract = attribute(L"Contract", contracts);
		ibChoiceParameterLinksDescription within;
		ibChoiceParameterLinkDescription row;
		row.m_parameter = contracts->GetDataOwner()->GetAppMetaId();
		row.m_source.AppendSource(invoiceParty->GetMetaId());
		within.m_rows.push_back(row);
		ibDataValue node;
		ASSERT_TRUE(ibChoiceLinkDescriptionMemory::WriteNode(node, within));
		ASSERT_TRUE(invoiceContract->GetProperty(wxT("ChoiceParameterLinks"))->SetNodeValue(node));

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		ASSERT_GT(contracts->GetDataOwner()->GetClsidCount(), 0u);

		CreateTable(goods);
		CreateTable(parties);
		CreateTable(contracts);
		InsertGoods(fixture["goods"]["nodes"]);
		InsertParties();
		InsertContracts();
		ready = true;
	}

	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		if (!dbPath.IsEmpty()) {
			if (wxFileExists(dbPath)) wxRemoveFile(dbPath);
			if (wxFileExists(dbPath + wxT("-wal"))) wxRemoveFile(dbPath + wxT("-wal"));
			if (wxFileExists(dbPath + wxT("-shm"))) wxRemoveFile(dbPath + wxT("-shm"));
		}
	}

	void CreateTable(ibValueMetaObjectCatalog* catalog) {
		ibString list;
		std::set<ibString> seen;
		for (const ibValueMetaObjectAttributeBase* attribute : catalog->GetGenericAttributeArrayObject()) {
			if (attribute == nullptr || attribute->GetQueryColumn() == nullptr)
				continue;
			for (const ibString& field : ColumnFieldNames(*attribute->GetQueryColumn())) {
				if (!seen.insert(field).second)
					continue;
				list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
			}
		}
		ASSERT_FALSE(list.IsEmpty());
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + catalog->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + list + wxT(")"));
	}

	void Assign(std::vector<ibDmlAssign>& out, const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value) const {
		const std::vector<ibString> fields = ColumnFieldNames(*column);
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		ibColumnCodec::WriteValue(*column, cfg.get(), value, &capture, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		for (size_t i = 0; i < fields.size(); ++i)
			out.push_back(ibDmlAssign{ fields[i], (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue()) });
	}

	ibValue NewRef(ibValueMetaObjectCatalog* catalog) const {
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), catalog->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
	}

	void InsertRow(ibValueMetaObjectCatalog* catalog, const ibValue& self, const nlohmann::json& node,
		const ibValue& parent, const ibValue& owner) {
		std::vector<ibDmlAssign> row;
		Assign(row, catalog->GetDataReference()->GetQueryColumn(), self);
		Assign(row, catalog->GetDataDeletionMark()->GetQueryColumn(), ibValue(node.value("deletion_mark", false)));
		Assign(row, catalog->GetDataCode()->GetQueryColumn(), ibValue(AsWx(node["code"])));
		Assign(row, catalog->GetDataDescription()->GetQueryColumn(), ibValue(AsWx(node["code"])));
		const std::string predefined = node.value("predefined", std::string());
		Assign(row, catalog->GetDataPredefinedName()->GetQueryColumn(), ibValue(ibString::FromUTF8(predefined)));
		if (catalog->HasParentLink())
			Assign(row, catalog->GetDataParent()->GetQueryColumn(), parent);
		if (catalog->HasFolders())
			Assign(row, catalog->GetDataIsFolder()->GetQueryColumn(), ibValue(node.value("folder", false)));
		if (catalog->GetDataOwner()->GetClsidCount() > 0)
			Assign(row, catalog->GetDataOwner()->GetQueryColumn(), owner);
		ibDatabaseQueryBuilder insert;
		ASSERT_GE(insert.Execute(ibInsert(catalog->GetQueryable()->GetQueryTableName(), row)), 0);
	}

	void InsertGoods(const nlohmann::json& nodes) {
		for (const auto& node : nodes)
			goodsRef[AsWx(node["code"])] = NewRef(goods);
		for (const auto& node : nodes) {
			const ibString code = AsWx(node["code"]);
			const ibString parent = AsWx(node["parent"]);
			const ibValue parentRef = parent.IsEmpty() ? ibValue() : goodsRef[parent];
			InsertRow(goods, goodsRef[code], node, parentRef, ibValue());
		}
	}

	void InsertParties() {
		for (const auto& node : fixture["contracts"]["owners"]) {
			nlohmann::json row = node;
			row["deletion_mark"] = false;
			row["folder"] = false;
			const ibString code = AsWx(node["code"]);
			partyRef[code] = NewRef(parties);
			InsertRow(parties, partyRef[code], row, ibValue(), ibValue());
		}
	}

	void InsertContracts() {
		for (const auto& node : fixture["contracts"]["items"]) {
			nlohmann::json row = node;
			row["folder"] = false;
			row["predefined"] = "";
			const ibString code = AsWx(node["code"]);
			contractRef[code] = NewRef(contracts);
			InsertRow(contracts, contractRef[code], row, ibValue(), partyRef[AsWx(node["owner"])]);
		}
	}

	void DeleteGoods(const ibString& code) {
		std::vector<ibDmlAssign> key;
		Assign(key, goods->GetDataReference()->GetQueryColumn(), goodsRef[code]);
		ibQueryExprPtr where;
		for (const ibDmlAssign& one : key) {
			const ibQueryExprPtr term = ibBinOp(ibQueryBinOp::Eq, ibCol(one.m_column), one.m_value);
			where = where ? ibBinOp(ibQueryBinOp::And, where, term) : term;
		}
		ibDatabaseQueryBuilder drop;
		ASSERT_GE(drop.Execute(ibDelete(goods->GetQueryable()->GetQueryTableName(), where)), 0);
	}

	ibQueryHierarchyScope Scope(const ibString& root, ibQueryDimUnfold unfold) const {
		return ibQueryHierarchyScope(goods->GetQueryable(), goods->GetDataParent()->GetQueryColumn(),
			{ goodsRef.at(root) }, unfold);
	}

	std::set<ibString> Admitted(const ibQueryHierarchyScope& scope) const {
		std::set<ibString> codes;
		for (const auto& one : goodsRef)
			if (scope.Admits(one.second))
				codes.insert(one.first);
		return codes;
	}

	std::set<ibString> CodesWhere(ibValueMetaObjectCatalog* catalog, const std::shared_ptr<const ibBackendQueryColumn>& extra,
		const ibValue& extraValue, bool unmarkedOnly) {
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(catalog->GetQueryable());
		q.Select(catalog->GetDataCode()->GetQueryColumn(), wxT("code"));
		if (unmarkedOnly)
			q.Where(catalog->GetDataDeletionMark()->GetQueryColumn(), ibQueryFilterOp::Equal, ibValue(false));
		if (extra != nullptr)
			q.Where(extra, extraValue);
		ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
		std::set<ibString> codes;
		while (rows.Next())
			codes.insert(rows.GetValue(catalog->GetDataCode()->GetQueryColumn()).GetString());
		return codes;
	}

	std::set<ibString> CodesInHierarchy(const ibString& root) {
		ibQueryCondition cond;
		cond.m_col = goods->GetDataReference()->GetQueryColumn();
		cond.m_op = ibQueryFilterOp::In;
		cond.m_unfold = ibQueryDimUnfold::Hierarchy;
		cond.m_values.push_back(goodsRef.at(root));
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(goods->GetQueryable());
		q.Select(goods->GetDataCode()->GetQueryColumn(), wxT("code"));
		q.Where(cond);
		ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
		std::set<ibString> codes;
		while (rows.Next())
			codes.insert(rows.GetValue(goods->GetDataCode()->GetQueryColumn()).GetString());
		return codes;
	}

	ibNumber RolledUnder(const ibString& root) {
		std::shared_ptr<const ibBackendQueryColumn> refCol = goods->GetDataReference()->GetQueryColumn();
		std::shared_ptr<const ibBackendQueryColumn> qtySlot = goods->GetDataCode()->GetQueryColumn();
		ibQueryRamTable snap;
		snap.AddColumn(refCol->GetColumnId(), refCol->GetName(), refCol->GetTypeDesc());
		snap.AddColumn(qtySlot->GetColumnId(), wxT("qty"), ibTypeDescription());
		for (const auto& node : fixture["goods"]["nodes"]) {
			const long row = snap.AppendRow();
			snap.SetCell(row, refCol->GetColumnId(), goodsRef.at(AsWx(node["code"])));
			snap.SetCell(row, qtySlot->GetColumnId(), ibValue(ibNumber(AsWx(node["qty"]))));
		}
		const ibAggregateItem total{ ibAggregateFn::Sum, qtySlot, wxT("qty") };
		const ibSelectorTree tree = ibQueryComposer::BuildReferenceHierarchy(
			snap, refCol, { total }, ibConnectionPool::ThreadHolder(),
			goods->GetQueryable(), ibDimensionKind::Hierarchy);
		const ibSelectorTree::Node* found = FindNode(tree.Root(), refCol->GetColumnId(), goodsRef.at(root));
		if (found == nullptr)
			return ibNumber();
		const ibValue* figure = found->m_values.find_value(qtySlot->GetColumnId());
		return figure != nullptr ? figure->GetNumber() : ibNumber();
	}

	// THE GOODS A HIERARCHY WALK VISITS, by their codes, in order - as a script walks a query's totals:
	// New Query(text).Execute().Select(QueryResultIteration.ByGroupsHierarchy), the reference `R` read on every Next().
	std::vector<ibString> HierarchyWalk(const ibString& text) const {
		std::vector<ibString> codes;
		const ibSourceMetaDataScope application(cfg.get());
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue said(text);
		ibValue* init[] = { &said };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		ibValue result;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		ibValue by = ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroupsHierarchy);
		ibValue* args[] = { &by };
		ibValueQueryResult* read = nullptr;
		ibValue selected;
		ibValueQuerySelect* selection = nullptr;
		if (!result.ConvertToValue(read) || read == nullptr
		    || !read->CallAsFunc(read->FindMethod(wxT("Select")), selected, args, 1)
		    || !selected.ConvertToValue(selection) || selection == nullptr) {
			ADD_FAILURE() << "no hierarchy walk: " << text;
			return codes;
		}
		const long next = selection->FindMethod(wxT("Next"));
		ibValue more, ref;
		while (selection->CallAsFunc(next, more, nullptr, 0) && more.GetBoolean()) {
			selection->GetPropVal(selection->FindProp(wxT("R")), ref);
			for (const auto& known : goodsRef)
				if (known.second.CompareValueEQ(ref))
					codes.push_back(known.first);
		}
		return codes;
	}

	static const ibSelectorTree::Node* FindNode(const ibSelectorTree::Node& node, ibMetaId refId, const ibValue& want) {
		if (const ibValue* key = node.m_values.find_value(refId))
			if (key->CompareValueEQ(want))
				return &node;
		for (const auto& child : node.m_children)
			if (const ibSelectorTree::Node* found = FindNode(*child, refId, want))
				return found;
		return nullptr;
	}

	// THE LIST A PERSON SEES, narrowed by one line of its filter — the composer's own read of the
	// contracts, the road a dynamic list takes, not a hand-built condition.
	std::set<ibString> ContractsWhere(const ibString& path, ibComparisonKind comparison, const ibValue& value) {
		ibDataDBComposer composer;
		composer.FromSource(contracts->GetQueryable());   // as its descriptor hands it out
		composer.Select(contracts->GetDataCode()->GetQueryColumn());
		composer.UserSettings().m_filter.Append(path, comparison, ibStoreValue(value));
		std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
		bool hasTotals = false;
		ibDataQueryResult rows = composer.Execute(schema, hasTotals);
		std::set<ibString> codes;
		while (rows.Next())
			codes.insert(rows.GetValue(contracts->GetDataCode()->GetQueryColumn()).GetString());
		return codes;
	}

	std::set<ibString> ChoiceCodes(ibValueMetaObjectCatalog* catalog) {
		ibValue holder(ibValueReferenceDataObject::Create(cfg.get(), catalog->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		ibValueReferenceDataObject* ref = holder.ConvertToType<ibValueReferenceDataObject>();
		std::vector<ibValue> list;
		if (ref != nullptr)
			ref->FindValue(wxEmptyString, ibChoiceCondition(), list);
		std::map<ibString, ibValue> all = goodsRef;
		all.insert(partyRef.begin(), partyRef.end());
		all.insert(contractRef.begin(), contractRef.end());
		std::set<ibString> codes;
		for (const ibValue& one : list)
			for (const auto& known : all)
				if (known.second.CompareValueEQ(one))
					codes.insert(known.first);
		return codes;
	}
};

} // namespace

// A CONTRACT OF THE COUNTERPARTY JUST WRITTEN STAYS, whichever of the two was written first; somebody else's goes, and the same
// counterparty written again touches nothing.
TEST_F(AcceptanceCatalogs, AContractStaysWithItsOwnCounterpartyAndGoesWithAnother)
{
	if (!ready) return;
	const auto& item = fixture["contracts"]["items"][0];
	const ibValue contract = contractRef.at(AsWx(item["code"])), owner = partyRef.at(AsWx(item["owner"]));
	ibValue another;
	for (const auto& [code, party] : partyRef)
		if (!(party == owner))
			another = party;
	ASSERT_FALSE(another.IsEmpty());

	const ibValuePtr<ibValueRecordDataObject> object = invoice->CreateRecordDataObjectValue();
	ASSERT_TRUE(object);
	const auto standing = [&]() {
		ibValue value;
		EXPECT_TRUE(object->GetValueByMetaId(invoiceContract->GetAppMetaId(), value));
		return value;
	};
	ASSERT_TRUE(object->SetValueByMetaId(invoiceContract->GetAppMetaId(), contract));
	ASSERT_TRUE(object->SetValueByMetaId(invoiceParty->GetAppMetaId(), owner));
	EXPECT_TRUE(standing() == contract) << "its own counterparty, written after it";
	ASSERT_TRUE(object->SetValueByMetaId(invoiceParty->GetAppMetaId(), owner));
	EXPECT_TRUE(standing() == contract) << "nothing changed";
	ASSERT_TRUE(object->SetValueByMetaId(invoiceParty->GetAppMetaId(), another));
	EXPECT_TRUE(standing().IsEmpty()) << "a contract with somebody else";
}

TEST_F(AcceptanceCatalogs, AFolderContainsItsItemsAndTheFoldersUnderIt)
{
	if (!ready) return;
	const auto& before = fixture["goods"]["before"];
	for (auto it = before["in_hierarchy"].begin(); it != before["in_hierarchy"].end(); ++it) {
		EXPECT_EQ(Admitted(Scope(AsWx(it.key()), ibQueryDimUnfold::Hierarchy)), AsSet(it.value()))
			<< it.key();
	}
	EXPECT_EQ(Admitted(Scope(wxT("FOOD"), ibQueryDimUnfold::HierarchyOnly)),
		AsSet(before["hierarchy_only"]["FOOD"]));
	for (auto it = before["totals"].begin(); it != before["totals"].end(); ++it) {
		const ibNumber got = RolledUnder(AsWx(it.key()));
		EXPECT_EQ(0, got.Compare(ibNumber(AsWx(it.value())))) << it.key() << " " << got.ToString();
	}
	for (auto it = before["in_hierarchy"].begin(); it != before["in_hierarchy"].end(); ++it) {
		EXPECT_EQ(CodesInHierarchy(AsWx(it.key())), AsSet(it.value())) << it.key();
	}
}

TEST_F(AcceptanceCatalogs, MovingAnItemChangesTheFolderItSumsUnder)
{
	if (!ready) return;
	const ibString code = AsWx(fixture["goods"]["move"]["code"]);
	const ibString to = AsWx(fixture["goods"]["move"]["to"]);
	nlohmann::json node;
	for (const auto& one : fixture["goods"]["nodes"])
		if (AsWx(one["code"]) == code)
			node = one;
	ASSERT_FALSE(node.is_null());
	DeleteGoods(code);
	InsertRow(goods, goodsRef[code], node, goodsRef[to], ibValue());

	const auto& after = fixture["goods"]["after"];
	EXPECT_EQ(Admitted(Scope(wxT("FOOD"), ibQueryDimUnfold::Hierarchy)), AsSet(after["in_hierarchy"]["FOOD"]));
	EXPECT_EQ(Admitted(Scope(wxT("TOOLS"), ibQueryDimUnfold::Hierarchy)), AsSet(after["in_hierarchy"]["TOOLS"]));
	EXPECT_EQ(0, RolledUnder(wxT("FOOD")).Compare(ibNumber(AsWx(after["totals"]["FOOD"]))));
	EXPECT_EQ(0, RolledUnder(wxT("TOOLS")).Compare(ibNumber(AsWx(after["totals"]["TOOLS"]))));
	EXPECT_EQ(0, RolledUnder(wxT("GOODS")).Compare(ibNumber(AsWx(after["totals"]["GOODS"]))));
}

// TOTALS BY A CATALOG'S REFERENCE, HIERARCHY: each item heads under its folders, and a folder is walked before what it
// holds. The reference was sorted by its catalog's order over the statement that read it, which reads the reference
// alone — `Column unknown FLD…_S` (#744); the order is now walked to, as a foreign reference's is. HIERARCHYONLY, and a
// grouped select with a fold beside the key, the same.
TEST_F(AcceptanceCatalogs, TotalsByAReferencesHierarchyWalkAFolderBeforeWhatItHolds)
{
	if (!ready) return;
	std::map<ibString, ibString> parentOf;
	for (const auto& node : fixture["goods"]["nodes"])
		parentOf[AsWx(node["code"])] = AsWx(node["parent"]);
	for (const ibString& text : { ibString(wxT("SELECT T.Ref AS R FROM Catalog.Goods AS T TOTALS BY R HIERARCHY")),
	                              ibString(wxT("SELECT T.Ref AS R FROM Catalog.Goods AS T TOTALS BY R HIERARCHYONLY")),
	                              ibString(wxT("SELECT T.Ref AS R, MAX(T.Description) AS D FROM Catalog.Goods AS T "
	                                           "GROUP BY T.Ref TOTALS MAX(D) BY R HIERARCHY")) }) {
		std::vector<ibString> walked;
		ASSERT_NO_THROW(walked = HierarchyWalk(text)) << text;
		EXPECT_NE(walked.end(), std::find(walked.begin(), walked.end(), ibString(wxT("GOODS")))) << text;
		EXPECT_NE(walked.end(), std::find(walked.begin(), walked.end(), ibString(wxT("SERVICES")))) << text;
		for (auto child = walked.begin(); child != walked.end(); ++child) {
			const auto parent = std::find(walked.begin(), walked.end(), parentOf[*child]);
			if (parent != walked.end())
				EXPECT_TRUE(parent < child) << text << ": " << *child;
		}
	}
}

// TOTALS BY A CATALOG'S REFERENCE, HIERARCHY, UNLOADED BY GROUPS WITH HIERARCHY: a value tree whose rows stand as the
// catalog's do. The items are counted (one each); a folder's row stands under its parent folder's, with the count of every
// item under it at any depth, and each item is found under its own folder (#697).
TEST_F(AcceptanceCatalogs, TotalsByAReferencesHierarchyUnloadAsTheCatalogsTree)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	const ibString text = wxT("SELECT T.Ref AS R, 1 AS N FROM Catalog.Goods AS T WHERE NOT T.IsFolder TOTALS SUM(N) BY R HIERARCHY");
	ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
	ibValue said(text);
	ibValue* init[] = { &said };
	ASSERT_TRUE(query->Init(init, 1));
	ibValue result;
	ASSERT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0));
	ibValueQueryResult* read = nullptr;
	ASSERT_TRUE(result.ConvertToValue(read) && read != nullptr);
	ibValue by = ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(ibSelectKind::ibSelectKind_ByGroupsHierarchy);
	ibValue* args[] = { &by };
	ibValue tree;
	ASSERT_TRUE(read->CallAsFunc(read->FindMethod(wxT("Unload")), tree, args, 1));
	ASSERT_TRUE(ibValuePtr<ibValueModelTree>(tree) != nullptr) << "unloaded by groups with hierarchy: a value tree";

	const auto field = [](ibValue row, const ibString& name) {
		ibValue out;
		row.GetPropVal(row.FindProp(name), out);
		return out;
	};
	const auto rowsUnder = [&field](ibValue owner) {
		std::vector<ibValue> out;
		const std::shared_ptr<ibValueIteratorState> walk = field(owner, wxT("Rows")).CreateIterator();
		ibValue row;
		while (walk != nullptr && walk->MoveNext(row))
			out.push_back(row);
		return out;
	};
	const auto codeOf = [this, &field](const ibValue& row) {
		const ibValue ref = field(row, wxT("R"));
		for (const auto& known : goodsRef)
			if (known.second.CompareValueEQ(ref))
				return known.first;
		return ibString();
	};

	// Every row by its code, the first time the code is met — a heading before the record it heads — with its parent's.
	std::map<ibString, ibValue> first;
	std::map<ibString, ibString> under;
	std::vector<ibString> top;
	const std::function<void(const ibValue&, const ibString&)> walk = [&](const ibValue& owner, const ibString& parent) {
		for (const ibValue& row : rowsUnder(owner)) {
			const ibString code = codeOf(row);
			if (parent.IsEmpty())
				top.push_back(code);
			if (first.emplace(code, row).second)
				under[code] = parent;
			walk(row, code);
		}
	};
	walk(tree, ibString());

	EXPECT_EQ(std::set<ibString>(top.begin(), top.end()), (std::set<ibString>{ wxT("GOODS"), wxT("SERVICES") }))
		<< "the top folders stand at the top";
	const std::map<ibString, int> counted = { { wxT("GOODS"), 4 }, { wxT("FOOD"), 3 }, { wxT("TOOLS"), 1 },
	                                          { wxT("SERVICES"), 1 } };
	for (const auto& [code, items] : counted) {
		ASSERT_TRUE(first.count(code)) << code;
		EXPECT_EQ(field(first[code], wxT("N")).GetInteger(), items) << code << ": the folder carries the count under it";
	}
	for (const auto& node : fixture["goods"]["nodes"]) {
		const ibString code = AsWx(node["code"]);
		ASSERT_TRUE(first.count(code)) << code << " is in the tree";
		EXPECT_EQ(under[code], AsWx(node["parent"])) << code << " stands under its folder";
	}
	ibValue level;
	ibValue food = first[wxT("FOOD")];
	food.CallAsFunc(food.FindMethod(wxT("Level")), level, nullptr, 0);
	EXPECT_EQ(level.GetInteger(), 1);
	EXPECT_EQ(codeOf(field(food, wxT("Parent"))), ibString(wxT("GOODS")));
}

// ⭐ A FOLDER A FILTER LEFT OUT IS STILL CALLED WHAT IT IS. A filter by a field of the items leaves out every folder, each is
// in the tree by the items under it, and it came with no field at all: the choice of an item for a sale showed folders with
// not a word in them (Max, 2026-12-26). Its fields are its own row's — and only those: the code of the folder it lies in,
// walked to or read from the same table joined a second time, is no field of that row, though both spell it `Code`.
TEST_F(AcceptanceCatalogs, AFolderAFilterLeftOutKeepsItsOwnFields)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	for (const ibString& text : {
			ibString(wxT("SELECT T.Ref AS Ref, T.Code AS Code, T.Parent.Code AS Folder FROM Catalog.Goods AS T WHERE NOT T.IsFolder")),
			ibString(wxT("SELECT T.Ref AS Ref, T.Code AS Code, O.Code AS Folder FROM Catalog.Goods AS T "
			             "LEFT JOIN Catalog.Goods AS O ON O.Ref = T.Parent WHERE NOT T.IsFolder")) }) {
		ibDataDBComposer composer;
		composer.SetMetaData(cfg.get());
		composer.FromText(text, { wxT("Ref") });   // the key named, as a list names it
		composer.SetReadsEveryField(true);
		composer.TotalBy(wxT("Ref"), ibQueryDimUnfold::Hierarchy);
		std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
		bool hasTotals = false;
		ibDataQueryResult result = composer.Execute(schema, hasTotals);
		const std::shared_ptr<ibSelectorTree> folded = result.Select(ibSelectKind_ByGroups).FoldedTree();
		ASSERT_NE(folded, nullptr) << text;

		const auto cell = [&folded](const ibSelectorTree::Node& node, const ibString& name) {
			for (const ibQueryRamColumn& column : folded->Columns())
				if (column.m_name == name)
					if (const ibValue* const value = node.m_values.find_value(column.m_id))
						return *value;
			return ibValue();
		};
		std::map<ibString, const ibSelectorTree::Node*> drawn;
		const std::function<void(const ibSelectorTree::Node&)> walk = [&](const ibSelectorTree::Node& node) {
			for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children) {
				const ibValue ref = cell(*child, wxT("Ref"));
				for (const auto& known : goodsRef)
					if (known.second.CompareValueEQ(ref))
						drawn[known.first] = child.get();
				walk(*child);
			}
		};
		walk(folded->Root());

		for (const auto& node : fixture["goods"]["nodes"]) {
			const ibString code = AsWx(node["code"]);
			ASSERT_TRUE(drawn.count(code)) << text << ": " << code;
			EXPECT_EQ(cell(*drawn[code], wxT("Code")).GetString(), code) << text;
			EXPECT_EQ(cell(*drawn[code], wxT("Folder")).GetString(), node["folder"].get<bool>() ? ibString() : AsWx(node["parent"])) << text << ": " << code;
		}
	}
}

// A CATALOG BY ITS OWN REFERENCE, HIERARCHYONLY, IS ITS FOLDERS ALONE. A heading on the reference IS the row it names, so
// no record stands under it; an element's one place is its record, so it is drawn nowhere — inside a folder, or at the top,
// where it came out as a record under an empty heading. The list reads this fold too (RunComposerPage), and showed every
// element while the sheet drew the folders (Max, 2026-12-07: "what is the difference in the list between hierarchy and
// hierarchy only").
TEST_F(AcceptanceCatalogs, HierarchyOnlyByItsReferenceIsTheFoldersAlone)
{
	if (!ready) return;
	ibDataDBComposer composer;
	composer.SetMetaData(cfg.get());
	composer.FromSource(goods->GetQueryable());
	composer.SetReadsEveryField(true);
	composer.TotalBy(goods->GetDataReference()->GetName(), ibQueryDimUnfold::HierarchyOnly);
	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	bool hasTotals = false;
	ibDataQueryResult result = composer.Execute(schema, hasTotals);
	const std::shared_ptr<ibSelectorTree> folded = result.Select(ibSelectKind_ByGroups).FoldedTree();
	ASSERT_NE(folded, nullptr);
	ibMetaId refId = ibNOT_FOUND;
	for (const ibQueryRamColumn& column : folded->Columns())
		if (column.m_name == goods->GetDataReference()->GetName())
			refId = column.m_id;
	ASSERT_NE(refId, ibMetaId(ibNOT_FOUND));

	// The key of every heading, and how many records stand anywhere.
	std::vector<ibValue> headings;
	size_t records = 0;
	const std::function<void(const ibSelectorTree::Node&)> walk = [&](const ibSelectorTree::Node& node) {
		for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children) {
			if (child->m_kind == ibSelectorNodeKind::Detail) {
				++records;
				continue;
			}
			if (child->m_kind == ibSelectorNodeKind::Group) {
				const ibValue* const key = child->m_values.find_value(refId);
				headings.push_back(key != nullptr ? *key : ibValue());
			}
			walk(*child);
		}
	};
	walk(folded->Root());
	EXPECT_EQ(0u, records);
	for (const ibValue& key : headings)
		EXPECT_FALSE(key.IsEmpty());

	// Drawn: what something stands under — a folder holding nothing names no level either.
	std::set<ibString> holders;
	for (const auto& node : fixture["goods"]["nodes"])
		if (!AsWx(node["parent"]).IsEmpty())
			holders.insert(AsWx(node["parent"]));
	for (const auto& node : fixture["goods"]["nodes"]) {
		const ibString code = AsWx(node["code"]);
		const ibValue& ref = goodsRef.at(code);
		const bool drawn = std::any_of(headings.begin(), headings.end(),
			[&ref](const ibValue& key) { return key.CompareValueEQ(ref); });
		EXPECT_EQ(holders.count(code) != 0, drawn) << code;
	}
}

// WHAT THE AUTHOR SET ON A LIST STANDS OVER WHAT IT WAS OPENED WITH. A list form's list is made by its catalog, with an order to read in and
// the conditions of the opening, and then takes the settings its form keeps. Told to the composer as the list was made, the first were the
// reader's setting and covered the second whole: the author's filter, order and conditional appearance were never in force (2026-12-26).
TEST_F(AcceptanceCatalogs, TheAuthorsSettingsOfAListStandOverWhatItWasOpenedWith)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	const ibString name = goods->GetDataPresentationAttribute()->GetName(), folder = goods->GetDataIsFolder()->GetName();
	ibCreateRequest request;
	request.m_condition.m_parameters[folder] = ibValue(true);
	const ibValuePtr<ibValueDynamicList> list(ibCreateList(request, goods->GetQueryable(), goods->GetDataPresentationAttribute()->GetQueryColumn()));
	const ibDataComposer& composer = list->GetModelComposer();

	// Nothing said by the author: read in the order it was opened with, by the condition it was opened by.
	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(name, composer.GetCurrentSortDesc().m_lines[0].m_path);
	ASSERT_EQ(1u, composer.GetCurrentFilterDesc().m_nodes.size());
	EXPECT_EQ(folder, composer.GetCurrentFilterDesc().m_nodes[0].m_left.m_path);

	ibCompositionDescription description = list->GetCompositionDesc();
	description.m_variants.resize(1);
	ibSettingsDescription& settings = description.m_variants.front().m_settings;
	settings.m_sort.Append(folder, false);
	settings.m_filter.m_rootKind = ibFilterGroupKind_Or;
	settings.m_filter.Append(name, ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("a")))));
	settings.m_filter.Append(name, ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("b")))));
	settings.m_conditionalAppearance.m_rules.emplace_back();
	list->SetCompositionDesc(description);
	list->OnChildChanged();

	EXPECT_FALSE(composer.ReaderHasSetting()) << "nobody has touched it yet";
	ASSERT_EQ(1u, composer.GetCurrentSortDesc().m_lines.size());
	EXPECT_EQ(folder, composer.GetCurrentSortDesc().m_lines[0].m_path) << "the author's order, not the default";
	EXPECT_EQ(1u, composer.GetCurrentConditionalAppearanceDesc().m_rules.size());
	const ibFilterDescription& filter = composer.GetCurrentFilterDesc();
	EXPECT_EQ(ibFilterGroupKind_And, filter.m_rootKind);
	ASSERT_EQ(2u, filter.m_nodes.size()) << "the author's alternatives as one group, and the opening's condition beside them";
	EXPECT_EQ(2u, filter.m_nodes[0].m_children.size());
	EXPECT_EQ(folder, filter.m_nodes[1].m_left.m_path);
	EXPECT_EQ(0u, list->GetCompositionDesc().m_variants.front().m_settings.m_filter.m_nodes.size() - 2u) << "the author's own are as they were";
}

// A SCRIPT ARRANGES A LIST BY THE LINES ITS SETTINGS WINDOW SHOWS: a condition added is the reader's, over the author's, and the list
// reads by it; the setting is taken whole, given up and given back.
TEST_F(AcceptanceCatalogs, AScriptArrangesAListByTheLinesOfItsSetting)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	const ibValuePtr<ibValueDynamicList> list(new ibValueDynamicList(goods->GetQueryable()));
	const auto read = [](const ibValue& of, const wxChar* name) {
		ibValue owner = of, value;
		EXPECT_TRUE(owner.GetPropVal(owner.FindProp(name), value)) << ibString(name);
		return value;
	};
	const auto call = [](const ibValue& of, const wxChar* method, std::vector<ibValue> given) {
		ibValue owner = of, answer;
		std::vector<ibValue*> arguments;
		for (ibValue& one : given)
			arguments.push_back(&one);
		EXPECT_TRUE(owner.CallAsFunc(owner.FindMethod(method), answer, arguments.data(), static_cast<long>(arguments.size()))) << ibString(method);
		return answer;
	};
	const auto rows = [&list] {
		ibDataViewItemArray level;
		list->RunComposerPage(ibDataViewItem(), ibDataViewItem(), 100, ibFetchDirection::Reset, level);
		return level.size();
	};
	const size_t all = rows();
	ASSERT_GT(all, 1u);

	const ibString name = goods->GetDataPresentationAttribute()->GetName();
	const ibValue filter = read(list, wxT("Filter")), one = goodsRef.begin()->second;
	const ibValue line = call(filter, wxT("Add"), { ibString(wxT("Ref")), ibValue(), one });
	EXPECT_EQ(rows(), 1u);
	EXPECT_TRUE(list->GetModelComposer().ReaderHasSetting());
	EXPECT_TRUE(read(line, wxT("RightValue")) == one);
	// The setting whole is the list's as it stands, its Filter the very table above; kept, it is a copy.
	const ibValue settings = read(list, wxT("Settings"));
	EXPECT_EQ(call(read(settings, wxT("Filter")), wxT("Count"), {}).GetInteger(), 1);
	EXPECT_EQ(ibValue(settings).FindProp(wxT("Structure")), wxNOT_FOUND) << "a list has none";
	ibValue given = settings;
	ibValue* const from[] = { &given };
	const ibValuePtr<ibValueCompositionSettings> kept(new ibValueCompositionSettings());
	ASSERT_TRUE(kept->Init(const_cast<ibValue**>(from), 1));

	ibValue held = line;
	ASSERT_TRUE(held.SetPropVal(held.FindProp(wxT("Use")), ibValue(false)));
	EXPECT_EQ(rows(), all) << "a line switched off is not asked";
	call(read(list, wxT("Sort")), wxT("Add"), { ibString(name), ibValue() });
	EXPECT_EQ(call(read(list, wxT("Sort")), wxT("Count"), {}).GetInteger(), 1);

	ibValue owner = list;
	ASSERT_TRUE(owner.SetPropVal(owner.FindProp(wxT("Settings")), ibValue()));
	EXPECT_FALSE(list->GetModelComposer().ReaderHasSetting()) << "given up: the author's is in force again";
	EXPECT_EQ(call(filter, wxT("Count"), {}).GetInteger(), 0) << "the table a script holds shows what is in force";
	ASSERT_TRUE(owner.SetPropVal(owner.FindProp(wxT("Settings")), kept));
	EXPECT_EQ(rows(), 1u);
	EXPECT_THROW(owner.SetPropVal(owner.FindProp(wxT("Settings")), ibValue(5)), ibCoreException);
}

// A FOLDER OF A RUNG THAT UNFOLDS A TREE LIES UNDER THE RUNGS ABOVE IT. A list is opened along the line it stands on
// (BuildAncestorBreadcrumb); a folder heading of the second rung was counted by its path alone and lost the heading of the
// first (Max, 2026-12-04). The catalog grouped by IsFolder, then by `Parent HIERARCHY`: the folder GOODS lies in the
// heading it is read under, and the crumb is that heading as the read hands it out.
TEST_F(AcceptanceCatalogs, AFolderOfATreeRungLiesUnderTheRungAbove)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	ibValueDynamicList list(goods->GetQueryable());
	list.GetModelComposer().UserSettings().m_group.Append(goods->GetDataIsFolder()->GetName());
	list.GetModelComposer().UserSettings().m_group.Append(wxT("Parent"), ibQueryDimUnfold::Hierarchy);

	const auto read = [&list](const ibDataViewItem& parent) {
		ibDataViewItemArray level;
		list.RunComposerPage(parent, ibDataViewItem(), 50, ibFetchDirection::Reset, level);
		return level;
	};
	ibDataViewItem rung, folder;
	for (const ibDataViewItem& heading : read(ibDataViewItem())) {
		for (const ibDataViewItem& item : read(heading)) {
			const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
			if (node != nullptr && node->GetSubPath().size() == 1
			    && node->GetSubPath().front().CompareValueEQ(goodsRef.at(wxT("GOODS")))) {
				rung = heading;
				folder = item;
				break;
			}
		}
		if (folder.IsOk())
			break;
	}
	ASSERT_TRUE(folder.IsOk()) << "GOODS, a folder of the second rung";

	ibDataViewItemArray crumbs;
	list.BuildAncestorBreadcrumb(folder, crumbs);
	ASSERT_EQ(1u, crumbs.size()) << "the heading of the first rung";
	EXPECT_TRUE(crumbs[0] == rung);
}

// THE FOLDERS OVER A ROW STAND WHATEVER THE FILTER SAYS OF THEM. A choice of goods is filtered by what a folder has not (its type), and
// opens on the goods chosen already: its folders were read under the filter, none was found, and the tree stood closed with no row
// current (Max, 2026-12-27). Here the list shows elements alone, and BREAD lies in FOOD, which lies in GOODS.
TEST_F(AcceptanceCatalogs, TheFoldersOverARowStandPastTheFilter)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	ibValueDynamicList list(goods->GetQueryable());
	list.AddFilter(goods->GetDataIsFolder()->GetName(), ibValue(false));

	const ibDataViewItem row = list.FindRowValue(goodsRef.at(wxT("BREAD")));
	ibDataViewItemArray crumbs;
	list.BuildAncestorBreadcrumb(row, crumbs);

	ASSERT_EQ(2u, crumbs.size());
	const wxString over[] = { wxT("FOOD"), wxT("GOODS") };   // the nearest first
	for (size_t i = 0; i < 2; ++i) {
		const ibValueModel::ibComposerNode* const folder = list.GetViewData<ibValueModel::ibComposerNode>(crumbs[i]);
		ASSERT_NE(folder, nullptr);
		ASSERT_EQ(1u, folder->GetRowKey().size());
		EXPECT_TRUE(folder->GetRowKey().front().CompareValueEQ(goodsRef.at(over[i])));
	}
}

// A HEADING OF A TREE OVER ANOTHER REFERENCE OPENS ONTO WHAT THE FOLD HUNG UNDER IT. Under HIERARCHYONLY a folder holds the
// records of the values it has no heading for; opened by `<rung> = <heading>`, it held only the records naming the folder
// itself — a document list by its counterparty showed one document of 121 (Max, 2026-12-07). The catalog grouped by
// `Parent HIERARCHYONLY`, alone and with a grouping under it: walked from the top, the list reaches every row, once.
TEST_F(AcceptanceCatalogs, AHeadingOfATreeOverAReferenceOpensOntoWhatTheFoldHungUnderIt)
{
	if (!ready) return;
	for (const bool groupedUnder : { false, true }) {
		SCOPED_TRACE(groupedUnder ? "Parent, then IsFolder" : "Parent");
		const ibSourceMetaDataScope application(cfg.get());
		ibValueDynamicList list(goods->GetQueryable());
		list.GetModelComposer().UserSettings().m_group.Append(wxT("Parent"), ibQueryDimUnfold::HierarchyOnly);
		if (groupedUnder)
			list.GetModelComposer().UserSettings().m_group.Append(goods->GetDataIsFolder()->GetName());

		std::vector<ibValue> reached;
		const std::function<void(const ibDataViewItem&, int)> walk = [&](const ibDataViewItem& parent, int depth) {
			ASSERT_LT(depth, 16) << "a heading opened onto itself";
			ibDataViewItemArray level;
			list.RunComposerPage(parent, ibDataViewItem(), 1000, ibFetchDirection::Reset, level);
			for (const ibDataViewItem& item : level) {
				const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
				ASSERT_NE(node, nullptr);
				if (node->IsGroup())
					walk(item, depth + 1);
				else if (!node->GetRowKey().empty())
					reached.push_back(node->GetRowKey().front());
			}
		};
		walk(ibDataViewItem(), 0);

		size_t rows = 0;
		for (const auto& node : fixture["goods"]["nodes"]) {
			const ibString code = AsWx(node["code"]);
			const ibValue& ref = goodsRef.at(code);
			EXPECT_EQ(1, std::count_if(reached.begin(), reached.end(),
				[&ref](const ibValue& key) { return key.CompareValueEQ(ref); })) << code;
			++rows;
		}
		EXPECT_EQ(rows, reached.size());
	}
}

// ⭐ A LIST OVER A QUERY OF ITS OWN IS READ BY PAGES UNDER ITS AUTHOR'S FILTER, each row once (2026-12-23). The query joins,
// so under a filter it stands one level down with no key of its own: read on from its last row, every page came back the
// first one; and the filter itself was not stated when the list was made of its description.
TEST_F(AcceptanceCatalogs, AListOverAQueryIsReadByPagesUnderItsFilter)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	size_t inFolders = 0;
	for (const auto& node : fixture["goods"]["nodes"])
		inFolders += AsWx(node["parent"]).IsEmpty() ? 0 : 1;
	ASSERT_GT(inFolders, 2u) << "more than a page";

	ibCompositionDescription description;
	description.m_arbitraryQuery = true;
	description.SetQuery(wxT("SELECT G.Code AS Item, P.Code AS Folder FROM Catalog.Goods AS G LEFT JOIN Catalog.Goods AS P ON P.Ref = G.Parent"));
	ibFilterNodeDescription named;
	named.m_left.m_path = wxT("Folder");
	named.m_comparison  = ibComparisonKind_NotEqual;
	named.m_right.m_value = ibStoreValue(ibValue(ibString()));
	description.m_variants.resize(1);
	description.m_variants.front().m_settings.m_filter.m_nodes.push_back(named);

	ibValueDynamicList list(goods->GetQueryable());
	description.m_mainTable = list.GetCompositionDesc().m_mainTable;
	list.SetCompositionDesc(description);
	list.OnChildChanged();   // as a settings window's OK tells it: the source and its columns are made again

	std::vector<ibValue> reached;
	ibDataViewItem last;
	for (int page = 0; page < 50; ++page) {
		ibDataViewItemArray rows;
		list.RunComposerPage(s_constIgnoreParent, last, 2, last.IsOk() ? ibFetchDirection::Forward : ibFetchDirection::Reset, rows);
		if (rows.empty())
			break;
		for (const ibDataViewItem& item : rows) {
			const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
			ASSERT_NE(node, nullptr);
			ASSERT_FALSE(node->GetRowKey().empty());
			const ibValue& key = node->GetRowKey().front();
			EXPECT_TRUE(std::none_of(reached.begin(), reached.end(), [&key](const ibValue& had) { return had.CompareValueEQ(key); })) << "a row twice";
			reached.push_back(key);
			last = item;
		}
	}
	EXPECT_EQ(reached.size(), inFolders);
}

// ⭐ A LIST OVER A QUERY THAT GROUPS IS READ BY PAGES EACH GROUP ONCE (#938), forward, back and around a row - the read a
// table makes when its list is read again standing on a row: that row and the rows before it. A grouped query showed each
// group twice when read by pages, once when read whole.
TEST_F(AcceptanceCatalogs, AListOverAGroupingQueryIsReadByPagesEachGroupOnce)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	std::set<ibString> codes;
	for (const auto& node : fixture["goods"]["nodes"])
		codes.insert(AsWx(node["code"]));
	ASSERT_GT(codes.size(), 2u) << "more than a page";

	ibCompositionDescription description;
	description.m_arbitraryQuery = true;
	description.SetQuery(wxT("SELECT G.Code AS Item, SUM(1) AS Times FROM Catalog.Goods AS G GROUP BY G.Code"));
	ibValueDynamicList list(goods->GetQueryable());
	description.m_mainTable = list.GetCompositionDesc().m_mainTable;
	list.SetCompositionDesc(description);
	list.OnChildChanged();
	ASSERT_TRUE(list.IsDynamicRead());

	const auto itemOf = [&list](const ibDataViewItem& item) {
		const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
		ibValue code;
		if (node != nullptr)
			node->GetValue(list.GetColumnIdByName(wxT("Item")), code);
		return code.GetString();
	};
	const auto read = [&](const ibDataViewItem& anchor, unsigned int count, ibFetchDirection way) {
		ibDataViewItemArray rows;
		list.RunComposerPage(s_constIgnoreParent, anchor, count, way, rows);
		return rows;
	};

	// Forward, two at a time: every code once. (The rows hold no key of the catalog's: a read keyed by it repeated them.)
	std::vector<ibString> forward;
	ibDataViewItem last, first;
	for (int page = 0; page < 50; ++page) {
		const ibDataViewItemArray rows = read(last, 2, last.IsOk() ? ibFetchDirection::Forward : ibFetchDirection::Reset);
		if (rows.empty())
			break;
		if (!first.IsOk())
			first = rows.front();
		for (const ibDataViewItem& item : rows)
			forward.push_back(itemOf(item));
		last = rows.back();
	}
	EXPECT_EQ(forward.size(), codes.size());
	EXPECT_EQ(std::set<ibString>(forward.begin(), forward.end()).size(), forward.size()) << "a group twice";

	// Back from the first row read: nothing before it.
	EXPECT_TRUE(read(first, 5, ibFetchDirection::Backward).empty()) << "the first group again, before itself";
	// Back from the last: every other code once, none of them the last again.
	const ibDataViewItemArray before = read(last, static_cast<unsigned int>(codes.size()), ibFetchDirection::Backward);
	EXPECT_EQ(before.size(), codes.size() - 1);
	for (const ibDataViewItem& item : before)
		EXPECT_NE(itemOf(item), itemOf(last));

	// Read again standing on a row in the middle, as a table does after a refresh: the window is around THAT row, told
	// by its values. Stamped with the catalog's key, every row carried one empty value and was the first one.
	ASSERT_GE(forward.size(), 5u);
	ibDataViewItem middle;
	for (int page = 0; !middle.IsOk() && page < 50; ++page) {
		const ibDataViewItemArray rows = read(middle, 50, ibFetchDirection::Reset);
		for (const ibDataViewItem& item : rows)
			if (itemOf(item) == forward[4]) { middle = item; break; }
		if (!middle.IsOk()) break;
	}
	ASSERT_TRUE(middle.IsOk());
	const ibDataViewItemArray around = read(middle, 2, ibFetchDirection::Forward);
	ASSERT_FALSE(around.empty());
	EXPECT_EQ(itemOf(around.front()), forward[5]) << "the next page after the middle row starts after it";
	list.RefetchAll();
	const ibDataViewItemArray again = read(middle, 2, ibFetchDirection::Forward);
	ASSERT_FALSE(again.empty());
	EXPECT_EQ(itemOf(again.front()), forward[5]) << "after a re-read the row stood on is found by its values, not as the first";
}

// A MODULE WALKS A LIST AS THE LIST READS IT: every row it gives, page after page, in its order. A list holds no rows of its
// own, and one with no setting at all was walked as if it did: `foreach` met none (#1071).
TEST_F(AcceptanceCatalogs, AListIsWalkedByAModuleAsItReads)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	std::set<ibString> codes;
	for (const auto& node : fixture["goods"]["nodes"])
		codes.insert(AsWx(node["code"]));
	for (int more = 0; more < 130; ++more) {   // more than two pages of the walk
		const std::string code = "W" + std::to_string(1000 + more);
		InsertRow(goods, NewRef(goods), nlohmann::json{ { "code", code }, { "deletion_mark", false }, { "folder", false }, { "predefined", "" } },
			ibValue(), ibValue());
		codes.insert(ibString::FromUTF8(code));
	}
	const ibValuePtr<ibValueDynamicList> list(new ibValueDynamicList(goods->GetQueryable()));
	const auto walked = [&list] {
		std::vector<ibString> met;
		const std::shared_ptr<ibValueIteratorState> walk = list->CreateIterator();
		ibValue row, code;
		while (walk != nullptr && walk->MoveNext(row)) {
			EXPECT_TRUE(row.GetPropVal(row.FindProp(wxT("Code")), code));
			met.push_back(code.GetString());
		}
		return met;
	};

	const std::vector<ibString> plain = walked();
	EXPECT_EQ(plain.size(), codes.size()) << "a list nobody has filtered or sorted";
	EXPECT_EQ(std::set<ibString>(plain.begin(), plain.end()), codes);

	list->GetModelComposer().Sort(wxT("Code"), true);
	list->RefetchAll();
	std::vector<ibString> ascending = walked();
	ASSERT_EQ(ascending.size(), codes.size());
	list->GetModelComposer().ClearSorts();
	list->GetModelComposer().Sort(wxT("Code"), false);
	list->RefetchAll();
	std::reverse(ascending.begin(), ascending.end());
	EXPECT_EQ(walked(), ascending);

	const ibValuePtr<ibValueDynamicList> empty(new ibValueDynamicList());
	const std::shared_ptr<ibValueIteratorState> nothing = empty->CreateIterator();
	ibValue row;
	EXPECT_TRUE(nothing == nullptr || !nothing->MoveNext(row)) << "a list of no table";
}

// ⭐ A LIST'S HEADINGS STAND IN THEIR OWN ORDER, AND A PAGE OF THEM IS A PAGE (Max, 2026-12-23). Ordered by what the rows are
// sorted by, forty-two headings cost the fold of every record; by name they are read off the table they point into - each
// once, forward and back, the one nobody names not at all, and those that lead nowhere (no owner, an owner that is gone)
// last. The sort orders the rows inside.
TEST_F(AcceptanceCatalogs, AListsHeadingsStandInTheirOwnOrderAndAreReadByPages)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	const auto add = [this](ibValueMetaObjectCatalog* catalog, const char* code, const ibValue& owner) {
		const ibValue self = NewRef(catalog);
		InsertRow(catalog, self, nlohmann::json{ { "code", code }, { "deletion_mark", false }, { "folder", false }, { "predefined", "" } },
			ibValue(), owner);
		return self;
	};
	int number = 20;
	for (const char* name : { "DELTA", "BETA", "NOBODY", "EPSILON", "ALPHA" }) {
		const ibValue party = add(parties, name, ibValue());
		partyRef[ibString::FromUTF8(name)] = party;
		if (std::string(name) != "NOBODY")
			add(contracts, ("C" + std::to_string(number--)).c_str(), party);   // the later the name is met, the earlier its code
	}
	add(contracts, "C30", ibValue());          // of nobody
	add(contracts, "C31", NewRef(parties));    // of one that is gone

	const auto named = [this](const ibValueDynamicList& list, const ibDataViewItem& item) {
		const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
		if (node != nullptr && !node->GetGroupPath().empty())
			for (const auto& [code, party] : partyRef)
				if (party.CompareValueEQ(node->GetGroupPath().back()))
					return code;
		return ibString(wxT("?"));
	};
	// The level read to its end by pages of three, one way.
	const auto walk = [&named](const ibValueDynamicList& list, ibFetchDirection way) {
		std::vector<ibString> names;
		ibDataViewItem anchor;
		for (int page = 0; page < 20; ++page) {
			ibDataViewItemArray rows;
			list.RunComposerPage(ibDataViewItem(), anchor, 3, way == ibFetchDirection::Backward || anchor.IsOk() ? way : ibFetchDirection::Reset, rows);
			if (rows.empty())
				break;
			std::vector<ibString> read;
			for (const ibDataViewItem& item : rows)
				read.push_back(named(list, item));
			names.insert(way == ibFetchDirection::Backward ? names.begin() : names.end(), read.begin(), read.end());
			anchor = way == ibFetchDirection::Backward ? rows[0] : rows[rows.size() - 1];
		}
		return names;
	};

	const std::vector<ibString> byName{ wxT("ACME"), wxT("ALPHA"), wxT("BETA"), wxT("DELTA"), wxT("EPSILON"), wxT("GLOBEX"), wxT("?"), wxT("?") };
	{
		ibValueDynamicList list(contracts->GetQueryable());
		list.GetModelComposer().UserSettings().m_group.Append(wxT("Owner"));
		list.GetModelComposer().UserSettings().m_sort.Append(wxT("Code"), false);   // the rows', not the headings'
		EXPECT_EQ(byName, walk(list, ibFetchDirection::Forward));
		EXPECT_EQ(byName, walk(list, ibFetchDirection::Backward));

		// A page past a heading folds nothing.
		ibDataViewItemArray first, second, rows;
		list.RunComposerPage(ibDataViewItem(), ibDataViewItem(), 2, ibFetchDirection::Reset, first);
		ASSERT_EQ(2u, first.size());
		const SentToDatabase sent = MeasureSent([&] { list.RunComposerPage(ibDataViewItem(), first[1], 2, ibFetchDirection::Forward, second); });
		EXPECT_EQ(0u, Mentions(sent, wxT("GROUP BY"))) << sent;

		// …and the heading opens onto its rows, sorted as the list is.
		list.RunComposerPage(first[0], ibDataViewItem(), 10, ibFetchDirection::Reset, rows);
		std::vector<ibString> codes;
		for (const ibDataViewItem& item : rows) {
			const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
			ASSERT_NE(node, nullptr);
			ibValue code;
			node->GetValue(contracts->GetDataCode()->GetColumnId(), code);
			codes.push_back(code.GetString());
		}
		EXPECT_EQ((std::vector<ibString>{ wxT("C2"), wxT("C1") }), codes);
	}
	{
		// Sorted by the grouping's own field, the headings go the way it says; the ones that lead nowhere stay last.
		ibValueDynamicList list(contracts->GetQueryable());
		list.GetModelComposer().UserSettings().m_group.Append(wxT("Owner"));
		list.GetModelComposer().UserSettings().m_sort.Append(wxT("Owner"), false);
		EXPECT_EQ((std::vector<ibString>{ wxT("GLOBEX"), wxT("EPSILON"), wxT("DELTA"), wxT("BETA"), wxT("ALPHA"), wxT("ACME"), wxT("?"), wxT("?") }),
			walk(list, ibFetchDirection::Forward));
	}
	{
		// Read whole into memory, the same names in the same order. In a session, as a list is read: a reference is told its
		// name by the session that holds it, and with none it is ordered by its guid.
		const auto session = std::make_shared<ibSession>(ibT("whole-list"), ibSessionKind::Workspace);
		const ibSessionScope bound(session.get());
		ibValueDynamicList list(contracts->GetQueryable());
		list.GetProperty(ibT("DynamicRead"))->SetValue(ibVariant(false));
		ASSERT_FALSE(list.IsDynamicRead());
		list.GetModelComposer().UserSettings().m_group.Append(wxT("Owner"));
		list.GetModelComposer().UserSettings().m_sort.Append(wxT("Code"), false);
		std::vector<ibString> names = walk(list, ibFetchDirection::Forward);
		std::erase(names, ibString(wxT("?")));
		EXPECT_EQ(std::vector<ibString>(byName.begin(), byName.end() - 2), names);
	}
}

// EVERY LIST IS ITS OWN. A form's key falls back to its source's identity; a list keyed by its catalog's table made a
// choice opened over an open list come up as the list (Max, 2026-12-09). A list, a choice or not, is a window of its own
// and never the table; what it reads is still the catalog, which its settings are kept by (SettingsObjectKey).
TEST_F(AcceptanceCatalogs, EveryDynamicListIsItsOwn)
{
	if (!ready) return;
	const ibSourceMetaDataScope application(cfg.get());
	const ibUniqueKey& table = goods->GetQueryable()->GetQueryTableGuid();
	ASSERT_TRUE(table.isValid());

	const ibValueDynamicList list(goods->GetQueryable()), second(goods->GetQueryable()),
		choice(goods->GetQueryable(), ibDynamicListView_Choice);
	EXPECT_TRUE(list.GetSourceGuid().isValid());
	EXPECT_FALSE(list.GetSourceGuid() == table);
	EXPECT_FALSE(list.GetSourceGuid() == second.GetSourceGuid());
	EXPECT_FALSE(choice.GetSourceGuid() == list.GetSourceGuid());
	EXPECT_EQ(list.GetSourceMetaObject(), goods);
}

// ⭐ WHETHER AN ITEM IS PREDEFINED IS ITS PredefinedName, a query field as Code is (#768): `<> ""` selects the items the
// application declares — the root folder here — and `= ""` the ones people made. One fact, one field: no second name.
TEST_F(AcceptanceCatalogs, APredefinedItemIsSelectedByItsPredefinedName)
{
	if (!ready) return;
	EXPECT_EQ((std::vector<ibString>{ wxT("GOODS") }), HierarchyWalk(
		wxT("SELECT T.Ref AS R FROM Catalog.Goods AS T WHERE T.PredefinedName <> \"\"")));
	const std::vector<ibString> made = HierarchyWalk(
		wxT("SELECT T.Ref AS R FROM Catalog.Goods AS T WHERE T.PredefinedName = \"\" AND T.IsFolder"));
	EXPECT_TRUE(std::find(made.begin(), made.end(), wxT("GOODS")) == made.end());
	EXPECT_FALSE(made.empty());
}

// Disabled, not skipped on a mismatch: known gap #234 — the choice still offers an item
// marked for deletion. Enabled by the change that closes it.
TEST_F(AcceptanceCatalogs, DISABLED_ADeletionMarkStaysInTheTreeAndTheChoiceStillShowsIt)
{
	if (!ready) return;
	const ibString marked = AsWx(fixture["choice"]["marked_code"]);
	EXPECT_TRUE(Admitted(Scope(wxT("FOOD"), ibQueryDimUnfold::Hierarchy)).count(marked))
		<< "a mark does not take the item out of the tree";

	EXPECT_EQ(CodesWhere(goods, nullptr, ibValue(), true), AsSet(fixture["choice"]["offered"]));

	// The accountant's list leaves the marked item out. FindValue still offers it (#234).
	EXPECT_EQ(ChoiceCodes(goods), AsSet(fixture["choice"]["offered"]));
}

TEST_F(AcceptanceCatalogs, AQueryNarrowsASubordinateCatalogToItsOwner)
{
	if (!ready) return;
	const std::set<ibString> partiesSeen = CodesWhere(parties, nullptr, ibValue(), false);
	EXPECT_TRUE(partiesSeen.count(wxT("ACME")));
	EXPECT_TRUE(partiesSeen.count(wxT("GLOBEX")));

	const auto& block = fixture["contracts"];
	std::shared_ptr<const ibBackendQueryColumn> ownerCol = contracts->GetDataOwner()->GetQueryColumn();
	// Where(owner, ref) narrows on this tree. A tree that stops narrowing fails here, and that is
	// the regression to fix, not a reason to edit the oracle.
	for (auto it = block["of_owner_including_marked"].begin(); it != block["of_owner_including_marked"].end(); ++it)
		EXPECT_EQ(CodesWhere(contracts, ownerCol, partyRef[AsWx(it.key())], false), AsSet(it.value()));
}

// A catalog's `Select(Parent, Owner, Filter)` narrows by every argument given - the parent and the owner two more
// fields of the filter - and one the catalog cannot select by is refused in words (#698: the arguments were taken and
// dropped, and every item came back; `Select(, Owner)` closed the application).
TEST_F(AcceptanceCatalogs, ACatalogsSelectNarrowsByParentOwnerAndFields)
{
	if (!ready) return;
	const auto selected = [](ibValueMetaObjectCatalog* catalog, const ibValue& parent, const ibValue& owner, const ibValue& filter) {
		const ibCtorMetaValueType* managerType = catalog->GetTypeCtor(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
		EXPECT_NE(managerType, nullptr);
		ibValue manager = managerType->CreateObject(), selection;
		ibValue first(parent), second(owner), third(filter);
		ibValue* args[] = { &first, &second, &third };
		EXPECT_TRUE(manager.CallAsFunc(manager.FindMethod(wxT("Select")), selection, args, 3));
		return selection;
	};
	const auto rows = [](const ibValue& selected) {
		ibValueSelectorRecordDataObject* selection = nullptr;
		if (!selected.ConvertToValue(selection) || selection == nullptr)
			return -1;
		int count = 0;
		while (selection->Next())
			++count;
		return count;
	};
	const auto fieldIs = [](const ibString& name, const ibValue& value) {
		const ibValuePtr<ibValueStructure> filter(new ibValueStructure());
		filter->Insert(ibValue(name), value);
		return ibValue(filter);
	};

	// Under a folder, the items whose parent it is; nothing given, every item.
	const nlohmann::json& nodes = fixture["goods"]["nodes"];
	std::map<ibString, int> children;
	ibString child, itsFolder;
	for (const auto& node : nodes) {
		const ibString parent = AsWx(node["parent"]);
		if (parent.IsEmpty())
			continue;
		++children[parent];
		child = AsWx(node["code"]);
		itsFolder = parent;
	}
	ASSERT_FALSE(children.empty());
	for (const auto& [folder, count] : children)
		EXPECT_EQ(rows(selected(goods, goodsRef[folder], ibValue(), ibValue())), count) << folder;
	EXPECT_EQ(rows(selected(goods, ibValue(), ibValue(), ibValue())), static_cast<int>(nodes.size()));

	// By the owner, the contracts of each counterparty, the marked ones among them.
	std::map<ibString, int> owned;
	for (const auto& item : fixture["contracts"]["items"])
		++owned[AsWx(item["owner"])];
	for (const auto& [owner, count] : owned)
		EXPECT_EQ(rows(selected(contracts, ibValue(), partyRef[owner], ibValue())), count) << owner;

	// By a field, alone and beside the parent.
	EXPECT_EQ(rows(selected(goods, ibValue(), ibValue(), fieldIs(ibT("Code"), ibValue(child)))), 1);
	EXPECT_EQ(rows(selected(goods, goodsRef[itsFolder], ibValue(), fieldIs(ibT("Code"), ibValue(child)))), 1);

	// Refused: a parent of a flat list, an owner of a catalog that has none, a field the catalog does not have.
	EXPECT_THROW(selected(parties, partyRef.begin()->second, ibValue(), ibValue()), ibCoreException);
	EXPECT_THROW(selected(goods, ibValue(), partyRef.begin()->second, ibValue()), ibCoreException);
	EXPECT_THROW(rows(selected(goods, ibValue(), ibValue(), fieldIs(ibT("NoSuchField"), ibValue(ibNumber(1))))), ibCoreException);
}

// AN ITEM IS FOUND BY ANY OF ITS ATTRIBUTES, named as the items have them (#364): the code, the parent, the owner —
// and an EMPTY value is looked for as any other (False is "empty" to a value, and the items not folders are found
// by it). An empty code still names no item; a name the items do not have is refused.
TEST_F(AcceptanceCatalogs, AnItemIsFoundByAnyOfItsAttributes)
{
	if (!ready) return;
	const auto call = [](ibValueMetaObjectCatalog* catalog, const ibString& method, std::vector<ibValue> args) {
		const ibCtorMetaValueType* managerType = catalog->GetTypeCtor(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
		EXPECT_NE(managerType, nullptr);
		ibValue manager = managerType->CreateObject(), found;
		std::vector<ibValue*> params;
		for (ibValue& arg : args)
			params.push_back(&arg);
		EXPECT_TRUE(manager.CallAsFunc(manager.FindMethod(method), found, params.data(), static_cast<long>(params.size()))) << method;
		return found;
	};
	const auto byAttribute = [&](ibValueMetaObjectCatalog* catalog, const ibString& name, const ibValue& value,
	                             const ibValue& parent = ibValue(), const ibValue& owner = ibValue()) {
		return call(catalog, wxT("FindByAttribute"), { ibValue(name), value, parent, owner });
	};

	EXPECT_TRUE(byAttribute(goods, goods->GetDataCode()->GetName(), ibValue(ibString(wxT("BREAD")))).CompareValueEQ(goodsRef[wxT("BREAD")]));

	// One of the items the fixture puts under FOOD, the marked STALE among them: which one comes first is not said.
	const auto isFoods = [&](const ibValue& found) {
		for (const auto& node : fixture["goods"]["nodes"])
			if (AsWx(node["parent"]) == wxT("FOOD") && found.CompareValueEQ(goodsRef[AsWx(node["code"])]))
				return true;
		return false;
	};
	const ibValue underFood = byAttribute(goods, goods->GetDataParent()->GetName(), goodsRef[wxT("FOOD")]);
	EXPECT_TRUE(isFoods(underFood));

	const ibValue ofGlobex = byAttribute(contracts, contracts->GetDataOwner()->GetName(), partyRef[wxT("GLOBEX")]);
	bool owned = false;
	for (const auto& item : fixture["contracts"]["items"])
		if (AsWx(item["owner"]) == wxT("GLOBEX") && ofGlobex.CompareValueEQ(contractRef[AsWx(item["code"])]))
			owned = true;
	EXPECT_TRUE(owned) << "the contract found is not GLOBEX's";

	const ibValue notAFolder = byAttribute(goods, goods->GetDataIsFolder()->GetName(), ibValue(false));
	EXPECT_FALSE(notAFolder.IsEmpty()) << "an empty value was not looked for";
	EXPECT_FALSE(notAFolder.CompareValueEQ(goodsRef[wxT("GOODS")]) || notAFolder.CompareValueEQ(goodsRef[wxT("FOOD")]));

	// Under a parent, of an owner: an item that is no folder, under FOOD; GLOBEX's contract that is not marked.
	const ibValue itemOfFood = byAttribute(goods, goods->GetDataIsFolder()->GetName(), ibValue(false), goodsRef[wxT("FOOD")]);
	EXPECT_TRUE(isFoods(itemOfFood));
	EXPECT_TRUE(byAttribute(contracts, contracts->GetDataDeletionMark()->GetName(), ibValue(false), ibValue(), partyRef[wxT("GLOBEX")])
		.CompareValueEQ(contractRef[wxT("C3")]));

	EXPECT_TRUE(call(goods, wxT("FindByCode"), { ibValue(ibString()) }).IsEmpty());
	EXPECT_THROW(byAttribute(goods, wxT("NoSuchField"), ibValue(ibNumber(1))), ibCoreException);
	EXPECT_THROW(byAttribute(parties, parties->GetDataCode()->GetName(), ibValue(ibString(wxT("ACME"))), partyRef[wxT("ACME")]), ibCoreException)
		<< "a parent of a flat list";
	EXPECT_THROW(byAttribute(goods, goods->GetDataCode()->GetName(), ibValue(ibString(wxT("BREAD"))), ibValue(), partyRef[wxT("ACME")]), ibCoreException)
		<< "an owner of a catalog that has none";
}

// «CONTAINS» IS A SUBSTRING, on a stored list as in memory. The condition used to reach the
// database as `LIKE 'value'` — an exact match — so "contains 1" found nothing while "%1%" did.
TEST_F(AcceptanceCatalogs, AContainsConditionOnAStoredListMatchesASubstring)
{
	if (!ready) return;
	EXPECT_EQ(ContractsWhere(wxT("Code"), ibComparisonKind_Contains, ibValue(ibT("3"))),
		(std::set<ibString>{ wxT("C3") }));
	EXPECT_EQ(ContractsWhere(wxT("Code"), ibComparisonKind_Contains, ibValue(ibT("C"))),
		(std::set<ibString>{ wxT("C1"), wxT("C2"), wxT("C3") }));
	// …through a reference, too: the owner's code, read by a join.
	EXPECT_EQ(ContractsWhere(wxT("Owner.Code"), ibComparisonKind_Contains, ibValue(ibT("CM"))),
		(std::set<ibString>{ wxT("C1"), wxT("C2") }));
	// A wildcard the person typed stays a wildcard, as it does in memory (ibCompositionCompare).
	EXPECT_EQ(ContractsWhere(wxT("Owner.Code"), ibComparisonKind_Contains, ibValue(ibT("G_OBEX"))),
		(std::set<ibString>{ wxT("C3") }));

	// …while a LIKE condition of the query builder (ibQueryFilterOp::Like) keeps the pattern its author wrote: the
	// wrapping is the filter's «contains», not the LIKE's.
	ibQueryCondition like;
	like.m_col = contracts->GetDataCode()->GetQueryColumn();
	like.m_op = ibQueryFilterOp::Like;
	like.m_value = ibValue(ibT("C"));
	ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
	q.From(contracts->GetQueryable());
	q.Select(contracts->GetDataCode()->GetQueryColumn(), wxT("code"));
	q.Where(like);
	ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
	EXPECT_FALSE(rows.Next()) << "LIKE 'C' is not a substring match";
}

// ⭐ EVERY APPLICATION'S FACTORY FINDS THE REGISTRATION JOURNAL — by the name a query writes, with the period the
// turnovers take, and read by the computed provider: in memory, never in a statement of the base.
TEST_F(AcceptanceCatalogs, EveryApplicationsFactoryFindsTheJournal)
{
	if (!ready) return;
	ibQueryableFactory* const factory = cfg->GetSourceFactory();
	ASSERT_NE(factory, nullptr);
	ibQueryableSourceDescriptor* const journal = factory->FindDescriptor(wxT("Journal"), wxT("Events"));
	ASSERT_NE(journal, nullptr);
	EXPECT_NE(journal->GetPicture(), 0u) << "the constructor's list draws it with a picture of its own";

	std::vector<ibQuerySourceParameter> parameters;
	journal->DescribeParameters(parameters);
	ASSERT_EQ(parameters.size(), 2u);
	EXPECT_EQ(parameters[0].m_name, ibString(wxT("BeginOfPeriod")));
	EXPECT_EQ(parameters[1].m_name, ibString(wxT("EndOfPeriod")));

	const std::shared_ptr<const ibBackendQueryable> events = journal->CreateQueryable(nullptr, 0, {}, ibQueryReadColumns());
	ASSERT_NE(events, nullptr);
	std::vector<ibString> names;
	for (const std::shared_ptr<const ibBackendQueryColumn>& column : events->GetQueryColumns())
		names.push_back(column->GetName());
	EXPECT_EQ(names, (std::vector<ibString>{ wxT("Date"), wxT("Level"), wxT("Session"), wxT("User"), wxT("Host"),
		wxT("Source"), wxT("Event"), wxT("Message"), wxT("Object"), wxT("Details") }));
	EXPECT_TRUE(events->GetProvider().IsComputedInRam());
	EXPECT_FALSE(events->GetProvider().CanJoinOn(nullptr)) << "the journal's rows never go into a statement of the base";

	// The period is a pair of moments; anything else is refused, by the source's name.
	ibValue word(ibT("yesterday"));
	ibValue* args[] = { &word };
	EXPECT_THROW(journal->CreateQueryable(args, 1, {}, ibQueryReadColumns()), ibCoreException);
}

// ⭐ …AND IT IS THE PLATFORM'S, NOT THE APPLICATION'S — the factory names it among its platform sources (a catalog it
// does not), the constructor's catalogue draws it under Platform, and LINQ reads it as Data.Platform.Journal.Events:
// the same source, by the namespace and the name a query writes.
TEST_F(AcceptanceCatalogs, TheJournalIsThePlatformsSource)
{
	if (!ready) return;
	ibQueryableFactory* const factory = cfg->GetSourceFactory();
	ASSERT_NE(factory, nullptr);
	ibQueryableSourceDescriptor* const journal = factory->FindDescriptor(wxT("Journal"), wxT("Events"));
	ASSERT_NE(journal, nullptr);
	ibQueryableSourceDescriptor* const contractsSource = factory->FindDescriptor(wxT("Catalog"), wxT("Contracts"));
	ASSERT_NE(contractsSource, nullptr);
	const std::vector<ibQueryableSourceDescriptor*> platform = factory->GetDescriptors(ibQueryableSourceKind::Platform);
	EXPECT_NE(std::find(platform.begin(), platform.end(), journal), platform.end());
	EXPECT_EQ(std::find(platform.begin(), platform.end(), contractsSource), platform.end());

	int journalRows = 0, contractRows = 0;
	for (const ibQueryConstructorSource& source : ibQueryConstructorModel(cfg.get()).GetSources()) {
		if (source.Text() == ibString(wxT("Journal.Events"))) {
			++journalRows;
			EXPECT_TRUE(source.m_platform) << "drawn under Platform";
		}
		if (source.Text() == ibString(wxT("Catalog.Contracts"))) {
			++contractRows;
			EXPECT_FALSE(source.m_platform) << "a catalog is the application's";
		}
	}
	EXPECT_EQ(journalRows, 1);
	EXPECT_EQ(contractRows, 1);

	auto prop = [](ibValue& value, const wxChar* name) {
		ibValue result;
		const long number = value.FindProp(name);
		EXPECT_NE(number, wxNOT_FOUND) << name;
		if (number != wxNOT_FOUND)
			value.GetPropVal(number, result);
		return result;
	};
	ibValue data = new ibValueModuleManager::ibValueDataUnit(cfg.get());
	ibValue namespaces = prop(data, wxT("Platform"));
	ibValue sources = prop(namespaces, wxT("Journal"));
	ibValue events = prop(sources, wxT("Events"));
	ibValueQueryable* queryable = nullptr;
	ASSERT_TRUE(events.ConvertToValue(queryable) && queryable != nullptr) << "Data.Platform.Journal.Events is a source";
	EXPECT_EQ(queryable->GetSourceName(), ibString(wxT("Journal.Events")));
	ASSERT_NE(queryable->GetQueryable(), nullptr);
	EXPECT_TRUE(queryable->GetQueryable()->GetProvider().IsComputedInRam()) << "read by the computed provider";
}

// ⭐ ITS OBJECT IS DECLARED ANY REFERENCE AND HOLDS THIS APPLICATION'S — as a field declared `AnyRef` does
// (ibOpenBarriers), so a field tree opens it by type. It showed a [+] with nothing behind it (2026-11-17): the column
// held the bare barrier, and the constructor's branches are asked per class.
TEST_F(AcceptanceCatalogs, TheJournalsObjectHoldsTheApplicationsReferences)
{
	if (!ready) return;
	ibQueryableFactory* const factory = cfg->GetSourceFactory();
	ASSERT_NE(factory, nullptr);
	ibQueryableSourceDescriptor* const journal = factory->FindDescriptor(wxT("Journal"), wxT("Events"));
	ASSERT_NE(journal, nullptr);
	const std::shared_ptr<const ibBackendQueryable> events = journal->CreateQueryable(nullptr, 0, {}, ibQueryReadColumns());
	ASSERT_NE(events, nullptr);
	const std::shared_ptr<const ibBackendQueryColumn> object = events->ResolveColumnByName(wxT("Object"));
	ASSERT_NE(object, nullptr);

	ASSERT_EQ(object->GetTypeDesc().GetClsidCount(), 1u);
	EXPECT_TRUE(clsid_is_any(object->GetTypeDesc().GetClsidList().front())) << "declared any reference - what the Fields tab shows";

	const ibCtorMetaValueType* const contractRefCtor = cfg->GetTypeCtor(contracts, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
	ASSERT_NE(contractRefCtor, nullptr);
	const std::vector<ibClassId>& holds = object->GetTypeValueDesc().GetClsidList();
	EXPECT_NE(std::find(holds.begin(), holds.end(), contractRefCtor->GetClassType()), holds.end())
		<< "a contract is one of the objects an event can be about";

	// …and the tables a settings tree's [+] is answered by (ibWriteSettingsReferences): the reference's own, and the
	// barrier's members. A loop over the opened type's list read a temporary that was gone and answered nothing — every
	// [+] of every field tree vanished (2026-11-17).
	const std::vector<ibAppMetaId> own = ibValueReferenceDataObject::ConvertToMetaIds({ contractRefCtor->GetClassType() }, cfg.get());
	EXPECT_EQ(own, std::vector<ibAppMetaId>{ contracts->GetAppMetaId() });
	const std::vector<ibAppMetaId> admitted = ibValueReferenceDataObject::ConvertToMetaIds(object->GetTypeDesc().GetClsidList(), cfg.get());
	EXPECT_NE(std::find(admitted.begin(), admitted.end(), contracts->GetAppMetaId()), admitted.end());

	const ibQueryConstructorModel model(cfg.get());
	bool contractsBranch = false;
	for (const ibQueryConstructorField& branch : model.GetReferenceBranches(object->GetTypeValueDesc()))
		contractsBranch = contractsBranch || branch.m_referenceClsid == contractRefCtor->GetClassType();
	EXPECT_TRUE(contractsBranch) << "the field tree's [+] has the contracts behind it";
}

// ⭐ …AND A QUERY JOINS IT TO A TABLE OF THE BASE, by the name and in the words of any other source. Each side is read by
// its own provider and the two are stitched in memory; no event of the journal is about a contract here, so every
// contract comes once, with no event.
TEST_F(AcceptanceCatalogs, AQueryJoinsTheJournalToACatalog)
{
	if (!ready) return;
	ibDataDBComposer composer;
	composer.SetMetaData(cfg.get());   // the application its names resolve in — the journal is this one's
	composer.FromText(wxT("SELECT C.Code AS Code, J.Event AS Event FROM Catalog.Contracts AS C ")
		wxT("LEFT JOIN Journal.Events AS J ON J.Object = C.Ref"));
	std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
	bool hasTotals = false;
	ibDataQueryResult rows = composer.Execute(schema, hasTotals);
	std::vector<ibString> codes;
	while (rows.Next()) {
		codes.push_back(rows.GetColumn(wxT("Code")).GetString());
		EXPECT_TRUE(rows.GetColumn(wxT("Event")).GetString().IsEmpty());
	}
	std::sort(codes.begin(), codes.end());
	std::vector<ibString> expected;
	for (const auto& contract : contractRef)
		expected.push_back(contract.first);   // a map: in order already
	EXPECT_EQ(codes, expected);
}
