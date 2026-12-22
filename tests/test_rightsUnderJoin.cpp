// =============================================================================
// OES Enterprise — a reader's rights in a query of several tables, over an application that declares two catalogs: firms,
// and the stores of each.
//
// ⭐ A TABLE'S RIGHTS ARE ITS OWN, NOT THE RESULT'S. The restriction of the joined side of a LEFT JOIN stood in the WHERE,
// over the row the join had made: a firm with no store its reader may see left the answer together with the stores. And a
// table closed whole emptied a SELECT ALLOWED whole.
//
// 🛑 …AND EVERY READING OF A TABLE HAS THEM. A table joined to itself was restricted once, in its first reading, and the
// second showed every row the role keeps out.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/filename.h>
#include <wx/init.h>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "frmserver/mcp/mcpTool.h"
#include "core/clsid.h"
#include "core/query/queryParser.h"
#include "core/serialize/dataBuilder.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/query/queryLowering.h"
#include "backend/query/queryable.h"   // ibSourceMetaDataScope - the application a query's names resolve in
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"

#include "activeMetaDataAccess.h"
#include "queryAnswer.h"

namespace {

struct RightsUnderJoin : ::testing::Test {
	wxInitializer m_wxInit;
	// RunDatabase sets this thread's code style to the application's; put back, as the other fixtures that run one do.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectRecordDataHierarchyMutableRef* firms = nullptr;
	ibValueMetaObjectRecordDataHierarchyMutableRef* stores = nullptr;
	ibValueMetaObjectRole* role = nullptr;
	std::shared_ptr<ibSession> session;
	bool ready = false;

	void SetUp() override
	{
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesjoinrights"));   // a file: a second connection sees the same rows
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ASSERT_NO_FATAL_FAILURE(Declare());
		ASSERT_NO_FATAL_FAILURE(Apply());
		ready = true;
	}

