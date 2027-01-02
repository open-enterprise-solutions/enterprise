// =============================================================================
// A walk through a COMPOSITE reference in the query language — live, on SQLite.
//
// A register field may hold a reference to one of several document types. A query walks it like any
// reference — T.Doc.Date — and the field is read from whichever type the row holds (#410).
// =============================================================================

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_composition.h"   // ibStoreValue / ibStoredValue — a value as a report keeps it
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/composition/dataComposer.h"
#include "backend/composition/drivers/tableComposeDriver.h"   // ibGroupingComposeDriver - a report's lines read back
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/metaCollection/partial/informationRegister.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/partial/accumulationRegisterEnum.h"
#include "backend/databaseLayer/databaseMaterializeBuilder.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/table/metaTableObject.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryConstructorModel.h"
#include "backend/query/queryLowering.h"
#include "core/query/queryParser.h"
#include "core/query/queryRender.h"
#include "backend/query/queryable.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/session/session.h"
#include "backend/system/value/valueDynamicList.h"
#include "backend/system/value/valuePointInTime.h"   // a movement's moment
#include "backend/system/value/valueQuery.h"
#include "backend/system/value/valueTable.h"
#include "core/clsid.h"

#include "activeMetaDataAccess.h"
#include "queryRoad.h"   // MeasureSent — the road a query took
#include "threadSpeaks.h"   // ThreadSpeaks - the language a number is read in

namespace {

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

struct QueryCompositeWalk : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::shared_ptr<ibSession> session;
	std::unique_ptr<ibSessionScope> scope;
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectInformationRegister* reg = nullptr;
	ibValueMetaObjectDimension* key = nullptr;
	ibValueMetaObjectResource* resource = nullptr;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		// A file, so a connection checked out of the pool sees the same rows.
		dbPath = wxFileName::CreateTempFileName(wxT("oeswalk"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/2, /*minIdle=*/0);
		// The manager reads through the session's connection (ses_query).
		session = std::make_shared<ibSession>(wxT("query-composite-walk"), ibSessionKind::Workspace);
		scope = std::make_unique<ibSessionScope>(session.get());
	}

	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		scope.reset();
		session.reset();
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

	ibValueMetaObjectRecordDataRecorderRef* docA = nullptr;
	ibValueMetaObjectAccumulationRegister* settlements = nullptr;
	ibValueMetaObjectDimension* settled = nullptr;
	ibValueMetaObjectDimension* counterparty = nullptr;
	ibValueMetaObjectDimension* item = nullptr;   // Settlements.Item, a contract, when a test asks for it (withItem)
	bool withItem = false;
	std::map<const ibValueMetaObjectRecordDataRecorderRef*, ibValueMetaObjectAttribute*> openedOf;   // …when it was opened: DocA keeps the moment, DocB the day alone (withOpened)
	bool withOpened = false;
	std::map<const ibValueMetaObjectRecordDataRecorderRef*, ibValueMetaObjectAttribute*> basisOf;   // …what either document is based on, either of them, when a test asks for it (withBasis)
	bool withBasis = false;
	bool invoiceOnReceipt = false;   // …the invoice on a receipt alone
	bool recordedByBoth = false;     // …and the settlements written by either document, where a test asks for it: else by the invoice
	ibValueMetaObjectRecordDataRef* contracts = nullptr;
	ibValueMetaObjectAttribute* contractOf = nullptr;
	ibValueMetaObjectAttribute* contractCounterparty = nullptr;
	ibValueMetaObjectTableDataRef* lines = nullptr;
	ibValueMetaObjectAttribute* quantity = nullptr;
	ibValueMetaObjectRecordDataRecorderRef* docB = nullptr;
	// A type Settlements.Doc and an invoice's Contract hold beside their references, when a test sets it
	// (BuildSettlements): such a column's first value field is that type's, not the reference key.
	ibValueTypes heldBeside = ibValueTypes::TYPE_EMPTY;
	std::map<const ibValueMetaObjectRecordDataRecorderRef*, ibValueMetaObjectAttribute*> amountOf;   // Build

	// Two document types and a register, Payments: dimension Key (a string), resource Doc holding a reference to
	// EITHER document — a composite reference, the shape a settlement register's "credit document" has. Independent
	// unless asked; subordinate to a recorder, the invoice is the recorder.
	void Build(ibPeriodicity periodicity = ibPeriodicity::eNonPeriodic,
	           ibWriteRegisterMode mode = ibWriteRegisterMode::eIndependent) {
		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		// TYPE(<name>) names a type in the application.
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		docA = dynamic_cast<ibValueMetaObjectRecordDataRecorderRef*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		docB = dynamic_cast<ibValueMetaObjectRecordDataRecorderRef*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(docA, nullptr);
		ASSERT_NE(docB, nullptr);
		docA->SetName(wxT("Invoice"));
		docB->SetName(wxT("Receipt"));
		// Each has an Amount that is a Boolean or a Number: its spread opens with the Boolean's field.
		for (ibValueMetaObjectRecordDataRecorderRef* doc : { docA, docB }) {
			auto* amount = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, doc, false));
			ASSERT_NE(amount, nullptr);
			amount->SetName(wxT("Amount"));
			amount->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_BOOLEAN);
			amount->GetTypeDesc().AppendMetaType(ibValueTypes::TYPE_NUMBER);
			amountOf[doc] = amount;
		}
		reg = dynamic_cast<ibValueMetaObjectInformationRegister*>(
			cfg->CreateMetaObject(g_metaInformationRegisterCLSID, root, false));
		ASSERT_NE(reg, nullptr);
		reg->SetName(wxT("Payments"));
		reg->GetProperty(ibT("Periodicity"))->SetValue(ibVariant(static_cast<long>(periodicity)));
		reg->GetProperty(ibT("WriteMode"))->SetValue(ibVariant(static_cast<long>(mode)));
		if (reg->HasRecorder())
			reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
				reference_to_clsid(docA->GetAppMetaId(), clsid_metaclass(docA->GetClassType())));
		key = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false));
		resource = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(key, nullptr);
		ASSERT_NE(resource, nullptr);
		key->SetName(wxT("Key"));
		resource->SetName(wxT("Doc"));
		key->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		resource->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(docA->GetAppMetaId(), clsid_metaclass(docA->GetClassType())));
		resource->GetTypeDesc().AppendMetaType(reference_to_clsid(docB->GetAppMetaId(), clsid_metaclass(docB->GetClassType())));
		ASSERT_EQ(resource->GetTypeDesc().GetClsidCount(), 2u);
		ASSERT_TRUE(cfg->RunDatabase());

		const ibSchemaSnapshot snapshot = cfg->BuildSchemaSnapshot();
		for (const ibSchemaTable& table : snapshot.Tables())
			if (!table.m_derived)
				CreateTable(table);
	}

	// An accumulation register of balances, Settlements: dimension Doc holding a reference to EITHER
	// document, resource Amount; the invoice is the recorder. Its totals are installed as an apply does.
	void BuildSettlements() {
		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		docA = dynamic_cast<ibValueMetaObjectRecordDataRecorderRef*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		docB = dynamic_cast<ibValueMetaObjectRecordDataRecorderRef*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(docA, nullptr);
		ASSERT_NE(docB, nullptr);
		docA->SetName(wxT("Invoice"));
		docB->SetName(wxT("Receipt"));
		// Only the invoice has a contract; the contract names its counterparty.
		contracts = dynamic_cast<ibValueMetaObjectRecordDataRef*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		ASSERT_NE(contracts, nullptr);
		contracts->SetName(wxT("Contracts"));
		contractCounterparty = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, contracts, false));
		contractOf = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, docA, false));
		ASSERT_NE(contractCounterparty, nullptr);
		ASSERT_NE(contractOf, nullptr);
		contractCounterparty->SetName(wxT("Counterparty"));
		contractCounterparty->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		contractOf->SetName(wxT("Contract"));
		contractOf->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(contracts->GetAppMetaId(), clsid_metaclass(contracts->GetClassType())));
		if (heldBeside != ibValueTypes::TYPE_EMPTY)
			contractOf->GetTypeDesc().AppendMetaType(heldBeside);
		// The invoice's lines, Quantity each: a section whose `Ref` keeps the invoice's key in a field of its own.
		lines = dynamic_cast<ibValueMetaObjectTableDataRef*>(cfg->CreateMetaObject(g_metaTableCLSID, docA, false));
		ASSERT_NE(lines, nullptr);
		lines->SetName(wxT("Lines"));
		quantity = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, lines, false));
		ASSERT_NE(quantity, nullptr);
		quantity->SetName(wxT("Quantity"));
		quantity->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		settlements = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(
			cfg->CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
		ASSERT_NE(settlements, nullptr);
		settlements->SetName(wxT("Settlements"));
		if (withOpened)
			for (ibValueMetaObjectRecordDataRecorderRef* doc : { docA, docB }) {
				auto* opened = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, doc, false));
				ASSERT_NE(opened, nullptr);
				opened->SetName(wxT("Opened"));
				ibQualifierString text;
				opened->GetTypeDesc().SetDefaultMetaType(std::vector<ibClassId>{ g_valueDateCLSID }, ibQualifierNumber(), ibQualifierDate(doc == docA
					? ibDateFractions::ibDateFractions_DateTime : ibDateFractions::ibDateFractions_Date), text);
				openedOf[doc] = opened;
			}
		if (withBasis)
			for (ibValueMetaObjectRecordDataRecorderRef* doc : { docA, docB }) {
				auto* basis = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, doc, false));
				ASSERT_NE(basis, nullptr);
				basis->SetName(wxT("Basis"));
				if (doc == docB || !invoiceOnReceipt)
					basis->GetTypeDesc().AppendMetaType(reference_to_clsid(docA->GetAppMetaId(), clsid_metaclass(docA->GetClassType())));
				basis->GetTypeDesc().AppendMetaType(reference_to_clsid(docB->GetAppMetaId(), clsid_metaclass(docB->GetClassType())));
				basisOf[doc] = basis;
			}
		settled = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, settlements, false));
		auto* amount = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, settlements, false));
		ASSERT_NE(settled, nullptr);
		ASSERT_NE(amount, nullptr);
		counterparty = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, settlements, false));
		ASSERT_NE(counterparty, nullptr);
		settled->SetName(wxT("Doc"));
		amount->SetName(wxT("Amount"));
		counterparty->SetName(wxT("Counterparty"));
		counterparty->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		if (withItem) {
			item = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, settlements, false));
			ASSERT_NE(item, nullptr);
			item->SetName(wxT("Item"));
			item->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(contracts->GetAppMetaId(), clsid_metaclass(contracts->GetClassType())));
		}
		settled->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(docA->GetAppMetaId(), clsid_metaclass(docA->GetClassType())));
		settled->GetTypeDesc().AppendMetaType(reference_to_clsid(docB->GetAppMetaId(), clsid_metaclass(docB->GetClassType())));
		if (heldBeside != ibValueTypes::TYPE_EMPTY)
			settled->GetTypeDesc().AppendMetaType(heldBeside);
		settlements->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(docA->GetAppMetaId(), clsid_metaclass(docA->GetClassType())));
		if (recordedByBoth)
			settlements->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
				reference_to_clsid(docB->GetAppMetaId(), clsid_metaclass(docB->GetClassType())));
		ASSERT_TRUE(cfg->RunDatabase());

		const ibSchemaSnapshot snapshot = cfg->BuildSchemaSnapshot();
		for (const ibSchemaTable& table : snapshot.Tables())
			CreateTable(table);
		for (const ibSchemaTable& table : snapshot.Tables()) {
			if (!table.m_derived || table.m_name != settlements->GetRegisterTableNameDB())
				continue;
			const ibMaterializeSql sql = RenderMaterialization(table.m_materialize.ToRenderSpec(table.m_name),
				&ibDatabaseLayerSQLite::MaterializationDialect(), ibDatabaseLayerSQLite::Dialect());
			ASSERT_TRUE(sql.Apply(db)) << "the register's totals were not installed";
		}
	}

	// One receipt line of the recorder, settling `doc`.
	void Settle(const ibValue& recorder, int line, const ibValue& doc, int amount, const ibString& who = wxT("Acme"),
	            const ibDateTime& period = ibDateTime(2026, 3, 10), const ibValue& itemValue = ibValue()) {
		ibDataQueryBuilder q;
		q.From(settlements->GetQueryable());
		q.SetValue(settlements->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(settlements->GetRegisterPeriod()->GetQueryColumn(), ibValue(period));
		q.SetValue(settlements->GetRegisterRecorder()->GetQueryColumn(), recorder);
		q.SetValue(settlements->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		q.SetValue(settlements->GetRegisterRecordType()->GetQueryColumn(),
			ibValue::CreateEnumObject<ibValueEnumAccumulationRegisterRecordType>(ibRecordType::eReceipt));
		q.SetValue(settled->GetQueryColumn(), doc);
		q.SetValue(counterparty->GetQueryColumn(), ibValue(who));
		if (item != nullptr)
			q.SetValue(item->GetQueryColumn(), itemValue);
		q.SetValue(settlements->GetResourceArrayObject().front()->GetQueryColumn(), ibValue(ibNumber(amount)));
		ASSERT_TRUE(q.Insert()) << line;
	}

	// A line of the invoice's Lines, as the section writes it: the owner's key, the line's number, its Quantity.
	void NewLine(const ibValue& invoice, int line, int count) {
		ibValueReferenceDataObject* owner = nullptr;
		ASSERT_TRUE(invoice.ConvertToValue(owner) && owner != nullptr);
		ibDataQueryBuilder q;
		q.From(lines->GetQueryable());
		q.SetValue(ibOwnerRefColumn(), ibValue(owner->GetGuid()));
		q.SetValue(lines->GetLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		q.SetValue(quantity->GetQueryColumn(), ibValue(ibNumber(count)));
		ASSERT_TRUE(q.Insert()) << line;
	}

	ibValue NewContract(const ibString& who, const ibString& description = ibString()) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), contracts->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		ibDataQueryBuilder q;
		q.From(contracts->GetQueryable());
		q.SetValue(contracts->GetDataReference()->GetQueryColumn(), ref);
		q.SetValue(contractCounterparty->GetQueryColumn(), ibValue(who));
		if (!description.IsEmpty())
			q.SetValue(dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef&>(*contracts).GetDataDescription()->GetQueryColumn(),
			           ibValue(description));
		EXPECT_TRUE(q.Insert()) << who;
		return ref;
	}

	// Settled for Acme: an invoice under Acme's contract, a receipt (no contract at all), and an
	// invoice under another counterparty's contract.
	void FillSettlements() {
		BuildSettlements();
		const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"), NewContract(wxT("Acme")));
		const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
		const ibValue foreign = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), NewContract(wxT("Beta")));
		Settle(invoice, 1, invoice, 10);
		Settle(invoice, 2, receipt, 5);
		Settle(foreign, 3, foreign, 7);
	}

	std::map<ibString, ibValue> Interval() const {
		return { { wxT("From"), ibValue(ibDateTime(2026, 3, 1)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	}

	// A document row: its reference, its date and its number, through the door a write stands on.
	ibValue NewDocument(ibValueMetaObjectRecordDataRecorderRef* doc, const ibDateTime& date, const ibString& number,
	                    const ibValue& contract = ibValue(), const ibValue& amount = ibValue(), const ibValue& opened = ibValue(), const ibValue& basis = ibValue()) {
		const ibValue ref(ibValueReferenceDataObject::Create(cfg.get(), doc->GetAppMetaId(), ibGuid(ibGuid::newGuid())));
		ibDataQueryBuilder q;
		q.From(doc->GetQueryable());
		q.SetValue(doc->GetDataReference()->GetQueryColumn(), ref);
		q.SetValue(doc->GetDocumentDate()->GetQueryColumn(), ibValue(date));
		q.SetValue(doc->GetDocumentNumber()->GetQueryColumn(), ibValue(number));
		if (contractOf != nullptr && doc == docA && !contract.IsEmpty())
			q.SetValue(contractOf->GetQueryColumn(), contract);
		if (!amount.IsEmpty())
			q.SetValue(amountOf.at(doc)->GetQueryColumn(), amount);
		if (!opened.IsEmpty())
			q.SetValue(openedOf.at(doc)->GetQueryColumn(), opened);
		if (!basis.IsEmpty())
			q.SetValue(basisOf.at(doc)->GetQueryColumn(), basis);
		EXPECT_TRUE(q.Insert()) << number;
		return ref;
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

	// The door a record manager's Write stands on: one row, by column, into the register.
	void Insert(const ibString& keyValue, const ibValue& value, const ibDateTime& period = ibDateTime()) {
		ibDataQueryBuilder q;
		q.From(reg->GetQueryable());
		if (reg->HasPeriod())
			q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(period));
		q.SetValue(key->GetQueryColumn(), ibValue(keyValue));
		q.SetValue(resource->GetQueryColumn(), value);
		ASSERT_TRUE(q.Insert()) << keyValue;
	}

	// The door a recorder's record set writes through: one line of its records.
	void Record(const ibValue& recorder, int line, const ibString& keyValue, const ibValue& value, const ibDateTime& period) {
		ibDataQueryBuilder q;
		q.From(reg->GetQueryable());
		q.SetValue(reg->GetRegisterActive()->GetQueryColumn(), ibValue(true));
		q.SetValue(reg->GetRegisterPeriod()->GetQueryColumn(), ibValue(period));
		q.SetValue(reg->GetRegisterRecorder()->GetQueryColumn(), recorder);
		q.SetValue(reg->GetRegisterLineNumber()->GetQueryColumn(), ibValue(ibNumber(line)));
		q.SetValue(key->GetQueryColumn(), ibValue(keyValue));
		q.SetValue(resource->GetQueryColumn(), value);
		ASSERT_TRUE(q.Insert()) << keyValue;
	}

	// The rows a query text gives, as a script reads them: New Query(text).Execute().Unload().
	ibValuePtr<ibValueModelTable> Table(const ibString& text) const {
		// A query resolves its sources in the application it runs on behalf of.
		const ibSourceMetaDataScope application(cfg.get());
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue textValue(text);
		ibValue* init[] = { &textValue };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		ibValue result;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		ibValueQueryResult* rows = nullptr;
		if (!result.ConvertToValue(rows) || rows == nullptr) {
			ADD_FAILURE() << "Execute answered no QueryResult";
			return nullptr;
		}
		ibValue unloaded;
		EXPECT_TRUE(rows->CallAsFunc(rows->FindMethod(wxT("Unload")), unloaded, nullptr, 0));
		ibValueModelTable* table = nullptr;
		if (!unloaded.ConvertToValue(table) || table == nullptr) {
			ADD_FAILURE() << "Unload answered no table";
			return nullptr;
		}
		return ibValuePtr<ibValueModelTable>(table);
	}

	long Count(const ibString& text) const {
		const ibValuePtr<ibValueModelTable> table = Table(text);
		return table != nullptr ? table->GetRowCount() : -1;
	}

	// …and one column of them, off the table.
	std::vector<ibString> Unloaded(const ibString& text, const ibString& column) const {
		std::vector<ibString> cells;
		const ibValuePtr<ibValueModelTable> table = Table(text);
		for (long i = 0; table != nullptr && i < table->GetRowCount(); ++i) {
			ibValue row, cell;
			EXPECT_TRUE(table->GetAt(ibValue(ibNumber(static_cast<int>(i))), row));
			EXPECT_TRUE(row.GetPropVal(row.FindProp(column), cell));
			cells.push_back(cell.GetString());
		}
		return cells;
	}

	// The Key column of the rows a query text gives, in their order, as a script walks them:
	// s = New Query(text).Execute().Select(); while (s.Next()) { s.Key }.
	std::vector<ibString> Keys(const ibString& text) const { return Column(text, wxT("Key")); }

	// …walked as `kind` says — Select(QueryResultIteration.ByGroups) reads a TOTALS result's overall row first.
	std::vector<ibString> Column(const ibString& text, const ibString& column,
	                             const std::map<ibString, ibValue>& parameters = {},
	                             ibSelectKind kind = ibSelectKind::ibSelectKind_Direct, int levels = 1) const {
		std::vector<ibString> keys;
		// A query resolves its sources in the application it runs on behalf of.
		const ibSourceMetaDataScope application(cfg.get());
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue textValue(text);
		ibValue* init[] = { &textValue };
		EXPECT_TRUE(query->Init(init, 1)) << text;
		for (const auto& [name, value] : parameters) {
			ibValue parameterName(name), parameterValue(value);
			ibValue* parameter[] = { &parameterName, &parameterValue };
			EXPECT_TRUE(query->CallAsProc(query->FindMethod(wxT("SetParameter")), parameter, 2));
		}
		ibValue result;
		EXPECT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0)) << text;
		ibValueQueryResult* rows = nullptr;
		if (!result.ConvertToValue(rows) || rows == nullptr) {
			ADD_FAILURE() << "Execute answered no QueryResult";
			return keys;
		}
		ibValue selection;
		ibValue by = ibValue::CreateEnumObject<ibValueEnumQuerySelectKind>(kind);
		ibValue* walk[] = { &by };
		EXPECT_TRUE(rows->CallAsFunc(rows->FindMethod(wxT("Select")), selection,
			kind == ibSelectKind::ibSelectKind_Direct ? nullptr : walk, kind == ibSelectKind::ibSelectKind_Direct ? 0 : 1));
		ibValueQuerySelect* cursor = nullptr;
		if (!selection.ConvertToValue(cursor) || cursor == nullptr) {
			ADD_FAILURE() << "Select answered no QuerySelect";
			return keys;
		}
		// …each group with the ones under it, `levels` deep.
		const std::function<void(ibValueQuerySelect&, int)> read = [&](ibValueQuerySelect& of, int left) {
			for (;;) {
				ibValue more;
				EXPECT_TRUE(of.CallAsFunc(of.FindMethod(wxT("Next")), more, nullptr, 0));
				if (!more.GetBoolean())
					break;
				ibValue keyValue;
				EXPECT_TRUE(of.GetPropVal(of.FindProp(column), keyValue));
				keys.push_back(keyValue.GetString());
				ibValue below;
				ibValueQuerySelect* groups = nullptr;
				if (left > 1 && of.CallAsFunc(of.FindMethod(wxT("Select")), below, walk, 1) && below.ConvertToValue(groups) && groups != nullptr)
					read(*groups, left - 1);
			}
		};
		read(*cursor, levels);
		return keys;
	}

	// An invoice dated after a receipt: ordered by the document's date, the receipt's row comes first.
	void Fill(ibPeriodicity periodicity = ibPeriodicity::eNonPeriodic) {
		Build(periodicity);
		const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
		const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
		const ibDateTime period(2026, 3, 5);
		Insert(wxT("invoice"), invoice, period);
		Insert(wxT("receipt"), receipt, period);
	}

	// The same rows, recorded by the invoice on its lines 1 and 2.
	void FillRecorded() {
		Build(ibPeriodicity::eWithinDay, ibWriteRegisterMode::eSubordinateRecorder);
		const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
		const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
		const ibDateTime period(2026, 3, 5);
		Record(invoice, 1, wxT("invoice"), invoice, period);
		Record(invoice, 2, wxT("receipt"), receipt, period);
	}
};

