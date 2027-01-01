// =============================================================================
// A DOCUMENT'S OWN RECORD SETS, over more than one write of the same object.
//
// The Posting handler is given its sets empty; a set somebody read or changed stays. What the last posting filled is
// neither: posted again, the same object writes the same movements and not twice as many. A posting refused leaves
// the sets as it took them. A set written by its own Write keeps its lines when it replaced, and gives them up when it
// added - past the last line stored.
//
// One document and one accumulation register in an application in memory, its structure applied to SQLite.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <vector>

#include <wx/filename.h>
#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/documentEnum.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/objCtor.h"
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"

namespace {

// Two lines a posting; the second is not reached when the caller asks for a refusal half way.
const ibString kModule =
	wxT("Procedure Posting(Cancel, PostingMode) {\n")
	wxT("\tfor (i = 1 To 2) {\n")
	wxT("\t\tline = RegisterRecords.Stock.AddReceipt();\n")
	wxT("\t\tline.Period = Date;\n")
	wxT("\t\tline.Item = \"item\" + String(i);\n")
	wxT("\t\tline.Quantity = i;\n")
	wxT("\t\tif (AdditionalProperties.Property(\"Refuse\")) {\n")
	wxT("\t\t\tCancel = true;\n")
	wxT("\t\t\treturn;\n")
	wxT("\t\t}\n")
	wxT("\t}\n")
	wxT("}\n");

struct DocumentMovements : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString                               dbPath;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument*             delivery = nullptr;
	ibValueMetaObjectAccumulationRegister* stock    = nullptr;
	ibValueMetaObjectRole*                 role     = nullptr;
	std::shared_ptr<ibSession>             session;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesmovements"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		delivery = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		stock    = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(cfg->CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
		role     = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(delivery, nullptr);
		ASSERT_NE(stock, nullptr);
		ASSERT_NE(role, nullptr);
		delivery->SetName(wxT("Delivery"));
		stock->SetName(wxT("Stock"));
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		auto* item = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, stock, false));
		auto* quantity = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, stock, false));
		ASSERT_NE(item, nullptr);
		ASSERT_NE(quantity, nullptr);
		item->SetName(wxT("Item"));
		item->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		quantity->SetName(wxT("Quantity"));
		quantity->GetTypeDesc().SetNumber(15, 2);
		stock->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(delivery->GetAppMetaId(), clsid_metaclass(delivery->GetClassType())));
		ibDataValue registers;
		ASSERT_TRUE(ibBackendMetaDescriptionMemory::WriteNode(registers, ibMetaDescription(stock->GetAppMetaId()), cfg.get()));
		ASSERT_TRUE(delivery->GetProperty(ibT("ListRegisterRecord"))->SetNodeValue(registers));
		const_cast<ibValueMetaObjectModule*>(delivery->GetObjectModule())->SetModuleText(kModule);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, cfg->BuildSchemaSnapshot(), nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		// The totals' trigger names its keys, and the index it asks for is made here (as test_accountingReadings.cpp says).
		const ibSchemaSnapshot snapshot = cfg->BuildSchemaSnapshot();
		for (const ibSchemaTable& table : snapshot.Tables()) {
			if (!table.m_derived)
				continue;
			const ibMaterializeSpec render = table.m_materialize.ToRenderSpec(table.m_name);
			ibString keys = render.m_periodColumn;
			if (!render.m_periodUnitColumn.IsEmpty())
				keys += ibT(", ") + render.m_periodUnitColumn;
			for (const ibString& field : render.m_keyColumns)
				keys += ibT(", ") + field;
			db->RunQuery(wxT("%s"), wxT("CREATE UNIQUE INDEX IF NOT EXISTS ") + table.m_name + wxT("_KEYS ON ") + table.m_name + wxT(" (") + keys + wxT(")"));
		}
		// A document takes its number from the numbering's table - laid out as test_numberPeriodicity.cpp lays it.
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE IF NOT EXISTS sys_sequence (interval INTEGER, meta_guid TEXT, prefix TEXT, number INTEGER)"));
		db->RunQuery(wxT("%s"), wxT("CREATE UNIQUE INDEX IF NOT EXISTS sequence_index ON sys_sequence (interval, meta_guid, prefix)"));

		session = SessionInRole();
		ASSERT_NE(session, nullptr);
	}
	void TearDown() override {
		if (session) {
			ibSessionScope bound(session.get());
			session->ClearRoot();
		}
		session.reset();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		for (const char* tail : { "", "-wal", "-shm" })
			if (!dbPath.IsEmpty() && wxFileExists(dbPath + ibString::FromUTF8(tail)))
				wxRemoveFile(dbPath + ibString::FromUTF8(tail));
	}

	// A session of a user in the role, its runtime compiled: an object's module runs in one.
	std::shared_ptr<ibSession> SessionInRole() {
		auto made = std::make_shared<ibSession>(wxT("clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return nullptr;
		registry->InstallUser(made.get(), user);
		ibSessionScope bound(made.get());
		if (made->CreateRoot(cfg.get()) == nullptr)
			return nullptr;
		try {
			return made->CompileRoot() ? made : nullptr;
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return nullptr;
		}
	}

	static ibValue Manager(const ibValueMetaObjectGenericData* of) {
		const ibCtorMetaValueType* managerType = of->GetTypeCtor(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
		return managerType != nullptr ? ibValue(managerType->CreateObject()) : ibValue();
	}
	// A function of a value called as a module calls it: by name, with what was passed.
	static ibValue Call(ibValue on, const ibString& name, std::vector<ibValue> passed = {}) {
		const long method = on.FindMethod(name);
		if (method == wxNOT_FOUND) {
			ADD_FAILURE() << "no method " << name.ToStdString();
			return ibValue();
		}
		std::vector<ibValue*> frame;
		for (ibValue& value : passed)
			frame.push_back(&value);
		ibValue notPassed;   // the call frame is as wide as the method declares
		while (static_cast<long>(frame.size()) < on.GetNParams(method))
			frame.push_back(&notPassed);
		ibValue result;
		on.CallAsFunc(method, result, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
		return result;
	}
	static ibValue Get(ibValue on, const ibString& name) {
		const long prop = on.FindProp(name);
		ibValue value;
		if (prop == wxNOT_FOUND)
			ADD_FAILURE() << "no property " << name.ToStdString();
		else
			on.GetPropVal(prop, value);
		return value;
	}
	static void Set(ibValue on, const ibString& name, const ibValue& to) {
		const long prop = on.FindProp(name);
		ASSERT_NE(prop, wxNOT_FOUND) << name.ToStdString();
		on.SetPropVal(prop, to);
	}

	// Written in `mode`: empty when it went through, else what the refusal said.
	static std::string Write(const ibValue& document, ibDocumentWriteMode mode) {
		try {
			Call(document, wxT("Write"), { ibValue::CreateEnumObject<ibValueEnumDocumentWriteMode>(mode) });
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
	ibValue StockOf(const ibValue& document) const { return Get(Get(document, wxT("RegisterRecords")), wxT("Stock")); }
	static int Lines(const ibValue& set) { return Call(set, wxT("Count")).GetInteger(); }
	static void AddLine(const ibValue& set, const ibString& item, int quantity) {
		const ibValue line = Call(set, wxT("Add"));
		Set(line, wxT("Period"), ibValue(ibDateTime(2026, 12, 23)));
		Set(line, wxT("Item"), ibValue(item));
		Set(line, wxT("Quantity"), ibValue(ibNumber(quantity)));
	}
	// The register's rows as they are stored.
	int Stored() const {
		ibDatabaseQueryBuilder q;
		ibQueryResult rows = q.ExecuteIR(ibQueryIR(ibProject(ibScan(stock->GetPhysicalTableName()),
			{ { ibFunc(ibT("COUNT"), { ibCol(ibRegField()) }), ibT("n") } })));
		return rows.Next() ? rows.GetResultInt(ibT("n")) : -1;
	}
	ibString ibRegField() const { return ColumnFieldNames(*stock->GetRegisterRecorder()->GetQueryColumn()).back(); }
};

} // namespace

TEST_F(DocumentMovements, PostedAgainByTheSameObject_WritesTheSameMovements)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	for (int time = 1; time <= 3; ++time) {
		ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
		EXPECT_EQ(Stored(), 2) << "posting " << time;
		EXPECT_EQ(Lines(StockOf(document)), 2) << "what was written stays in the set, posting " << time;
	}
	ASSERT_EQ(Write(document, ibDocumentWriteMode_UndoPosting), std::string());
	EXPECT_EQ(Stored(), 0);
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
	EXPECT_EQ(Stored(), 2);
}

// ⭐ A COPY IS A DOCUMENT OF ITS OWN: not posted, whatever it was made of, nor marked for deletion. The marks came over with the rest, and a
// copy of a posted document written plainly stood in the base posted, over no movements at all (2027-01-01).
TEST_F(DocumentMovements, ACopyOfAPostedDocumentIsNotPosted)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
	ASSERT_TRUE(Get(document, wxT("Posted")).GetBoolean());

	const ibValue copy = Call(document, wxT("Copy"));
	EXPECT_FALSE(Get(copy, wxT("Posted")).GetBoolean());
	EXPECT_FALSE(Get(copy, wxT("DeletionMark")).GetBoolean());
	ASSERT_EQ(Write(copy, ibDocumentWriteMode_Write), std::string());
	EXPECT_FALSE(Get(copy, wxT("Posted")).GetBoolean());
	EXPECT_EQ(Stored(), 2) << "the first one's alone";
	ASSERT_EQ(Write(copy, ibDocumentWriteMode_Posting), std::string());
	EXPECT_EQ(Stored(), 4);

	// …a plain write of a posted document leaves it posted, its movements as they are.
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Write), std::string());
	EXPECT_TRUE(Get(document, wxT("Posted")).GetBoolean());
	EXPECT_EQ(Stored(), 4);
}

