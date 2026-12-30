// A dimension that loses a type keeps its totals equal to the movements, with no rebuild.
// CatalogRef.A|B and A share one reference pair; the differ clears every B the same way in
// the movements and in the totals, because both tables declare the same column.
//
// DiffSnapshots is the call OnSaveDatabase makes once ApplyApplication has the two
// snapshots. Driving that verb twice from a headless fixture does not get there: the
// application reloaded from the blob describes the catalog's own reference with an _RTRef
// the first apply never created, and the second apply stops on that column. The diff below
// is the restructuring itself, with both snapshots still in memory and the meta ids the same.
//
// The totals are kept by the register's own triggers, as in a working base. A test that
// switches that maintenance off can only ever see a rebuild — see schemaSnapshot.h.

#include <gtest/gtest.h>

#include <wx/init.h>

#include "backend/compiler/value.h"
#include "backend/query/columnLayout.h"
#include "backend/query/queryable.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "core/clsid.h"

#include <chrono>
#include <cstdlib>
#include <map>
#include <string>

#include <wx/filename.h>
#include <wx/stdpaths.h>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/databaseResultSet.h"
#ifdef OES_USE_FIREBIRD
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#endif
#ifdef OES_USE_POSTGRESQL
#include "backend/databaseLayer/postgres/postgresDatabaseLayer.h"
#endif
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/metadataApplication.h"
#include "backend/propertyManager/property/propertyBoolean.h"
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/restructureInfo.h"
#include "core/guid.h"