const std::vector<ibString> kReceiptFirst = { wxT("receipt"), wxT("invoice") };

} // namespace

// A field every document type has — the date — read through a reference that may point at either.
TEST_F(QueryCompositeWalk, OrderByTheDateOfACompositeReference)
{
	Fill();
	EXPECT_EQ(kReceiptFirst, Keys(wxT("SELECT T.Key FROM InformationRegister.Payments AS T ORDER BY T.Doc.Date")));
}

TEST_F(QueryCompositeWalk, FilterByTheNumberOfACompositeReference)
{
	Fill();
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") },
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments AS T WHERE T.Doc.Number = \"A-1\"")));
}

// …and by the type of a reference reached through it: each kind's leaf is asked its own tag. It left as a raw
// std::logic_error, "unknown exception" to the script (#366).
TEST_F(QueryCompositeWalk, FilterByTheTypeOfAReferenceReachedThroughACompositeOne)
{
	Fill();
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") },
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments AS T WHERE T.Doc.Ref REFS Document.Invoice")));
	EXPECT_EQ(std::vector<ibString>{ wxT("receipt") },
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments AS T WHERE T.Doc.Ref NOT REFS Document.Invoice")));
}

TEST_F(QueryCompositeWalk, SelectTheDateOfACompositeReference)
{
	Fill();
	EXPECT_EQ(kReceiptFirst,
		Keys(wxT("SELECT T.Key, T.Doc.Date AS D FROM InformationRegister.Payments AS T ORDER BY D")));
}

// …AND OVER A JOIN THE SAME (#733). A walk through a reference of several types was refused as soon as the query joined
// anything - "must be a single-target reference" - though the other table has nothing to do with it. The join is read
// as the composite it is, and the walk answers what it answers over the one table.
TEST_F(QueryCompositeWalk, SelectTheDateOfACompositeReferenceOverAJoin)
{
	Fill();
	const std::vector<ibString> alone =
		Column(wxT("SELECT T.Key AS Key, T.Doc.Date AS D FROM InformationRegister.Payments AS T ORDER BY T.Key"), wxT("D"));
	ASSERT_EQ(2u, alone.size());
	EXPECT_NE(alone[0], alone[1]) << "the two documents' dates differ";
	EXPECT_EQ(alone, Column(wxT("SELECT T.Key AS Key, T.Doc.Date AS D FROM InformationRegister.Payments AS T ")
		wxT("LEFT JOIN InformationRegister.Payments AS U ON T.Key = U.Key ORDER BY T.Key"), wxT("D")));
}

// …and grouped by, filtered by and asked its type over the join, as over the one table: the walk stays a walk and the
// join is read as the composite it is. Each was refused as "must be a single-target reference" (#366).
TEST_F(QueryCompositeWalk, GroupAndFilterByAFieldOfACompositeReferenceOverAJoin)
{
	Fill();
	const ibString joined = wxT(" FROM InformationRegister.Payments AS T ")
		wxT("LEFT JOIN InformationRegister.Payments AS U ON T.Key = U.Key");
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1") }),
		Column(wxT("SELECT T.Doc.Number AS N, COUNT(*) AS C") + joined + wxT(" GROUP BY T.Doc.Number ORDER BY N"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1") }),
		Column(wxT("SELECT T.Doc AS D, T.Doc.Number AS N, COUNT(*) AS C") + joined + wxT(" GROUP BY T.Doc ORDER BY N"), wxT("N")));
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") },
		Keys(wxT("SELECT T.Key AS Key") + joined + wxT(" WHERE T.Doc.Number = \"A-1\"")));
	EXPECT_EQ(std::vector<ibString>{ wxT("receipt") },
		Keys(wxT("SELECT T.Key AS Key") + joined + wxT(" WHERE T.Doc.Ref REFS Document.Receipt")));
	// …and folded: by a field of the other table, by an expression over one, and by a condition of the groups.
	const ibString folded = wxT(", MAX(T.Doc.Number) AS N") + joined;
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1") }),
		Column(wxT("SELECT U.Key AS K") + folded + wxT(" GROUP BY U.Key ORDER BY K"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1") }),
		Column(wxT("SELECT ISNULL(U.Key, \"\") AS K") + folded + wxT(" GROUP BY ISNULL(U.Key, \"\") ORDER BY K"), wxT("N")));
	EXPECT_EQ(std::vector<ibString>{ wxT("B-1") },
		Column(wxT("SELECT U.Key AS K") + folded + wxT(" GROUP BY U.Key HAVING MAX(T.Doc.Number) > \"A-1\""), wxT("N")));
	// A computed key is sorted by as it is named, over a join and over one table, and so is a computed output of rows.
	const std::vector<ibString> down{ wxT("receipt!"), wxT("invoice!") };
	EXPECT_EQ(down, Column(wxT("SELECT U.Key + \"!\" AS K, COUNT(*) AS C") + joined + wxT(" GROUP BY U.Key + \"!\" ORDER BY K DESC"), wxT("K")));
	EXPECT_EQ(down, Column(wxT("SELECT U.Key + \"!\" AS K, T.Doc AS D") + joined + wxT(" ORDER BY K DESC"), wxT("K")));
	EXPECT_EQ(down, Column(wxT("SELECT T.Key + \"!\" AS K, COUNT(*) AS C FROM InformationRegister.Payments AS T GROUP BY T.Key + \"!\" ORDER BY K DESC"), wxT("K")));
	EXPECT_EQ(down, Column(wxT("SELECT T.Key + \"!\" AS K, COUNT(*) AS C FROM InformationRegister.Payments AS T GROUP BY T.Key + \"!\" ORDER BY T.Key + \"!\" DESC"), wxT("K")));
}

// …and SORTED by over the join, through a reference of ONE type: the key's leaf is joined and grouped by as a column, and the
// sort stayed a walk that named nothing grouped by - it was left out, and the rows came back by the next key alone. The
// key itself, and a field walked on to from a key.
TEST_F(QueryCompositeWalk, AGroupedJoinOrdersByAFieldReachedThroughAReference)
{
	Build(ibPeriodicity::eNonPeriodic);
	NewDocument(docA, ibDateTime(2026, 5, 2), wxT("A-1"));
	NewDocument(docA, ibDateTime(2026, 4, 2), wxT("A-2"));
	NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-3"));
	const ibString joined = wxT(" FROM Document.Invoice AS D INNER JOIN Document.Invoice AS E ON D.Ref = E.Ref");
	const std::vector<ibString> down{ wxT("A-3"), wxT("A-2"), wxT("A-1") };
	EXPECT_EQ(down, Column(wxT("SELECT D.Ref.Number AS N, COUNT(*) AS C") + joined
		+ wxT(" GROUP BY D.Ref.Number, D.Ref.Date ORDER BY D.Ref.Number DESC, C"), wxT("N")));
	EXPECT_EQ(down, Column(wxT("SELECT D.Ref.Number AS N, MAX(D.Date) AS M") + joined
		+ wxT(" GROUP BY D.Ref.Number ORDER BY N DESC, M"), wxT("N")));
	EXPECT_EQ(down, Column(wxT("SELECT D.Ref AS R, D.Ref.Number AS N, COUNT(*) AS C") + joined
		+ wxT(" GROUP BY D.Ref ORDER BY D.Ref.Date"), wxT("N")));
}

// ⭐ A NESTED SOURCE IS THE SERVER'S, on one of two roads — never read into memory and handed over. Every composition
// reads its source as a nested query (dataComposer.cpp), so these are the roads every report starts on. The rows are
// the same on every road; the statements are what tell them apart.
//
// A plain one is folded into the reader (queryRewrite.h, rule 2): its condition joins the outer one, and one read of
// the table answers both.
TEST_F(QueryCompositeWalk, ANestedPlainSelectIsReadInTheReadersStatement)
{
	Fill();
	std::vector<ibString> keys;
	const SentToDatabase sent = MeasureSent([&] {
		keys = Keys(wxT("SELECT T.Key FROM (SELECT P.Key FROM InformationRegister.Payments AS P ")
		            wxT("WHERE P.Key = \"invoice\") AS T"));
	});
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") }, keys);
	EXPECT_EQ(sent.m_statements, 1u) << sent;
	EXPECT_EQ(sent.m_rows, 1u) << "the condition was the server's\n" << sent;
}

// One the rule may not fold — TOP here, whose limit merging would lose — is declared on the reader's statement as
// `WITH`, its limit in the body, and read by its name.
TEST_F(QueryCompositeWalk, ANestedSourceIsDeclaredToTheServer)
{
	Fill();
	std::vector<ibString> keys;
	const SentToDatabase sent = MeasureSent([&] {
		keys = Keys(wxT("SELECT T.Key FROM (SELECT TOP 5 P.Key FROM InformationRegister.Payments AS P ")
		            wxT("WHERE P.Key = \"invoice\") AS T"));
	});
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") }, keys);
	EXPECT_TRUE(std::any_of(sent.m_texts.begin(), sent.m_texts.end(),
		[](const ibString& text) { return text.Contains(wxT("WITH ")); }))
		<< "the nested query went to the server as WITH, inside the reader's statement\n" << sent;
}

// ⭐ A LIST OF DOCUMENTS JOINED TO THE SUM OF THEIR LINES IS ONE STATEMENT: the fold declared beside the table, and the
// documents' moment with them, which a list's query names though nobody shows it. The whole table was read into memory
// for a page (2026-12-27). The moment is read out of the join as it is out of the table, and sorts by its date.
TEST_F(QueryCompositeWalk, DocumentsJoinedToAFoldLeaveInOneStatementWithTheirMoment)
{
	Fill();
	const ibValue later = NewDocument(docA, ibDateTime(2026, 5, 2), wxT("A-7"));
	const ibValue earlier = NewDocument(docA, ibDateTime(2026, 4, 2), wxT("A-8"));
	const ibString text = wxT("SELECT Q.Number AS N, Q.PointInTime AS P, Q.Last AS L, Q.Total AS T FROM (SELECT D.Number AS Number, ")
		wxT("D.PointInTime AS PointInTime, S.Last AS Last, S.Total AS Total FROM Document.Invoice AS D ")
		wxT("LEFT JOIN (SELECT G.Ref AS Ref, MAX(G.Date) AS Last, COUNT(*) AS Total FROM Document.Invoice AS G GROUP BY G.Ref) AS S ")
		wxT("ON S.Ref = D.Ref WHERE D.Number IN (\"A-7\", \"A-8\")) AS Q ORDER BY Q.PointInTime DESC");
	std::vector<ibString> numbers;
	const SentToDatabase sent = MeasureSent([&] { numbers = Column(text, wxT("N")); });
	EXPECT_EQ((std::vector<ibString>{ wxT("A-7"), wxT("A-8") }), numbers);
	EXPECT_EQ(sent.m_statements, 1u) << sent;
	EXPECT_EQ(sent.m_rows, 2u) << "the documents nobody asked for stayed at the server\n" << sent;
	EXPECT_EQ((std::vector<ibString>{ wxT("1"), wxT("1") }), Column(text, wxT("T")));
	const std::vector<ibString> moments = Column(text, wxT("P")), last = Column(text, wxT("L"));
	ASSERT_EQ(moments.size(), 2u);
	EXPECT_EQ(last, (std::vector<ibString>{ ibValue(ibDateTime(2026, 5, 2)).GetString(), ibValue(ibDateTime(2026, 4, 2)).GetString() }));
	EXPECT_EQ(moments, Column(wxT("SELECT D.PointInTime AS P FROM Document.Invoice AS D WHERE D.Number IN (\"A-7\", \"A-8\") ORDER BY D.PointInTime DESC"), wxT("P")));
}

// ⭐ A UNION IS ONE STATEMENT TOO, its branches declared and stacked: a balance and what is taken from it, grouped by a field
// walked to — the query of every report of stock — was copied into memory branch by branch, and its goods read whole.
TEST_F(QueryCompositeWalk, AUnionOfBalancesIsOneStatementWhereverItIsRead)
{
	FillSettlements();
	const ibString stacked = wxT("SELECT %sB.Doc AS Doc, B.AmountBalance AS Held, 0 AS Taken FROM AccumulationRegister.Settlements.Balance(, Doc REFS Document.Invoice) AS B ")
		wxT("UNION ALL SELECT R.Doc, 0, 0 - R.AmountBalance FROM AccumulationRegister.Settlements.Balance(, Doc REFS Document.Invoice) AS R");
	const ibString text = wxT("SELECT U.Doc.Number AS N, SUM(U.Held) AS H, SUM(U.Taken) AS T, SUM(U.Held + U.Taken) AS Z FROM (") + stacked
		+ wxT(") AS U GROUP BY U.Doc.Number ORDER BY N");
	ibString onServer(text), inMemory(text);
	onServer.Replace(wxT("%s"), ibString());
	inMemory.Replace(wxT("%s"), wxT("TOP 1000 "));
	for (const wxChar* column : { wxT("N"), wxT("H"), wxT("T"), wxT("Z") }) {
		const std::vector<ibString> read = Column(onServer, column);
		EXPECT_FALSE(read.empty());
		EXPECT_EQ(read, Column(inMemory, column)) << column;
	}
	const SentToDatabase sent = MeasureSent([&] { Column(onServer, wxT("N")); });
	EXPECT_EQ(sent.m_statements, 1u) << sent;
}

// ⭐ A LEVEL OF SEVERAL FIELDS IS SORTED FIELD BY FIELD, each by its kind's order, wherever the groups are made: sorted by its
// first one, the server took all of the level's keys for its order, and the second came by its identifiers (2026-12-27).
TEST_F(QueryCompositeWalk, ALevelOfTwoFieldsIsSortedByBoth)
{
	Fill();
	for (int day = 9; day > 1; --day)   // the later, the earlier made
		NewDocument(docA, ibDateTime(2026, 6, day), ibString::Format(wxT("A-6%d"), day));
	const std::vector<ibString> sorted = Column(wxT("SELECT D.Ref AS R FROM Document.Invoice AS D ORDER BY R"), wxT("R"));
	const std::vector<ibString> levels = Column(wxT("SELECT D.Posted AS P, D.Ref AS R, COUNT(*) AS C FROM Document.Invoice AS D GROUP BY D.Posted, D.Ref ")
		wxT("ORDER BY P, R TOTALS SUM(C) BY (P, R)"), wxT("R"), {}, ibSelectKind::ibSelectKind_ByGroups);
	EXPECT_EQ(sorted.size(), 9u);
	EXPECT_EQ(sorted, levels);
	EXPECT_EQ(sorted, Column(wxT("SELECT U.P AS P, U.R AS R, SUM(U.C) AS C FROM (SELECT D.Posted AS P, D.Ref AS R, COUNT(*) AS C FROM Document.Invoice AS D ")
		wxT("GROUP BY D.Posted, D.Ref) AS U GROUP BY U.P, U.R ORDER BY P, R TOTALS SUM(C) BY (P, R)"), wxT("R"), {}, ibSelectKind::ibSelectKind_ByGroups));
}

// …AND WHATEVER ITS BRANCHES GIVE, IT GIVES WHAT THE ROWS GIVE: the same union with a TOP no row reaches is stacked in memory.
TEST_F(QueryCompositeWalk, AUnionAnswersOnTheServerAsItsRowsDo)
{
	Fill();
	NewDocument(docA, ibDateTime(2026, 5, 2), wxT("A-7"));
	const wxChar* const bodies[] = {
		wxT("SELECT %sI.Ref AS K, I.Number AS V FROM Document.Invoice AS I UNION ALL SELECT R.Ref, R.Number FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Number AS K, I.Date AS V FROM Document.Invoice AS I UNION ALL SELECT R.Number, R.Date FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Number AS K, TRUE AS V FROM Document.Invoice AS I UNION ALL SELECT R.Number, FALSE FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Number AS K, BEGINOFPERIOD(I.Date, Month) AS V FROM Document.Invoice AS I UNION ALL SELECT R.Number, ENDOFPERIOD(R.Date, Month) FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Number AS K, 0 AS V FROM Document.Invoice AS I UNION ALL SELECT R.Number, 1.25 FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Number AS K, 0 AS V FROM Document.Invoice AS I UNION ALL SELECT P.Key, P.Doc FROM InformationRegister.Payments AS P"),
		wxT("SELECT %sI.Number AS K, NULL AS V FROM Document.Invoice AS I UNION ALL SELECT R.Number, R.Ref FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Ref AS K, \"x\" AS V FROM Document.Invoice AS I UNION ALL SELECT R.Ref, R.Number FROM Document.Receipt AS R"),
		wxT("SELECT %sI.Posted AS K, COUNT(*) AS V FROM Document.Invoice AS I GROUP BY I.Posted UNION ALL SELECT R.Posted, MAX(YEAR(R.Date)) FROM Document.Receipt AS R GROUP BY R.Posted"),
		wxT("SELECT %sI.Posted AS K, 1 AS V FROM Document.Invoice AS I UNION SELECT R.Posted, 1 FROM Document.Receipt AS R"),
		wxT("SELECT %sP.Doc AS K, P.Doc.Date AS V FROM InformationRegister.Payments AS P UNION ALL SELECT I.Ref, I.Date FROM Document.Invoice AS I"),
	};
	for (const wxChar* body : bodies)
		for (const wxChar* read : { wxT("SELECT T.K AS K, T.V AS V FROM (%b) AS T"), wxT("SELECT T.K AS K, COUNT(*) AS V FROM (%b) AS T GROUP BY T.K"),
		                            wxT("SELECT T.K AS K, T.V AS V FROM (%b) AS T WHERE NOT T.V IS NULL ORDER BY K, V"), wxT("%b") }) {
			const auto rows = [&](const wxChar* top) {
				ibString text(read);
				text.Replace(wxT("%b"), body);
				text.Replace(wxT("%s"), top);
				const std::vector<ibString> keys = Column(text, wxT("K")), values = Column(text, wxT("V"));
				std::multiset<std::pair<std::string, std::string>> out;
				for (size_t i = 0; i < keys.size(); ++i)
					out.emplace(keys[i].ToStdString(), values[i].ToStdString());
				return out;
			};
			const auto onServer = rows(wxT(""));
			EXPECT_FALSE(onServer.empty()) << read << wxT(" | ") << body;
			EXPECT_EQ(onServer, rows(wxT("TOP 1000 "))) << read << wxT(" | ") << body;
		}
}

// …and joined to a nested query over a register's slice, renamed: the two are read apart and
// joined here, and the declared one is read with its declaration. Read alone it went as `SELECT * FROM q_sub0` with no
// `WITH` before it, and the engine answered "Table unknown Q_SUB0" (#908).
TEST_F(QueryCompositeWalk, ADeclaredNestedSourceJoinedToANestedSliceIsReadWithItsDeclaration)
{
	Fill(ibPeriodicity::eWithinDay);
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") }, Keys(
		wxT("SELECT T.K AS Key FROM (SELECT TOP 5 I.Ref AS X FROM Document.Invoice AS I) AS A ")
		wxT("LEFT JOIN (SELECT S.Doc AS D, S.Key AS K FROM InformationRegister.Payments.SliceLast() AS S) AS T ")
		wxT("ON A.X = T.D")));
}