	void TearDown() override
	{
		if (session != nullptr)
			session->ClearRoot();   // its runtime let go before the application closes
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

	void Call(const ibString& name, const ibDataNode& params)
	{
		const ibMcpTool* tool = ibFindMcpTool(name);
		ASSERT_NE(tool, nullptr) << name.ToStdString();
		ibDataNode result;
		ibString why;
		ASSERT_TRUE(tool->Call(params, result, why)) << name.ToStdString() << ": " << why.ToStdString();
	}

	void Predefine(const ibValueMetaObject* object, const ibString& name, const ibString& code, const ibString& firm = ibString())
	{
		ibDataNode params;
		params.SetValue(ibT("id"), (std::int32_t)object->GetMetaId());
		params.SetValue(ibT("name"), name);
		params.SetValue(ibT("code"), code);
		params.SetValue(ibT("description"), name);
		if (!firm.IsEmpty()) {
			auto values = std::make_shared<ibDataNode>();
			values->SetValue(ibT("Firm"), firm);
			params.AddField(ibT("values"), ibDataValue::Child(values));
		}
		Call(wxT("predefined_add"), params);
	}

	void Declare()
	{
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		firms = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		stores = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		ASSERT_NE(firms, nullptr);
		ASSERT_NE(stores, nullptr);
		firms->SetName(wxT("Firms"));
		stores->SetName(wxT("Stores"));
		auto* firm = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, stores, false));
		ASSERT_NE(firm, nullptr);
		firm->SetName(wxT("Firm"));
		firm->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(firms->GetAppMetaId(), clsid_metaclass(firms->GetClassType())));

		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(role, nullptr);
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));   // it would filter nothing
		ASSERT_TRUE(cfg->RunDatabase());

		ASSERT_NO_FATAL_FAILURE(Predefine(firms, wxT("Ours"), wxT("1")));
		ASSERT_NO_FATAL_FAILURE(Predefine(firms, wxT("Theirs"), wxT("2")));
		ASSERT_NO_FATAL_FAILURE(Predefine(stores, wxT("Open"), wxT("1"), wxT("Ours")));
		ASSERT_NO_FATAL_FAILURE(Predefine(stores, wxT("Hidden"), wxT("2"), wxT("Theirs")));
	}

	void Apply()
	{
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, cfg->BuildSchemaSnapshot(), nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();
	}

	// A clerk the store Hidden is kept from.
	bool SessionOfAClerk()
	{
		const_cast<ibValueMetaObjectManagerModule*>(role->GetRoleModule())->SetModuleText(
			wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
			wxT("{\n")
			wxT("\tif (Source.Type == Type(\"CatalogRef.Stores\")) {\n")
			wxT("\t\tSource = Source.Where(Function(x) { Return x.Description != \"Hidden\"; });\n")
			wxT("\t}\n")
			wxT("\tAllowed = True;\n")
			wxT("}\n"));
		session = std::make_shared<ibSession>(wxT("join-clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("66666666-6666-6666-6666-666666666666");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return false;
		registry->InstallUser(session.get(), user, wxEmptyString);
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

	// The rows of a query of two outputs, Who and What, as "who:what".
	std::multiset<std::string> Ask(const ibString& text) const
	{
		const ibSourceMetaDataScope application(cfg.get());
		std::multiset<std::string> out;
		const std::vector<ibQueryLowering::ibQueryPackageResult> answers =
			ibQueryLowering::ExecutePackage(ibQueryParser().ParsePackage(text), {});
		if (answers.empty() || answers.back().m_result == nullptr)
			return out;
		while (answers.back().m_result->Next())
			out.insert(AnswerOf(answers.back(), wxT("Who")).GetString().ToStdString() + ":"
				+ AnswerOf(answers.back(), wxT("What")).GetString().ToStdString());
		return out;
	}
};

using ibRows = std::multiset<std::string>;

const ibString kFirmsAndStores =
	wxT(" F.Description AS Who, ISNULL(S.Description, \"\") AS What FROM Catalog.Firms AS F LEFT JOIN Catalog.Stores AS S ON S.Firm = F.Ref");

} // namespace

TEST_F(RightsUnderJoin, AFirmStaysWhenItsStoresAreKeptOut)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_EQ(Ask(ibString(wxT("SELECT")) + kFirmsAndStores), (ibRows{ "Ours:Open", "Theirs:" }));
	// …the other way round the restricted side is the one kept, and loses its row as ever.
	EXPECT_EQ(Ask(wxT("SELECT S.Description AS Who, F.Description AS What FROM Catalog.Stores AS S LEFT JOIN Catalog.Firms AS F ON S.Firm = F.Ref")),
		(ibRows{ "Open:Ours" }));
	// …and an inner join has nobody to keep.
	EXPECT_EQ(Ask(wxT("SELECT F.Description AS Who, S.Description AS What FROM Catalog.Firms AS F INNER JOIN Catalog.Stores AS S ON S.Firm = F.Ref")),
		(ibRows{ "Ours:Open" }));
}

TEST_F(RightsUnderJoin, EveryReadingOfATableIsRestricted)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_EQ(Ask(wxT("SELECT A.Description AS Who, B.Description AS What FROM Catalog.Stores AS A INNER JOIN Catalog.Stores AS B ON TRUE")),
		(ibRows{ "Open:Open" }));
	EXPECT_EQ(Ask(wxT("SELECT A.Description AS Who, ISNULL(B.Description, \"\") AS What FROM Catalog.Stores AS A ")
	              wxT("LEFT JOIN Catalog.Stores AS B ON B.Ref <> A.Ref")),
		(ibRows{ "Open:" })) << "the second reading showed the hidden store";
}

TEST_F(RightsUnderJoin, UnderAllowedAClosedTableIsEmptyAndWhatItWasJoinedToStays)
{
	if (!ready) return;
	ASSERT_TRUE(stores->SetRight(wxT("Read"), role->GetAppMetaId(), false));
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_THROW(Ask(ibString(wxT("SELECT")) + kFirmsAndStores), ibBackendAccessException);
	EXPECT_EQ(Ask(ibString(wxT("SELECT ALLOWED")) + kFirmsAndStores), (ibRows{ "Ours:", "Theirs:" }));
	EXPECT_TRUE(Ask(wxT("SELECT ALLOWED F.Description AS Who, S.Description AS What FROM Catalog.Firms AS F ")
	                wxT("INNER JOIN Catalog.Stores AS S ON S.Firm = F.Ref")).empty());
}
