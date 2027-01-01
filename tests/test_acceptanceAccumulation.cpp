// =============================================================================
// Accountant's examples — an accumulation register of balances.
//
// Expected figures: tools/oracle/acceptance.py (tests/fixtures/acceptance/accumulation.json).
// The register is the platform's own: ContributeTables declares the totals, the
// triggers keep them, and the balance is read through the Balance, Turnovers and
// BalanceAndTurnovers queryables. Movements are written and deleted through the
// same door the record set uses. A line stored inactive is not an unposted document:
// unposting deletes the document's lines.
//
// A BalanceAndTurnovers opening still includes the point the period starts on. The
// accountant's answer excludes that point. That behaviour change is a separate platform
// change and is not made here; the case stays a known gap until it lands.
// =============================================================================

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include <nlohmann/json.hpp>

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/lock/lockException.h"
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseMaterializeBuilder.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "activeMetaDataAccess.h"   // a role's restriction asks the base's active application
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/partial/accumulationRegisterEnum.h"
#include "backend/metaCollection/partial/accumulationRegisterManager.h"   // the manager a script calls Balance on (#409)
#include "backend/query/provider/database/registerQueryLowering.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/query/columnLayout.h"
#include "backend/query/provider/database/columnCodec.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/system/value/valueBoundary.h"
#include "backend/system/value/valueTable.h"
#include "backend/system/value/valueQueryable.h"   // ibValueQueryable — a register's readings as its members
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"   // InstallUser — a user in a role, for the readings' rights
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/userInfo.h"
#include "backend/lock/lockManager.h"     // what another holder may take while a LOCK stands
#include "backend/query/queryable.h"      // ibSourceMetaDataScope — the application a LOCK's names resolve in
#include "backend/query/queryLowering.h"  // ExecutePackage — the LOCK run as a script runs it
#include "backend/query/queryTempStore.h" // a running query's store — the LOCK's holder with no transaction open
#include "backend/compiler/procUnit.h"    // ibProcUnit — a block run as a module runs it
#include "backend/system/value/valueMap.h"         // ibValueStructure — whose fields stand in for the application's names
#include "backend/compiler/byteCode.h"    // ibByteCode — a block's `lock` with no where reads none of it
#include "core/clsid.h"
#include "core/query/queryParser.h"
#include "queryAnswer.h"
#include "queryRoad.h"   // MeasureSent — the road a totals read took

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