// The same walk over a register's VIRTUAL table: rows the engine computes rather than reads.
TEST_F(QueryCompositeWalk, OrderByTheDateOfACompositeReferenceOverASlice)
{
	Fill(ibPeriodicity::eWithinDay);
	EXPECT_EQ(kReceiptFirst,
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments.SliceLast() AS T ORDER BY T.Doc.Date")));
}

// …and sorted by an EXPRESSION over it — a CASE computed per row, as the statement would compute it.
TEST_F(QueryCompositeWalk, OrderByAnExpressionOverASlice)
{
	Fill(ibPeriodicity::eWithinDay);
	EXPECT_EQ((std::vector<ibString>{ wxT("invoice"), wxT("receipt") }),
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments.SliceLast() AS T ")
		     wxT("ORDER BY CASE WHEN T.Key = \"invoice\" THEN 0 ELSE 1 END")));
}

// Two fields of ONE referenced document over the slice: one copy of the target holds both, and both arrive (a slice read
// `A.Benefit.Percent` and lost `A.Benefit.PerChild` once, 2026-09-11).
TEST_F(QueryCompositeWalk, TwoFieldsOfOneReferenceOverASlice)
{
	Fill(ibPeriodicity::eWithinDay);
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1") }), Column(
		wxT("SELECT T.Doc.Date AS D, T.Doc.Number AS N FROM InformationRegister.Payments.SliceLast() AS T ORDER BY D"),
		wxT("N")));
}

// A walk inside an OR over the slice: the documents it reads are copied beside the slice's rows like any other walk's.
TEST_F(QueryCompositeWalk, AnOrOfAWalkAndAFieldOverASlice)
{
	Fill(ibPeriodicity::eWithinDay);
	EXPECT_EQ(std::vector<ibString>{ wxT("receipt") },
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments.SliceLast() AS T WHERE T.Doc.Number = \"B-1\" OR T.Key = \"none\"")));
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") },
		Keys(wxT("SELECT T.Key FROM InformationRegister.Payments.SliceLast() AS T WHERE T.Doc.Number = \"Z-9\" OR T.Key = \"invoice\"")));
}

// A slice of a register subordinate to a recorder is the whole record: its recorder and line come with it (the slice
// read the period, the keys and the resources only, and lost the rest, 2026-12-18).
TEST_F(QueryCompositeWalk, ASliceOfARecordedRegisterCarriesItsRecorderAndLine)
{
	FillRecorded();
	const ibString text = wxT("SELECT T.Key AS Key, T.Recorder.Number AS N, T.LineNumber AS L ")
	                      wxT("FROM InformationRegister.Payments.SliceLast() AS T ORDER BY T.Key");
	EXPECT_EQ((std::vector<ibString>{ wxT("invoice"), wxT("receipt") }), Keys(text));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-1") }), Column(text, wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("1"), wxT("2") }), Column(text, wxT("L")));
}

// Several records of one key at one period are one record of its slice: the one no other stands past — by the recorder,
// then by the line within it. The first slice takes the other end of the same order.
TEST_F(QueryCompositeWalk, ASliceOfARecordedRegisterTakesOneRecordOfAPeriod)
{
	Build(ibPeriodicity::eWithinDay, ibWriteRegisterMode::eSubordinateRecorder);
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
	const ibValue other = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-2"));   // the register's recorder is an invoice
	const ibDateTime period(2026, 3, 5);
	Record(invoice, 1, wxT("key"), invoice, period);
	Record(invoice, 2, wxT("key"), invoice, period);
	Record(other, 1, wxT("key"), invoice, period);

	const auto recorderAndLine = [this](const ibString& slice) {
		const ibString text = wxT("SELECT T.Key AS Key, T.Recorder.Number AS N, T.LineNumber AS L ")
		                      wxT("FROM InformationRegister.Payments.") + slice + wxT("() AS T");
		const std::vector<ibString> numbers = Column(text, wxT("N")), lines = Column(text, wxT("L"));
		EXPECT_EQ(1u, numbers.size());
		EXPECT_EQ(1u, lines.size());
		return numbers.size() == 1 && lines.size() == 1 ? numbers.front() + wxT(":") + lines.front() : ibString();
	};
	// Which of the two documents is the greater is their ids' to say; whichever it is, the slices take the two ends.
	const ibString last = recorderAndLine(wxT("SliceLast")), first = recorderAndLine(wxT("SliceFirst"));
	if (last == wxT("A-2:1"))
		EXPECT_EQ(ibString(wxT("A-1:1")), first);
	else {
		EXPECT_EQ(ibString(wxT("A-1:2")), last);
		EXPECT_EQ(ibString(wxT("A-2:1")), first);
	}
}

// ⭐ A SLICE IS THE SERVER'S: joined to a table, it is a relation of the one statement the join is (2026-12-23) — read
// apart, the register was carried out whole for the few rows that met it.
TEST_F(QueryCompositeWalk, ASliceJoinedToATableIsReadInOneStatement)
{
	Fill(ibPeriodicity::eWithinDay);
	std::vector<ibString> keys;
	const SentToDatabase sent = MeasureSent([&] {
		keys = Keys(wxT("SELECT T.Key AS Key FROM Document.Invoice AS I ")
		            wxT("LEFT JOIN InformationRegister.Payments.SliceLast() AS T ON T.Doc = I.Ref"));
	});
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") }, keys);
	EXPECT_EQ(1, std::count_if(sent.m_texts.begin(), sent.m_texts.end(),
		[](const ibString& text) { return text.StartsWith(wxT("SELECT")); })) << sent;
}

// The register's virtual table, ordered by a field of the composite dimension.
TEST_F(QueryCompositeWalk, OrderByTheDateOfACompositeDimensionOverBalanceAndTurnovers)
{
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1"), wxT("A-2") }), Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS T ")
		wxT("ORDER BY T.Doc.Date"), wxT("N"), Interval()));
}

// ⭐ A WALK LEAVES A COLUMN BY ITS REFERENCE KEY (#904). A column that holds a date beside its references leads with the
// date's field, and the walk joined the documents on that field: SQLite met no row and every number came back empty, a
// server refused to compare a date with a key. Through the composite dimension, on through the invoice's contract (a
// reference of one kind that holds a date too), and asked as a condition.
TEST_F(QueryCompositeWalk, AWalkThroughAColumnHoldingADateToo_JoinsOnTheReference)
{
	heldBeside = ibValueTypes::TYPE_DATE;
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1"), wxT("A-2") }), Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Doc.Date"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("Acme"), wxT("Beta") }), Column(
		wxT("SELECT T.Doc.Contract.Counterparty AS C FROM AccumulationRegister.Settlements AS T ")
		wxT("WHERE T.Doc.Contract.Counterparty <> \"\" ORDER BY C"), wxT("C")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T ")
		wxT("WHERE T.Doc.Contract.Counterparty = \"Beta\""), wxT("N")));
}

// ⭐ A MOVEMENT STANDS AT A MOMENT - its period together with the document that wrote it: read, sorted and compared as a document's own.
TEST_F(QueryCompositeWalk, AMovementStandsAtItsPeriodAndItsRecorder)
{
	recordedByBoth = true;
	BuildSettlements();
	const ibDateTime noon(2026, 3, 10, 12, 0, 0);
	const ibValue invoice = NewDocument(docA, noon, wxT("A-1"), NewContract(wxT("Acme"))), receipt = NewDocument(docB, noon, wxT("B-1"));
	Settle(invoice, 1, invoice, 10, wxT("Acme"), noon);
	Settle(receipt, 1, invoice, 5, wxT("Acme"), noon);
	Settle(receipt, 2, invoice, 1, wxT("Acme"), ibDateTime(2026, 3, 11));
	const ibString movements = wxT("SELECT T.Recorder.Number AS N, T.PointInTime AS P FROM AccumulationRegister.Settlements AS T ");
	const std::map<ibString, ibValue> at{ { wxT("At"), ibValue(new ibValuePointInTime(noon, invoice)) } };

	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), Column(movements + wxT("WHERE T.PointInTime = &At"), wxT("N"), at));
	// Of one instant the kind decides, and only then the key: the receipt is after the invoice whatever their keys, and so is the later day.
	EXPECT_EQ(std::vector<ibString>{}, Column(movements + wxT("WHERE T.PointInTime < &At"), wxT("N"), at));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("B-1") }), Column(movements + wxT("WHERE T.PointInTime > &At"), wxT("N"), at));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1"), wxT("B-1") }), Column(movements + wxT("ORDER BY T.PointInTime"), wxT("N")));
	// …and it is the moment of the document itself, in the document's own order.
	EXPECT_EQ(Column(wxT("SELECT D.PointInTime AS P FROM Document.Invoice AS D"), wxT("P")), Column(movements + wxT("WHERE T.PointInTime = &At"), wxT("P"), at));
	EXPECT_EQ(Column(movements + wxT("ORDER BY T.PointInTime"), wxT("P")), Column(movements + wxT("ORDER BY T.Period, T.Recorder"), wxT("P")));
}

// …AND A LIST OF THEM THAT SHOWS A FIELD THROUGH THE RECORDER IS READ BY PAGES, EACH ROW ONCE. Two kinds of document at one
// instant: the rows were sorted by the recorder's key alone and the next page asked for by its kind first, so a page could begin
// with a row already shown and pass over another.
TEST_F(QueryCompositeWalk, MovementsOfOneInstantByTwoKinds_AreReadByPagesEachOnce)
{
	recordedByBoth = true;
	BuildSettlements();
	const ibDateTime noon(2026, 3, 10, 12, 0, 0);
	const int each = 5;
	for (int number = 1; number <= each; ++number) {
		const ibValue invoice = NewDocument(docA, noon, ibString::Format(wxT("A-%d"), number));
		const ibValue receipt = NewDocument(docB, noon, ibString::Format(wxT("B-%d"), number));
		Settle(invoice, 1, invoice, number, wxT("Acme"), noon);
		Settle(receipt, 1, invoice, number, wxT("Acme"), noon);
	}
	const ibSourceMetaDataScope application(cfg.get());
	ibValueDynamicList list(settlements->GetQueryable());
	ibCompositionDescription description;
	description.m_arbitraryQuery = true;
	description.SetQuery(wxT("SELECT T.Period, T.Recorder, T.LineNumber, T.Recorder.Number AS N FROM AccumulationRegister.Settlements AS T"));
	description.m_mainTable = list.GetCompositionDesc().m_mainTable;
	description.m_variants.resize(1);
	description.m_variants.front().m_settings.m_sort.Append(wxT("Period"), true);
	description.m_variants.front().m_settings.m_sort.Append(wxT("Recorder"), true);
	list.SetCompositionDesc(description);
	list.OnChildChanged();

	std::vector<ibValue> reached;
	ibDataViewItem last;
	for (int page = 0; page < 4 * each; ++page) {
		ibDataViewItemArray rows;
		list.RunComposerPage(s_constIgnoreParent, last, 2, last.IsOk() ? ibFetchDirection::Forward : ibFetchDirection::Reset, rows);
		if (rows.empty())
			break;
		for (const ibDataViewItem& item : rows) {
			const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
			ASSERT_NE(node, nullptr);
			ASSERT_FALSE(node->GetRowKey().empty());
			reached.push_back(node->GetRowKey().front());
			last = item;
		}
	}
	ASSERT_EQ(reached.size(), 2u * each);
	for (size_t at = 1; at < reached.size(); ++at)
		EXPECT_LT(reached[at - 1].CompareValueLS(reached[at]), 0) << at;   // in the references' own order, so none of them twice
}

// …AND A REGISTER NO DOCUMENT WRITES HAS ITS MOMENT SWITCHED OFF, as its recorder is, and keeps its number: read so, and as its
// write mode is changed in the studio.
TEST_F(QueryCompositeWalk, ARegisterNoDocumentWrites_HasItsMomentSwitchedOff)
{
	Build(ibPeriodicity::eWithinDay, ibWriteRegisterMode::eIndependent);
	const auto told = [this] {
		return std::make_tuple(reg->GetRegisterRecorder()->IsEnabled(), reg->GetPointInTime()->IsEnabled(),
			reg->GetQueryable()->ResolveColumnByName(wxT("PointInTime")) != nullptr);
	};
	const ibModelId number = reg->GetPointInTime()->GetMetaId();
	EXPECT_NE(number, 0);
	EXPECT_EQ(told(), std::make_tuple(false, false, false));
	EXPECT_TRUE(ibPropertyGate::SetValue(reg, reg->GetProperty(ibT("WriteMode")), ibVariant(static_cast<long>(ibWriteRegisterMode::eSubordinateRecorder)), nullptr));
	EXPECT_EQ(told(), std::make_tuple(true, true, true));
	EXPECT_EQ(reg->GetPointInTime()->GetMetaId(), number);
}

// …AND A COLUMN THAT IS ITS KEY WHOLE IS LEFT BY THAT FIELD. A section's `Ref` keeps the invoice's key in a field of its
// own and has no slot of the key's role, so a walk that asked for that slot alone had nothing to join on. Read, grouped
// by, asked as a condition, and on through the contract that holds a date too, where the walk forks.
TEST_F(QueryCompositeWalk, AWalkThroughASectionsRef_JoinsOnItsOneField)
{
	heldBeside = ibValueTypes::TYPE_DATE;
	BuildSettlements();
	const ibValue acme = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"), NewContract(wxT("Acme")));
	const ibValue beta = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), NewContract(wxT("Beta")));
	NewLine(acme, 1, 4);
	NewLine(acme, 2, 6);
	NewLine(beta, 1, 3);
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-1"), wxT("A-2") }), Column(
		wxT("SELECT L.Ref.Number AS N FROM Document.Invoice.Lines AS L ORDER BY L.Ref.Date, L.Quantity"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("10"), wxT("3") }), Column(
		wxT("SELECT L.Ref.Number AS N, SUM(L.Quantity) AS Q FROM Document.Invoice.Lines AS L ")
		wxT("GROUP BY L.Ref.Number ORDER BY N"), wxT("Q")));
	EXPECT_EQ((std::vector<ibString>{ wxT("3") }), Column(
		wxT("SELECT L.Quantity AS Q FROM Document.Invoice.Lines AS L WHERE L.Ref.Number = \"A-2\""), wxT("Q")));
	EXPECT_EQ((std::vector<ibString>{ wxT("Acme"), wxT("Acme"), wxT("Beta") }), Column(
		wxT("SELECT L.Ref.Contract.Counterparty AS C FROM Document.Invoice.Lines AS L ORDER BY C"), wxT("C")));
	EXPECT_EQ((std::vector<ibString>{ wxT("3") }), Column(
		wxT("SELECT L.Quantity AS Q FROM Document.Invoice.Lines AS L ")
		wxT("WHERE L.Ref.Contract.Counterparty = \"Beta\""), wxT("Q")));
}

// A section's `Ref` — a raw reference, sixteen bytes and a target — selected under a name is the reference: in an IN
// over the lines, in a nested query TOP keeps nested, beside a JOIN. It was read by the name alone, and matched
// nothing, came back empty, and came back as its bytes spelled as text (2026-12-21).
TEST_F(QueryCompositeWalk, ASectionsRefSelectedUnderAName_IsTheReference)
{
	BuildSettlements();
	const ibValue acme = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"), NewContract(wxT("Acme")));
	const ibValue beta = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), NewContract(wxT("Beta")));
	NewLine(acme, 1, 4);
	NewLine(beta, 1, 3);
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), Column(
		wxT("SELECT I.Number AS N FROM Document.Invoice AS I ")
		wxT("WHERE I.Ref IN (SELECT L.Ref FROM Document.Invoice.Lines AS L WHERE L.Quantity = 3)"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), Column(
		wxT("SELECT I.Number AS N FROM Document.Invoice AS I ")
		wxT("WHERE I.Ref IN (SELECT L.Ref AS R FROM Document.Invoice.Lines AS L WHERE L.Quantity = 4)"), wxT("N")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), Column(
		wxT("SELECT X.R.Number AS N ")
		wxT("FROM (SELECT TOP 5 L.Ref AS R FROM Document.Invoice.Lines AS L WHERE L.Quantity = 3) AS X"), wxT("N")));
	const ibString joined = wxT("SELECT L.Ref AS R, I.Ref AS IR FROM Document.Invoice.Lines AS L ")
		wxT("LEFT JOIN Document.Invoice AS I ON I.Ref = L.Ref WHERE L.Quantity = 3");
	EXPECT_EQ(Column(joined, wxT("IR")), Column(joined, wxT("R")));
}

// Grouped by a walk through the reference of several kinds and sorted by it: the key binds the kind's typed empty
// (`COALESCE(…, ?)`), so the sort names it by its place, as the GROUP BY does — written out again, Firebird refused
// the statement (-104, 2026-12-21).
TEST_F(QueryCompositeWalk, AGroupedWalkThroughSeveralKindsIsSortedByItsPlace)
{
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-2"), wxT("B-1") }), Column(
		wxT("SELECT T.Doc.Number AS N, COUNT(*) AS C FROM AccumulationRegister.Settlements AS T ")
		wxT("GROUP BY T.Doc.Number ORDER BY N"), wxT("N")));
}

// …and filtered, inside the virtual table's own condition, by a field of the composite dimension.
TEST_F(QueryCompositeWalk, AConditionOfBalanceAndTurnoversWalksTheCompositeDimension)
{
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder, , ")
		wxT("Doc.Number = \"A-1\") AS T"), wxT("N"), Interval()));
}

// Grouped by the composite dimension and ordered by a field of it: the key fixes the document, so the
// sort walks on from the key. The sort was dropped without a word, and the rows came back in the
// order the server liked (#410).
TEST_F(QueryCompositeWalk, AGroupedQueryOrdersByTheDateOfItsCompositeKey)
{
	FillSettlements();
	const ibString query =
		wxT("SELECT T.Doc AS Doc, T.Doc.Number AS N, SUM(T.AmountClosingBalance) AS S ")
		wxT("FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS T ")
		wxT("GROUP BY T.Doc ORDER BY T.Doc.Date");
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1"), wxT("A-2") }), Column(query, wxT("N"), Interval()));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2"), wxT("A-1"), wxT("B-1") }),
		Column(query + wxT(" DESC"), wxT("N"), Interval()));
}

// …and the same through a key of ONE type, the recorder.
TEST_F(QueryCompositeWalk, AGroupedQueryOrdersByTheDateOfItsReferenceKey)
{
	FillSettlements();
	const ibString query =
		wxT("SELECT T.Recorder AS R, T.Recorder.Number AS N, SUM(T.AmountClosingBalance) AS S ")
		wxT("FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS T ")
		wxT("GROUP BY T.Recorder ORDER BY T.Recorder.Date");
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-2") }), Column(query, wxT("N"), Interval()));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2"), wxT("A-1") }),
		Column(query + wxT(" DESC"), wxT("N"), Interval()));
}

// ⭐ A READER BY PLACE IS HANDED THE OUTPUTS IT WROTE (#871). A select that takes the recorder of turnovers by recorder
// and leaves the period carries the period along, for a reader by name; a union's branch handed it counted one column
// more than it wrote, the second branch's columns were not named by the first's, and its every resource came back
// Null. `IN (SELECT S.Recorder …)` was refused as a select of two columns.
TEST_F(QueryCompositeWalk, AUnionAndAnInReadTurnoversByRecorderAsWritten)
{
	FillSettlements();
	std::vector<ibString> amounts = Column(
		wxT("SELECT T.Recorder AS R, T.AmountReceipt AS V FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS T ")
		wxT("UNION ALL SELECT T.Recorder, T.AmountTurnover FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS T"),
		wxT("V"), Interval());
	std::sort(amounts.begin(), amounts.end());
	// A recorder a row: the document it settles is named by nobody and splits nothing (#848), so 10 and 5 are one 15.
	EXPECT_EQ((std::vector<ibString>{ wxT("15"), wxT("15"), wxT("7"), wxT("7") }), amounts);

	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T WHERE T.Recorder IN ")
		wxT("(SELECT S.Recorder FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS S WHERE S.AmountReceipt = 7)"),
		wxT("N"), Interval()));
}

