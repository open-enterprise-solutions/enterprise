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
//
// 🛑 …AND A TABULAR SECTION HAS ITS OBJECT'S. The goods of a store were read by whoever asked for them: of a store the role
// keeps out, and with the stores closed whole (2026-12-27).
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
#include "backend/metaCollection/metaCommandObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/query/queryLowering.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryException.h"
#include "backend/query/queryable.h"   // ibSourceMetaDataScope - the application a query's names resolve in
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/system/value/valueQueryable.h"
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

	void Predefine(const ibValueMetaObject* object, const ibString& name, const ibString& code, const ibString& firm = ibString(),
	               const ibString& item = ibString())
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
		if (!item.IsEmpty()) {
			auto line = std::make_shared<ibDataNode>();
			line->SetValue(ibT("Item"), item);
			auto lines = std::make_shared<ibDataNode>();
			lines->AddField(ibT("Goods"), ibDataValue::Array({ ibDataValue::Child(line) }));
			params.AddField(ibT("lines"), ibDataValue::Child(lines));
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

		ibValueMetaObject* goods = cfg->CreateMetaObject(g_metaTableCLSID, stores, false);
		ASSERT_NE(goods, nullptr);
		goods->SetName(wxT("Goods"));
		auto* item = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
		ASSERT_NE(item, nullptr);
		item->SetName(wxT("Item"));
		item->GetTypeDesc().SetString(50);

		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(role, nullptr);
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));   // it would filter nothing
		ASSERT_TRUE(cfg->RunDatabase());

		ASSERT_NO_FATAL_FAILURE(Predefine(firms, wxT("Ours"), wxT("1")));
		ASSERT_NO_FATAL_FAILURE(Predefine(firms, wxT("Theirs"), wxT("2")));
		ASSERT_NO_FATAL_FAILURE(Predefine(stores, wxT("Open"), wxT("1"), wxT("Ours"), wxT("tea")));
		ASSERT_NO_FATAL_FAILURE(Predefine(stores, wxT("Hidden"), wxT("2"), wxT("Theirs"), wxT("coffee")));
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

	// A clerk the store Hidden is kept from, by its name unless said otherwise.
	bool SessionOfAClerk(const ibString& restricted = wxT("Source.Where(Function(x) { Return x.Description != \"Hidden\"; })"))
	{
		const_cast<ibValueMetaObjectManagerModule*>(role->GetRoleModule())->SetModuleText(
			wxT("Procedure OnAccessRead(Source, Operation, Allowed)\n")
			wxT("{\n")
			wxT("\tif (Source.Type == Type(\"CatalogRef.Stores\")) {\n")
			+ ibString(wxT("\t\tSource = ")) + restricted + wxT(";\n")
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

// …and by its firm, a table of its own the restriction joins.
const ibString kByTheFirm =
	wxT("restrict s in Source join f in Data.Catalogs.Firms.Where(Function(x) { return x.Description == \"Ours\"; }) on s.Firm == f.Ref");

const ibString kGoods = wxT(" G.Item AS Who, G.LineNumber AS What FROM Catalog.Stores.Goods AS G");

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

// The lines of a store are read as the store is: under either form of the restriction, alone, beside their store, and in the
// question another table asks of them.
TEST_F(RightsUnderJoin, TheLinesOfAStoreKeptOutAreNotRead)
{
	if (!ready) return;
	EXPECT_EQ(Ask(ibString(wxT("SELECT")) + kGoods), (ibRows{ "tea:1", "coffee:1" })) << "nothing to keep out - the test tells nothing";
	for (const ibString& restricted : { ibString(wxT("Source.Where(Function(x) { Return x.Description != \"Hidden\"; })")), kByTheFirm }) {
		if (session != nullptr)
			session->ClearRoot();
		ASSERT_TRUE(SessionOfAClerk(restricted));
		ibSessionScope bound(session.get());
		EXPECT_EQ(Ask(ibString(wxT("SELECT")) + kGoods), (ibRows{ "tea:1" })) << restricted.ToStdString();
		EXPECT_EQ(Ask(wxT("SELECT S.Description AS Who, G.Item AS What FROM Catalog.Stores AS S ")
		              wxT("INNER JOIN Catalog.Stores.Goods AS G ON G.Ref = S.Ref")), (ibRows{ "Open:tea" })) << restricted.ToStdString();
		EXPECT_EQ(Ask(wxT("SELECT F.Description AS Who, F.Description AS What FROM Catalog.Firms AS F ")
		              wxT("WHERE F.Ref IN (SELECT G.Ref.Firm FROM Catalog.Stores.Goods AS G)")), (ibRows{ "Ours:Ours" })) << restricted.ToStdString();
	}
}

// A restriction by another table that has lost the field it is compared by is refused: left out, it let every row through.
TEST_F(RightsUnderJoin, ARestrictionWithNothingToCompareByIsRefused)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	const std::shared_ptr<const ibBackendQueryable> table = stores->GetQueryable();
	ibQueryCondition keyless;
	keyless.m_semiJoin = std::make_shared<ibSemiJoinExists>();
	keyless.m_semiJoin->m_inner = table;
	keyless.m_semiJoin->m_innerKey = table->GetPrimaryKeyColumns().front();
	ibDataQueryBuilder query;
	query.From(table).Select(table->GetPrimaryKeyColumns().front(), wxT("Ref")).Where(ibQueryPredicate::Leaf(keyless));
	EXPECT_THROW((void)query.Execute(ibReadPageRequest()), ibBackendQueryException);
}

TEST_F(RightsUnderJoin, TheLinesOfAClosedTableAreRefusedWithIt)
{
	if (!ready) return;
	ASSERT_TRUE(stores->SetRight(wxT("Read"), role->GetAppMetaId(), false));
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_THROW(Ask(ibString(wxT("SELECT")) + kGoods), ibBackendAccessException);
	EXPECT_TRUE(Ask(ibString(wxT("SELECT ALLOWED")) + kGoods).empty());
}

// A query joined to a fold is put together in memory, where the table the restriction looks into is not: it is asked where the
// rows are read. It answered "Table unknown", and the list of sales was closed to whoever a role keeps to their own warehouses.
TEST_F(RightsUnderJoin, ARestrictionByAJoinStandsBesideAFold)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk(kByTheFirm));
	ibSessionScope bound(session.get());
	EXPECT_EQ(Ask(wxT("SELECT S.Description AS Who, T.Lines AS What FROM Catalog.Stores AS S ")
	              wxT("LEFT JOIN (SELECT G.Ref AS Ref, COUNT(*) AS Lines FROM Catalog.Stores.Goods AS G GROUP BY G.Ref) AS T ON T.Ref = S.Ref")),
		(ibRows{ "Open:1" }));
}