ibDateTime At(const nlohmann::json& node)
{
	int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
	const std::string text = node.get<std::string>();
	if (std::sscanf(text.c_str(), "%d-%d-%d %d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) {
		ADD_FAILURE() << "malformed date: " << text;
		return ibDateTime();
	}
	return ibDateTime(year, static_cast<unsigned>(month), static_cast<unsigned>(day),
		static_cast<unsigned>(hour), static_cast<unsigned>(minute), static_cast<unsigned>(second));
}

ibString SqliteTypeOf(const ibColumnType& type)
{
	switch (type.m_kind) {
	case ibCanonicalKind::Number: return wxT(" NUMERIC");
	case ibCanonicalKind::Date:
	case ibCanonicalKind::String: return wxT(" TEXT");
	case ibCanonicalKind::Blob:
	case ibCanonicalKind::Binary:
	case ibCanonicalKind::Guid:   return wxT(" BLOB");
	default:                      return wxT(" INTEGER");
	}
}

struct Movement {
	ibString doc;
	int line = 0;
	ibDateTime when;
	ibString wh;
	ibString item;
	bool receipt = false;
	ibString qty;
	bool active = true;
};

// What the lowering folds a projection through (ProjectionHandle, queryLowering.cpp): a column named by the
// projection in the statement's spelling, with an id of its own.
class ProjectionHandle : public ibBackendColumnRawDB {
public:
	ProjectionHandle(const ibString& alias, ibQueryId id)
		: ibBackendColumnRawDB(ibSqlAliasOf(alias), RawType::Number), m_id(SyntheticId(SyntheticKind::Output, id)) {}

	ibQueryId GetColumnId() const override { return m_id; }

private:
	ibQueryId m_id;
};

struct AcceptanceAccumulation : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES
	// (test_compiler.cpp), so TearDown puts it back, as StyleGuard does.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObject* document = nullptr;
	ibValueMetaObjectAccumulationRegister* reg = nullptr;
	ibValueMetaObjectDimension* warehouse = nullptr;
	ibValueMetaObjectDimension* item = nullptr;
	ibMaterializeSpec readSpec;
	ibMaterializeView turnovers;
	ibString movementsTable;
	ibString receiptAlias;
	ibString expenseAlias;
	ibString turnoverAlias;
	std::vector<ibString> keyColumns;
	std::vector<ibString> warehouseFields;
	std::vector<ibString> itemFields;
	nlohmann::json fixture;
	std::map<ibString, ibValue> recorders;
	std::vector<Movement> posted;
	bool ready = false;

	// What a fixture over this one declares beside the register, before the application runs.
	virtual void Declare(ibValueMetaObjectApplication* /*root*/) {}

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		// A file, so a second connection checked out of the pool sees the same rows.
		// A clone of :memory: would be an empty database.
		dbPath = wxFileName::CreateTempFileName(wxT("oesacc"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		fixture = LoadFixture(wxT("accumulation.json"));
		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
		reg = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(
			cfg->CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
		ASSERT_NE(document, nullptr);
		ASSERT_NE(reg, nullptr);
		reg->SetName(wxT("Stock"));
		warehouse = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false));
		item = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false));
		auto* resource = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(warehouse, nullptr);
		ASSERT_NE(item, nullptr);
		ASSERT_NE(resource, nullptr);
		warehouse->SetName(wxT("Warehouse"));
		item->SetName(wxT("Item"));
		resource->SetName(wxT("Quantity"));
		// The quantities posted carry two decimals: a resource is declared to hold them. Left at its default, the
		// resource was a whole number - the queries, read raw, never said so, but the manager's Balance answers a value
		// table, whose cells are of the declared type, and gave 130 for 130.18.
		resource->GetTypeDesc().SetNumber(15, 2);
		warehouse->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		item->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);

		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType())));
		Declare(root);
		ASSERT_TRUE(cfg->RunDatabase());
		ASSERT_TRUE(reg->HasMovementArm());
		ASSERT_EQ(reg->GetTotalsPeriodUnit(), ibTotalsPeriod::Day);

		ibSchemaSnapshot snapshot;
		reg->ContributeTables(snapshot);
		for (const ibSchemaTable& table : snapshot.Tables())
			CreateTable(table);

		const ibSchemaTable* totals = nullptr;
		for (const ibSchemaTable& table : snapshot.Tables())
			if (table.m_derived && table.m_name == reg->GetRegisterTableNameDB())
				totals = &table;
		ASSERT_NE(totals, nullptr);
		const ibMaterializeSpec render = totals->m_materialize.ToRenderSpec(totals->m_name);
		readSpec = totals->m_materialize.ToReadSpec(totals->m_name);
		movementsTable = render.m_source;
		ASSERT_FALSE(movementsTable.IsEmpty());

		const ibMaterializeSql sql = RenderMaterialization(render,
			&ibDatabaseLayerSQLite::MaterializationDialect(), ibDatabaseLayerSQLite::Dialect());
		ASSERT_TRUE(sql.Apply(db)) << "the register's totals were not installed";

		bool foundView = false;
		for (const ibMaterializeView& view : readSpec.m_views) {
			if (view.m_name == reg->GetTurnoverViewName()) {
				turnovers = view;
				foundView = true;
			}
		}
		ASSERT_TRUE(foundView);
		ASSERT_TRUE(turnovers.m_withMovements);
		for (const ibMaterializeViewColumn& column : turnovers.m_columns) {
			if (column.m_alias.EndsWith(wxT("_Receipt"))) receiptAlias = column.m_alias;
			else if (column.m_alias.EndsWith(wxT("_Expense"))) expenseAlias = column.m_alias;
			else if (column.m_alias.EndsWith(wxT("_Turnover"))) turnoverAlias = column.m_alias;
		}
		ASSERT_FALSE(receiptAlias.IsEmpty());
		ASSERT_FALSE(expenseAlias.IsEmpty());
		ASSERT_FALSE(turnoverAlias.IsEmpty());
		ASSERT_FALSE(turnovers.m_movementColumns.empty());

		const std::vector<ibString> periodFields = ColumnFieldNames(*reg->GetRegisterPeriod()->GetQueryColumn());
		for (const ibString& field : readSpec.m_keyColumns)
			if (std::find(periodFields.begin(), periodFields.end(), field) == periodFields.end())
				keyColumns.push_back(field);
		const auto keepKeyed = [&](const std::vector<ibString>& fields) {
			std::vector<ibString> kept;
			for (const ibString& field : fields)
				if (std::find(keyColumns.begin(), keyColumns.end(), field) != keyColumns.end())
					kept.push_back(field);
			return kept;
		};
		warehouseFields = keepKeyed(ColumnFieldNames(*warehouse->GetQueryColumn()));
		itemFields = keepKeyed(ColumnFieldNames(*item->GetQueryColumn()));
		ASSERT_FALSE(warehouseFields.empty());
		ASSERT_FALSE(itemFields.empty());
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

	void CreateTable(const ibSchemaTable& table) {
		if (table.m_name.IsEmpty())
			return;
		ibString list;
		std::set<ibString> seen;
		auto addNamed = [&](const ibString& field, const ibString& sqlType) {
			if (field.IsEmpty() || !seen.insert(field).second)
				return;
			list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << sqlType;
		};
		auto addColumn = [&](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			if (column == nullptr)
				return;
			for (const ibColumnSlot& slot : DescribeColumnLayout(*column))
				addNamed(slot.m_name, SqliteTypeOf(slot.m_type));
		};
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : table.m_scaffold)
			addColumn(column);
		for (const ibSchemaColumn& column : table.m_columns)
			addColumn(column.m_column);
		// The trigger names the period by the string the declaration stored, which is the
		// movement's date field. A scaffold date does not always expand to that same name.
		// An accumulator is a raw number: its name does not end in _N, and an integer
		// column would drop the fraction the oracle is checking.
		if (table.m_derived) {
			addNamed(table.m_materialize.m_periodColumn, wxT(" TEXT"));
			addNamed(table.m_materialize.m_keyHashColumn, wxT(" TEXT"));
			if (table.m_materialize.m_shards > 1)
				addNamed(ibString(ShardColumnName()), wxT(" INTEGER"));
			for (const std::shared_ptr<const ibBackendQueryColumn>& key : table.m_materialize.m_keys)
				addColumn(key);
			for (const ibSchemaDelta& delta : table.m_materialize.m_deltas)
				addColumn(delta.m_column);
		}
		if (list.IsEmpty())
			return;
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + table.m_name + wxT(" (") + list + wxT(")"));
		if (!table.m_derived)
			return;
		// ON CONFLICT names this key. The trigger does not create the index; the table has to.
		const ibMaterializeSpec render = table.m_materialize.ToRenderSpec(table.m_name);
		ibString keys;
		auto addKey = [&](const ibString& field) {
			if (field.IsEmpty())
				return;
			keys << (keys.IsEmpty() ? wxT("") : wxT(", ")) << field;
		};
		// The conflict target is the hash only when this engine can digest one. SQLite has no
		// digest, so the trigger names the period and the dimensions even if the declaration
		// also grew a hash column for a wider engine.
		const bool hashed = !render.m_keyHashColumn.IsEmpty()
			&& !ibDatabaseLayerSQLite::MaterializationDialect().m_keyHashDigest.IsEmpty();
		if (hashed)
			addKey(render.m_keyHashColumn);
		else {
			addKey(render.m_periodColumn);
			addKey(render.m_periodUnitColumn);   // the trigger keys each unit's row by it
			for (const ibString& field : render.m_keyColumns)
				addKey(field);
			// The declaration may ask for several shards. SQLite keeps one: the trigger's
			// conflict target leaves the shard column out, and the index has to name the same columns.
			if (!ibDatabaseLayerSQLite::MaterializationDialect().m_connectionIdExpr.IsEmpty()
				&& render.m_shards > 1)
				addKey(ibString(ShardColumnName()));
		}
		if (!keys.IsEmpty())
			db->RunQuery(wxT("%s"), wxT("CREATE UNIQUE INDEX ") + table.m_name
				+ wxT("_PK ON ") + table.m_name + wxT(" (") + keys + wxT(")"));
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

	const ibValue& Recorder(const ibString& doc) {
		const auto found = recorders.find(doc);
		if (found != recorders.end())
			return found->second;
		recorders[doc] = ibValue(ibValueReferenceDataObject::Create(
			cfg.get(), document->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		return recorders[doc];
	}

	// The door WriteRecordSet's SaveData stands on: one row, by column, into the register.
	void Insert(const Movement& movement) {
		const ibValue kind = ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(
			movement.receipt ? ibRecordType::eReceipt : ibRecordType::eExpense);
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(movement.active));
		q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(movement.when));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), Recorder(movement.doc));
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(movement.line)));
		q.SetValue(reg->GetRegisterRecordType()->GetQueryColumn(), kind);
		q.SetValue(warehouse->GetQueryColumn(), ibValue(movement.wh));
		q.SetValue(item->GetQueryColumn(), ibValue(movement.item));
		q.SetValue(reg->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(movement.qty)));
		ASSERT_TRUE(q.Insert()) << movement.doc << " " << movement.line;
	}

	// The door DeleteRecordSet stands on. Unposting deletes the document's lines.
	void DeleteLine(const ibString& doc, int line) {
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(reg->GetQueryable());
		q.Where(reg->GetRegisterRecorder()->GetQueryColumn(), Recorder(doc));
		q.Where(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		ASSERT_TRUE(q.Delete());
	}

	Movement FromJson(const nlohmann::json& node) const {
		Movement movement;
		movement.doc = AsWx(node["doc"]);
		movement.line = node["line"].get<int>();
		movement.when = At(node["when"]);
		movement.wh = AsWx(node["wh"]);
		movement.item = AsWx(node["item"]);
		movement.receipt = node["receipt"].get<bool>();
		movement.qty = AsWx(node["qty"]);
		movement.active = node["active"].get<bool>();
		return movement;
	}

	void PostOpening() {
		posted.clear();
		for (const auto& node : fixture["movements"]) {
			posted.push_back(FromJson(node));
			Insert(posted.back());
		}
	}

	ibValue Position(const ibDateTime& moment, const std::string& road) const {
		if (road == "bare")
			return ibValue(moment);
		const ibBoundaryKind kind = road == "excluding" ? ibBoundaryKind_Excluding : ibBoundaryKind_Including;
		return ibValue(new ibValueBoundary(ibValue(moment), kind));
	}

	std::shared_ptr<const ibBackendQueryColumn> MustColumn(const std::shared_ptr<const ibBackendQueryable>& source,
		const ibString& name) const {
		std::shared_ptr<const ibBackendQueryColumn> col = source != nullptr ? source->ResolveColumnByName(name) : nullptr;
		EXPECT_NE(col, nullptr) << name;
		return col;
	}

	ibNumber FigureOf(const std::shared_ptr<const ibBackendQueryable>& source,
		const std::shared_ptr<const ibBackendQueryColumn>& figure, const ibString& wh, const ibString& itemCode) {
		if (source == nullptr || figure == nullptr)
			return ibNumber();
		std::shared_ptr<const ibBackendQueryColumn> whCol = MustColumn(source, wxT("Warehouse"));
		std::shared_ptr<const ibBackendQueryColumn> itemCol = MustColumn(source, wxT("Item"));
		if (whCol == nullptr || itemCol == nullptr)
			return ibNumber();
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(source);
		q.Select(figure, wxT("fig"));
		q.Select(whCol, wxT("wh"));
		q.Select(itemCol, wxT("item"));
		ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
		while (rows.Next()) {
			if (rows.GetValue(whCol).GetString() == wh && rows.GetValue(itemCol).GetString() == itemCode)
				return rows.GetValue(figure).GetNumber();
		}
		return ibNumber();
	}

	void ExpectNear(const ibNumber& got, const ibString& want, const ibString& where) const {
		EXPECT_EQ(0, got.Compare(ibNumber(want))) << where << " got " << got.ToString() << " want " << want;
	}

	ibNumber BalanceOf(const nlohmann::json& question) {
		const std::string road = question["road"].get<std::string>();
		const auto view = std::make_shared<ibBalanceQueryable>(reg, Position(At(question["at"]), road));
		return FigureOf(view, MustColumn(view, wxT("QuantityBalance")),
			AsWx(question["wh"]), AsWx(question["item"]));
	}

	void ExpectBalance(const nlohmann::json& question) {
		ASSERT_EQ(question["kind"], "balance");
		const ibNumber got = BalanceOf(question);
		ExpectNear(got, AsWx(question["qty"]), AsWx(question["wh"]) + wxT(" ") + AsWx(question["item"])
			+ wxT(" ") + ibString::FromUTF8(question["road"].get<std::string>()));
	}

	void ExpectBalanceAndTurnovers(const nlohmann::json& question) {
		const ibValue from = Position(At(question["from"]), "excluding");
		const ibValue to = Position(At(question["to"]), "excluding");
		const auto view = std::make_shared<ibBalanceAndTurnoverQueryable>(reg, from, to);
		const ibString wh = AsWx(question["wh"]);
		const ibString itemCode = AsWx(question["item"]);
		const ibString where = wh + wxT(" ") + itemCode;
		ExpectNear(FigureOf(view, MustColumn(view, wxT("QuantityOpeningBalance")), wh, itemCode),
			AsWx(question["opening"]), where + wxT(" opening"));
		ExpectNear(FigureOf(view, MustColumn(view, wxT("QuantityReceipt")), wh, itemCode),
			AsWx(question["receipt"]), where + wxT(" receipt"));
		ExpectNear(FigureOf(view, MustColumn(view, wxT("QuantityExpense")), wh, itemCode),
			AsWx(question["expense"]), where + wxT(" expense"));
		ExpectNear(FigureOf(view, MustColumn(view, wxT("QuantityClosingBalance")), wh, itemCode),
			AsWx(question["closing"]), where + wxT(" closing"));
	}

	void ApplyRepostAndUnpost() {
		const auto& repost = fixture["repost"];
		DeleteLine(AsWx(repost["doc"]), repost["line"].get<int>());
		Movement again;
		for (const Movement& movement : posted)
			if (movement.doc == AsWx(repost["doc"]) && movement.line == repost["line"].get<int>())
				again = movement;
		again.qty = AsWx(repost["qty"]);
		again.receipt = repost["receipt"].get<bool>();
		Insert(again);
		ExpectBalance(repost["then"]);

		const auto& unpost = fixture["unpost"];
		DeleteLine(AsWx(unpost["doc"]), unpost["line"].get<int>());
		ExpectBalance(unpost["then"]);
	}
};