// A comparison value moved by a period from a parameter — the ages of a stock report: what came in after the report
// date less a month, in a CASE of the WHERE as in a plain condition. It was refused as "expected a literal or a
// parameter as the comparison value" (#964).
TEST_F(QueryCompositeWalk, AComparisonValueMovedByAPeriodFromAParameter)
{
	FillSettlements();
	std::map<ibString, ibValue> parameters = Interval();
	parameters[wxT("Name")] = ibValue(ibString(wxT("N-A-1")));
	const auto count = [&](const ibString& where) {
		return Column(ibString(wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T WHERE ")) + where,
		              wxT("N"), parameters).size();
	};
	EXPECT_EQ(3u, count(wxT("T.Period > DATEADD(&From, Day, 5)")));
	EXPECT_EQ(0u, count(wxT("T.Period > DATEADD(&From, Day, 10)")));
	EXPECT_EQ(3u, count(wxT("CASE WHEN T.Period > DATEADD(&To, Month, -1) AND T.Period <= &To THEN 4 ELSE 1 END IN (4)")));
	EXPECT_EQ(3u, count(wxT("T.Period >= BEGINOFPERIOD(&To, Month) AND T.Period <= ENDOFPERIOD(&From, Month)")));

	// …and any other call over constants, one inside another, and a condition of constants alone.
	EXPECT_EQ(3u, count(wxT("YEAR(T.Period) = YEAR(&To)")));
	EXPECT_EQ(0u, count(wxT("MONTH(T.Period) = MONTH(DATEADD(&To, Month, 1))")));
	EXPECT_EQ(0u, count(wxT("T.Period > DATEADD(&From, Day, DATEDIFF(&From, &To, Day))")));
	EXPECT_EQ(3u, count(wxT("DATEDIFF(&From, &To, Day) = 30")));
	EXPECT_EQ(0u, count(wxT("BEGINOFPERIOD(&To, Month) > &From")));
	EXPECT_EQ(1u, count(wxT("T.Doc.Number = SUBSTRING(&Name, 3, 3)")));
}

// Turnovers by record joined to the register's own table on the recorder and the line (a condition on a field the
// turnovers do not carry), their receipt and expense taken in one figure twice. The line number came twice into the
// joined read, as the turnovers' own field and as the key's, and Firebird refused it (#963).
TEST_F(QueryCompositeWalk, TurnoversByRecordJoinedToTheirTableOnTheLine)
{
	FillSettlements();
	std::vector<ibString> amounts;
	const SentToDatabase sent = MeasureSent([&] {
		amounts = Column(
			wxT("SELECT T.Doc AS D, CASE WHEN SUM(T.AmountReceipt - T.AmountExpense) > 0 THEN SUM(T.AmountReceipt - T.AmountExpense) ")
			wxT("ELSE 0 END AS V, T.Recorder ")
			wxT("FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Record, ) AS T ")
			wxT("INNER JOIN AccumulationRegister.Settlements AS S ON T.Recorder = S.Recorder AND T.LineNumber = S.LineNumber ")
			wxT("WHERE S.Counterparty = \"Acme\" GROUP BY T.Doc, T.Recorder"),
			wxT("V"), Interval());
	});
	std::sort(amounts.begin(), amounts.end());
	EXPECT_EQ((std::vector<ibString>{ wxT("10"), wxT("5"), wxT("7") }), amounts);
	// a field given twice in a derived table is refused by a server (Firebird) — SQLite takes it, so it is read off the text
	// (a field read off a table, `Qual.fld AS j0_fld`; the statement over it names it again as itself)
	for (const ibString& text : sent.m_texts) {
		std::map<ibString, int> named;
		wxString rest = text;
		for (int at = rest.Find(wxT(" AS j")); at != wxNOT_FOUND; at = rest.Find(wxT(" AS j"))) {
			const ibString read = rest.Left(at).AfterLast(wxT(' '));
			rest = rest.Mid(at + 4);
			const ibString alias = rest.BeforeFirst(wxT(',')).BeforeFirst(wxT(' ')).BeforeFirst(wxT(')'));
			if (read.Find(wxT('.')) != wxNOT_FOUND)
				EXPECT_EQ(1, ++named[alias]) << alias << " in " << text;
		}
	}
}

// ⭐ A TOTAL OF AN OPENING IS THE GROUP'S OPENING, once a key however many rows a join repeats it on (#834) — where the
// field says it is one. A figure computed over a balance is a figure (a SUM of openings over several moments is no
// opening), and `ROLE OPENING` says what it is: the receipt's opening, joined to both documents that moved it, is 5.
TEST_F(QueryCompositeWalk, ATotalOfAFieldSaidToBeAnOpeningIsTakenOnceAKey)
{
	BuildSettlements();
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
	const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
	const ibValue later   = NewDocument(docA, ibDateTime(2026, 3, 15), wxT("A-3"));
	const ibValue latest  = NewDocument(docA, ibDateTime(2026, 3, 16), wxT("A-4"));
	Settle(invoice, 1, receipt, 5);
	Settle(later, 1, receipt, 1, wxT("Acme"), ibDateTime(2026, 3, 15));
	Settle(latest, 1, receipt, 2, wxT("Acme"), ibDateTime(2026, 3, 16));
	const std::map<ibString, ibValue> interval = {
		{ wxT("From"), ibValue(ibDateTime(2026, 3, 11)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	const auto overall = [&](const ibString& role) {
		const std::vector<ibString> read = Column(
			ibString(wxT("SELECT T.Recorder AS R, T.Doc AS P, SUM(ISNULL(O.AmountBalance, 0)) ")) + role + wxT(" AS B ")
			wxT("FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS T ")
			wxT("LEFT JOIN AccumulationRegister.Settlements.Balance(&From) AS O ON T.Doc = O.Doc ")
			wxT("GROUP BY T.Recorder, T.Doc TOTALS SUM(B) BY OVERALL"), wxT("B"), interval, ibSelectKind::ibSelectKind_ByGroups);
		return read.empty() ? ibString() : read.front();   // the overall row, first by groups
	};
	EXPECT_EQ(ibString(wxT("5")), overall(wxT("ROLE OPENING"))) << "the receipt's opening, once";
	EXPECT_EQ(ibString(wxT("10")), overall(wxT(""))) << "…and a figure unsaid is added up, a row a document";
}

// ⭐ A BALANCE SUMMED A DOCUMENT IS THAT DOCUMENT'S BALANCE: grouped by the moment it stands at, the fold keeps the field's
// role, and totals over it take the first opening and the last closing, never their sum. And a recorder read alone is a
// moment by its date: documents compared by their references closed the interval at whichever sorted last (#977).
TEST_F(QueryCompositeWalk, TotalsOverBalancesFoldedByRecorderTakeTheFirstAndTheLast)
{
	BuildSettlements();
	const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
	for (int day = 3; day <= 12; ++day)
		Settle(NewDocument(docA, ibDateTime(2026, 3, day), ibString::Format(wxT("A-%d"), day)), 1, receipt, day, wxT("Acme"), ibDateTime(2026, 3, day));
	const std::map<ibString, ibValue> interval = {
		{ wxT("From"), ibValue(ibDateTime(2026, 3, 4)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	const auto overall = [&](const ibString& nested) {
		ibString told;
		for (const wxChar* column : { wxT("O"), wxT("C") }) {
			const std::vector<ibString> read = Column(wxT("SELECT T.D AS D, T.R AS R, T.O AS O, T.C AS C FROM (") + nested
				+ wxT(") AS T TOTALS SUM(O), SUM(C) BY OVERALL"), column, interval, ibSelectKind::ibSelectKind_ByGroups);
			told << (read.empty() ? ibString() : read.front()) << wxT(" ");
		}
		return told;
	};
	const ibString from = wxT(" FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS B");
	const ibString expected = wxT("3 75 ");   // 3 before the interval, 4 + … + 12 within it
	EXPECT_EQ(expected, overall(wxT("SELECT B.Doc AS D, B.Recorder AS R, B.AmountOpeningBalance AS O, B.AmountClosingBalance AS C") + from));
	EXPECT_EQ(expected, overall(wxT("SELECT B.Doc AS D, B.Recorder AS R, SUM(B.AmountOpeningBalance) AS O, SUM(B.AmountClosingBalance) AS C")
		+ from + wxT(" GROUP BY B.Doc, B.Recorder")));
	EXPECT_EQ(expected, overall(wxT("SELECT B.Doc AS D, B.Recorder AS R, SUM(B.AmountOpeningBalance) ROLE OPENING AS O, "
		"SUM(B.AmountClosingBalance) ROLE CLOSING AS C") + from + wxT(" GROUP BY B.Doc, B.Recorder")));
}

// ⭐ A FIGURE OVER ONE LEVEL IS THE SAME WHOEVER FOLDS IT: the server with the rest of the figures, or the detail rows here - where an
// average beside it sends them, which groups do not add up to. Every node with its own figure and its area's.
TEST_F(QueryCompositeWalk, AFigureOverALevelIsTheSameFoldedByTheServer)
{
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	BuildSettlements();
	const ibValue first = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1")), second = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"));
	const ibValue by = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"));
	int line = 0;
	for (const auto& [who, doc, amount] : std::vector<std::tuple<ibString, ibValue, int>>{ { wxT("Acme"), first, 10 }, { wxT("Acme"), first, 5 },
			{ wxT("Acme"), second, 25 }, { wxT("Bolt"), first, 7 }, { wxT("Bolt"), second, 3 }, { wxT("Bolt"), second, 0 } })
		Settle(by, ++line, doc, amount, who);
	const auto figures = [&](const ibString& more) {
		const ibString text = wxT("SELECT S.Counterparty AS Who, S.Doc AS Doc, S.Amount AS X FROM AccumulationRegister.Settlements AS S "
			"TOTALS SUM(X) AS Own, SUM(X) OVER Who AS Whole, COUNT(X) OVER Who AS Lines, MAX(X) OVER Who AS Most, "
			"SUM(X) * 100 / SUM(X) OVER Who AS Share, SUM(X) * 100 / SUM(X) OVER OVERALL AS Part") + more + wxT(" BY Who, Doc");
		ibString told;
		for (const wxChar* column : { wxT("Own"), wxT("Whole"), wxT("Lines"), wxT("Most"), wxT("Share"), wxT("Part") })
			for (const ibString& one : Column(text, column, {}, ibSelectKind::ibSelectKind_ByGroups, 2))
				told << one << wxT(" ");
		return told;
	};
	// …and a second figure over one field does not count what is not there.
	EXPECT_EQ((std::vector<ibString>{ wxT("2"), wxT("1") }), Column(wxT("SELECT S.Counterparty AS Who, CASE WHEN S.Amount > 6 THEN S.Amount END AS X "
		"FROM AccumulationRegister.Settlements AS S TOTALS SUM(X) AS Own, COUNT(X) AS Lines BY Who"), wxT("Lines"), {},
		ibSelectKind::ibSelectKind_ByGroups));
	const ibString server = figures(wxEmptyString);
	EXPECT_EQ(server, figures(wxT(", AVG(X) AS Mean")));
	EXPECT_NE(server.Find(wxT("40")), wxNOT_FOUND) << server.ToStdString();
	// …a share is of its level, and of the whole.
	EXPECT_NE(server.Find(wxT("100 37.5 62.5 ")), wxNOT_FOUND) << server.ToStdString();
	EXPECT_NE(server.Find(wxT("80 30 50 ")), wxNOT_FOUND) << server.ToStdString();
	// …a level whose field is not selected is the level all the same, as a report writes it.
	EXPECT_EQ((std::vector<ibString>{ wxT("40"), wxT("10") }), Column(wxT("SELECT S.Amount AS X FROM AccumulationRegister.Settlements AS S "
		"TOTALS SUM(X) AS Own, SUM(X) OVER Counterparty AS Whole BY Counterparty, Doc"), wxT("Whole"), {}, ibSelectKind::ibSelectKind_ByGroups));
}

// ⭐ …AND A REPORT OF SUCH FIGURES READS ITS GROUPS, NOT ITS RECORDS: the figure over a level is folded where the rest are, so a share
// costs no more than the sum it is made of. It brought every record here (2027-01-01: 2.3 s without a share, 22 s with one, of two million; 2.3 s now).
TEST_F(QueryCompositeWalk, AReportWithAShareReadsItsGroups)
{
	ThreadSpeaks english{ ibString() };   // whatever the machine speaks
	BuildSettlements();
	const ibValue first = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1")), second = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"));
	const ibValue by = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"));
	int line = 0;
	for (const auto& [who, doc, amount, day] : std::vector<std::tuple<ibString, ibValue, int, int>>{
			{ wxT("Acme"), first, 10, 1 }, { wxT("Acme"), first, 5, 1 }, { wxT("Acme"), second, 25, 2 },
			{ wxT("Bolt"), first, 7, 1 }, { wxT("Bolt"), second, 3, 2 }, { wxT("Bolt"), second, 0, 2 } })
		Settle(by, ++line, doc, amount, who, ibDateTime(2026, 3, day));
	// Every line of the report with its figures; `sent` is what it took to read them.
	const auto report = [&](const ibGroupLineDescription& under, bool withDistinct, SentToDatabase& sent) {
		const ibSourceMetaDataScope application(cfg.get());
		ibDataDBComposer composer;
		composer.SetMetaData(cfg.get());
		composer.FromText(wxT("SELECT S.Counterparty AS Who, S.Doc AS Doc, S.Period AS Day, S.Amount AS X FROM AccumulationRegister.Settlements AS S"));
		composer.Resource(wxT("SUM"), wxT("X"));
		composer.Resource({ wxT("SUM"), wxT("X"), wxT("Whole"), wxT("Who") });
		composer.Resource({ wxT("COUNT"), wxT("X"), wxT("Lines"), wxT("Who") });
		composer.Resource({ wxT("MIN"), wxT("X"), wxT("Least"), wxT("Who") });
		composer.Resource({ wxT("MAX"), wxT("X"), wxT("Most"), wxT("Who") });
		composer.Resource({ ibString(), wxT("SUM(X) * 100 / SUM(X) OVER Who"), wxT("Share") });
		composer.Resource({ ibString(), wxT("SUM(X) * 100 / SUM(X) OVER OVERALL"), wxT("Part") });
		composer.Resource({ ibString(), wxT("COUNT(*)"), wxT("Records") });
		if (withDistinct)
			composer.Resource({ ibString(), wxT("COUNT(DISTINCT X)"), wxT("Kinds") });
		for (const wxChar* name : { wxT("X"), wxT("Whole"), wxT("Lines"), wxT("Least"), wxT("Most"), wxT("Share"), wxT("Part"), wxT("Records"), wxT("Kinds") })
			if (withDistinct || !ibString(wxT("Kinds")).IsSameAs(name))
				composer.CommonSelected().push_back(ibSelectedFieldDescription::Field(name));
		ibLevelDescription outer, inner;
		outer.m_settings.m_group.Append(wxT("Who"));
		inner.m_settings.m_group.m_lines.push_back(under);
		ibDataComposer::Output& output = composer.Outputs().front();
		output.m_rowGroups = { outer, inner };
		ibGroupingComposeDriver lines;
		output.m_driver = &lines;
		sent = MeasureSent([&] { EXPECT_TRUE(composer.Run()); });
		std::multiset<std::string> told;
		for (const ibComposedNode& node : lines.Lines()) {
			ibString figures = ibString::Format(wxT("%d:"), node.m_level);
			for (size_t i = 2; i < 10; ++i)   // after the two levels' own, in the order the resources stand
				figures << wxT(" ") << node.m_values[i].GetString();
			told.insert(figures.ToStdString());
		}
		return told;
	};
	ibGroupLineDescription document, month;
	document.m_path = wxT("Doc");
	month.m_path = wxT("Day");
	month.m_periods.m_unit = wxT("DAY");
	for (const ibGroupLineDescription& under : { document, month }) {
		SentToDatabase server, memory;
		const std::multiset<std::string> folded = report(under, /*withDistinct*/ false, server);
		EXPECT_EQ(folded, report(under, /*withDistinct*/ true, memory)) << under.m_path;
		EXPECT_EQ(folded.size(), 7u) << "the report's own line, two counterparties and two lines under each: " << under.m_path;
		EXPECT_EQ(folded.count("1: 40 40 3 5 25 100 80 3"), 1u) << under.m_path;
		EXPECT_EQ(folded.count("2: 25 40 3 5 25 62.5 50 1"), 1u) << under.m_path;
		// (…and beside the documents' groups, the three documents they are shown by.)
		const std::uint64_t shown = under.m_path == document.m_path ? 3 : 0;
		EXPECT_EQ(server.m_rows, 4u + shown) << under.m_path << "\n" << server;
		EXPECT_EQ(memory.m_rows, 6u) << "the different ones are told from the records, or this compares the server with itself: " << under.m_path << "\n" << memory;
	}
}

// AN INNER JOIN BY ANY CONDITION — `ON A.x = B.y OR A.x = B.z` — is every pair the condition holds for (2026-12-30); an outer
// one still takes a key, and says so.
TEST_F(QueryCompositeWalk, AnInnerJoinTakesAnyCondition)
{
	BuildSettlements();
	NewDocument(docA, ibDateTime(2026, 3, 1), wxT("N-1"));
	NewDocument(docA, ibDateTime(2026, 3, 2), wxT("N-2"));
	NewDocument(docB, ibDateTime(2026, 3, 9), wxT("N-1"));   // by the number
	NewDocument(docB, ibDateTime(2026, 3, 2), wxT("N-7"));   // by the date
	NewDocument(docB, ibDateTime(2026, 3, 8), wxT("N-8"));   // by neither
	const ibString text = wxT("SELECT A.Number + \"/\" + B.Number AS P FROM Document.Invoice AS A %s JOIN Document.Receipt AS B "
		"ON A.Number = B.Number OR A.Date = B.Date ORDER BY P");
	EXPECT_EQ((std::vector<ibString>{ wxT("N-1/N-1"), wxT("N-2/N-7") }), Column(ibString::Format(text, wxT("INNER")), wxT("P")));
	EXPECT_ANY_THROW(Column(ibString::Format(text, wxT("LEFT")), wxT("P")));
}

// ⭐ WHAT KEEPS A BALANCE APART COMES UP WITH IT, however many queries stand over the one that reads it: a key read only to
// join by, a field the author's query puts out and its reader does not name. A field read beside a table's balance is no key of it,
// and a balance the query says itself is kept apart by the fields it reads, never by a figure (2026-12-30).
TEST_F(QueryCompositeWalk, WhatKeepsABalanceApartComesUpThroughEveryQueryOverIt)
{
	BuildSettlements();
	const ibValue first  = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
	const ibValue second = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-2"));
	int number = 0;
	const auto settle = [&](int day, const ibValue& doc, int amount) {
		Settle(NewDocument(docA, ibDateTime(2026, 3, day), ibString::Format(wxT("A-%d"), ++number)), 1, doc, amount, wxT("Acme"), ibDateTime(2026, 3, day));
	};
	settle(3, first, 10); settle(3, second, 20);     // before the interval: 30
	settle(5, first, 1);  settle(6, second, 2);  settle(7, first, 4);
	const std::map<ibString, ibValue> interval = {
		{ wxT("From"), ibValue(ibDateTime(2026, 3, 4)) }, { wxT("To"), ibValue(ibDateTime(2026, 3, 31)) } };
	const auto overall = [&](const ibString& nested, const ibString& beside) {
		ibString told;
		for (const wxChar* column : { wxT("O"), wxT("C") }) {
			const std::vector<ibString> read = Column(wxT("SELECT T.O AS O, T.C AS C") + beside + wxT(" FROM (") + nested
				+ wxT(") AS T TOTALS SUM(O), SUM(C) BY OVERALL"), column, interval, ibSelectKind::ibSelectKind_ByGroups);
			told << (read.empty() ? ibString() : read.front()) << wxT(" ");
		}
		return told;
	};
	const ibString figures = wxT(", B.Recorder AS R, B.AmountOpeningBalance AS O, B.AmountClosingBalance AS C");
	const ibString table = wxT("AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS B");
	const ibString expected = wxT("30 37 ");
	// …the key its reader does not name, and a walk from the moment beside it, which is no key
	EXPECT_EQ(expected, overall(wxT("SELECT B.Doc AS D, B.Recorder.Number AS N") + figures + wxT(" FROM ") + table, ibString()));
	EXPECT_EQ(expected, overall(wxT("SELECT B.Doc AS D, B.Recorder.Number AS N") + figures + wxT(" FROM ") + table, wxT(", T.N AS N")));
	// …the key read to join by, another table's field put out for it
	const ibString joined = wxT("SELECT G.Number AS N") + figures + wxT(" FROM Document.Receipt AS G INNER JOIN ") + table + wxT(" ON B.Doc = G.Ref");
	EXPECT_EQ(expected, overall(joined, ibString()));
	EXPECT_EQ(expected, overall(joined, wxT(", T.N AS N")));
	EXPECT_EQ(expected, overall(wxT("SELECT Q.N AS N, Q.R AS R, Q.O AS O, Q.C AS C FROM (") + joined + wxT(") AS Q"), ibString()));
	// …and a balance said by the query, its key without a word: the figure beside it is none
	const ibString said = wxT("SELECT B.Doc.Number AS N, B.Period ROLE PERIOD 1 AS P, B.Recorder ROLE PERIOD 2 AS R, B.AmountReceipt + 0 AS A, "
		"B.AmountOpeningBalance + 0 ROLE OPENING AS O, B.AmountClosingBalance + 0 ROLE CLOSING AS C FROM ") + table;
	EXPECT_EQ(expected, overall(said, ibString()));
	EXPECT_EQ(expected, overall(said, wxT(", T.A AS A")));
}

// The door's own rule, asked of the door: a sort's walk is grouped by only where it goes on from a key. The query
// language refuses the other sort itself; the door is everyone's — a report's levels, a list, a script — and a walk no
// key fixes, grouped by, would split the groups: one total a row per document.
TEST_F(QueryCompositeWalk, ASortThatWalksOnFromNoKeyKeepsTheGroups)
{
	BuildSettlements();
	const std::shared_ptr<const ibBackendQueryColumn> doc = settled->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> recorder = settlements->GetRegisterRecorder()->GetQueryColumn();
	const std::shared_ptr<const ibBackendQueryColumn> amount = settlements->GetResourceArrayObject().front()->GetQueryColumn();
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> docDate{ doc, docA->GetDocumentDate()->GetQueryColumn() };

	ibDataQueryBuilder onFromTheKey;
	onFromTheKey.From(settlements->GetQueryable());
	onFromTheKey.GroupBy(doc);
	onFromTheKey.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, amount, wxT("S"));
	onFromTheKey.OrderBy(docDate, true);
	EXPECT_EQ(onFromTheKey.GetGroupBy().size(), 2u) << "the walk on from the key is a key as well";

	ibDataQueryBuilder onFromAnother;
	onFromAnother.From(settlements->GetQueryable());
	onFromAnother.GroupBy(recorder);
	onFromAnother.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, amount, wxT("S"));
	onFromAnother.OrderBy(docDate, true);
	EXPECT_EQ(onFromAnother.GetGroupBy().size(), 1u) << "a walk on from what is not a key adds no group";

	ibDataQueryBuilder noKey;
	noKey.From(settlements->GetQueryable());
	noKey.Aggregate(ibDataQueryBuilder::AggregateFn::Sum, amount, wxT("S"));
	noKey.OrderBy(docDate, true);
	EXPECT_TRUE(noKey.GetGroupBy().empty()) << "one total stays one";
}

// A FIELD REACHED THROUGH A REFERENCE OF SEVERAL KINDS IS GROUPED BY, SORTED BY AND FOLDED as one through a reference of
// one kind is (#696). The key was grouped by, but a sort by that walk asked the single-kind join and was refused, and so
// was an aggregate of it - while the same walk selected, or folded over a subquery that selected it, was read.
TEST_F(QueryCompositeWalk, GroupedByTheDateOfACompositeReferenceUnderAName_SortedByIt)
{
	Fill();
	EXPECT_EQ(kReceiptFirst, Keys(wxT("SELECT T.Doc.Date AS D, MAX(T.Key) AS Key FROM InformationRegister.Payments AS T ")
		wxT("GROUP BY T.Doc.Date ORDER BY T.Doc.Date")));
	EXPECT_EQ(kReceiptFirst, Keys(wxT("SELECT T.Doc.Date AS D, MAX(T.Key) AS Key FROM InformationRegister.Payments AS T ")
		wxT("GROUP BY T.Doc.Date ORDER BY D")));
}

TEST_F(QueryCompositeWalk, GroupedByTheDateOfACompositeReference_SortedByIt)
{
	Fill();
	EXPECT_EQ(kReceiptFirst, Keys(wxT("SELECT MAX(T.Key) AS Key FROM InformationRegister.Payments AS T ")
		wxT("GROUP BY T.Doc.Date ORDER BY T.Doc.Date")));
	EXPECT_EQ((std::vector<ibString>{ wxT("invoice"), wxT("receipt") }), Keys(wxT("SELECT MAX(T.Key) AS Key FROM InformationRegister.Payments AS T ")
		wxT("GROUP BY T.Doc.Date ORDER BY T.Doc.Date DESC"))) << "the order is the sort's, not the server's";
}

TEST_F(QueryCompositeWalk, AnAggregateOfTheDateOfACompositeReference_IsItsSubquerysAnswer)
{
	Fill();
	for (const ibString& fn : { ibString(wxT("MAX")), ibString(wxT("MIN")) }) {
		const std::vector<ibString> direct = Keys(wxT("SELECT ") + fn + wxT("(T.Doc.Date) AS Key FROM InformationRegister.Payments AS T"));
		const std::vector<ibString> nested = Keys(wxT("SELECT ") + fn + wxT("(S.D) AS Key FROM ")
			wxT("(SELECT T.Doc.Date AS D FROM InformationRegister.Payments AS T) AS S"));
		ASSERT_EQ(direct.size(), 1u) << fn;
		EXPECT_FALSE(direct.front().IsEmpty()) << fn;
		EXPECT_EQ(direct, nested) << fn;
	}
	EXPECT_NE(Keys(wxT("SELECT MAX(T.Doc.Date) AS Key FROM InformationRegister.Payments AS T")),
		Keys(wxT("SELECT MIN(T.Doc.Date) AS Key FROM InformationRegister.Payments AS T"))) << "the two documents' dates differ";
}

// …AND THE LEAST AND THE GREATEST OF THE REFERENCE ITSELF ARE THE ONES A SORT BY IT PUTS FIRST AND LAST, and over a group
// of one record its own: a field of several kinds is folded by the key, as a sort by it orders it, and the type comes
// from the same row. It was refused for having no one order — while the sort by it had one.
TEST_F(QueryCompositeWalk, TheLeastAndGreatestOfACompositeReference_AreTheOnesItsSortPutsFirstAndLast)
{
	Fill();
	const std::vector<ibString> least = Keys(wxT("SELECT TOP 1 T.Doc AS Key FROM InformationRegister.Payments AS T ORDER BY T.Doc"));
	const std::vector<ibString> greatest = Keys(wxT("SELECT TOP 1 T.Doc AS Key FROM InformationRegister.Payments AS T ORDER BY T.Doc DESC"));
	ASSERT_EQ(least.size(), 1u);
	ASSERT_EQ(greatest.size(), 1u);
	ASSERT_NE(least, greatest) << "the two documents are two references";
	EXPECT_EQ(least, Keys(wxT("SELECT MIN(T.Doc) AS Key FROM InformationRegister.Payments AS T")));
	EXPECT_EQ(greatest, Keys(wxT("SELECT MAX(T.Doc) AS Key FROM InformationRegister.Payments AS T")));

	// A group of one record: its own document, of whichever kind it is.
	EXPECT_EQ(Keys(wxT("SELECT T.Doc AS Key FROM InformationRegister.Payments AS T ORDER BY T.Key")),
		Keys(wxT("SELECT T.Key AS K, MAX(T.Doc) AS Key FROM InformationRegister.Payments AS T GROUP BY T.Key ORDER BY T.Key")));
	EXPECT_EQ(Keys(wxT("SELECT T.Doc AS Key FROM InformationRegister.Payments AS T ORDER BY T.Key")),
		Keys(wxT("SELECT T.Key AS K, MIN(T.Doc) AS Key FROM InformationRegister.Payments AS T GROUP BY T.Key ORDER BY T.Key")));

	// …and over a nested query that groups, read as the server's declaration.
	const ibString nested = wxT(" FROM (SELECT P.Key AS Key, P.Doc AS Doc FROM InformationRegister.Payments AS P GROUP BY P.Key, P.Doc) AS T");
	EXPECT_EQ(greatest, Keys(wxT("SELECT MAX(T.Doc) AS Key") + nested));
	EXPECT_EQ(Keys(wxT("SELECT T.Doc AS Key FROM InformationRegister.Payments AS T ORDER BY T.Key")),
		Keys(wxT("SELECT T.Key AS K, MAX(T.Doc) AS Key") + nested + wxT(" GROUP BY T.Key ORDER BY T.Key")));
}

// ⭐ ISNULL OF A FIELD OF SEVERAL KINDS, COMPARED WITH A REFERENCE, IS COMPARED AS THE FIELD IS — every field of its
// spread, the reference written as the field writes it — in WHERE and in a CASE's WHEN. Reduced to the layout's first
// field it compared that field with the reference cast to a number: Firebird refused the statement ("Datatypes are not
// comparable in expression CASE"), SQLite found nothing. The NULL is the one a LEFT JOIN that met no row gives.
TEST_F(QueryCompositeWalk, IsNullOfACompositeReferenceComparedWithAReference_ComparesTheReference)
{
	Fill();
	const ibString joined = wxT(" FROM InformationRegister.Payments AS A LEFT JOIN (SELECT P.Key AS Key, P.Doc AS Doc ")
		wxT("FROM InformationRegister.Payments AS P WHERE P.Key = \"invoice\") AS B ON B.Key = A.Key");
	// The receipt's row met no invoice: its B.Doc is NULL, taken as the empty invoice.
	EXPECT_EQ(std::vector<ibString>{ wxT("receipt") }, Keys(wxT("SELECT A.Key AS Key") + joined
		+ wxT(" WHERE ISNULL(B.Doc, VALUE(Document.Invoice.EmptyRef)) = VALUE(Document.Invoice.EmptyRef)")));
	EXPECT_EQ(std::vector<ibString>{ wxT("invoice") }, Keys(wxT("SELECT A.Key AS Key") + joined
		+ wxT(" WHERE ISNULL(B.Doc, VALUE(Document.Invoice.EmptyRef)) <> VALUE(Document.Invoice.EmptyRef)")));
	EXPECT_EQ((std::vector<ibString>{ wxT("invoice"), wxT("unset") }), Column(wxT("SELECT A.Key AS N, ")
		wxT("CASE WHEN ISNULL(B.Doc, VALUE(Document.Invoice.EmptyRef)) = VALUE(Document.Invoice.EmptyRef) THEN \"unset\" ")
		wxT("ELSE B.Key END AS Key") + joined + wxT(" ORDER BY A.Key"), wxT("Key")));

	// …and with a reference that is there: the row holding it, of whichever kind.
	ibValue doc;
	{
		const ibSourceMetaDataScope application(cfg.get());
		ibValuePtr<ibValueQueryExec> query(new ibValueQueryExec());
		ibValue text(ibString(wxT("SELECT T.Doc AS Doc FROM InformationRegister.Payments AS T WHERE T.Key = \"receipt\"")));
		ibValue* init[] = { &text };
		ASSERT_TRUE(query->Init(init, 1));
		ibValue result;
		ASSERT_TRUE(query->CallAsFunc(query->FindMethod(wxT("Execute")), result, nullptr, 0));
		ibValueQueryResult* rows = nullptr;
		ASSERT_TRUE(result.ConvertToValue(rows) && rows != nullptr);
		ibValue selection;
		ASSERT_TRUE(rows->CallAsFunc(rows->FindMethod(wxT("Select")), selection, nullptr, 0));
		ibValueQuerySelect* cursor = nullptr;
		ASSERT_TRUE(selection.ConvertToValue(cursor) && cursor != nullptr);
		ibValue more;
		ASSERT_TRUE(cursor->CallAsFunc(cursor->FindMethod(wxT("Next")), more, nullptr, 0) && more.GetBoolean());
		ASSERT_TRUE(cursor->GetPropVal(cursor->FindProp(wxT("Doc")), doc));
	}
	EXPECT_EQ(std::vector<ibString>{ wxT("receipt") }, Column(wxT("SELECT A.Key AS Key FROM InformationRegister.Payments AS A ")
		wxT("WHERE ISNULL(A.Doc, VALUE(Document.Invoice.EmptyRef)) = &D"), wxT("Key"), { { wxT("D"), doc } }));
}

// …AND A FIGURE FOLDED THROUGH IT IS ITS NUMBER — the field the fold of the totals takes, not the first of the leaf's
// spread: the Amount of both documents opens with a Boolean's field, and that is what was summed.
TEST_F(QueryCompositeWalk, ASumOfAFigureOfACompositeReference_IsOfItsNumber)
{
	Build();
	const ibDateTime period(2026, 3, 5);
	Insert(wxT("invoice"), NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"), ibValue(), ibValue(ibNumber(10))), period);
	Insert(wxT("receipt"), NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"), ibValue(), ibValue(ibNumber(5))), period);
	EXPECT_EQ(std::vector<ibString>{ ibValue(ibNumber(15)).GetString() },
		Keys(wxT("SELECT SUM(T.Doc.Amount) AS Key FROM InformationRegister.Payments AS T")));
}

// A BalanceAndTurnovers joined on the right is read as the derived table it is, as the one on the left: it was scanned by
// the name of its shape, a table no schema creates (#832: "no such table …_BalanceAndTurnovers"). A Latin alias and a
// Cyrillic one alike, and a word SQL keeps for itself: the reading is scanned under a name of its own, never the author's
// (Firebird refused the Cyrillic one, SQLite refuses `Check`).
TEST_F(QueryCompositeWalk, AVirtualTableOnTheRightOfAJoinIsReadAsItsDerivedTable)
{
	FillSettlements();
	for (const ibString& alias : { ibString(wxT("Ost")), ibString(wxT("Остатки")), ibString(wxT("Check")) }) {
		const ibString query =
			wxT("SELECT O.Recorder.Number AS N, SUM(ISNULL(") + alias + wxT(".AmountClosingBalance, 0)) AS S ")
			wxT("FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS O ")
			wxT("LEFT JOIN AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To) AS ") + alias +
			wxT(" ON O.Doc = ") + alias + wxT(".Doc GROUP BY O.Recorder.Number ORDER BY N");
		EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-2") }), Column(query, wxT("N"), Interval())) << alias.ToStdString();
	}
}

// ⭐ AN OUTPUT OVER A VIRTUAL TABLE IS NOT LEFT OUT, read or not (query-builder.md § 4.1): a register's reading is cut
// by what is read of it (#848), so the nested query's rows are the ones its text names. Here it names the document
// settled, which its reader does not read: a row a recorder AND a document, three, as the table read with both says —
// left out, the document would split nothing and the invoice's two settlements would be one row.
TEST_F(QueryCompositeWalk, ANestedTurnoversKeepsTheRowsItsTextNames)
{
	FillSettlements();
	std::vector<ibString> nested = Column(
		wxT("SELECT Nested.N AS N FROM (SELECT TOP 100 T.Recorder.Number AS N, T.Doc AS D ")
		wxT("FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS T) AS Nested"), wxT("N"), Interval());
	std::vector<ibString> direct = Column(
		wxT("SELECT T.Recorder.Number AS N, T.Doc AS D FROM AccumulationRegister.Settlements.Turnovers(&From, &To, Recorder) AS T"),
		wxT("N"), Interval());
	std::sort(nested.begin(), nested.end());
	std::sort(direct.begin(), direct.end());
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("A-1"), wxT("A-2") }), direct);
	EXPECT_EQ(direct, nested);
}