// A new document is dated as it is made, and that is no change of the person's: closed untouched, it asks nothing (2026-12-30).
TEST_F(DocumentMovements, ANewDocumentIsDatedAsItIsMade)
{
	ibSessionScope bound(session.get());
	const ibValue made = Call(Manager(delivery), wxT("CreateDocument"));
	ibValueRecordDataObjectRecorderRef* document = nullptr;
	ASSERT_TRUE(made.ConvertToValue(document));
	EXPECT_EQ(Get(made, wxT("Date")).GetDate().BeginOfPeriod(ibTotalsPeriod::Day), ibDateTime::Now().BeginOfPeriod(ibTotalsPeriod::Day));
	EXPECT_FALSE(document->IsModified());
}

// The sets are walked as well as named: what shows a document's movements knows none of its registers (2026-12-28).
TEST_F(DocumentMovements, TheSetsOfADocumentAreWalked)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	const std::shared_ptr<ibValueIteratorState> walk = Get(document, wxT("RegisterRecords")).CreateIterator();
	ASSERT_NE(walk, nullptr);
	EXPECT_EQ(walk->Remaining(), 1);
	ibValue set;
	ASSERT_TRUE(walk->MoveNext(set));
	EXPECT_EQ(set.GetRef(), StockOf(document).GetRef()) << "the very set the document writes";
	EXPECT_FALSE(walk->MoveNext(set));
}