// The same register with a role declared beside it, and a user in that role: what a reading is read under.
struct AccumulationUnderRole : AcceptanceAccumulation {
	ibValueMetaObjectRole* role = nullptr;
	std::shared_ptr<ibSession> session;

	void Declare(ibValueMetaObjectApplication* root) override {
		// The base's active application, as on a live base: a role's restriction names a type of it (`Type(…)`).
		ActiveMetaDataAccess::Replace(cfg);
		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(role, nullptr);
		role->SetName(wxT("Clerk"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));
	}

	void TearDown() override {
		// Its runtime let go before the application closes.
		if (session != nullptr)
			session->ClearRoot();
		session.reset();
		AcceptanceAccumulation::TearDown();
	}

	// A session of a user in the role, its runtime compiled: what builds the policy every read under it carries.
	bool SessionInRole(const ibString& roleModule) {
		const_cast<ibValueMetaObjectManagerModule*>(role->GetRoleModule())->SetModuleText(roleModule);

		session = std::make_shared<ibSession>(wxT("stock-clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("44444444-4444-4444-4444-444444444444");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return false;
		registry->InstallUser(session.get(), user);

		ibSessionScope bound(session.get());
		if (session->CreateRoot(cfg.get()) == nullptr)
			return false;
		try {
			return session->CompileRoot();
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return false;
		}
	}

	// The warehouses a balance read under the session shows.
	std::set<ibString> WarehousesOfTheBalance() {
		const auto balance = std::make_shared<ibBalanceQueryable>(reg);
		const std::shared_ptr<const ibBackendQueryColumn> whCol = MustColumn(balance, wxT("Warehouse"));
		std::set<ibString> shown;
		if (whCol == nullptr)
			return shown;
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.WithAccessPolicy(session->GetAccessPolicy()).From(balance);
		q.Select(whCol, wxT("wh"));
		ibDataQueryResult rows = q.Execute(ibReadPageRequest{});
		while (rows.Next())
			shown.insert(rows.GetValue(whCol).GetString());
		return shown;
	}
};

// …with a session parameter a restriction reads, filled by the session module as on a live base: the bar is kept out.
struct AccumulationUnderRoleWithParameter : AccumulationUnderRole {
	void Declare(ibValueMetaObjectApplication* root) override {
		AccumulationUnderRole::Declare(root);
		ibValueMetaObject* const parameter = cfg->CreateMetaObject(g_metaSessionParameterCLSID, root, false);
		ASSERT_NE(parameter, nullptr);
		parameter->SetName(wxT("KeptOut"));   // a string, as a parameter is declared
		const_cast<ibValueMetaObjectManagerModule*>(root->GetSessionModule())->SetModuleText(
			wxT("Procedure SetSessionParameters()\n")
			wxT("{\n")
			wxT("\tSessionParameters.KeptOut = \"bar\";\n")
			wxT("}\n"));
	}
};

} // namespace

TEST_F(AcceptanceAccumulation, TheBalanceAtMidnightLeavesOutTheDayThatStarts)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["balances"]) {
		if (question["road"] == "bare")
			continue;
		ExpectBalance(question);
	}
}

// A balance at a bare date is what stood before it (Max, 2026-12-30: ibReadBalanceBound).
TEST_F(AcceptanceAccumulation, ABareDateIsTheBalanceBeforeThatPoint)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["balances"]) {
		if (question["road"] != "bare")
			continue;
		const ibNumber got = BalanceOf(question);
		const ibNumber want(AsWx(question["qty"]));
		EXPECT_EQ(0, got.Compare(want)) << "got " << got.ToString() << ", the accountant wants " << want.ToString();
	}
}

TEST_F(AcceptanceAccumulation, TurnoversRunFromMidnightUpToTheNext)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["turnovers"]) {
		const ibValue from = Position(At(question["from"]), "including");
		const ibValue to = Position(At(question["to"]), "excluding");
		const auto view = std::make_shared<ibTurnoverQueryable>(reg, from, to);
		std::shared_ptr<const ibBackendQueryColumn> receiptCol = MustColumn(view, wxT("QuantityReceipt"));
		std::shared_ptr<const ibBackendQueryColumn> expenseCol = MustColumn(view, wxT("QuantityExpense"));
		const ibString wh = AsWx(question["wh"]);
		const ibString itemCode = AsWx(question["item"]);
		ExpectNear(FigureOf(view, receiptCol, wh, itemCode), AsWx(question["receipt"]), wh + wxT(" receipt"));
		ExpectNear(FigureOf(view, expenseCol, wh, itemCode), AsWx(question["expense"]), wh + wxT(" expense"));
	}
}

TEST_F(AcceptanceAccumulation, BalanceAndTurnoversIsTheOpeningPlusTheMonth)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["balance_and_turnovers"]) {
		// A period that opens on a posted movement is the start-point case below.
		if (question["from"] != "2026-03-01 00:00:00")
			continue;
		ExpectBalanceAndTurnovers(question);
	}
}

// ⭐ A REGISTER'S READINGS ARE MEMBERS OF ITS SOURCE — `Data.AccumulationRegisters.Stock.Balance` whole, and
// `.Turnovers(Begin, End)` with the arguments a query gives them: found when the source is made, among the sources
// whose owner it is, and each a source of its own.
TEST_F(AcceptanceAccumulation, ARegistersReadingsAreMembersOfItsSource)
{
	if (!ready) return;
	const ibValuePtr<ibValueQueryable> stock(new ibValueQueryable(reg->GetQueryable(), wxT("AccumulationRegisters.Stock")));
	for (const ibString& reading : { ibString(wxT("Balance")), ibString(wxT("Turnovers")), ibString(wxT("BalanceAndTurnovers")) }) {
		EXPECT_NE(stock->FindProp(reading), ibNOT_FOUND) << reading << " is read whole";
		EXPECT_NE(stock->FindMethod(reading), ibNOT_FOUND) << reading << " takes its arguments";
	}

	ibValue balance;
	ASSERT_TRUE(stock->GetPropVal(stock->FindProp(wxT("Balance")), balance));
	ibValueQueryable* read = nullptr;
	ASSERT_TRUE(balance.ConvertToValue(read));
	ASSERT_NE(read, nullptr);
	EXPECT_EQ(read->GetSourceName(), ibString(wxT("AccumulationRegisters.Stock.Balance")));
	EXPECT_NE(read->GetQueryable(), nullptr);
	EXPECT_EQ(read->FindProp(wxT("Balance")), ibNOT_FOUND) << "a reading has no readings of its own";
}

// Disabled for the same known gap: the opening still includes the point the period starts on.
TEST_F(AcceptanceAccumulation, DISABLED_TheOpeningLeavesOutThePointThePeriodStartsOn)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["balance_and_turnovers"]) {
		if (question["from"] == "2026-03-01 00:00:00")
			continue;
		const ibValue from = Position(At(question["from"]), "excluding");
		const ibValue to = Position(At(question["to"]), "excluding");
		const auto view = std::make_shared<ibBalanceAndTurnoverQueryable>(reg, from, to);
		const ibString wh = AsWx(question["wh"]);
		const ibString itemCode = AsWx(question["item"]);
		const ibNumber opening = FigureOf(view, MustColumn(view, wxT("QuantityOpeningBalance")), wh, itemCode);
		const ibNumber receipt = FigureOf(view, MustColumn(view, wxT("QuantityReceipt")), wh, itemCode);
		const ibNumber wantOpening(AsWx(question["opening"]));
		const ibNumber wantReceipt(AsWx(question["receipt"]));
		EXPECT_EQ(0, opening.Compare(wantOpening)) << "opening got " << opening.ToString()
			<< ", the accountant wants " << wantOpening.ToString();
		EXPECT_EQ(0, receipt.Compare(wantReceipt)) << "receipt got " << receipt.ToString()
			<< ", the accountant wants " << wantReceipt.ToString();
		ExpectBalanceAndTurnovers(question);
	}
}

TEST_F(AcceptanceAccumulation, DayAndMonthReadingsSpanMarchIntoApril)
{
	if (!ready) return;
	PostOpening();
	for (const auto& question : fixture["periods"]) {
		ibRegFold fold;
		fold.m_kind = ibRegGranularity::Calendar;
		fold.m_unit = question["unit"] == "day" ? ibTotalsPeriod::Day : ibTotalsPeriod::Month;
		const ibValue from = Position(At(question["from"]), "including");
		const ibValue to = Position(At(question["to"]), "excluding");
		const auto view = std::make_shared<ibTurnoverQueryable>(reg, from, to, nullptr, fold);
		std::shared_ptr<const ibBackendQueryColumn> receiptCol = MustColumn(view, wxT("QuantityReceipt"));
		std::shared_ptr<const ibBackendQueryColumn> expenseCol = MustColumn(view, wxT("QuantityExpense"));
		std::shared_ptr<const ibBackendQueryColumn> whCol = MustColumn(view, wxT("Warehouse"));
		std::shared_ptr<const ibBackendQueryColumn> itemCol = MustColumn(view, wxT("Item"));
		ASSERT_NE(receiptCol, nullptr);
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(view);
		q.Select(receiptCol, wxT("in"));
		q.Select(expenseCol, wxT("out"));
		if (whCol != nullptr) q.Select(whCol, wxT("wh"));
		if (itemCol != nullptr) q.Select(itemCol, wxT("item"));
		ibNumber receipt;
		ibNumber expense;
		int rows = 0;
		ibDataQueryResult got = q.Execute(ibReadPageRequest{});
		while (got.Next()) {
			if (whCol != nullptr && got.GetValue(whCol).GetString() != AsWx(question["wh"]))
				continue;
			if (itemCol != nullptr && got.GetValue(itemCol).GetString() != AsWx(question["item"]))
				continue;
			receipt = receipt + got.GetValue(receiptCol).GetNumber();
			expense = expense + got.GetValue(expenseCol).GetNumber();
			++rows;
		}
		const ibString unit = ibString::FromUTF8(question["unit"].get<std::string>());
		EXPECT_EQ(question["rows"].get<int>(), rows) << unit;
		ExpectNear(receipt, AsWx(question["receipt"]), unit + wxT(" receipt"));
		ExpectNear(expense, AsWx(question["expense"]), unit + wxT(" expense"));
	}
}