// ⭐ A WHERE OVER A REGISTER'S TABLE IS READ INSIDE THE TABLE (query-builder.md § 4.2) — before its fold, as the table's
// own condition is — and answers as that does. Over the finished balance it stood after the GROUP BY: every
// counterparty folded, and then one kept. A report's filter passed down into its author's query comes this way. So
// does a test of a field the ON equates with the table's (`T.Counterparty = C.Counterparty`, a test of the contract's),
// said in the table's words — over an inner join and a LEFT one alike — and a test of the table's own field under a
// LEFT join, which no empty row passes.
TEST_F(QueryCompositeWalk, AWhereOverABalanceIsReadInsideIt)
{
	FillSettlements();
	const ibValue other = NewDocument(docA, ibDateTime(2026, 3, 4), wxT("A-3"));
	Settle(other, 1, other, 3, wxT("Beta"));
	ibString field;
	for (const ibString& name : ColumnFieldNames(*counterparty->GetQueryColumn()))
		if (name.EndsWith(wxT("_S")))
			field = name;
	ASSERT_FALSE(field.IsEmpty());
	// Read before the fold: the comparison stands ahead of the table's GROUP BY in the statement sent.
	const auto readBeforeTheFold = [&field](const SentToDatabase& sent) {
		return std::any_of(sent.m_texts.begin(), sent.m_texts.end(), [&field](const ibString& text) {
			const size_t compared = text.find(field + wxT(" = CAST(?"));   // the value is typed by its column's kind
			const size_t folded = text.find(wxT("GROUP BY"));
			return compared != ibString::npos && folded != ibString::npos && compared < folded;
		});
	};
	std::vector<ibString> inside;
	const SentToDatabase sentInside = MeasureSent([&] { inside = Column(
		wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements.Balance(&To, Counterparty = \"Beta\") AS T"),
		wxT("N"), Interval()); });
	EXPECT_EQ((std::vector<ibString>{ wxT("A-3") }), inside);
	EXPECT_TRUE(readBeforeTheFold(sentInside)) << "the table's own condition, the yardstick\n" << sentInside;

	const ibString balance = wxT("AccumulationRegister.Settlements.Balance(&To) AS T");
	const ibString contracts = wxT("SELECT T.Doc.Number AS N FROM Catalog.Contracts AS C ");
	for (const ibString& text : {
	         wxT("SELECT T.Doc.Number AS N FROM ") + balance + wxT(" WHERE T.Counterparty = \"Beta\""),
	         contracts + wxT("INNER JOIN ") + balance + wxT(" ON T.Counterparty = C.Counterparty WHERE C.Counterparty = \"Beta\""),
	         contracts + wxT("LEFT JOIN ") + balance + wxT(" ON T.Counterparty = C.Counterparty WHERE C.Counterparty = \"Beta\""),
	         contracts + wxT("LEFT JOIN ") + balance + wxT(" ON T.Counterparty = C.Counterparty WHERE T.Counterparty = \"Beta\"") }) {
		std::vector<ibString> where;
		std::map<ibString, ibValue> given = Interval();
		const SentToDatabase sentWhere = MeasureSent([&] { where = Column(text, wxT("N"), given); });
		EXPECT_EQ(inside, where) << text.ToStdString();
		EXPECT_TRUE(readBeforeTheFold(sentWhere)) << text.ToStdString() << "\n" << sentWhere;
	}
}

// ⭐ A FIELD OF A REFERENCE NAMES THE REFERENCES FIRST — over a join as over one table: the catalog it leads to is asked by
// itself, and the tables beside it are read by what it answered. An empty value is asked over the joined rows: a row the
// join padded has no reference to say anything of.
TEST_F(QueryCompositeWalk, AFilterThroughAReferenceOverAJoinIsAskedOfItsTable)
{
	FillSettlements();
	const ibValue bare = NewDocument(docA, ibDateTime(2026, 3, 4), wxT("A-3"));   // under no contract
	Settle(bare, 1, bare, 3);
	const ibString joined = wxT("SELECT I.Number AS N, B.AmountBalance AS A FROM Document.Invoice AS I ")
		wxT("LEFT JOIN AccumulationRegister.Settlements.Balance() AS B ON B.Doc = I.Ref WHERE ");
	std::vector<ibString> found;
	const SentToDatabase sent = MeasureSent([&] { found = Column(joined + wxT("I.Contract.Counterparty = \"Beta\""), wxT("N")); });
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), found);
	const ibString catalog = contracts->GetQueryable()->GetQueryTableName(), register_ = settlements->GetRegisterTableNameDB();
	for (const ibString& text : sent.m_texts)
		EXPECT_FALSE(text.Contains(catalog) && text.Contains(register_)) << "the catalog is asked by itself\n" << sent;
	EXPECT_TRUE(std::any_of(sent.m_plan.begin(), sent.m_plan.end(), [](const ibString& step) {
		return step.Contains(wxT("Contract.Counterparty")); })) << "and the plan says so";

	const ibString padded = wxT("SELECT B.AmountBalance AS A, B.Doc.Number AS N FROM AccumulationRegister.Settlements.Balance() AS B ")
		wxT("LEFT JOIN Document.Invoice AS I ON I.Ref = B.Doc ");
	EXPECT_EQ(Column(padded + wxT("LEFT JOIN Catalog.Contracts AS C ON C.Ref = I.Contract WHERE C.Counterparty = \"\""), wxT("N")),
		Column(padded + wxT("WHERE I.Contract.Counterparty = \"\""), wxT("N")));
}