namespace {

ibString EnvOr(const char* name, const ibString& fallback)
{
	const char* value = std::getenv(name);
	return (value != nullptr && *value != '\0') ? ibString::FromUTF8(value) : fallback;
}

ibString ScratchPath(const char* engine)
{
	const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
	const char* ext = std::string(engine) == "firebird" ? "fdb" : "db";
	return wxFileName(wxStandardPaths::Get().GetTempDir(),
		ibString::Format(wxT("oes_totals_%s_%lld.%s"), engine, (long long)now, ext)).GetFullPath();
}

std::shared_ptr<ibDatabaseLayer> OpenEngine(const char* engine)
{
	if (std::string(engine) == "sqlite") {
		auto db = std::make_shared<ibDatabaseLayerSQLite>();
		return db->Open(ScratchPath(engine)) ? db : nullptr;
	}
	if (std::string(engine) == "postgres") {
#ifdef OES_USE_POSTGRESQL
		if (std::getenv("OES_PG_USER") == nullptr || *std::getenv("OES_PG_USER") == '\0')
			return nullptr;
		auto db = std::make_shared<ibDatabaseLayerPostgres>();
		if (!db->Open(EnvOr("OES_PG_HOST", wxT("127.0.0.1")),
		              EnvOr("OES_PG_PORT", wxT("5432")),
		              wxT("oes_totals"),
		              EnvOr("OES_PG_USER", wxT("postgres")),
		              EnvOr("OES_PG_PASSWORD", wxEmptyString)))
			return nullptr;
		db->RunQuery(wxT("%s"), wxT("DROP SCHEMA IF EXISTS public CASCADE"));
		db->RunQuery(wxT("%s"), wxT("CREATE SCHEMA public"));
		if (db->IsActiveTransaction())
			db->Commit();
		return db;
#else
		return nullptr;
#endif
	}
#ifdef OES_USE_FIREBIRD
	try {
		auto db = std::make_shared<ibDatabaseLayerFirebird>();
		db->SetUser(wxT("SYSDBA"));
		db->SetPassword(wxT("masterkey"));
		if (!db->Open(ScratchPath(engine)))
			return nullptr;
		return db;
	}
	catch (...) {
		return nullptr;
	}
#else
	return nullptr;
#endif
}

void Settle()
{
	if (db_query->IsActiveTransaction())
		db_query->Commit();
	ibSchemaBuilder(nullptr).Flush();
	if (db_query->IsActiveTransaction())
		db_query->Commit();
}

bool FindSlot(const std::shared_ptr<const ibBackendQueryColumn>& col, ibColumnRole role, ibColumnSlot& out)
{
	for (const ibColumnSlot& slot : DescribeColumnLayout(*col))
		if (slot.m_role == role) {
			out = slot;
			return true;
		}
	return false;
}

void Put(std::vector<ibDmlAssign>& row, const ibString& name, const ibValue& value)
{
	row.push_back({ name, ibConst(value) });
}

void PutRef(std::vector<ibDmlAssign>& row, const std::shared_ptr<const ibBackendQueryColumn>& col, ibClassId clsid, const ibGuid& id)
{
	for (const ibColumnSlot& slot : DescribeColumnLayout(*col)) {
		if (slot.m_role == ibColumnRole::Discriminator)
			Put(row, slot.m_name, ibValue(static_cast<int>(ibFieldTypes_Reference)));
		else if (slot.m_role == ibColumnRole::ReferenceType)
			Put(row, slot.m_name, ibValue(ibNumber(static_cast<unsigned long long>(clsid))));
		else if (slot.m_role == ibColumnRole::ReferenceId)
			row.push_back({ slot.m_name, ibConstBlob(id.bytes().data(), id.bytes().size()) });
	}
}

void PutTagged(std::vector<ibDmlAssign>& row, const std::shared_ptr<const ibBackendQueryColumn>& col, int tag, const ibValue& value)
{
	for (const ibColumnSlot& slot : DescribeColumnLayout(*col)) {
		if (slot.m_role == ibColumnRole::Discriminator)
			Put(row, slot.m_name, ibValue(tag));
		else if (slot.m_role == ibColumnRole::Number || slot.m_role == ibColumnRole::Raw
		         || slot.m_role == ibColumnRole::Enum || slot.m_role == ibColumnRole::Date
		         || slot.m_role == ibColumnRole::Boolean)
			Put(row, slot.m_name, value);
	}
}

struct RegisterShape {
	ibValueMetaObject* catalogA = nullptr;
	ibValueMetaObject* catalogB = nullptr;
	ibValueMetaObject* document = nullptr;
	ibValueMetaObjectAccumulationRegister* reg = nullptr;
	ibValueMetaObjectDimension* dimension = nullptr;
	ibValueMetaObjectResource* resource = nullptr;
	ibClassId refA = 0;
	ibClassId refB = 0;
	ibClassId refDoc = 0;
};

RegisterShape Declare(ibMetaDataApplicationFile& cfg)
{
	RegisterShape shape;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	shape.catalogA = cfg.CreateMetaObject(g_metaCatalogCLSID, root, false);
	shape.catalogB = cfg.CreateMetaObject(g_metaCatalogCLSID, root, false);
	shape.document = cfg.CreateMetaObject(g_metaDocumentCLSID, root, false);
	shape.reg = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(
		cfg.CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
	if (shape.reg == nullptr)
		return shape;
	shape.dimension = dynamic_cast<ibValueMetaObjectDimension*>(
		cfg.CreateMetaObject(g_metaDimensionCLSID, shape.reg, false));
	shape.resource = dynamic_cast<ibValueMetaObjectResource*>(
		cfg.CreateMetaObject(g_metaResourceCLSID, shape.reg, false));
	if (shape.catalogA == nullptr || shape.catalogB == nullptr || shape.document == nullptr
	    || shape.dimension == nullptr || shape.resource == nullptr)
		return shape;

	shape.catalogA->SetName(wxT("Goods"));
	shape.catalogB->SetName(wxT("Services"));
	shape.document->SetName(wxT("Sale"));
	shape.reg->SetName(wxT("Stock"));
	shape.dimension->SetName(wxT("Item"));
	shape.resource->SetName(wxT("Qty"));
	if (ibPropertyBoolean* split = dynamic_cast<ibPropertyBoolean*>(shape.reg->GetProperty(ibT("SplitTotals"))))
		split->SetValue(false);

	shape.refA = reference_to_clsid(shape.catalogA->GetAppMetaId(), clsid_metaclass(shape.catalogA->GetClassType()));
	shape.refB = reference_to_clsid(shape.catalogB->GetAppMetaId(), clsid_metaclass(shape.catalogB->GetClassType()));
	shape.refDoc = reference_to_clsid(shape.document->GetAppMetaId(), clsid_metaclass(shape.document->GetClassType()));
	shape.dimension->GetTypeDesc().ClearMetaType();
	shape.dimension->GetTypeDesc().AppendMetaType(shape.refA);
	shape.dimension->GetTypeDesc().AppendMetaType(shape.refB);
	shape.resource->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
	shape.reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(shape.refDoc);
	return shape;
}

ibString HexOf(const ibMemoryBuffer& buffer)
{
	ibString hex;
	const auto* bytes = static_cast<const unsigned char*>(buffer.GetData());
	for (size_t i = 0; i < buffer.GetDataLen(); ++i)
		hex += ibString::Format(wxT("%02x"), bytes[i]);
	return hex;
}

struct KeySum {
	ibNumber m_in;
	ibNumber m_out;
};

// `where` narrows the rows — the totals keep a row per unit, and only the stored grain's equal the movements.
std::map<ibString, KeySum> ReadFigures(const ibString& table, const ibString& tag, const ibString& target,
	const ibString& guid, const ibString& inColumn, const ibString& outColumn, const ibQueryExprPtr& where = nullptr)
{
	ibDatabaseQueryBuilder query;
	query.From(table);
	if (where)
		query.Where(where);
	std::vector<ibQueryProjItem> projection{
		{ ibCol(tag), wxT("tag_") },
		{ ibCol(target), wxT("target_") },
		{ ibCol(guid), wxT("guid_") },
	};
	if (!inColumn.IsEmpty())
		projection.push_back({ ibCol(inColumn), wxT("in_") });
	if (!outColumn.IsEmpty())
		projection.push_back({ ibCol(outColumn), wxT("out_") });
	query.Project(projection);

	std::map<ibString, KeySum> sums;
	ibQueryResult rows = query.Execute();
	while (rows.Next()) {
		ibMemoryBuffer id;
		if (!rows.IsResultNull(wxT("guid_")))
			rows.GetResultBlob(wxT("guid_"), id);
		// _RTRef is a BIGINT. Firebird's reader refuses a number asked for as text
		// ("Invalid field type"); the codec reads this slot with GetResultLong.
		ibString targetText;
		if (!rows.IsResultNull(wxT("target_")))
			targetText = ibString::Format(wxT("%lld"), rows.GetResultLong(wxT("target_")));
		const ibString key = ibString::Format(wxT("%lld|%s|%s"),
			rows.IsResultNull(wxT("tag_")) ? 0LL : rows.GetResultLong(wxT("tag_")),
			targetText, HexOf(id));
		KeySum& sum = sums[key];
		if (!inColumn.IsEmpty() && !rows.IsResultNull(wxT("in_")))
			sum.m_in = sum.m_in + rows.GetResultNumber(wxT("in_"));
		if (!outColumn.IsEmpty() && !rows.IsResultNull(wxT("out_")))
			sum.m_out = sum.m_out + rows.GetResultNumber(wxT("out_"));
	}
	return sums;
}

} // namespace

class TotalsTypeLossApply : public ::testing::TestWithParam<const char*> {
protected:
	void TearDown() override
	{
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

TEST_P(TotalsTypeLossApply, ADimensionThatLosesATypeKeepsTotalsAtTheMovementSum)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);
	std::shared_ptr<ibDatabaseLayer> db = OpenEngine(GetParam());
	if (!db)
		GTEST_SKIP() << GetParam() << " is not available";
	pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