// ⭐ BY THE RECORDER THE SERVER ANSWERS WHAT THE RAM ROAD ANSWERS (#646). The turnovers and the balance-and-turnovers
// by Recorder or Record were computed in memory only; they now stand on the totals — a row per movement, each opening
// where the one before it closed, a key carried in and untouched at the interval's beginning — and the RAM road, which
// reads the movements themselves, is their oracle. From the 1st, with the line out of force inside the interval (it
// moved nothing on either road — the RAM one counted it, ibRegWhereActive), and from the 2nd, so what the 1st left is
// carried in.
TEST_F(AcceptanceAccumulation, ByTheRecorderTheServerAnswersAsTheRamRoad)
{
	if (!ready) return;
	PostOpening();
	const ibValue to(ibDateTime(2026, 4, 30, 23, 59, 59));

	// A row: its key as text, its figures as numbers. The two roads answer in orders of their own, so each list is
	// sorted before they are compared.
	struct Row {
		ibString key;
		std::vector<ibNumber> figures;
	};
	const auto sorted = [](std::vector<Row> rows) {
		std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
			if (a.key != b.key)
				return a.key < b.key;
			for (size_t i = 0; i < a.figures.size() && i < b.figures.size(); ++i)
				if (const int c = a.figures[i].Compare(b.figures[i]); c != 0)
					return c < 0;
			return false;
		});
		return rows;
	};
	const auto served = [&](const std::shared_ptr<const ibBackendQueryable>& view, const std::vector<ibString>& keys,
		const std::vector<ibString>& figures) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols, figureCols;
		for (const ibString& name : keys)
			keyCols.push_back(MustColumn(view, name));
		for (const ibString& name : figures)
			figureCols.push_back(MustColumn(view, name));
		ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
		q.From(view);
		unsigned n = 0;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : keyCols)
			if (column != nullptr) q.Select(column, ibString::Format(wxT("k%u"), n++));
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : figureCols)
			if (column != nullptr) q.Select(column, ibString::Format(wxT("f%u"), n++));
		std::vector<Row> rows;
		ibDataQueryResult got = q.Execute(ibReadPageRequest{});
		while (got.Next()) {
			Row row;
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : keyCols)
				row.key << (column != nullptr ? got.GetValue(column).GetString() : ibString()) << wxT("|");
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : figureCols)
				row.figures.push_back(column != nullptr ? got.GetValue(column).GetNumber() : ibNumber());
			rows.push_back(std::move(row));
		}
		return sorted(std::move(rows));
	};
	const auto computed = [&](const ibQueryRamTable& table, const std::vector<ibString>& keys, const std::vector<ibString>& figures) {
		std::vector<Row> rows;
		for (long r = 0; r < table.RowCount(); ++r) {
			Row row;
			for (const ibString& name : keys)
				row.key << table.GetCell(r, table.ColumnIdByName(name)).GetString() << wxT("|");
			for (const ibString& name : figures)
				row.figures.push_back(table.GetCell(r, table.ColumnIdByName(name)).GetNumber());
			rows.push_back(std::move(row));
		}
		return sorted(std::move(rows));
	};
	const auto expectSame = [](const std::vector<Row>& server, const std::vector<Row>& ram, const ibString& what) {
		ASSERT_EQ(server.size(), ram.size()) << what;
		for (size_t i = 0; i < server.size(); ++i) {
			EXPECT_EQ(server[i].key, ram[i].key) << what << " row " << i;
			for (size_t f = 0; f < server[i].figures.size() && f < ram[i].figures.size(); ++f)
				EXPECT_EQ(0, server[i].figures[f].Compare(ram[i].figures[f]))
					<< what << " " << server[i].key << " figure " << f << ": server " << server[i].figures[f].ToString()
					<< ", RAM " << ram[i].figures[f].ToString();
		}
	};

	for (const ibValue& from : { ibValue(ibDateTime(2026, 3, 1)), ibValue(ibDateTime(2026, 3, 2)) })
	for (const ibRegGranularity kind : { ibRegGranularity::Recorder, ibRegGranularity::Record }) {
		ibRegFold fold;
		fold.m_kind = kind;
		std::vector<ibString> keys = { wxT("Warehouse"), wxT("Item"), reg->GetRegisterPeriod()->GetName() };
		if (fold.HasLineNumber())
			keys.push_back(reg->GetRegisterLineNumber()->GetName());
		const ibString what = (kind == ibRegGranularity::Record ? ibString(wxT("Record")) : ibString(wxT("Recorder")))
			+ wxT(" from ") + from.GetString();

		const auto turnovers = std::make_shared<ibTurnoverQueryable>(reg, from, to, nullptr, fold);
		if (!turnovers->CanReadOnServer())
			GTEST_SKIP() << "no totals on this driver - both roads are the RAM one";
		const std::vector<ibString> moved = { wxT("QuantityReceipt"), wxT("QuantityExpense"), wxT("QuantityTurnover") };
		// The RAM road through the reading's own door (ComputeRows) — the register's Compute* are not exported.
		expectSame(served(turnovers, keys, moved), computed(turnovers->ComputeRows({}), keys, moved),
			what + wxT(" turnovers"));

		const auto both = std::make_shared<ibBalanceAndTurnoverQueryable>(reg, from, to, fold);
		const std::vector<ibString> run = { wxT("QuantityOpeningBalance"), wxT("QuantityReceipt"), wxT("QuantityExpense"),
			wxT("QuantityClosingBalance") };
		expectSame(served(both, keys, run), computed(both->ComputeRows({}), keys, run),
			what + wxT(" balance and turnovers"));
	}
}

// ⭐ A LADDER OF TOTALS IS FOLDED BY THE SERVER AS IN MEMORY (2026-11-05). SQLite has no ROLLUP, so two levels read
// every movement into memory to make their headings; one GROUP BY over both levels' fields now returns the items under
// each warehouse, and the warehouses and the grand total add up from them. Ordered by the figure, each level stands in
// the order the rows read by it meet its groups — by the largest movement under each, the largest first: the kitchen
// before the bar, which the alphabet would not put there. The oracle is the movements read plainly and added up here;
// the road is what came back (queryRoad.h) — the items under each warehouse, where memory reads every movement.
TEST_F(AcceptanceAccumulation, ALadderOfTotalsIsFoldedByTheServerAsInMemory)
{
	if (!ready) return;
	PostOpening();
	const std::shared_ptr<const ibBackendQueryColumn> whCol   = warehouse->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> itemCol = item->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> qtyCol  = reg->GetResourceArrayObject().front()->GetQueryColumn();

	struct Figures { ibNumber sum; ibNumber largest; bool seen = false; };
	std::map<ibString, Figures> byWarehouse;
	std::map<std::pair<ibString, ibString>, Figures> byItem;
	ibNumber total;
	size_t movements = 0;
	{
		ibDataQueryBuilder rows(ibConnectionPool::ThreadHolder());
		rows.From(reg->GetQueryable());
		rows.Select(whCol, wxT("wh"));
		rows.Select(itemCol, wxT("item"));
		rows.Select(qtyCol, wxT("qty"));
		const auto add = [](Figures& figures, const ibNumber& qty) {
			figures.sum = figures.sum + qty;
			if (!figures.seen || qty.Compare(figures.largest) > 0)
				figures.largest = qty;
			figures.seen = true;
		};
		ibDataQueryResult read = rows.Execute(ibReadPageRequest{});
		while (read.Next()) {
			const ibString wh = read.GetValue(whCol).GetString();
			const ibNumber qty = read.GetValue(qtyCol).GetNumber();
			add(byWarehouse[wh], qty);
			add(byItem[{ wh, read.GetValue(itemCol).GetString() }], qty);
			total = total + qty;
			++movements;
		}
	}
	ASSERT_GT(byItem.size(), byWarehouse.size()) << "a warehouse holds several items";
	ASSERT_LT(byItem.size(), movements) << "an item moved more than once";

	ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
	q.From(reg->GetQueryable());
	q.TotalBy(whCol, ibDimensionKind::Elements);
	q.TotalBy(itemCol, ibDimensionKind::Elements);
	q.Totals().Sum(qtyCol, wxT("Qty"));   // named, as the lowering names it: the server's answer is read back by the name
	q.OrderBy(qtyCol, /*ascending*/ false);
	ibSelectorTree tree;
	const SentToDatabase sent = MeasureSent([&] { tree = q.SelectTotals(); });
	EXPECT_EQ(sent.m_rows, byItem.size()) << "the server's GROUP BY answers the items under each warehouse, not the "
		"movements\n" << sent;

	const ibSelectorTree::Node& root = tree.Root();
	EXPECT_EQ(0, root.m_values.at(qtyCol->GetColumnId()).GetNumber().Compare(total)) << "the grand total";
	ASSERT_EQ(root.m_children.size(), byWarehouse.size());
	const ibNumber* whBefore = nullptr;
	for (const std::unique_ptr<ibSelectorTree::Node>& w : root.m_children) {
		const ibString wh = w->m_values.at(whCol->GetColumnId()).GetString();
		const auto at = byWarehouse.find(wh);
		ASSERT_NE(at, byWarehouse.end()) << wh;
		EXPECT_EQ(0, w->m_values.at(qtyCol->GetColumnId()).GetNumber().Compare(at->second.sum)) << wh;
		if (whBefore != nullptr)
			EXPECT_LE(at->second.largest.Compare(*whBefore), 0) << wh << " stands after a warehouse whose largest movement is smaller";
		whBefore = &at->second.largest;
		EXPECT_TRUE(w->m_hasChildren) << wh;

		size_t items = 0;
		const ibNumber* itemBefore = nullptr;
		for (const std::unique_ptr<ibSelectorTree::Node>& i : w->m_children) {
			const ibString code = i->m_values.at(itemCol->GetColumnId()).GetString();
			const auto found = byItem.find({ wh, code });
			ASSERT_NE(found, byItem.end()) << wh << "/" << code;
			EXPECT_EQ(0, i->m_values.at(qtyCol->GetColumnId()).GetNumber().Compare(found->second.sum)) << wh << "/" << code;
			if (itemBefore != nullptr)
				EXPECT_LE(found->second.largest.Compare(*itemBefore), 0) << wh << "/" << code << " stands after a smaller one";
			itemBefore = &found->second.largest;
			++items;
		}
		EXPECT_EQ(items, static_cast<size_t>(std::count_if(byItem.begin(), byItem.end(),
			[&](const auto& kv) { return kv.first.first == wh; }))) << wh;
	}
	EXPECT_EQ(root.m_children.front()->m_values.at(whCol->GetColumnId()).GetString(), ibString(wxT("kitchen")))
		<< "the kitchen moved the most at once";
}