// ⭐ A PACKAGE IS DESCRIBED BY ITS LAST STATEMENT, over the tables the ones before it would make — and makes none of them. A
// report over a temporary table was refused as its form composed it: its query was read there as one statement.
TEST_F(QueryCompositeWalk, APackageIsDescribedByItsLastStatementAndMakesNothing)
{
	FillSettlements();
	const ibSourceMetaDataScope application(cfg.get());
	const auto outputs = [](const ibString& text) {
		std::vector<ibQueryLowering::ibQueryOutputColumn> schema;
		ibQueryLowering::DescribeOutput(ibQueryParser().ParsePackage(text), {}, schema);
		std::vector<ibString> names;
		for (const ibQueryLowering::ibQueryOutputColumn& output : schema)
			names.push_back(output.m_name + (output.GetTypeDesc().ContainType(ibValueTypes::TYPE_NUMBER) ? wxT(":number") : wxT("")));
		return names;
	};
	const ibString balance = wxT("FROM AccumulationRegister.Settlements.Balance() AS B");
	std::vector<ibString> described;
	const SentToDatabase sent = MeasureSent([&] { described = outputs(
		wxT("SELECT B.Doc AS Doc, B.AmountBalance AS A INTO Due ") + balance
		+ wxT("; SELECT D.Doc AS Doc, D.A AS Amount INTO Twice FROM Due AS D; DROP Due")
		+ wxT("; SELECT T.Doc.Number AS N, T.Amount AS Amount, C.Counterparty AS Who FROM Twice AS T LEFT JOIN Catalog.Contracts AS C ON TRUE")); });
	EXPECT_EQ((std::vector<ibString>{ wxT("N"), wxT("Amount:number"), wxT("Who") }), described);
	EXPECT_EQ(sent.m_statements, 0u) << "nothing is read to say what would be\n" << sent;

	EXPECT_EQ((std::vector<ibString>{ wxT("A:number") }), outputs(wxT("SELECT B.AmountBalance AS A ONTO Due ") + balance + wxT("; SELECT Due.A FROM Due")));
	EXPECT_TRUE(outputs(wxT("SELECT B.AmountBalance AS A INTO Due ") + balance).empty()) << "its answer is a number of rows";
	EXPECT_EQ((std::vector<ibString>{ wxT("A:number") }), outputs(wxT("SELECT B.AmountBalance AS A ") + balance)) << "one statement, as ever";
	EXPECT_ANY_THROW(outputs(wxT("SELECT B.AmountBalance AS A INTO Due ") + balance + wxT("; SELECT D.Nothing FROM Due AS D")));
}

// ⭐ A REFERENCE OF A TEMPORARY TABLE SORTS BY ITS KIND'S ORDER WHATEVER THE STATEMENT JOINS (#967). The reserves at a
// document's moment are put into a table, joined to today's balance of the register they came from and taken in a fixed
// order: item, then reserve document. Joined to that register, a sort by a contract asked for `Column unknown: fldN_S`;
// a sort by a document of several kinds was refused as a walk ("must be a single-target catalog/document reference").
// The rows come in the order they come without the join: contracts by their description, documents by their date.
TEST_F(QueryCompositeWalk, AReferenceOfATemporaryTableSortsByItsKindsOrderOverAJoin)
{
	withItem = true;
	BuildSettlements();
	const ibValue gamma = NewContract(wxT("Acme"), wxT("Gamma"));
	const ibValue alpha = NewContract(wxT("Acme"), wxT("Alpha"));
	const ibValue beta  = NewContract(wxT("Acme"), wxT("Beta"));
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
	const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
	const ibValue foreign = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"));
	Settle(invoice, 1, invoice, 10, wxT("i"), ibDateTime(2026, 3, 10), gamma);
	Settle(invoice, 2, receipt, 5, wxT("r"), ibDateTime(2026, 3, 10), alpha);
	Settle(foreign, 3, foreign, 7, wxT("f"), ibDateTime(2026, 3, 10), beta);

	// Each statement on its own: a refusal is reported as the one row it answers, beside the others.
	const auto who = [this](const ibString& text, const ibString& column) {
		try { return Column(text, column); }
		catch (const std::exception& e) { return std::vector<ibString>{ ibString(e.what()) }; }
	};
	const ibString items = wxT("SELECT R.Item AS Item, R.Counterparty AS Who INTO TT FROM AccumulationRegister.Settlements AS R; ")
		wxT("SELECT TT.Item AS Item, TT.Who AS Who FROM TT AS TT ");
	const std::vector<ibString> byDescription = { wxT("r"), wxT("f"), wxT("i") };   // Alpha, Beta, Gamma
	ASSERT_EQ(byDescription, who(items + wxT("ORDER BY Item"), wxT("Who")));
	EXPECT_EQ(byDescription, who(items + wxT("LEFT JOIN AccumulationRegister.Settlements.Balance() AS B ON TT.Item = B.Item ORDER BY Item"), wxT("Who")));
	EXPECT_EQ(byDescription, who(items + wxT("LEFT JOIN AccumulationRegister.Settlements AS B ON TT.Item = B.Item ORDER BY Item"), wxT("Who")));
	EXPECT_EQ(byDescription, who(items + wxT("LEFT JOIN Catalog.Contracts AS C ON TT.Item = C.Ref ORDER BY Item"), wxT("Who")));

	const ibString docs = wxT("SELECT R.Doc AS Doc, R.Counterparty AS Who INTO TT FROM AccumulationRegister.Settlements AS R; ")
		wxT("SELECT TT.Doc AS Doc, TT.Who AS Who FROM TT AS TT ");
	const std::vector<ibString> byDate = { wxT("r"), wxT("i"), wxT("f") };   // 1, 2 and 3 March
	ASSERT_EQ(byDate, who(docs + wxT("ORDER BY Doc"), wxT("Who")));
	EXPECT_EQ(byDate, who(docs + wxT("LEFT JOIN TT AS T2 ON TT.Doc = T2.Doc ORDER BY Doc"), wxT("Who")));
	EXPECT_EQ(byDate, who(docs + wxT("LEFT JOIN AccumulationRegister.Settlements.Balance() AS B ON TT.Doc = B.Doc ORDER BY Doc"), wxT("Who")));
	EXPECT_EQ(byDate, who(docs + wxT("LEFT JOIN AccumulationRegister.Settlements AS B ON TT.Doc = B.Doc ORDER BY Doc"), wxT("Who")));
}

// ⭐ WHAT THE PLATFORM DID WITH A QUERY IS THE QUERY'S (ibQueryProfiler::ibPlanScope): not that of a read made on the way,
// and nobody's where it ran as written. It crosses to the studio with the rest.
TEST_F(QueryCompositeWalk, APlanIsOfTheQueryItWasMadeFor)
{
	FillSettlements();
	const auto measured = [&](const ibString& text) {
		ibQueryProfiler profiler;
		Column(text, wxT("N"));
		profiler.Stop();
		ibWriterMemory written;
		profiler.GetProfile().Write(written);
		ibQueryDebugData read;
		read.Read(ibReaderMemory(written.buffer()));
		return read.m_queries;
	};
	for (const ibQueryDebugData::ibQuery& query : measured(wxT("SELECT C.Counterparty AS N FROM Catalog.Contracts AS C")))
		EXPECT_TRUE(query.m_plan.empty()) << query.m_source << ": " << query.m_plan.front();

	const std::vector<ibQueryDebugData::ibQuery> queries = measured(
		wxT("SELECT I.Number AS N, B.AmountBalance AS A FROM Document.Invoice AS I ")
		wxT("LEFT JOIN AccumulationRegister.Settlements.Balance() AS B ON B.Doc = I.Ref WHERE I.Contract.Counterparty = \"Beta\""));
	int planned = 0;
	for (const ibQueryDebugData::ibQuery& query : queries) {
		if (query.m_source.Contains(wxT("_Balance")))   // the statement's tables, by their names in the base
			planned += static_cast<int>(query.m_plan.size());
		else
			EXPECT_TRUE(query.m_plan.empty()) << query.m_source << " is a read made on the way";
	}
	EXPECT_GT(planned, 0);

	// The reader's filter, through a nested query, into the table — and a field nobody asked for left out.
	std::vector<ibString> steps;
	for (const ibQueryDebugData::ibQuery& query : measured(
		wxT("SELECT Q.N AS N FROM (SELECT TOP 100 T.Doc.Number AS N, T.Counterparty AS Who, C.Counterparty AS Unused ")
		wxT("FROM AccumulationRegister.Settlements.Balance() AS T LEFT JOIN Catalog.Contracts AS C ON C.Counterparty = T.Counterparty ")
		wxT("WHERE T.Counterparty = \"Beta\") AS Q")))
		steps.insert(steps.end(), query.m_plan.begin(), query.m_plan.end());
	const auto says = [&steps](const wxChar* word) {
		return std::any_of(steps.begin(), steps.end(), [word](const ibString& step) { return step.Contains(word); });
	};
	EXPECT_TRUE(says(wxT("Settlements.Balance AS T")));
	EXPECT_TRUE(says(wxT("Unused")));
}

// ⭐ A READER'S FILTER OVER A VIRTUAL TABLE'S FIELD IS THE TABLE'S CONDITION (query-builder.md § 4.3): followed through the
// author's query to a table a LEFT join brings, whatever the comparison, and into nothing else — every row of the other
// side stays. Over a table no join pads, and over a computed output, it is left for the WHERE.
TEST_F(QueryCompositeWalk, AReadersFilterBecomesTheConditionOfTheTableItsFieldComesFrom)
{
	FillSettlements();
	const ibSourceMetaDataScope application(cfg.get());
	const ibString body = wxT("SELECT A.Doc AS Doc, B.Counterparty AS Who, B.Counterparty + \"\" AS Said, A.Counterparty AS Own ")
		wxT("FROM AccumulationRegister.Settlements.Balance() AS A ")
		wxT("LEFT JOIN AccumulationRegister.Settlements.Balance() AS B ON B.Doc = A.Doc");
	const auto put = [&](const ibString& text, const wxChar* filter, ibString& answered) {
		ibQueryPackage package = ibQueryParser().ParsePackage(text);
		package.m_statements.back().m_select->m_filter = ibQueryParser().ParseExpression(filter);
		const ibQueryPackage read = ibQueryLowering::NarrowPackage(package, {});
		answered = ibRenderQueryPackage(read);
		return read.m_statements.back().m_select->m_where == nullptr;
	};
	ibString text;
	const ibString nested = wxT("SELECT Q.Doc FROM (") + body + wxT(") AS Q");
	for (const wxChar* filter : { wxT("Q.Who = \"Beta\""), wxT("Q.Who <> \"Beta\""), wxT("NOT Q.Who IN (\"Beta\")"), wxT("Q.Who LIKE \"B%\"") }) {
		EXPECT_TRUE(put(nested, filter, text)) << filter;
		EXPECT_FALSE(text.Contains(wxT("WHERE"))) << text;
		EXPECT_FALSE(text.Contains(wxT("Balance AS B"))) << text;
		EXPECT_TRUE(text.Contains(wxT("Balance AS A"))) << text;
	}
	EXPECT_FALSE(put(nested, wxT("Q.Own = \"Beta\""), text)) << "no join pads it: the WHERE answers the same";
	EXPECT_FALSE(put(nested, wxT("Q.Said = \"Beta\""), text)) << "computed, not a field";
	EXPECT_FALSE(put(nested, wxT("Q.Who IS NULL"), text)) << "whether there is a row at all, only the finished rows can say";
	EXPECT_FALSE(put(nested, wxT("Q.Who = \"Beta\" OR Q.Own = \"Beta\""), text)) << "fields of two tables";
	EXPECT_TRUE(put(body.Left(body.Find(wxT(" FROM "))) + wxT(" INTO Made") + body.Mid(body.Find(wxT(" FROM "))) + wxT("; SELECT Made.Doc FROM Made"),
		wxT("Made.Who = \"Beta\""), text)) << "through a temporary table";

	// …and through one that is read twice: the reader that filters gets its own, the other one's rows stay whole.
	EXPECT_TRUE(put(body.Left(body.Find(wxT(" FROM "))) + wxT(" INTO Made") + body.Mid(body.Find(wxT(" FROM ")))
		+ wxT("; SELECT One.Doc, One.Who AS Who INTO Next FROM Made AS One")
		+ wxT("; SELECT Next.Doc, Other.Who AS OtherWho FROM Next INNER JOIN Made AS Other ON Other.Doc = Next.Doc"), wxT("Next.Who = \"Beta\""), text)) << text;
	EXPECT_TRUE(text.Contains(wxT("INTO Made_f1"))) << text;
	EXPECT_TRUE(text.Contains(wxT("Made_f1 AS One"))) << text;
	EXPECT_TRUE(text.Contains(wxT("Made AS Other"))) << text;
	EXPECT_TRUE(text.Contains(wxT("Balance AS B"))) << "the first is made as it was\n" << text;
	EXPECT_TRUE(text.Contains(wxT("Counterparty = \"Beta\""))) << text;
}

// ⭐ A PARAMETER'S TYPE IS ASKED OF THE QUERY AS IT STANDS (ibParameterTypeOf) and kept nowhere: moved out of the table's
// arguments, it is no periodicity any more. The author's own type stays, except where the place takes one enumeration.
TEST_F(QueryCompositeWalk, AParametersTypeIsItsPlacesInTheQueryAsItStands)
{
	FillSettlements();
	ibParameterDescription by;
	by.m_name = wxT("By");
	const auto typeIn = [&](const wxChar* text) { return ibParameterTypeOf(by, ibQueryParameterTypesOfText(text, cfg.get())); };
	const wxChar* const asPeriodicity = wxT("SELECT T.AmountTurnover AS A FROM AccumulationRegister.Settlements.Turnovers(, , &By) AS T");
	const wxChar* const asBegin       = wxT("SELECT T.AmountTurnover AS A FROM AccumulationRegister.Settlements.Turnovers(&By) AS T");
	const wxChar* const inTheWhere    = wxT("SELECT T.AmountTurnover AS A FROM AccumulationRegister.Settlements.Turnovers() AS T WHERE T.Counterparty = &By");
	EXPECT_TRUE(typeIn(asPeriodicity).ContainType(g_enumTurnoverPeriodicityCLSID));
	EXPECT_TRUE(typeIn(asBegin).ContainType(ibValueTypes::TYPE_DATE));
	EXPECT_FALSE(typeIn(inTheWhere).IsOk());
	EXPECT_FALSE(by.m_type.IsOk()) << "nothing is written into the parameter";

	by.m_type.AppendMetaType(ibValueTypes::TYPE_STRING);
	EXPECT_TRUE(typeIn(inTheWhere).ContainType(ibValueTypes::TYPE_STRING));
	EXPECT_TRUE(typeIn(asBegin).ContainType(ibValueTypes::TYPE_STRING)) << "the author's word";
	EXPECT_TRUE(typeIn(asPeriodicity).ContainType(g_enumTurnoverPeriodicityCLSID)) << "nothing else is taken there";
}

// …AND THE CONSTRUCTOR OFFERS NOTHING OF THE PERIOD under a parameter: what will be picked is not known, nothing among it.
TEST_F(QueryCompositeWalk, UnderAPeriodicityParameterNothingOfThePeriodIsOffered)
{
	FillSettlements();
	const ibSourceMetaDataScope application(cfg.get());
	const auto offers = [&](const wxChar* periodicity, const wxChar* field) {
		const ibQuerySelectPtr read = ibQueryParser().Parse(ibString(wxT("SELECT T.AmountTurnover AS A FROM AccumulationRegister.Settlements.Turnovers(, , "))
			+ periodicity + wxT(") AS T"));
		const std::vector<ibQueryConstructorField> fields = ibQueryConstructorModel(cfg.get()).GetFields(read->m_from, ibQueryPackage(), 0);
		return std::any_of(fields.begin(), fields.end(), [&](const ibQueryConstructorField& f) { return f.m_name.IsSameAs(field, false); });
	};
	EXPECT_FALSE(offers(wxT("&By"), wxT("Period")));
	EXPECT_FALSE(offers(wxT("&By"), wxT("Recorder")));
	EXPECT_FALSE(offers(wxT("&By"), wxT("PeriodMonth")));
	EXPECT_TRUE(offers(wxT("Recorder"), wxT("Recorder")));
	EXPECT_TRUE(offers(wxT("Auto"), wxT("PeriodMonth")));
	EXPECT_FALSE(offers(wxT(""), wxT("Period")));
}

// ⭐ Auto IS WHAT IS READ OF THE PERIOD (query-builder.md § 4.4): one query, and its reader's fields cut the table — by the
// month, by the document, or not at all; a finer field written beside and read by nobody cuts nothing.
TEST_F(QueryCompositeWalk, AutoIsThePeriodicityOfTheFieldsRead)
{
	FillSettlements();
	const auto rows = [&](const wxChar* periodicity, const wxChar* fields) {
		return Column(ibString(wxT("SELECT Q.A AS A FROM (SELECT T.AmountTurnover AS A")) + fields + wxT(" FROM AccumulationRegister.Settlements.Turnovers(, , ")
			+ periodicity + wxT(") AS T) AS Q"), wxT("A")).size();
	};
	EXPECT_EQ(rows(wxT("Auto"), wxT(", T.PeriodMonth AS M, T.PeriodDay AS D")), rows(wxT(""), wxT(""))) << "nobody reads them";
	const auto read = [&](const wxChar* periodicity, const wxChar* field) {
		return Column(ibString(wxT("SELECT T.AmountTurnover AS A, ")) + field + wxT(" AS F FROM AccumulationRegister.Settlements.Turnovers(, , ")
			+ periodicity + wxT(") AS T"), wxT("A")).size();
	};
	EXPECT_EQ(read(wxT("Auto"), wxT("T.PeriodMonth")), read(wxT("Month"), wxT("T.Period")));
	EXPECT_EQ(read(wxT("Auto"), wxT("T.PeriodDay")), read(wxT("Day"), wxT("T.Period")));
	EXPECT_EQ(read(wxT("Auto"), wxT("T.Recorder")), read(wxT("Recorder"), wxT("T.Recorder")));
	// …everything of it is its finest, and a reader above that takes no period of it reads it whole — by its dimensions, as
	// `*` over a table of that periodicity is.
	const auto everything = [&](const wxChar* fields, const wxChar* periodicity) {
		return Column(ibString(wxT("SELECT Q.AmountTurnover AS A")) + fields + wxT(" FROM (SELECT * FROM AccumulationRegister.Settlements.Turnovers(, , ")
			+ periodicity + wxT(") AS T) AS Q"), wxT("A")).size();
	};
	EXPECT_EQ(everything(wxT(", Q.PeriodMonth AS M"), wxT("Auto")), everything(wxT(""), wxT("Month")));
	EXPECT_EQ(everything(wxT(""), wxT("Auto")), everything(wxT(""), wxT("")));
	EXPECT_EQ(Column(wxT("SELECT * FROM AccumulationRegister.Settlements.Turnovers(, , Auto) AS T"), wxT("AmountTurnover")).size(),
		Column(wxT("SELECT * FROM AccumulationRegister.Settlements.Turnovers(, , Record) AS T"), wxT("AmountTurnover")).size());
	// The word Period is the period asked for, whole, as nothing given; the field, under Auto, the register's own.
	EXPECT_EQ(rows(wxT("Period"), wxT("")), rows(wxT(""), wxT("")));
	EXPECT_EQ(read(wxT("Auto"), wxT("T.Period")), read(wxT("Day"), wxT("T.Period")));
}

// ⭐ HOWEVER MANY CONDITIONS STAND ON ONE FIELD OF A REFERENCE, IT IS WALKED ONCE (#872). Inside a register's table a walk is a
// nested query for every type the dimension may hold: an interval of the document's date was two of them for each, in each
// of the selections a balance is read by, and over sixty document types Firebird refused the statement — it reads 256
// tables at most.
TEST_F(QueryCompositeWalk, ConditionsOnOneWalkedFieldInsideARegistersTableWalkOnce)
{
	FillSettlements();
	std::map<ibString, ibValue> given = Interval();
	given[wxT("First")] = ibValue(ibDateTime(2026, 3, 2));
	given[wxT("Last")]  = ibValue(ibDateTime(2026, 3, 2));
	std::vector<ibString> found;
	const auto nestedQueries = [&](const wxChar* condition) {
		const SentToDatabase sent = MeasureSent([&] { found = Column(
			ibString(wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder, , "))
			+ condition + wxT(") AS T ORDER BY T.Doc.Date"), wxT("N"), given); });
		size_t count = 0;
		for (const ibString& text : sent.m_texts)
			for (size_t at = 0; (at = text.find(wxT("EXISTS"), at)) != ibString::npos; ++at)
				++count;
		return count;
	};
	const size_t one = nestedQueries(wxT("Doc.Date <= &Last"));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1") }), found);
	EXPECT_GT(one, 0u);
	EXPECT_LE(one, 4u) << "two kinds of document, once for the opening balance and once for the turnovers";

	EXPECT_EQ(one, nestedQueries(wxT("Doc.Date >= &First AND Doc.Date <= &Last")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), found);
	EXPECT_EQ(one, nestedQueries(wxT("Doc.Date >= &First AND Counterparty = \"Acme\" AND Doc.Date <= &Last"))) << "whatever stands between them";
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), found);
	EXPECT_EQ(one, nestedQueries(wxT("Doc.Date BETWEEN &First AND &Last")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), found);
	EXPECT_EQ(one, nestedQueries(wxT("Doc.Number = \"A-2\" OR Doc.Number = \"B-1\"")));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-2") }), found);
	EXPECT_EQ(one, nestedQueries(wxT("NOT (Doc.Date >= &First AND Doc.Date <= &Last)")));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-2") }), found);

	// Two fields are two questions, each with its own answer: only the invoices have a contract.
	nestedQueries(wxT("Doc.Contract.Counterparty = \"Beta\" AND Doc.Date >= &First"));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2") }), found);
}