	ibMetaDataApplicationFile wideCfg;
	ibMetaDataApplicationFile narrowCfg;
	const RegisterShape wide = Declare(wideCfg);
	const RegisterShape narrow = Declare(narrowCfg);
	ASSERT_NE(wide.reg, nullptr);
	ASSERT_NE(narrow.dimension, nullptr);
	ASSERT_EQ(wide.dimension->GetMetaId(), narrow.dimension->GetMetaId());
	narrow.dimension->GetTypeDesc().ClearMetaType(narrow.refB);
	ASSERT_TRUE(wideCfg.RunDatabase());     // run, as a saved one is: a catalog's Parent is typed on the run
	ASSERT_TRUE(narrowCfg.RunDatabase());

	const ibSchemaSnapshot wideSnap = wideCfg.BuildSchemaSnapshot();
	ibRestructureInfo created;
	ASSERT_EQ(DiffSnapshots(nullptr, wideSnap, nullptr, &created), 1);
	Settle();

	const ibSchemaTable* totals = nullptr;
	for (const ibSchemaTable& table : wideSnap.Tables())
		if (table.m_derived && !table.m_materialize.m_deltas.empty())
			totals = &table;
	ASSERT_NE(totals, nullptr);
	const ibSchemaTable* movements = nullptr;
	for (const ibSchemaTable& table : wideSnap.Tables())
		if (!table.m_derived && table.m_name == totals->m_materialize.SourceTable())
			movements = &table;
	ASSERT_NE(movements, nullptr);