// ⭐ A VALUE SPELLED TWO WAYS IS ONE HEADING ON THE SERVER, AS IN MEMORY (2026-11-18). A level is grouped by its fields
// and read back as values; the headings above the bottom were keyed by what they read, the bottom by the group the
// statement returned — so a list drilling one level at a time, where the level asked is the bottom, showed two
// headings for one value while a report over the same rows printed one. Two movements are given the spelling a
// restructuring used to leave (the tag cleared, the reference it held still beside it): both read as the empty
// recorder, and the statement returns them as two groups.
TEST_F(AcceptanceAccumulation, AValueSpelledTwoWaysIsOneHeadingOnTheServer)
{
	if (!ready) return;
	PostOpening();
	const std::shared_ptr<const ibBackendQueryColumn> recCol = reg->GetRegisterRecorder()->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> qtyCol = reg->GetResourceArrayObject().front()->GetQueryColumn();
	ibString tagField, keyField;
	for (const ibColumnSlot& slot : DescribeColumnLayout(*recCol)) {
		if (slot.m_role == ibColumnRole::Discriminator) tagField = slot.m_name;
		if (slot.m_role == ibColumnRole::ReferenceId)   keyField = slot.m_name;
	}
	ASSERT_FALSE(tagField.IsEmpty());
	ASSERT_FALSE(keyField.IsEmpty());
	ASSERT_GE(db->RunQuery(wxT("UPDATE %s SET %s = 0 WHERE rowid IN (SELECT MIN(rowid) FROM %s GROUP BY %s LIMIT 2)"),
		movementsTable, tagField, movementsTable, keyField), 0);
	if (db->IsActiveTransaction())
		db->Commit();

	// The oracle: the movements read plainly, added up by the recorder each reads as.
	std::unordered_map<ibValue, ibNumber, ibValueHash, ibValueEqual> byRecorder;
	{
		ibDataQueryBuilder rows(ibConnectionPool::ThreadHolder());
		rows.From(reg->GetQueryable());
		rows.Select(recCol, wxT("rec"));
		rows.Select(qtyCol, wxT("qty"));
		ibDataQueryResult read = rows.Execute(ibReadPageRequest{});
		while (read.Next()) {
			ibNumber& sum = byRecorder[read.GetValue(recCol)];
			sum = sum + read.GetValue(qtyCol).GetNumber();
		}
	}
	ASSERT_EQ(std::count_if(byRecorder.begin(), byRecorder.end(), [](const auto& kv) { return kv.first.IsEmpty(); }), 1)
		<< "both movements read as the empty recorder";

	ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
	q.From(reg->GetQueryable());
	q.TotalBy(recCol, ibDimensionKind::Elements);
	q.Totals().Sum(qtyCol, wxT("Qty"));
	ibSelectorTree tree;
	const SentToDatabase sent = MeasureSent([&] { tree = q.SelectTotals(); });
	EXPECT_EQ(sent.m_rows, byRecorder.size() + 1) << "the server's GROUP BY returns the two spellings apart\n" << sent;

	const ibSelectorTree::Node& root = tree.Root();
	ASSERT_EQ(root.m_children.size(), byRecorder.size()) << "one heading a value";
	for (const std::unique_ptr<ibSelectorTree::Node>& r : root.m_children) {
		const auto at = byRecorder.find(r->m_values.at(recCol->GetColumnId()));
		ASSERT_NE(at, byRecorder.end());
		EXPECT_EQ(0, r->m_values.at(qtyCol->GetColumnId()).GetNumber().Compare(at->second)) << "a heading adds up its spellings";
	}
}

// ⭐ A FIGURE OVER A PROJECTION IS FOLDED BY THE SERVER TOO (2026-11-05). A second fold over one column, a computed
// field: the lowering projects each and folds it through a handle named by the projection. The ladder aggregated that
// name over the bare source, and Firebird answered "Column unknown"; the source is now read with the projection beside
// its row. Twice the quantity, at every heading, is twice the quantity's figure.
TEST_F(AcceptanceAccumulation, AFigureOverAProjectionIsFoldedByTheServer)
{
	if (!ready) return;
	PostOpening();
	const std::shared_ptr<const ibBackendQueryColumn> whCol   = warehouse->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> itemCol = item->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> qtyCol  = reg->GetResourceArrayObject().front()->GetQueryColumn();
	const auto twice = std::make_shared<const ProjectionHandle>(wxT("Twice"), 1);

	ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
	q.From(reg->GetQueryable());
	q.SelectExpr(ibQueryColumnExpr::Arith(ibQueryColumnArithOp::Mul, ibQueryColumnExpr::Col(qtyCol),
	                                      ibQueryColumnExpr::Const(ibValue(ibNumber(2)))), wxT("Twice"));
	q.TotalBy(whCol, ibDimensionKind::Elements);
	q.TotalBy(itemCol, ibDimensionKind::Elements);
	q.Totals().Sum(qtyCol, wxT("Qty"));
	q.Totals().Sum(twice, wxT("TwiceQty"));
	ibSelectorTree tree;
	const SentToDatabase sent = MeasureSent([&] { tree = q.SelectTotals(); });
	EXPECT_LT(sent.m_rows, posted.size()) << "a figure over a projection of the source's row is the server's: its groups "
		"came back, not the movements\n" << sent;

	size_t headings = 0;
	const std::function<void(const ibSelectorTree::Node&)> check = [&](const ibSelectorTree::Node& node) {
		const ibNumber qty = node.m_values.at(qtyCol->GetColumnId()).GetNumber();
		EXPECT_EQ(0, node.m_values.at(twice->GetColumnId()).GetNumber().Compare(qty * ibNumber(2))) << "level " << node.m_level;
		++headings;
		for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children)
			check(*child);
	};
	check(tree.Root());
	EXPECT_NE(0, tree.Root().m_values.at(qtyCol->GetColumnId()).GetNumber().Compare(ibNumber(0))) << "the movements were read";
	EXPECT_GT(headings, 3u) << "the grand total, the warehouses and their items";
}

TEST_F(AcceptanceAccumulation, RepostingAndUnpostingChangeTheBalance)
{
	if (!ready) return;
	PostOpening();
	ApplyRepostAndUnpost();
}