// ⭐ A READING IS OF WHOEVER READS IT. A privileged module begins one with nobody's rights and hands it out; run outside, it is
// run with the reader's - it stayed without any for good, and a join put any table the caller named into it (2026-12-31).
TEST_F(RightsUnderJoin, AReadingBegunInATrustedWindowIsRunWithTheReadersRights)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	const auto countOf = [](ibValue& reading) {
		ibValue count;
		reading.DispatchLinqMethod(ibValue::ibLinqMethod::Count, count, nullptr, 0);
		return count.GetInteger();
	};
	ibValue begun;
	{
		const ibAccessTrustScope trusted(session.get());
		begun = new ibValueQueryable(stores->GetQueryable(), wxT("Catalog.Stores"));
		EXPECT_EQ(countOf(begun), 2) << "a privileged module reads it whole";
	}
	EXPECT_EQ(countOf(begun), 1) << "the store the clerk is kept from is counted outside of it";
}

// …AND SO IS WHAT A REFERENCE TELLS. One reference serves the whole session: read by a privileged module, it told its row to
// anybody who asked it next. Outside the window it is read again, with the rights of whoever asks; inside, the row their
// rights hid is found.
TEST_F(RightsUnderJoin, AReferenceReadInATrustedWindowKeepsItsRowToIt)
{
	if (!ready) return;
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	const ibAppMetaId description = stores->GetDataDescription()->GetAppMetaId();
	ibValue hidden;
	{
		const ibAccessTrustScope trusted(session.get());
		const std::shared_ptr<const ibBackendQueryable> table = stores->GetQueryable();
		ibDataQueryBuilder query;
		query.From(table).Select(table->GetPrimaryKeyColumns().front(), wxT("Ref"));
		ibDataQueryResult rows = query.Execute(ibReadPageRequest());
		while (rows.Next())
			if (ibValue one = rows.GetValue(table->GetPrimaryKeyColumns().front()); one.GetString() == wxT("Hidden"))
				hidden = one;
	}
	ibValueReferenceDataObject* reference = nullptr;
	ASSERT_TRUE(hidden.ConvertToValue(reference));
	const auto told = [reference, &description]() {
		ibValue value;
		reference->GetValueByMetaId(description, value);
		return value.GetString();
	};
	for (int turn = 0; turn < 2; ++turn) {
		{
			const ibAccessTrustScope trusted(session.get());
			EXPECT_EQ(hidden.GetString(), ibString(wxT("Hidden")));
			EXPECT_EQ(told(), ibString(wxT("Hidden")));
		}
		EXPECT_NE(hidden.GetString(), ibString(wxT("Hidden"))) << "the name of a row the clerk may not see";
		EXPECT_NE(told(), ibString(wxT("Hidden"))) << "a field of it";
	}
}

// A command's Use is asked where every road to its handler comes, and a command that may not be used is not offered.
TEST_F(RightsUnderJoin, ACommandARoleMayNotUseDoesNotRun)
{
	if (!ready) return;
	auto* command = dynamic_cast<ibValueMetaObjectCommand*>(cfg->CreateMetaObject(g_metaSharedCommandCLSID, cfg->GetRootMetaObject(), false));
	ASSERT_NE(command, nullptr);
	command->SetName(wxT("Fire"));
	ASSERT_TRUE(command->SetRight(wxT("Use"), role->GetAppMetaId(), false));
	ASSERT_TRUE(SessionOfAClerk());
	ibSessionScope bound(session.get());
	EXPECT_FALSE(command->AccessRight_Show());
	EXPECT_THROW(command->Execute(ibInterfaceCommandType::ibInterfaceCommandType_Default, nullptr, nullptr), ibBackendAccessException);
}