	ibColumnSlot tag, target, guidCol;
	ASSERT_TRUE(FindSlot(wide.dimension->GetQueryColumn(), ibColumnRole::Discriminator, tag));
	ASSERT_TRUE(FindSlot(wide.dimension->GetQueryColumn(), ibColumnRole::ReferenceType, target));
	ASSERT_TRUE(FindSlot(wide.dimension->GetQueryColumn(), ibColumnRole::ReferenceId, guidCol));
	ibString inColumn, outColumn;
	for (const ibSchemaDelta& delta : totals->m_materialize.m_deltas) {
		const ibString name = delta.m_column->GetPhysicalName();
		if (name.EndsWith(wxT("_In")))
			inColumn = name;
		else if (name.EndsWith(wxT("_Out")))
			outColumn = name;
	}
	ASSERT_FALSE(inColumn.IsEmpty());

	const ibGuid goods = ibGuid::newGuid();
	const ibGuid service = ibGuid::newGuid();
	const ibGuid recorder = ibGuid::newGuid();
	const ibDateTime day(2026, 3, 2);
	const int receipt = static_cast<int>(ibRecordType::eReceipt);
	const auto line = [&](int number, ibClassId kind, const ibGuid& id, long long qty) {
		std::vector<ibDmlAssign> row;
		for (const ibSchemaColumn& column : movements->m_columns) {
			const std::shared_ptr<const ibBackendQueryColumn>& field = column.m_column;
			if (field == nullptr)
				continue;
			const ibMetaId idOf = field->GetColumnId();
			if (idOf == wide.dimension->GetMetaId())
				PutRef(row, field, kind, id);
			else if (idOf == wide.resource->GetMetaId())
				PutTagged(row, field, static_cast<int>(ibFieldTypes_Number), ibValue(ibNumber(qty)));
			else if (idOf == wide.reg->GetRegisterRecorder()->GetMetaId())
				PutRef(row, field, wide.refDoc, recorder);
			else if (idOf == wide.reg->GetRegisterLineNumber()->GetMetaId())
				PutTagged(row, field, static_cast<int>(ibFieldTypes_Number), ibValue(ibNumber(static_cast<long long>(number))));
			else if (idOf == wide.reg->GetRegisterPeriod()->GetMetaId())
				PutTagged(row, field, static_cast<int>(ibFieldTypes_Date), ibValue(day));
			else if (idOf == wide.reg->GetRegisterActive()->GetMetaId())
				PutTagged(row, field, static_cast<int>(ibFieldTypes_Boolean), ibValue(true));
			else if (wide.reg->GetRegisterRecordType() != nullptr && idOf == wide.reg->GetRegisterRecordType()->GetMetaId())
				PutTagged(row, field, static_cast<int>(ibFieldTypes_Enum), ibValue(ibNumber(static_cast<long long>(receipt))));
		}
		ASSERT_EQ(ibDatabaseQueryBuilder().Execute(ibInsert(movements->m_name, row)), 1);
	};
	line(1, wide.refA, goods, 12);
	line(2, wide.refA, goods, 8);
	line(3, wide.refB, service, 4);
	if (db_query->IsActiveTransaction())
		db_query->Commit();

	const ibSchemaSnapshot narrowSnap = narrowCfg.BuildSchemaSnapshot();
	ASSERT_EQ(DiffSnapshots(&wideSnap, narrowSnap), 1);
	Settle();

	ibColumnSlot qtySlot;
	if (!FindSlot(wide.resource->GetQueryColumn(), ibColumnRole::Number, qtySlot)) {
		ASSERT_TRUE(FindSlot(wide.resource->GetQueryColumn(), ibColumnRole::Raw, qtySlot));
	}
	const std::map<ibString, KeySum> movement = ReadFigures(movements->m_name, tag.m_name, target.m_name, guidCol.m_name,
		qtySlot.m_name, ibString());
	const std::map<ibString, KeySum> total = ReadFigures(totals->m_name, tag.m_name, target.m_name, guidCol.m_name, inColumn, outColumn,
		ibBinOp(ibQueryBinOp::Eq, ibCol(totals->m_materialize.m_periodUnitColumn),
			ibConst(ibValue(static_cast<int>(totals->m_materialize.m_periodUnits.front())))));

	// The row that held a B holds the column's empty value, as a write spells it. The type left is CatalogRef.A alone,
	// so that value is A's empty reference: the reference tag, A's class, no object — not a tag of 0, which is what the
	// clear wrote while the application was not run and could not make an A.
	const ibGuid none;
	const ibString emptyOfA = ibString::Format(wxT("%d|%lld|%s"), static_cast<int>(ibFieldTypes_Reference),
		static_cast<long long>(narrow.refA), HexOf(ibMemoryBuffer(none.bytes().data(), none.bytes().size())));