// #409 — the manager's Balance takes what the reading is cut to: a comma list of dimensions and one of resources,
// either one folding the rows to those dimensions and adding up those resources. A resource's column is the
// resource's own name, as the value table a script gets back is read: `Total("Quantity")`.
TEST_F(AcceptanceAccumulation, TheManagersBalanceIsCutToTheDimensionsAndResourcesItIsGiven)
{
	if (!ready) return;
	PostOpening();
	// The manager reads through the session's connection, as a script does (ibRequireOpenBase) — a session held as
	// the registry holds one: bound off the stack, it was no session at all ("ses_query: no active session").
	const auto session = std::make_shared<ibSession>(wxT("balance-cut"), ibSessionKind::Service);
	ibSessionScope bound(session.get());
	const ibValue after(ibDateTime(2027, 1, 1, 0, 0, 0));   // past every movement of the fixture

	// Balance as a script calls it: the manager the register hands out, its method by name — the manager's class is
	// not exported, and a call of its own member does not link on Windows (InformationRegisterGet asks the same way).
	const ibValueMetaObjectGenericData& data = *reg;
	const ibValuePtr<ibValueManagerDataObject> manager = data.CreateManagerDataObjectValue();
	const auto balance = [&manager](std::vector<ibValue> args) {
		std::vector<ibValue*> params;
		for (ibValue& arg : args)
			params.push_back(&arg);
		ibValue answer;
		EXPECT_TRUE(manager->CallAsFunc(manager->FindMethod(wxT("Balance")), answer, params.data(), static_cast<long>(params.size())));
		return answer;
	};

	// the table lives in the answer: held by the caller, not read out of a temporary that dies with the line.
	// ⚠ Its pointer is not a const local: MSVC 2022 (Debug x64) took `T* const t = tableOf(answer)` for a constant -
	// the lambda is implicitly constexpr and its evaluation starts from nullptr - and passed a literal 0 to every later
	// use of t, while the stack held the table and the ASSERT on it passed (cdb, 2026-11-10: `xor edx,edx` at
	// hasColumn's call). GCC and Clang read the variable.
	const auto tableOf = [](const ibValue& value) {
		ibValueModelTable* table = nullptr;
		EXPECT_TRUE(value.ConvertToValue(table) && table != nullptr);
		return table;
	};
	const auto hasColumn = [](ibValueModelTable* table, const ibString& name) {
		return table->GetColumnCollection()->GetColumnByName(name) != nullptr;
	};

	{
		const ibValue answer = balance({ after });
		ibValueModelTable* all = tableOf(answer);
		ASSERT_NE(all, nullptr);
		EXPECT_TRUE(hasColumn(all, wxT("Quantity"))) << "the resource's own name";
		EXPECT_FALSE(hasColumn(all, wxT("QuantityBalance")));
		EXPECT_TRUE(hasColumn(all, wxT("Warehouse")));
		EXPECT_TRUE(hasColumn(all, wxT("Item")));
		ExpectNear(all->TotalOf(wxT("Quantity")).GetNumber(), wxT("130.18"), wxT("every line"));
	}
	{
		// No dimension: one line, the whole balance.
		const ibValue answer = balance({ after, ibValue(), ibValue(ibString()), ibValue(ibString(wxT("Quantity"))) });
		ibValueModelTable* total = tableOf(answer);
		ASSERT_NE(total, nullptr);
		EXPECT_EQ(total->GetRowCount(), 1);
		EXPECT_FALSE(hasColumn(total, wxT("Warehouse")));
		ExpectNear(total->TotalOf(wxT("Quantity")).GetNumber(), wxT("130.18"), wxT("the whole balance"));
	}
	{
		// By warehouse, every resource (left out).
		const ibValue answer = balance({ after, ibValue(), ibValue(ibString(wxT("warehouse"))) });
		ibValueModelTable* byWarehouse = tableOf(answer);
		ASSERT_NE(byWarehouse, nullptr);
		EXPECT_EQ(byWarehouse->GetRowCount(), 2) << "kitchen and bar";
		EXPECT_TRUE(hasColumn(byWarehouse, wxT("Warehouse"))) << "named as declared, whatever the case it was asked in";
		EXPECT_FALSE(hasColumn(byWarehouse, wxT("Item")));
		ExpectNear(byWarehouse->TotalOf(wxT("Quantity")).GetNumber(), wxT("130.18"), wxT("by warehouse"));
	}

	EXPECT_THROW(balance({ after, ibValue(), ibValue(ibString(wxT("Shelf"))) }), ibBackendRuntimeException)
		<< "a name that is not a dimension refuses";
	EXPECT_THROW(balance({ after, ibValue(), ibValue(), ibValue(ibString(wxT("Weight"))) }), ibBackendRuntimeException)
		<< "nor a resource";
}

// A LOCK'S KEYS (docs/private/record-locks.md, stage 7): the values its WHERE ties, held by the register's provider in
// its namespace — the one a record set's write and an object's own lock use (GetDocPath). Another holder is refused the
// item the LOCK names, not another, and gets it once the LOCK's holder lets go. A file base's open transaction IS its
// lock (SQLite: one writer at a time), so there the provider holds the keys by it and the lock table sees none. With no
// transaction open the LOCK is held while its query runs, in the lock table, written on a connection of its own beside
// the session's (a pool of 4), and let go when the query ends (Max, 2026-12-17: no UNLOCK, no manager holding it).
//
// A query still RUNNING is a composer's: its run keeps its query's locks until it ends (PreparePackage, ForgetLocks) —
// the one place a test looks at them held outside a transaction.
static void LockWhileRunning(const ibQueryPackage& package, const std::map<ibString, ibValue>& params,
	ibQueryTempDataStore& running)
{
	std::map<ibString, std::shared_ptr<const ibBackendQueryable>> sources;
	ibQueryLowering::PreparePackage(package, params, running, sources);
}

TEST_F(AcceptanceAccumulation, ALockHoldsTheValuesItsWhereTiesUntilItsHolderLetsGo)
{
	if (!ready) return;
	ibLockManager* const locks = ibApplicationInstance::GetLockManager();
	ASSERT_NE(locks, nullptr);

	const auto session = std::make_shared<ibSession>(ibT("lock-keys"), ibSessionKind::Service);
	ibSessionScope bound(session.get());
	const ibSourceMetaDataScope application(cfg.get());

	ibSingleLockHolder other(ibT("another session"));
	const auto itemKey = [this](const ibString& value) {
		ibLockItem key = ibLockItem::ForNamespace(reg->GetDocPath());
		key.keyFields.emplace_back(ibT("Item"), ibValue(value));
		return std::vector<ibLockItem>{ key };
	};

	const ibQueryPackage package = ibQueryParser().ParsePackage(ibT("LOCK FROM AccumulationRegister.Stock WHERE Item = &Item"));
	const std::map<ibString, ibValue> nails = { { ibT("Item"), ibValue(ibString(ibT("Nails"))) } };

	// The session's transaction, as a script's BeginTransaction opens it: the provider keeps the LOCK for it.
	ses_query->BeginTransaction();
	ibQueryLowering::ExecutePackage(package, nails);
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other)) << "the file base's transaction is the lock";
	ses_query->RollBack();

	// No transaction: held while its query runs — refused no longer — and let go when it ends, a manager handed or not.
	ibQueryLowering::ExecutePackage(package, nails);
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other)) << "its query has ended";
	ibQueryTempDataStore manager;
	ibQueryLowering::ExecutePackage(package, nails, &manager);
	EXPECT_TRUE(manager.Empty()) << "a manager keeps tables, never a lock";
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other)) << "nor does it hold one past the query";

	ibQueryTempDataStore running;
	LockWhileRunning(package, nails, running);
	EXPECT_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other), ibBackendLockException) << "the item the LOCK ties";
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Screws")), {}, &other)) << "another item";
	running.ForgetLocks();
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other)) << "the run's end let it go";
}

// ANY CONDITION, AS A QUERY'S (Max, 2026-11-26): what no key holds — a comparison, OR, LIKE — narrows nothing and is
// taken all the same; the item its equality ties is held, whatever the rest says, and the answer counts that one key.
// A field misspelt where no key reads it is refused, as a query refuses it, not passed over in silence.
TEST_F(AcceptanceAccumulation, ALockTakesAnyConditionAndKeysItsEqualities)
{
	if (!ready) return;
	ibLockManager* const locks = ibApplicationInstance::GetLockManager();
	ASSERT_NE(locks, nullptr);

	const auto session = std::make_shared<ibSession>(ibT("lock-any"), ibSessionKind::Service);
	ibSessionScope bound(session.get());
	const ibSourceMetaDataScope application(cfg.get());

	ibSingleLockHolder other(ibT("another session"));
	const auto itemKey = [this](const ibString& value) {
		ibLockItem key = ibLockItem::ForNamespace(reg->GetDocPath());
		key.keyFields.emplace_back(ibT("Item"), ibValue(value));
		return std::vector<ibLockItem>{ key };
	};
	const std::map<ibString, ibValue> nails = {
		{ ibT("Item"), ibValue(ibString(ibT("Nails"))) },
		{ ibT("Kitchen"), ibValue(ibString(ibT("Kitchen"))) },
	};

	const ibQueryPackage package = ibQueryParser().ParsePackage(ibT("LOCK FROM AccumulationRegister.Stock WHERE Item = &Item "
		"AND Quantity > 0 AND (Warehouse = &Kitchen OR Warehouse LIKE \"B%\")"));
	const std::vector<ibQueryLowering::ibQueryPackageResult> answers = ibQueryLowering::ExecutePackage(package, nails);
	ASSERT_EQ(answers.size(), 1u);
	ASSERT_NE(answers.front().m_result, nullptr);
	ASSERT_TRUE(answers.front().m_result->Next());
	EXPECT_EQ(answers.front().m_result->GetColumn(ibT("Count")).GetNumber().ToInt(), 1) << "one key: the item";

	ibQueryTempDataStore running;
	LockWhileRunning(package, nails, running);
	EXPECT_THROW(locks->Acquire(itemKey(ibT("Nails")), {}, &other), ibBackendLockException) << "the item its equality ties";
	EXPECT_NO_THROW(locks->Acquire(itemKey(ibT("Screws")), {}, &other)) << "another item";
	running.ForgetLocks();

	EXPECT_ANY_THROW(ibQueryLowering::ExecutePackage(
		ibQueryParser().ParsePackage(ibT("LOCK FROM AccumulationRegister.Stock WHERE Item = &Item AND Quantiti > 0")),
		nails)) << "a name no key reads is refused, as a query refuses it";
}