TEST_F(DocumentMovements, ARefusedPosting_LeavesNothingForTheNext)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	const ibValue asked = Get(document, wxT("AdditionalProperties"));
	Call(asked, wxT("Insert"), { ibValue(ibString(wxT("Refuse"))), ibValue(true) });
	EXPECT_NE(Write(document, ibDocumentWriteMode_Posting), std::string());
	EXPECT_EQ(Lines(StockOf(document)), 0) << "the line the handler had put there goes with the posting";
	Call(asked, wxT("Clear"));
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
	EXPECT_EQ(Stored(), 2);
}

TEST_F(DocumentMovements, LinesPutInByHand_StayForThePosting)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	AddLine(StockOf(document), wxT("by hand"), 7);
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Write), std::string());
	EXPECT_EQ(Stored(), 1);
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
	EXPECT_EQ(Stored(), 3) << "the person's line, and the handler's two beside it";
}

TEST_F(DocumentMovements, ASetWritten_KeepsItsLinesWhenItReplaced)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Write), std::string());
	const ibValue set = StockOf(document);
	AddLine(set, wxT("a"), 1);
	Call(set, wxT("Write"), { ibValue(true) });
	EXPECT_EQ(Lines(set), 1);
	AddLine(set, wxT("b"), 2);
	Call(set, wxT("Write"), { ibValue(true) });
	EXPECT_EQ(Stored(), 2) << "the first line is not replaced by the second";
}

TEST_F(DocumentMovements, ASetAdded_StandsPastWhatIsStored)
{
	ibSessionScope bound(session.get());
	const ibValue document = Call(Manager(delivery), wxT("CreateDocument"));
	ASSERT_EQ(Write(document, ibDocumentWriteMode_Posting), std::string());
	const ibValue set = Call(Manager(stock), wxT("CreateRecordSet"));
	Call(Get(Get(set, wxT("Filter")), wxT("Recorder")), wxT("Set"), { Get(document, wxT("Ref")) });
	for (int i = 1; i <= 2; ++i) {
		AddLine(set, wxT("added"), i);
		Call(set, wxT("Write"), { ibValue(false) });
		EXPECT_EQ(Lines(set), 0) << "handed over, or the next Write would add them twice";
		EXPECT_EQ(Stored(), 2 + i);
	}
}