	ASSERT_EQ(movement.size(), 2u);
	ibNumber moved;
	bool sawEmpty = false;
	for (const auto& one : movement) {
		moved = moved + one.second.m_in;
		const auto found = total.find(one.first);
		ASSERT_NE(found, total.end()) << "totals have no row for movement key " << one.first.ToStdString();
		EXPECT_EQ(found->second.m_in, one.second.m_in);
		EXPECT_EQ(found->second.m_out, ibNumber());
		if (one.first == emptyOfA)
			sawEmpty = true;
	}
	EXPECT_TRUE(sawEmpty) << "no movement row holds " << emptyOfA.ToStdString() << "; the keys are "
		<< movement.begin()->first.ToStdString() << " and " << std::next(movement.begin())->first.ToStdString();
	EXPECT_EQ(moved, ibNumber(24L));
}

// AN UPDATE LEAVES THE TOTALS' TRIGGERS STANDING WHILE THE MOVEMENTS KEEP THEIR COLUMNS, and takes them down where a
// column moves: every register's were dropped and put back by an update that changed a line of a module. A mark written
// into a standing trigger tells the one from the other.
TEST(TotalsMaintenance, StandsWhileTheMovementsKeepTheirColumns)
{
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	struct Destroyed { ~Destroyed() { ibApplicationInstance::DestroyAppDataEnv(); } } destroyed;
	std::shared_ptr<ibDatabaseLayer> db = OpenEngine("sqlite");
	ASSERT_NE(db, nullptr);
	ibApplicationInstance::GetConnectionPool()->Init(db, /*maxSize=*/1, /*minIdle=*/0);

	ibMetaDataApplicationFile stands;
	ibMetaDataApplicationFile widened;
	const RegisterShape was = Declare(stands);
	const RegisterShape now = Declare(widened);
	ASSERT_NE(was.resource, nullptr);
	ASSERT_NE(now.resource, nullptr);
	ibValueMetaObjectDimension* added = dynamic_cast<ibValueMetaObjectDimension*>(
		widened.CreateMetaObject(g_metaDimensionCLSID, now.reg, false));
	ASSERT_NE(added, nullptr);
	added->SetName(wxT("Service"));
	added->GetTypeDesc().SetDefaultMetaType(now.refB);
	ASSERT_TRUE(stands.RunDatabase());
	ASSERT_TRUE(widened.RunDatabase());

	const ibSchemaSnapshot before = stands.BuildSchemaSnapshot();
	ASSERT_EQ(DiffSnapshots(nullptr, before), 1);
	Settle();

	const ibString mark = wxT("/* standing */");
	const auto triggers = []() {
		std::map<ibString, ibString> texts;
		ibDatabaseQueryBuilder q;
		q.From(wxT("sqlite_master"));
		q.Where(ibBinOp(ibQueryBinOp::Eq, ibCol(wxT("type")), ibConst(ibValue(ibString(wxT("trigger"))))));
		q.Select({ wxT("name"), wxT("sql") });
		ibQueryResult rows = q.Execute();
		while (rows.Next())
			texts[rows.GetResultString(wxT("name"))] = rows.GetResultString(wxT("sql"));
		return texts;
	};
	const std::map<ibString, ibString> created = triggers();
	ASSERT_FALSE(created.empty());
	for (const auto& trigger : created) {
		ibString marked = trigger.second;
		const size_t body = marked.find(wxT("BEGIN"));
		ASSERT_NE(body, ibString::npos);
		marked.insert(body + 5, wxT(" ") + mark);
		db_query->RunStatement(wxT("DROP TRIGGER ") + trigger.first);
		db_query->RunStatement(marked);
	}

	ASSERT_EQ(DiffSnapshots(&before, stands.BuildSchemaSnapshot()), 1);
	Settle();
	const std::map<ibString, ibString> kept = triggers();
	EXPECT_EQ(kept.size(), created.size());
	for (const auto& trigger : kept)
		EXPECT_TRUE(trigger.second.Contains(mark)) << trigger.first.ToStdString() << " was put back over the same columns";

	ASSERT_EQ(DiffSnapshots(&before, widened.BuildSchemaSnapshot()), 1);
	Settle();
	const std::map<ibString, ibString> renewed = triggers();
	EXPECT_EQ(renewed.size(), created.size());
	for (const auto& trigger : renewed)
		EXPECT_FALSE(trigger.second.Contains(mark)) << trigger.first.ToStdString() << " still counts by the old dimensions";
}

INSTANTIATE_TEST_SUITE_P(Engines, TotalsTypeLossApply, ::testing::Values("sqlite", "postgres", "firebird"));