// ⭐ A RANGE KEYS ITS FIELD (2026-11-27, Max: "if I do not want BETWEEN, just greater or equal"): two conditions on
// `Period` meet into one key, a writer of a period in it is refused, one outside it is not — `<` leaves its bound out.
TEST_F(AcceptanceAccumulation, ALockOfARangeHoldsThePeriodsInIt)
{
	if (!ready) return;
	ibLockManager* const locks = ibApplicationInstance::GetLockManager();
	ASSERT_NE(locks, nullptr);

	const auto session = std::make_shared<ibSession>(ibT("lock-range"), ibSessionKind::Service);
	ibSessionScope bound(session.get());
	const ibSourceMetaDataScope application(cfg.get());

	ibSingleLockHolder other(ibT("another session"));
	const auto writeKey = [this](const ibDateTime& period) {   // a writer's key: every field it writes
		ibLockItem key = ibLockItem::ForNamespace(reg->GetDocPath());
		key.keyFields.emplace_back(reg->GetRegisterPeriod()->GetName(), ibValue(period));
		key.keyFields.emplace_back(ibT("Item"), ibValue(ibString(ibT("Nails"))));
		return std::vector<ibLockItem>{ key };
	};
	const std::map<ibString, ibValue> january = {
		{ ibT("From"), ibValue(ibDateTime(2026, 1, 1)) },
		{ ibT("To"),   ibValue(ibDateTime(2026, 2, 1)) },
	};

	const ibQueryPackage package =
		ibQueryParser().ParsePackage(ibT("LOCK FROM AccumulationRegister.Stock WHERE Period >= &From AND Period < &To"));
	const std::vector<ibQueryLowering::ibQueryPackageResult> answers = ibQueryLowering::ExecutePackage(package, january);
	ASSERT_EQ(answers.size(), 1u);
	ASSERT_NE(answers.front().m_result, nullptr);
	ASSERT_TRUE(answers.front().m_result->Next());
	EXPECT_EQ(answers.front().m_result->GetColumn(ibT("Count")).GetNumber().ToInt(), 1) << "one key: the month";

	ibQueryTempDataStore running;
	LockWhileRunning(package, january, running);
	EXPECT_THROW(locks->Acquire(writeKey(ibDateTime(2026, 1, 15, 10, 0, 0)), {}, &other), ibBackendLockException)
		<< "a period in it";
	EXPECT_THROW(locks->Acquire(writeKey(ibDateTime(2026, 1, 31, 23, 59, 59, 999)), {}, &other), ibBackendLockException)
		<< "its last millisecond";
	EXPECT_NO_THROW(locks->Acquire(writeKey(ibDateTime(2026, 2, 1)), {}, &other)) << "the bound `<` leaves out";
	EXPECT_NO_THROW(locks->Acquire(writeKey(ibDateTime(2025, 12, 31, 23, 59, 59)), {}, &other)) << "before it";
	running.ForgetLocks();
}

// A RECORD SET'S `LockForUpdate` IS ITS OWN PROPERTY, read back as it was set (stage 12): appended with no data of its
// own, its row answered no place, and `rs.LockForUpdate = True` went nowhere — the read held the set shared, and a
// second session read alongside it (found live 2026-11-26).
TEST_F(AcceptanceAccumulation, ARecordSetsLockForUpdateIsReadBackAsItWasSet)
{
	if (!ready) return;
	const ibValuePtr<ibValueRecordSetObject> set = reg->CreateRecordSetObjectValue(false);
	ASSERT_NE(static_cast<ibValueRecordSetObject*>(set), nullptr);
	const long prop = set->FindProp(ibT("LockForUpdate"));
	ASSERT_NE(prop, ibNOT_FOUND);

	ibValue value;
	ASSERT_TRUE(set->GetPropVal(prop, value));
	EXPECT_FALSE(value.GetBoolean()) << "a set reads shared until it is asked otherwise";
	ASSERT_TRUE(set->SetPropVal(prop, ibValue(true)));
	ASSERT_TRUE(set->GetPropVal(prop, value));
	EXPECT_TRUE(value.GetBoolean()) << "the set holds what it was given";
}

// A BLOCK'S `lock` names its source again, as the package's LOCK (LockByInstructions), and the name resolves in the
// source's own application: a script's block runs with no application in scope. The test above opens one itself, so it
// passed while a block on a live base was refused "unknown metaobject kind" (2026-11-26) — this one opens none.
TEST_F(AcceptanceAccumulation, ABlocksLockFindsItsSourceInTheSourcesApplication)
{
	if (!ready) return;

	const auto session = std::make_shared<ibSession>(ibT("block-lock"), ibSessionKind::Service);
	ibSessionScope bound(session.get());
	ASSERT_EQ(ibSourceMetaDataScope::Get(), nullptr) << "no application in scope, as a script's block runs";

	const ibValuePtr<ibValueQueryable> stock(new ibValueQueryable(reg->GetQueryable(), ibT("AccumulationRegister.Stock")));
	ses_query->BeginTransaction();
	EXPECT_NO_THROW(stock->LockByInstructions(ibByteCode(), 0, 0, {}, {}, /*shared*/ false, nullptr))
		<< "no where: the table whole, held by the transaction";
	ses_query->RollBack();
}

// A BLOCK'S `where` GOES TO THE BASE WHATEVER FRAME ITS VALUE STANDS IN — the procedure's, the module's, a name of the
// application's. A value from around the procedure was left to the loop without a word: `where r.Kind == Enumerations.Kind.Sale`
// read a register whole (2026-12-29).
TEST_F(AcceptanceAccumulation, ABlocksWhereReadsAValueOfTheModule)
{
	if (!ready) return;
	PostOpening();
	struct StyleGuard {
		const short m_was = ibCompileCode::GetCodeStyle();
		StyleGuard() { ibCompileCode::SetCodeStyle(CODE_CES); }
		~StyleGuard() { ibCompileCode::SetCodeStyle(m_was); }
	} ces;
	const auto session = std::make_shared<ibSession>(ibT("block-where"), ibSessionKind::Service);
	ibSessionScope bound(session.get());

	const ibValuePtr<ibValueQueryable> stock(new ibValueQueryable(reg->GetQueryable(), ibT("AccumulationRegister.Stock")));
	const ibValuePtr<ibValueStructure> limits(new ibValueStructure());
	limits->Insert(ibValue(ibString(ibT("Least"))), ibValue(ibNumber(10)));

	const auto read = [&](const wchar_t* least) {
		ibCompileCode code(ibT("test"), ibT("memory"), false);
		code.AddContextVariable(ibT("Stock"), ibValue(static_cast<ibValue*>(stock)), false);
		code.AddContextVariable(ibT("Limits"), ibValue(static_cast<ibValue*>(limits)), true);   // …its fields are names of the scope
		code.Load(ibString(ibT("var ofModule = 10;\nfunction Read() {\n\tvar own = 10;\n\tvar found = from r in Stock where r.Quantity > "))
			+ least + ibT(" select r.Quantity;\n\treturn found.Count();\n}\nRead();\n"));
		EXPECT_TRUE(code.Compile()) << least;
		return MeasureSent([&] {
			const auto run = std::make_shared<ibProcUnit>();
			ibByteBinder binder = code.CreateBinder();
			run->Execute(code.m_cByteCode, binder);
		});
	};
	const SentToDatabase own = read(L"own"), ofModule = read(L"ofModule"), ofScope = read(L"Least");
	EXPECT_LT(own.m_rows, posted.size()) << "the rows it keeps, not every one\n" << own;
	EXPECT_EQ(ofModule.m_rows, own.m_rows) << ofModule;
	EXPECT_EQ(ofScope.m_rows, own.m_rows) << ofScope;
}

// ⭐ A REGISTER'S READING IS READ UNDER THE REGISTER'S RIGHTS. A balance is the register's rows folded: a role that may
// not read the register may not read its balance. The reading answered no metaobject, so no right was asked of it and
// anyone read it.
TEST_F(AccumulationUnderRole, ABalanceIsRefusedToWhoMayNotReadTheRegister)
{
	if (!ready) return;
	ASSERT_TRUE(reg->SetRight(wxT("Read"), role->GetAppMetaId(), false));
	ASSERT_TRUE(SessionInRole(ibString()));
	ibSessionScope bound(session.get());
	ASSERT_NE(session->GetAccessPolicy(), nullptr) << "a user in a restricting role read under no policy";

	const auto balance = std::make_shared<ibBalanceQueryable>(reg);
	ibDataQueryBuilder q(ibConnectionPool::ThreadHolder());
	q.WithAccessPolicy(session->GetAccessPolicy()).From(balance);
	q.Select(MustColumn(balance, wxT("QuantityBalance")), wxT("q"));
	// …and it is told by the register, as people know it: it was the name of the table in the base.
	ibString said;
	try { (void)q.Execute(ibReadPageRequest{}); }
	catch (const ibBackendAccessException& refused) { said = refused.GetErrorDescription(); }
	EXPECT_NE(said.Find(reg->GetSynonym()), ibNOT_FOUND) << said;
	EXPECT_EQ(said.Find(balance->GetQueryTableName()), ibNOT_FOUND) << said;
}

// …AND UNDER THE ROLE'S RESTRICTION: the handler is asked for the balance as for the register — `Source.Type` is the
// register's record key — and what it folds on a dimension narrows the balance. The bar's flour stayed in it.
TEST_F(AccumulationUnderRole, ARolesRestrictionNarrowsTheBalance)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("{\n")
		wxT("\tif (Source.Type == Type(\"AccumulationRegisterRecordKey.Stock\")) {\n")
		wxT("\t\tSource = Source.Where(Function(x) { Return x.Warehouse != \"bar\"; });\n")
		wxT("\t}\n")
		wxT("\tAllowed = True;\n")
		wxT("}\n")));
	ibSessionScope bound(session.get());

	const std::set<ibString> shown = WarehousesOfTheBalance();
	EXPECT_EQ(shown, std::set<ibString>{ wxT("kitchen") }) << "the balance showed rows the role keeps out";
}