// ⭐ A UNION IS SORTED AS THE ONE SOURCE IT IS (#836) — by a field as its first select writes it, by a field of a reference
// it selects, by an expression, by what the reference is; TOP is of the sorted rows. Its ORDER BY knew the outputs' bare
// names alone, and refused every other.
TEST_F(QueryCompositeWalk, AUnionIsSortedByAWalk)
{
	FillSettlements();
	const auto sorted = [&](const wxChar* by, const wxChar* column = wxT("N"), const wxChar* top = wxT("")) {
		return Column(ibString(wxT("SELECT ")) + top + wxT(" T.Doc AS D, T.Doc.Number AS N, T.Amount AS A FROM AccumulationRegister.Settlements AS T ")
			+ wxT("UNION ALL SELECT I.Ref, I.Number, 100 FROM Document.Invoice AS I WHERE I.Number = \"A-2\" ORDER BY ") + by, column);
	};
	const std::vector<ibString> byDate{ wxT("B-1"), wxT("A-1"), wxT("A-2"), wxT("A-2") };
	EXPECT_EQ(byDate, sorted(wxT("D.Date")));
	EXPECT_EQ(byDate, sorted(wxT("T.Doc.Date")));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-2"), wxT("A-2"), wxT("A-1") }), sorted(wxT("T.Doc.Number DESC")));
	EXPECT_EQ(sorted(wxT("N DESC")), sorted(wxT("T.Doc.Number DESC"))) << "the output's own name says the same";
	EXPECT_EQ((std::vector<ibString>{ wxT("100"), wxT("10"), wxT("7"), wxT("5") }), sorted(wxT("0 - T.Amount"), wxT("A")));
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1") }), sorted(wxT("D.Date"), wxT("N"), wxT("TOP 2")));
	EXPECT_ANY_THROW(sorted(wxT("T.Counterparty"))) << "no branch hands it up";
}

// …AND A NAME THE SELECTION GAVE IS WALKED ON FROM outside a union too, as it is grouped into totals by.
TEST_F(QueryCompositeWalk, ASortWalksOnFromAnOutput)
{
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1"), wxT("A-1"), wxT("A-2") }), Column(
		wxT("SELECT T.Doc AS D, T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T ORDER BY D.Date"), wxT("N")));
}

// ⭐ A WINDOW OVER A WALK reads it with the rows (#836): what it folds, keeps apart by and is ordered by are fields of the
// rows it is worked out over.
TEST_F(QueryCompositeWalk, AWindowReadsAFieldOfAReference)
{
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("5"), wxT("15"), wxT("22") }), Column(
		wxT("SELECT T.Doc.Number AS N, SUM(T.Amount) OVER (ORDER BY T.Doc.Date) AS S ")
		wxT("FROM AccumulationRegister.Settlements AS T ORDER BY T.Doc.Date"), wxT("S")));
	EXPECT_EQ((std::vector<ibString>{ wxT("7"), wxT("10"), wxT("5") }), Column(
		wxT("SELECT T.Doc.Number AS N, SUM(T.Amount) OVER T.Doc.Number AS S ")
		wxT("FROM AccumulationRegister.Settlements AS T ORDER BY T.Doc.Date DESC"), wxT("S")));
}

// ⭐ A WINDOW GOES THROUGH ITS ROWS AS A SORT BY ITS KEY DOES: a document by its date, an item by its description, then the reference
// itself. The key went to the server bare, and a running total walked the documents as they were entered (2026-12-31).
TEST_F(QueryCompositeWalk, AWindowOrderedByAReferenceGoesByItsKindsOrder)
{
	withItem = true;
	BuildSettlements();
	const ibValue gamma = NewContract(wxT("Acme"), wxT("Gamma"));
	const ibValue alpha = NewContract(wxT("Acme"), wxT("Alpha"));
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));   // entered first, and dated second
	const ibValue receipt = NewDocument(docB, ibDateTime(2026, 3, 1), wxT("B-1"));
	const ibValue foreign = NewDocument(docA, ibDateTime(2026, 2, 3), wxT("A-2"));   // …entered last, and dated first
	Settle(invoice, 1, invoice, 10, wxT("i"), ibDateTime(2026, 3, 10), gamma);
	Settle(invoice, 2, receipt, 5, wxT("r"), ibDateTime(2026, 3, 10), alpha);
	Settle(foreign, 3, foreign, 7, wxT("f"), ibDateTime(2026, 3, 10), alpha);
	const auto numbered = [this](const ibString& select, const ibString& by) {
		return Column(wxT("SELECT N.Who AS Who FROM (SELECT ") + select + wxT(") AS N ORDER BY N.Place") + by, wxT("Who"));
	};
	using Rows = std::vector<ibString>;
	const ibString moved = wxT(" AS Place FROM AccumulationRegister.Settlements AS T");
	EXPECT_EQ((Rows{ wxT("f"), wxT("r"), wxT("i") }), numbered(wxT("T.Counterparty AS Who, RECORDAUTONUMBER(T.Doc)") + moved, wxT("")));
	EXPECT_EQ((Rows{ wxT("i"), wxT("r"), wxT("f") }), numbered(wxT("T.Counterparty AS Who, RECORDAUTONUMBER(T.Doc DESC)") + moved, wxT("")));
	EXPECT_EQ((Rows{ wxT("A-2"), wxT("A-1") }), numbered(wxT("I.Number AS Who, RECORDAUTONUMBER(I.Ref) AS Place FROM Document.Invoice AS I"), wxT("")));
	EXPECT_EQ((Rows{ wxT("7"), wxT("12"), wxT("22") }), Column(
		wxT("SELECT T.Doc.Date AS D, SUM(T.Amount) OVER (ORDER BY T.Doc) AS S FROM AccumulationRegister.Settlements AS T ORDER BY D"), wxT("S")));
	// …items by what they are called; two rows of one item are peers, whatever stands before the reference.
	EXPECT_EQ((Rows{ wxT("1"), wxT("1"), wxT("3") }), Column(
		wxT("SELECT RANK(T.Item) AS Place FROM AccumulationRegister.Settlements AS T ORDER BY Place"), wxT("Place")));
	EXPECT_EQ((Rows{ wxT("i") }), Column(wxT("SELECT N.Who AS Who FROM (SELECT T.Counterparty AS Who, RANK(T.Item)") + moved
		+ wxT(") AS N WHERE N.Place = 3"), wxT("Who")));
	// …and of rows a temporary table holds, of a nested query, of a join.
	EXPECT_EQ((Rows{ wxT("f"), wxT("r"), wxT("i") }), Column(wxT("SELECT T.Counterparty AS Who, T.Doc AS Doc INTO TT FROM AccumulationRegister.Settlements AS T; ")
		wxT("SELECT TT.Who AS Who, RECORDAUTONUMBER(TT.Doc) AS Place INTO TN FROM TT AS TT; SELECT TN.Who AS Who FROM TN AS TN ORDER BY TN.Place"), wxT("Who")));
	EXPECT_EQ((Rows{ wxT("f"), wxT("r"), wxT("i") }), numbered(wxT("A.Counterparty AS Who, RECORDAUTONUMBER(A.Doc) AS Place ")
		wxT("FROM AccumulationRegister.Settlements AS A INNER JOIN AccumulationRegister.Settlements AS B ON A.Doc = B.Doc"), wxT("")));
	// …of a query one level down that gives the reference alone, its own table's or another's: the date is not among its columns.
	// (Entered in the order opposite to their dates, and enough of them: keys are random, and two agree with the dates every other time.)
	Rows byDate;
	for (int nth = 3; nth <= 9; ++nth) {
		const ibString number = ibString::Format(wxT("A-%d"), nth);
		const ibValue earlier = NewDocument(docA, ibDateTime(2026, 1, 20 - nth), number);
		Settle(earlier, 1, earlier, 1, number, ibDateTime(2026, 3, 10), alpha);
		byDate.insert(byDate.begin(), number);
	}
	byDate.insert(byDate.end(), { wxT("A-2"), wxT("A-1") });
	for (const wxChar* rows : { wxT("SELECT I.Ref AS R FROM Document.Invoice AS I"), wxT("SELECT DISTINCT I.Ref AS R FROM Document.Invoice AS I"),
		wxT("SELECT T.Doc AS R FROM AccumulationRegister.Settlements AS T WHERE T.Doc REFS Document.Invoice") })
		EXPECT_EQ(byDate, numbered(wxT("Q.R.Number AS Who, RECORDAUTONUMBER(Q.R) AS Place FROM (") + ibString(rows) + wxT(") AS Q"), wxT(""))) << rows;
}

// …KEPT APART BY ALL A FIELD LIES IN, as a GROUP BY of it: a field that may hold a Boolean too was kept apart by the Boolean alone.
TEST_F(QueryCompositeWalk, AWindowKeepsApartTheValuesOfAFieldOfSeveralTypes)
{
	heldBeside = ibValueTypes::TYPE_BOOLEAN;
	FillSettlements();
	EXPECT_EQ((std::vector<ibString>{ wxT("5"), wxT("7"), wxT("10") }), Column(
		wxT("SELECT SUM(T.Amount) OVER T.Doc AS S FROM AccumulationRegister.Settlements AS T ORDER BY S"), wxT("S")));
}

// ⭐ A WINDOW IS COMPUTED OVER THE ROWS THE WHOLE WHERE KEPT, whatever stands around it, and a query is sorted by it as by any output.
// With a condition over two tables the rows are read one level down and the condition stays above: a window inside an expression went
// down with the rows and numbered what the condition was about to drop, with nothing said.
TEST_F(QueryCompositeWalk, AWindowIsOfTheRowsTheConditionKeptAndSortsThem)
{
	BuildSettlements();
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 2), wxT("A-1"));
	Settle(invoice, 1, invoice, 10, wxT("i"), ibDateTime(2026, 3, 10));
	Settle(invoice, 2, invoice, 5, wxT("r"), ibDateTime(2026, 3, 10));
	Settle(invoice, 3, invoice, 7, wxT("f"), ibDateTime(2026, 3, 10));
	using Rows = std::vector<ibString>;
	const ibString twice = wxT(" FROM AccumulationRegister.Settlements AS A INNER JOIN AccumulationRegister.Settlements AS B ON A.Counterparty = B.Counterparty ")
		wxT("WHERE A.Amount + B.Amount > 12");   // the 7 and the 10
	for (const wxChar* window : { wxT("RECORDAUTONUMBER(A.Amount)"), wxT("RECORDAUTONUMBER(A.Amount) + 0"), wxT("COUNT(*) OVER (ORDER BY A.Amount) * 1") }) {
		const ibString select = ibString(wxT("SELECT A.Counterparty AS Who, ")) + window + wxT(" AS N") + twice;
		EXPECT_EQ((Rows{ wxT("1"), wxT("2") }), Column(select + wxT(" ORDER BY N"), wxT("N"))) << window;
		EXPECT_EQ((Rows{ wxT("i"), wxT("f") }), Column(select + wxT(" ORDER BY N DESC"), wxT("Who"))) << window;
	}
	const ibString one = wxT(" FROM AccumulationRegister.Settlements AS T ORDER BY ");
	EXPECT_EQ((Rows{ wxT("i"), wxT("f"), wxT("r") }), Column(wxT("SELECT T.Counterparty AS Who, RECORDAUTONUMBER(T.Amount DESC) AS N") + one + wxT("N"), wxT("Who")));
	EXPECT_EQ((Rows{ wxT("i"), wxT("f") }), Column(wxT("SELECT FIRST 2 T.Counterparty AS Who, RECORDAUTONUMBER(T.Amount DESC) AS N") + one + wxT("N"), wxT("Who")));
	EXPECT_EQ((Rows{ wxT("r"), wxT("f"), wxT("i") }), Column(wxT("SELECT T.Counterparty AS Who") + one + wxT("RECORDAUTONUMBER(T.Amount DESC) DESC"), wxT("Who")));
}

// ⭐ A WINDOW STANDS IN NO CONDITION, and the check says so as the run does: it called the query good, and the run said that a column was expected.
// A condition given in the place of the periodicity is told which place is its (2027-01-01).
TEST_F(QueryCompositeWalk, AWindowInAConditionIsRefusedByTheCheckAndTheRunAlike)
{
	FillSettlements();
	const ibSourceMetaDataScope application(cfg.get());
	const auto checked = [](const ibString& text) {
		try { ibQueryLowering::CheckNames(ibQueryParser().ParsePackage(text), {}); }
		catch (const ibCoreException& refusal) { return ibString(refusal.GetErrorDescription()); }
		return ibString();
	};
	const ibString from = wxT("SELECT T.Counterparty AS Who FROM AccumulationRegister.Settlements AS T ");
	for (const wxChar* rest : { wxT("WHERE RANK(T.Amount DESC) OVER T.Counterparty <= 3"), wxT("WHERE T.Amount > 0 AND SUM(T.Amount) OVER OVERALL > 1"),
			wxT("GROUP BY T.Counterparty, RANK(T.Amount)") }) {
		EXPECT_TRUE(checked(from + rest).Contains(wxT("WHERE T.Place <= 3"))) << rest << wxT(" -> ") << checked(from + rest);
		EXPECT_THROW(Column(from + rest, wxT("Who")), ibCoreException) << rest;
	}
	// …said as it is told to be, it is read.
	EXPECT_EQ((std::vector<ibString>{ wxT("10") }), Column(wxT("SELECT Q.S AS S FROM (SELECT T.Amount AS S, RANK(T.Amount DESC) AS Place ")
		wxT("FROM AccumulationRegister.Settlements AS T) AS Q WHERE Q.Place = 1"), wxT("S")));

	const ibString early = checked(wxT("SELECT T.AmountTurnover AS S FROM AccumulationRegister.Settlements.Turnovers(, , Counterparty = &Who) AS T"));
	EXPECT_TRUE(early.Contains(wxT("Periodicity")) && early.Contains(wxT("4"))) << early;
}

// ⭐ TOTALS NAMES THE RESULT, and the check reads a name there as the run does: the figure and the level of a field selected under another name
// ran, and the constructor stood red over them (2027-01-01).
TEST_F(QueryCompositeWalk, TotalsOfAFieldSelectedUnderAnotherNameAreCheckedAsTheyRun)
{
	FillSettlements();
	const ibSourceMetaDataScope application(cfg.get());
	const auto checked = [](const ibString& text) {
		try { ibQueryLowering::CheckNames(ibQueryParser().ParsePackage(text), {}); }
		catch (const ibCoreException& refusal) { return ibString(refusal.GetErrorDescription()); }
		return ibString();
	};
	const ibString from = wxT("SELECT T.Counterparty AS Who, T.Amount AS Sold FROM AccumulationRegister.Settlements AS T ");
	for (const wxChar* totals : { wxT("TOTALS SUM(Sold) BY OVERALL"), wxT("TOTALS SUM(Sold) AS Sold BY Who"), wxT("TOTALS SUM(T.Amount) BY T.Counterparty") }) {
		EXPECT_EQ(ibString(), checked(from + totals)) << totals;
		EXPECT_NO_THROW(Column(from + totals, wxT("Sold"))) << totals;
	}
	// …and what neither the result nor a table has is refused still.
	EXPECT_NE(ibString(), checked(from + wxT("TOTALS SUM(Nothing) BY OVERALL")));
	EXPECT_NE(ibString(), checked(from + wxT("TOTALS SUM(Sold) BY Nobody")));
}

// ⭐ WHAT A WINDOW COMPUTED IS A NUMBER WHEREVER IT IS READ: in arithmetic of a link, over a temporary table and over a nested query.
// The column had no type, so a temporary table kept it as a value of any, and the arithmetic read a field that held nothing.
TEST_F(QueryCompositeWalk, AWindowsColumnIsComputedOverInALink)
{
	FillSettlements();
	const auto met = [this](const ibString& window, const ibString& link) {
		const ibString made = wxT("SELECT T.Amount AS A, ") + window + wxT(" AS W");
		const ibString rows = wxT(" FROM AccumulationRegister.Settlements AS T");
		const std::vector<ibString> kept = Column(made + wxT(" INTO Q") + rows + wxT("; SELECT X.A AS A FROM Q AS X INNER JOIN Q AS Y ON ") + link + wxT(" ORDER BY X.A"), wxT("A"));
		EXPECT_EQ(kept, Column(wxT("SELECT X.A AS A FROM (") + made + rows + wxT(") AS X INNER JOIN (") + made + rows + wxT(") AS Y ON ") + link + wxT(" ORDER BY X.A"), wxT("A"))) << window;
		return kept;
	};
	const std::vector<ibString> every{ wxT("5"), wxT("7"), wxT("10") };
	for (const wxChar* const window : { wxT("SUM(T.Amount) OVER OVERALL"), wxT("MAX(T.Amount) OVER OVERALL"), wxT("COUNT(*) OVER OVERALL"), wxT("RECORDAUTONUMBER(T.Amount)") })
		EXPECT_EQ(every, met(window, wxT("X.A = Y.A AND X.W > Y.W - 1"))) << window;
	// …neighbours by their number.
	EXPECT_EQ((std::vector<ibString>{ wxT("5"), wxT("7") }), met(wxT("RECORDAUTONUMBER(T.Amount)"), wxT("Y.W = X.W + 1")));
}

// A SHARE OF THE WHOLE — a window among the operands of a value: of a register, over its groups, inside a CASE, kept apart by a field of
// a reference. It was refused as "unsupported expression in a computed column" (2026-12-31).
TEST_F(QueryCompositeWalk, AWindowIsAnOperandLikeAnyOther)
{
	FillSettlements();
	const auto told = [&](const ibString& value, const ibString& source, const ibString& order) {
		return Column(wxT("SELECT ") + value + wxT(" AS S FROM ") + source + wxT(" ORDER BY ") + order, wxT("S"));
	};
	const ibString moved = wxT("AccumulationRegister.Settlements AS T");
	EXPECT_EQ((std::vector<ibString>{ wxT("5"), wxT("10"), wxT("7") }),
		told(wxT("T.Amount * 22 / SUM(T.Amount) OVER OVERALL"), moved, wxT("T.Doc.Date")));
	EXPECT_EQ((std::vector<ibString>{ wxT("0"), wxT("1"), wxT("0") }),
		told(wxT("CASE WHEN RANK(T.Amount DESC) = 1 THEN 1 ELSE 0 END"), moved, wxT("T.Doc.Date")));
	EXPECT_EQ((std::vector<ibString>{ wxT("10"), wxT("10"), wxT("10") }),
		told(wxT("T.Amount * 10 / SUM(T.Amount) OVER T.Doc.Number"), moved, wxT("T.Doc.Date")));
	EXPECT_EQ((std::vector<ibString>{ wxT("5"), wxT("7"), wxT("10") }),
		told(wxT("G.A * 22 / SUM(G.A) OVER OVERALL"),
			wxT("(SELECT T.Doc AS D, SUM(T.Amount) AS A FROM AccumulationRegister.Settlements AS T GROUP BY T.Doc) AS G"), wxT("G.A")));
}

// ⭐ RECORDAUTONUMBER() NUMBERS THE ROWS AS THEY ARE SHOWN: with no field of its own it goes by the statement's ORDER BY, an output
// named there read as what it is made of. A field of its own wins, whatever the rows are sorted by.
TEST_F(QueryCompositeWalk, ANumberOfARowGoesByTheOrderOfTheStatement)
{
	FillSettlements();
	const auto told = [&](const ibString& number, const ibString& order, const ibString& column) {
		return Column(wxT("SELECT T.Doc.Number AS N, ") + number + wxT(" AS Place FROM AccumulationRegister.Settlements AS T ORDER BY ") + order, column);
	};
	using Rows = std::vector<ibString>;
	EXPECT_EQ((Rows{ wxT("1"), wxT("2"), wxT("3") }), told(wxT("RECORDAUTONUMBER()"), wxT("T.Amount DESC"), wxT("Place")));
	EXPECT_EQ((Rows{ wxT("A-1"), wxT("A-2"), wxT("B-1") }), told(wxT("RECORDAUTONUMBER()"), wxT("T.Amount DESC"), wxT("N")));
	EXPECT_EQ((Rows{ wxT("1"), wxT("2"), wxT("3") }), told(wxT("RECORDAUTONUMBER()"), wxT("N DESC"), wxT("Place")));
	EXPECT_EQ((Rows{ wxT("3"), wxT("2"), wxT("1") }), told(wxT("RECORDAUTONUMBER(T.Amount)"), wxT("T.Amount DESC"), wxT("Place")));
	EXPECT_EQ((Rows{ wxT("1"), wxT("1"), wxT("2") }), told(wxT("RECORDAUTONUMBER(T.Amount) OVER (SUBSTRING(T.Doc.Number, 1, 1))"), wxT("T.Amount"), wxT("Place")));
}