// What a query over the register's reading answers, a row a pair: the item and the figure.
static std::vector<std::pair<ibString, ibNumber>> ItemsOf(ibMetaData* metaData, const ibString& text)
{
	const ibSourceMetaDataScope application(metaData);
	std::vector<std::pair<ibString, ibNumber>> out;
	const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
		ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), {});
	if (answers.empty() || answers.back().m_result == nullptr)
		return out;
	while (answers.back().m_result->Next())
		out.emplace_back(AnswerOf(answers.back(), wxT("Item")).GetString(),
		                 AnswerOf(answers.back(), wxT("Figure")).GetNumber());
	return out;
}

// The balances of the items, as the movements in force say them; `keptOut` — a warehouse left out of them.
static std::map<ibString, ibNumber> BalancesOf(const std::vector<Movement>& posted, const ibString& keptOut = ibString())
{
	std::map<ibString, ibNumber> out;
	for (const Movement& movement : posted) {
		if (!movement.active || movement.wh == keptOut)
			continue;
		const ibNumber quantity(movement.qty);
		out[movement.item] = movement.receipt ? out[movement.item] + quantity : out[movement.item] - quantity;
	}
	return out;
}

static void ExpectARowAnItem(const std::vector<std::pair<ibString, ibNumber>>& rows, std::map<ibString, ibNumber> expected)
{
	std::set<ibString> met;
	for (const auto& [item, figure] : rows) {
		EXPECT_TRUE(met.insert(item).second) << item.ToStdString() << " came back in several rows";
		EXPECT_EQ(0, figure.Compare(expected[item])) << item.ToStdString() << ": got " << figure.ToString()
			<< ", posted " << expected[item].ToString();
	}
	for (const auto& [item, figure] : expected)
		EXPECT_TRUE(met.count(item) != 0 || figure.IsZero()) << item.ToStdString() << " is not in the answer";
}

// ⭐ A DIMENSION THE QUERY DOES NOT NAME SPLITS NO BALANCE (#848). The item alone is asked for: one row an item, whatever
// warehouses it lies in.
TEST_F(AccumulationUnderRole, ADimensionTheQueryDoesNotNameSplitsNoBalance)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n{\n\tAllowed = True;\n}\n")));
	ibSessionScope bound(session.get());

	ExpectARowAnItem(ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure FROM AccumulationRegister.Stock.Balance() AS B")), BalancesOf(posted));
	ExpectARowAnItem(ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityClosingBalance AS Figure FROM AccumulationRegister.Stock.BalanceAndTurnovers() AS B")),
		BalancesOf(posted));

	// …nor does an OUTPUT called as the dimension is: a sort by it sorts the output.
	ExpectARowAnItem(ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure, B.Item AS Warehouse ")
		wxT("FROM AccumulationRegister.Stock.Balance() AS B ORDER BY Warehouse")), BalancesOf(posted));
	ExpectARowAnItem(ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure, B.Item AS Warehouse INTO Kept ")
		wxT("FROM AccumulationRegister.Stock.Balance() AS B INDEX BY Warehouse; ")
		wxT("SELECT K.Item AS Item, K.Figure AS Figure FROM Kept AS K")), BalancesOf(posted));
}

// …BUT A NESTED QUERY'S ROWS ARE ITS OWN: naming the warehouse, it is a row an item and warehouse, whatever its reader
// takes of it.
TEST_F(AccumulationUnderRole, ANestedQueryNamingADimensionKeepsItsRows)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n{\n\tAllowed = True;\n}\n")));
	ibSessionScope bound(session.get());

	const size_t named = ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure, B.Warehouse AS Warehouse ")
		wxT("FROM AccumulationRegister.Stock.Balance() AS B")).size();
	const size_t items = ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure FROM AccumulationRegister.Stock.Balance() AS B")).size();
	ASSERT_GT(named, items) << "no item lies in two warehouses - the test tells nothing";
	EXPECT_EQ(named, ItemsOf(cfg.get(),
		wxT("SELECT N.Item AS Item, N.Figure AS Figure FROM (SELECT B.Item AS Item, B.Warehouse AS Warehouse, ")
		wxT("B.QuantityBalance AS Figure FROM AccumulationRegister.Stock.Balance() AS B) AS N")).size());
}

// …AND BY RECORDER THE BALANCE RUNS OVER THE ITEM WHOLE: a row a document and item, the last of them the item's balance.
// The unnamed warehouse kept a run of its own, and three receipts of one read 1, 1, 1.
TEST_F(AccumulationUnderRole, ARunningBalanceIsOfTheDimensionsNamed)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n{\n\tAllowed = True;\n}\n")));
	ibSessionScope bound(session.get());

	const std::vector<std::pair<ibString, ibNumber>> rows = ItemsOf(cfg.get(),
		wxT("SELECT B.Recorder AS Doc, B.Item AS Item, B.QuantityClosingBalance AS Figure ")
		wxT("FROM AccumulationRegister.Stock.BalanceAndTurnovers(, , Recorder) AS B"));
	std::set<std::pair<ibString, ibString>> documents;
	for (const Movement& movement : posted)
		if (movement.active)
			documents.emplace(movement.doc, movement.item);
	EXPECT_EQ(rows.size(), documents.size()) << "a row a document and item";
	for (const auto& [item, balance] : BalancesOf(posted))
		EXPECT_TRUE(std::any_of(rows.begin(), rows.end(), [&item = item, &balance = balance](const auto& row) {
			return row.first == item && row.second.Compare(balance) == 0; })) << item.ToStdString() << " never reaches its balance";
}

// …AND THE ROLE'S RESTRICTION STANDS INSIDE THE FOLD. It names the warehouse and the query does not: laid over the
// finished rows it would find no warehouse there, and the bar's stock would be in every sum.
TEST_F(AccumulationUnderRole, ARestrictionByADimensionTheQueryDoesNotNameKeepsItOutOfTheSum)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("{\n")
		wxT("\tif (Source.Type == Type(\"AccumulationRegisterRecordKey.Stock\")) {\n")
		wxT("\t\tSource = Source.Where(Function(x) { Return x.Warehouse != \"bar\"; });\n")
		wxT("\t}\n")
		wxT("\tAllowed = True;\n")
		wxT("}\n")));
	ibSessionScope bound(session.get());

	ASSERT_NE(BalancesOf(posted), BalancesOf(posted, wxT("bar"))) << "the bar holds nothing - the test tells nothing";
	ExpectARowAnItem(ItemsOf(cfg.get(),
		wxT("SELECT B.Item AS Item, B.QuantityBalance AS Figure FROM AccumulationRegister.Stock.Balance() AS B")),
		BalancesOf(posted, wxT("bar")));
}

// …AND BY A SESSION PARAMETER, as the guides write a restriction (access-rights.md): `SessionParameters.KeptOut` is
// read off the global context once, when the query is folded, and goes to the base as a parameter. It was refused — a
// member of a value from outside the lambda — and a role so written read nothing (2026-12-17, the demo's
// OwnCompanyOnly).
TEST_F(AccumulationUnderRoleWithParameter, ARolesRestrictionBySessionParameterNarrowsTheBalance)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("{\n")
		wxT("\tif (Source.Type == Type(\"AccumulationRegisterRecordKey.Stock\")) {\n")
		wxT("\t\tSource = Source.Where(Function(x) { Return x.Warehouse != SessionParameters.KeptOut; });\n")
		wxT("\t}\n")
		wxT("\tAllowed = True;\n")
		wxT("}\n")));
	ibSessionScope bound(session.get());
	session->SetSessionParameters();

	const std::set<ibString> shown = WarehousesOfTheBalance();
	EXPECT_EQ(shown, std::set<ibString>{ wxT("kitchen") }) << "the balance showed rows the role keeps out";
}

// …and a member the value does not have is the run's refusal, in the run's words, made in the handler as the query is
// folded: the fold reads `kept.Missing` through the interpreter's own door (GetPropValue). It answered "not resolved"
// and the restriction went looking for another road, where only a row would have said why (2026-12-17). The handler
// failed, so the read is refused; the member's refusal is the one the handler's line made.
TEST_F(AccumulationUnderRole, ARestrictionByAMemberTheValueHasNotSaysWhich)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("{\n")
		wxT("\tkept = new Structure(\"Name\", \"bar\");\n")
		wxT("\tSource = Source.Where(Function(x) { Return x.Warehouse != kept.Missing; });\n")
		wxT("\tAllowed = True;\n")
		wxT("}\n")));
	ibSessionScope bound(session.get());

	(void)ibCoreException::DrainLastErrors();
	EXPECT_THROW((void)WarehousesOfTheBalance(), ibBackendAccessException);
	bool named = false;
	for (const ibString& said : ibCoreException::DrainLastErrors())
		named = named || said.find(wxT("Missing")) != ibString::npos;
	EXPECT_TRUE(named) << "the handler's line did not refuse the member it does not have";
}

// A restriction on a field the reading does not have — a movement's line — cannot be folded onto the balance, and a
// handler that cannot say what it admits admits nothing: the read is refused, not let through whole.
TEST_F(AccumulationUnderRole, ARestrictionTheBalanceCannotHoldRefusesIt)
{
	if (!ready) return;
	PostOpening();
	ASSERT_TRUE(SessionInRole(
		wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
		wxT("{\n")
		wxT("\tSource = Source.Where(Function(x) { Return x.LineNumber > 1; });\n")
		wxT("\tAllowed = True;\n")
		wxT("}\n")));
	ibSessionScope bound(session.get());

	EXPECT_THROW((void)WarehousesOfTheBalance(), ibBackendAccessException);
}