// ⭐ OF A QUERY THAT GROUPS, A WINDOW'S ROWS ARE ITS GROUPS: the place of a group by its sum, its share of them all, and the number of it
// as the groups are shown. It is what the constructor writes when a figure of the grouping tab is given a place.
TEST_F(QueryCompositeWalk, AWindowOfAGroupedQueryReadsItsGroups)
{
	FillSettlements();
	using Rows = std::vector<ibString>;
	const auto told = [&](const ibString& window) {
		return Column(wxT("SELECT T.Doc.Number AS N, SUM(T.Amount) AS S, ") + window
			+ wxT(" AS W FROM AccumulationRegister.Settlements AS T GROUP BY T.Doc.Number ORDER BY S"), wxT("W"));
	};
	EXPECT_EQ((Rows{ wxT("3"), wxT("2"), wxT("1") }), told(wxT("RANK(SUM(T.Amount) DESC)")));
	EXPECT_EQ((Rows{ wxT("22"), wxT("22"), wxT("22") }), told(wxT("SUM(SUM(T.Amount)) OVER OVERALL")));
	EXPECT_EQ((Rows{ wxT("1"), wxT("2"), wxT("3") }), told(wxT("RECORDAUTONUMBER()")));
	EXPECT_EQ((Rows{ wxT("3"), wxT("2"), wxT("1") }), told(wxT("RECORDAUTONUMBER(T.Doc.Number)"))) << "by a field of its own, whatever the groups are shown by";
}

// ⭐ SEVERAL GROUPINGS OF THE SAME ROWS stand one under another: a key a set goes without is NULL there, and GROUPING says which rows
// are subtotals. What is laid on top of them meets them as rows, and does not narrow what they were folded of.
TEST_F(QueryCompositeWalk, SeveralGroupingsStandOneUnderAnother)
{
	FillSettlements();
	using Rows = std::vector<ibString>;
	const ibString grouped = wxT("SELECT T.Counterparty AS Who, T.Doc.Number AS N, SUM(T.Amount) AS S, GROUPING(T.Doc.Number) AS Total ")
		wxT("FROM AccumulationRegister.Settlements AS T GROUP BY GROUPING SETS ((T.Counterparty, T.Doc.Number), (T.Counterparty), ())");
	EXPECT_EQ((Rows{ wxT("5"), wxT("7"), wxT("10"), wxT("22"), wxT("22") }), Column(grouped + wxT(" ORDER BY S"), wxT("S")));
	EXPECT_EQ((Rows{ wxT("0"), wxT("0"), wxT("0"), wxT("1"), wxT("1") }), Column(grouped + wxT(" ORDER BY SUM(T.Amount)"), wxT("Total")));
	EXPECT_EQ((Rows{ wxT("10") }), Column(wxT("SELECT Q.S AS S FROM (") + grouped + wxT(") AS Q WHERE Q.N = \"A-1\""), wxT("S")));
	EXPECT_EQ((Rows{ wxT("22"), wxT("22") }), Column(wxT("SELECT Q.S AS S FROM (") + grouped + wxT(") AS Q WHERE Q.Total = 1"), wxT("S")));
	// …sets with nothing in common, each by a field the other goes without: three documents, and the one counterparty.
	const ibString apart = wxT("SELECT T.Doc.Number AS N, T.Counterparty AS Who, SUM(T.Amount) AS S, GROUPING(T.Doc.Number) AS G ")
		wxT("FROM AccumulationRegister.Settlements AS T GROUP BY GROUPING SETS ((T.Doc.Number), (T.Counterparty)) ORDER BY S");
	EXPECT_EQ((Rows{ wxT("5"), wxT("7"), wxT("10"), wxT("22") }), Column(apart, wxT("S")));
	EXPECT_EQ((Rows{ wxT("0"), wxT("0"), wxT("0"), wxT("1") }), Column(apart, wxT("G")));
	// …folding nothing, everything together is one row still; and a condition on the figures is asked of every set.
	EXPECT_EQ(2u, Column(wxT("SELECT T.Counterparty AS Who FROM AccumulationRegister.Settlements AS T GROUP BY GROUPING SETS ((T.Counterparty), ())"), wxT("Who")).size());
	EXPECT_EQ((Rows{ wxT("10"), wxT("22") }), Column(wxT("SELECT T.Doc AS D, SUM(T.Amount) AS S FROM AccumulationRegister.Settlements AS T ")
		wxT("GROUP BY GROUPING SETS ((T.Doc), ()) HAVING SUM(T.Amount) > 7 ORDER BY S"), wxT("S")));
}

// ⭐ A PERIODICITY THE READER GIVES (docs/private/query-builder.md § 4.4): described, the table has every column it may
// have; run, a column the value given leaves out is empty and the query answers — Month has no document, nothing at all
// has no period.
TEST_F(QueryCompositeWalk, APeriodicityGivenByAParameterAnswersWhateverIsPicked)
{
	FillSettlements();
	for (const wxChar* argument : { wxT("&By") }) {
		const ibString text = ibString(wxT("SELECT T.Period AS P, T.Recorder AS R, T.AmountTurnover AS A FROM "))
			+ wxT("AccumulationRegister.Settlements.Turnovers(, , ") + argument + wxT(") AS T");
		const ibSourceMetaDataScope application(cfg.get());
		std::vector<ibQueryLowering::ibQueryOutputColumn> described;
		ibQueryLowering::DescribeOutput(*ibQueryParser().Parse(text), {}, described);
		EXPECT_EQ(described.size(), 3u) << argument;
		EXPECT_NO_THROW(ibQueryLowering::CheckNames(ibQueryParser().ParsePackage(text), {})) << argument;
		const auto by = [](ibTurnoverPeriodicity member) { return ibValue::CreateEnumObject<ibValueEnumTurnoverPeriodicity>(member); };
		for (const ibValue& given : { ibValue(), by(eTurnoverMonth), by(eTurnoverRecorder), by(eTurnoverAuto) }) {
			EXPECT_FALSE(Column(text, wxT("A"), { { wxT("By"), given } }).empty()) << argument << wxT(" ") << given.GetString();
			// …and as a report keeps it: packed into its settings and read back (2026-12-22, it refused every choice)
			const ibValue stored = ibStoredValue(ibStoreValue(given), cfg.get());
			EXPECT_EQ(Column(text, wxT("A"), { { wxT("By"), stored } }), Column(text, wxT("A"), { { wxT("By"), given } })) << given.GetString();
		}
		// …and one written with no number has no member, not the first of the list
		ibDataNode bare;
		bare.SetValue(kValueFieldClsid, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(g_enumTurnoverPeriodicityCLSID)));
		EXPECT_TRUE(ibStoredValue(bare, cfg.get()).IsEmpty());
		// …of its type alone: a string is no periodicity, nor is a word nobody declared
		EXPECT_ANY_THROW(Column(text, wxT("A"), { { wxT("By"), ibValue(ibString(wxT("Month"))) } }));
		EXPECT_ANY_THROW(Column(wxT("SELECT T.AmountTurnover AS A FROM AccumulationRegister.Settlements.Turnovers(, , Mnth) AS T"), wxT("A")));
	}
}

// ⭐ A LIST OVER A QUERY THAT COMPARES WHAT IT JOINED KEEPS EACH ROW'S KEY (#936). A query that compares a column with a
// column over a join - `CASE WHEN S.Paid > S.Amount`, or with ISNULL(...) or a CASE - is
// read one level down, and its outputs came back as columns of the nested query. The list took none of them for the
// document's attributes, read each row's key by the attribute and found nothing: every row had the same empty key, so a
// click made no row current and a double click opened nothing. Sorted or not, every row is keyed, and by its own document.
TEST_F(QueryCompositeWalk, AListOverAQueryComparingJoinedFieldsKeepsEachRowsKey)
{
	FillSettlements();
	NewDocument(docA, ibDateTime(2026, 3, 4), wxT("A-3"));   // nothing settled: the join finds nothing for it
	const ibSourceMetaDataScope application(cfg.get());
	const ibString balances = wxT(" FROM Document.Invoice AS D LEFT JOIN (SELECT R.Doc AS Doc, SUM(R.AmountBalance) AS Amount, ")
	                          wxT("MAX(R.AmountBalance) AS Paid FROM AccumulationRegister.Settlements.Balance(, Doc REFS Document.Invoice) AS R ")
	                          wxT("GROUP BY R.Doc) AS S ON S.Doc = D.Ref");
	const ibString queries[] = {
		wxT("SELECT D.Ref, D.Number, D.Date, CASE WHEN S.Paid > S.Amount THEN 1 ELSE 0 END AS Flag") + balances,
		wxT("SELECT D.Ref, D.Number, D.Date, CASE WHEN S.Paid > ISNULL(S.Amount, 0) THEN 1 ELSE 0 END AS Flag") + balances,
		wxT("SELECT D.Ref, D.Number, D.Date, CASE WHEN S.Paid > CASE WHEN S.Amount > 0 THEN S.Amount ELSE 0 END THEN 1 ELSE 0 END AS Flag") + balances,
		wxT("SELECT D.Ref, D.Number, D.Date, CASE WHEN S.Amount > 0 THEN 1 ELSE 0 END AS Flag") + balances,   // nothing read lower
		// …and over a query the author nested: the fields are read through it, and lower still.
		wxT("SELECT D.Ref, D.Number, D.Date, CASE WHEN S.Paid > S.Amount THEN 1 ELSE 0 END AS Flag FROM (SELECT I.Ref AS Ref, I.Number AS Number, I.Date AS Date FROM Document.Invoice AS I) AS D LEFT JOIN (SELECT R.Doc AS Doc, SUM(R.AmountBalance) AS Amount, ")
		wxT("MAX(R.AmountBalance) AS Paid FROM AccumulationRegister.Settlements.Balance(, Doc REFS Document.Invoice) AS R GROUP BY R.Doc) AS S ON S.Doc = D.Ref"),
	};
	for (const bool sorted : { false, true })
	for (const ibString& query : queries) {
		SCOPED_TRACE(query.ToStdString() + (sorted ? " (sorted)" : ""));
		ibValueDynamicList list(docA->GetQueryable());
		ibCompositionDescription description;
		description.m_arbitraryQuery = true;
		description.SetQuery(query);
		description.m_mainTable = list.GetCompositionDesc().m_mainTable;
		description.m_variants.resize(1);
		if (sorted)
			description.m_variants.front().m_settings.m_sort.Append(wxT("Date"), true);
		list.SetCompositionDesc(description);
		list.OnChildChanged();
		ibDataViewItemArray rows;
		list.RunComposerPage(s_constIgnoreParent, ibDataViewItem(), 100, ibFetchDirection::Reset, rows);
		ASSERT_EQ(rows.size(), 3u);
		std::vector<ibValue> keys;
		for (const ibDataViewItem& item : rows) {
			const ibValueModel::ibComposerNode* const node = list.GetViewData<ibValueModel::ibComposerNode>(item);
			ASSERT_NE(node, nullptr);
			ASSERT_EQ(node->GetRowKey().size(), 1u);
			const ibValue& key = node->GetRowKey().front();
			EXPECT_FALSE(key.IsEmpty());
			for (const ibValue& other : keys)
				EXPECT_FALSE(other.CompareValueEQ(key)) << "two rows share a key";
			keys.push_back(key);
		}
	}
}

// ⭐ A CONDITION COMPUTED THROUGH A WALK OVER GROUPED ROWS READS ITS OWN FIELD. The rows go a level down twice there, for the
// condition and for the walk, and the second level made up a name the first had given to the summed figure: the CASE compared
// the figure with the dates.
TEST_F(QueryCompositeWalk, AConditionComputedThroughAWalkOverGroupedRowsReadsItsField)
{
	BuildSettlements();
	const ibValue early = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1"));
	const ibValue late  = NewDocument(docB, ibDateTime(2026, 3, 20), wxT("B-1"));
	Settle(early, 1, early, 100);
	Settle(early, 2, late, 7);

	const auto found = [this](const wxChar* group) {
		return Column(ibString(wxT("SELECT N.D.Number AS Who, N.A AS A FROM (SELECT T.Doc AS D, SUM(T.AmountBalance) AS A "
			"FROM AccumulationRegister.Settlements.Balance(&At, ) AS T GROUP BY T.Doc) AS N "
			"WHERE CASE WHEN N.D.Date > &From AND N.D.Date <= &At THEN 4 ELSE 1 END IN (")) + group + wxT(")"), wxT("Who"),
			{ { wxT("At"), ibValue(ibDateTime(2026, 4, 1)) }, { wxT("From"), ibValue(ibDateTime(2026, 3, 10)) } });
	};
	EXPECT_EQ((std::vector<ibString>{ wxT("B-1") }), found(wxT("4")));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1") }), found(wxT("1, 3")));
}

// ⭐ A NESTED SELECT GROUPED BY WHAT IS ANSWERED OVER ITS ROWS (a CAST) IS READ WITH THE MOMENTS IT CARRIES, as its fields
// are published: read as written, it was refused — "no column 'q_moment0'".
TEST_F(QueryCompositeWalk, ANestedSelectGroupedByACastCarriesTheSeniorMoment)
{
	FillSettlements();
	const ibString text = wxT("SELECT N.R.Number AS Who, N.A AS A, N.O AS O FROM (SELECT B.Recorder AS R, CAST(B.AmountTurnover AS Number(15, 2)) AS A, "
		"SUM(B.AmountOpeningBalance) AS O FROM AccumulationRegister.Settlements.BalanceAndTurnovers(&From, &To, Recorder) AS B "
		"GROUP BY B.Recorder, CAST(B.AmountTurnover AS Number(15, 2))) AS N ORDER BY A");
	EXPECT_EQ((std::vector<ibString>{ wxT("7"), wxT("15") }), Column(text, wxT("A"), Interval()));
	EXPECT_EQ((std::vector<ibString>{ wxT("A-2"), wxT("A-1") }), Column(text, wxT("Who"), Interval()));
}

// ⭐ A DAY OF ONE KIND AND A MOMENT OF ANOTHER ARE ONE FIELD OF THE WALK - the day as the moment it begins. A DATE and a
// TIMESTAMP are no arguments of one COALESCE to Firebird, which refused the query whole; SQLite keeps both as text and
// minds neither, so the statement itself is asked.
TEST_F(QueryCompositeWalk, AWalkToADayOfOneKindAndAMomentOfAnotherReadsMoments)
{
	withOpened = true;
	BuildSettlements();
	const ibValue none;
	const ibValue order   = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1"), none, none, ibValue(ibDateTime(2026, 2, 3, 14, 30, 0)));
	const ibValue payment = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"), none, none, ibValue(ibDateTime(2026, 2, 4)));
	Settle(order, 1, order, 1);
	Settle(order, 2, payment, 2);

	for (const wxChar* text : { wxT("SELECT T.Doc.Opened AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Amount"),
	                            wxT("SELECT ISNULL(T.Doc.Opened, DATETIME(2026, 1, 1)) AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Amount"),
	                            wxT("SELECT T.Doc.Opened AS N, SUM(T.Amount) AS A FROM AccumulationRegister.Settlements AS T GROUP BY T.Doc.Opened ORDER BY N") }) {
		std::vector<ibString> found;
		const SentToDatabase sent = MeasureSent([&] { found = Column(text, wxT("N")); });
		EXPECT_GE(Mentions(sent, wxT("CAST(")), 1u) << text;
		ASSERT_EQ(2u, found.size()) << text;
		EXPECT_EQ(wxT("2026-02-03 14:30:00"), found[0]) << text;
		EXPECT_EQ(wxT("2026-02-04 00:00:00"), found[1]) << text;
	}
}

// ⭐ A TABLE A WALK REACHES IS JOINED ONCE A HOP, however many tables of the hop before lead to it. Joined for each of
// them apart, the tables of two composite hops multiplied: `Batch.Basis.Counterparty` over thirty kinds of document was a
// thousand joins, and Firebird reads no statement of more than 256 tables.
TEST_F(QueryCompositeWalk, AWalkThroughTwoCompositesJoinsATableOnceAHop)
{
	withBasis = true;
	BuildSettlements();
	const ibValue none;
	const ibValue order   = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1"), NewContract(wxT("Acme")));
	const ibValue payment = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"), none, none, none, order);
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), none, none, none, payment);
	const ibValue refund  = NewDocument(docB, ibDateTime(2026, 3, 4), wxT("B-2"), none, none, none, invoice);
	Settle(order, 1, order, 1);
	Settle(order, 2, payment, 2);
	Settle(order, 3, invoice, 3);
	Settle(order, 4, refund, 4);

	std::vector<ibString> found;
	const auto joins = [&](const wxChar* walk) {
		return Mentions(MeasureSent([&] { found = Column(ibString(wxT("SELECT T.Doc.")) + walk
			+ wxT(" AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Amount"), wxT("N")); }), wxT("JOIN"));
	};
	EXPECT_EQ(2u, joins(wxT("Number"))) << "a table for either kind of document";
	EXPECT_EQ((std::vector<ibString>{ wxT("A-1"), wxT("B-1"), wxT("A-2"), wxT("B-2") }), found);
	EXPECT_EQ(4u, joins(wxT("Basis.Number")));
	EXPECT_EQ((std::vector<ibString>{ wxT(""), wxT("A-1"), wxT("B-1"), wxT("A-2") }), found);
	EXPECT_EQ(6u, joins(wxT("Basis.Basis.Number")));
	EXPECT_EQ((std::vector<ibString>{ wxT(""), wxT(""), wxT("A-1"), wxT("B-1") }), found);
	EXPECT_EQ(4u, joins(wxT("Basis.Contract.Counterparty"))) << "only the invoice has a contract";
	EXPECT_EQ((std::vector<ibString>{ wxT(""), wxT("Acme"), wxT(""), wxT("") }), found);
}

// A field the walk's end has in one kind of basis only is found whichever document is asked first: an invoice is based on
// a receipt alone, a receipt has no contract, and the walk was refused for it though a receipt's basis may be an invoice.
TEST_F(QueryCompositeWalk, AWalkThroughAReferenceOfSeveralKindsEntersTheTableOfItsKind)
{
	FillSettlements();
	std::vector<ibString> numbers;
	const SentToDatabase sent = MeasureSent([&] {
		numbers = Column(wxT("SELECT T.Doc.Number AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Doc"), wxT("N")); });
	EXPECT_EQ(numbers.size(), 3u);
	for (const ibString& number : numbers)
		EXPECT_FALSE(number.IsEmpty());
	// The register's own field says the kind in the join of each of the two documents: a row looks one table through, not both.
	EXPECT_EQ(Mentions(sent, ibString(settled->GetPhysicalName()) + wxT("_RTRef = ")), 2u) << sent;
}

TEST_F(QueryCompositeWalk, AWalkGoesOnWhereOneOfTheTypesCarriesAllOfIt)
{
	withBasis = true;
	invoiceOnReceipt = true;
	BuildSettlements();
	const ibValue none;
	const ibValue order   = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1"), NewContract(wxT("Acme")));
	const ibValue payment = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"), none, none, none, order);
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), none, none, none, payment);
	Settle(order, 1, order, 1);
	Settle(order, 2, payment, 2);
	Settle(order, 3, invoice, 3);
	EXPECT_EQ((std::vector<ibString>{ wxT(""), wxT("Acme"), wxT("") }),
		Column(wxT("SELECT T.Doc.Basis.Contract.Counterparty AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Amount"), wxT("N")));
	EXPECT_ANY_THROW(Column(wxT("SELECT T.Doc.Basis.Nothing AS N FROM AccumulationRegister.Settlements AS T"), wxT("N")));
}

// …and what it ends on is of every type the kinds hold there: an invoice's basis is a receipt alone, a receipt's may be an
// invoice, and a table with a column of the invoice's type kept nothing of the receipt's basis.
TEST_F(QueryCompositeWalk, AWalkEndsOnAValueOfAnyTypeItsKindsHold)
{
	withBasis = true;
	invoiceOnReceipt = true;
	BuildSettlements();
	const ibValue none;
	const ibValue order   = NewDocument(docA, ibDateTime(2026, 3, 1), wxT("A-1"));
	const ibValue payment = NewDocument(docB, ibDateTime(2026, 3, 2), wxT("B-1"), none, none, none, order);
	const ibValue invoice = NewDocument(docA, ibDateTime(2026, 3, 3), wxT("A-2"), none, none, none, payment);
	Settle(order, 1, payment, 1);
	Settle(order, 2, invoice, 2);
	EXPECT_EQ((std::vector<ibString>{ order.GetString(), payment.GetString() }),
		Unloaded(wxT("SELECT T.Doc.Basis AS N FROM AccumulationRegister.Settlements AS T ORDER BY T.Amount"), wxT("N")));
}
