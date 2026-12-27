// =============================================================================
// AN OBJECT FORM READS ITS OBJECT FROM THE DATABASE AGAIN (#946).
//
// Somebody else wrote the object the form shows: its attribute and its tabular section. Read() puts in front of the
// form what is in the database now - the attribute, the lines, the data version the next write compares with - drops
// what was changed in the form and not written, and leaves the form not modified. A form with no written object has
// nothing to read and says so.
//
// One catalog with a tabular section in an application in memory, its structure applied to SQLite.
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
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/objCtor.h"
#include "backend/query/provider/database/structure/schemaBuilder.h"
#include "backend/query/provider/database/structure/schemaSnapshot.h"
#include "backend/restructureInfo.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"

#include "frmserver/visualView/ctrl/form.h"
#include "framedSession.h"   // KeyFrame, FramedSession - the frame a form is born against

namespace {

struct FormRead : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString                               dbPath;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog*              goods = nullptr;
	static inline ibValueMetaObjectCatalog* goods_ = nullptr;   // …for the static helpers
	ibValueMetaObjectRole*                 role  = nullptr;
	std::shared_ptr<FramedSession>         session;
	std::unique_ptr<KeyFrame>              frame;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesformread"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		goods = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		role  = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(goods, nullptr);
		ASSERT_NE(role, nullptr);
		goods->SetName(wxT("Goods"));
		goods_ = goods;
		role->SetName(wxT("Clerk"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		auto* note = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
		ASSERT_NE(note, nullptr);
		note->SetName(wxT("Note"));
		note->GetTypeDesc().SetString(50);
		ibValueMetaObject* lines = cfg->CreateMetaObject(g_metaTableCLSID, goods, false);
		ASSERT_NE(lines, nullptr);
		lines->SetName(wxT("Lines"));
		auto* quantity = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, lines, false));
		ASSERT_NE(quantity, nullptr);
		quantity->SetName(wxT("Quantity"));
		quantity->GetTypeDesc().SetNumber(15, 2);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		ibRestructureInfo report;
		ASSERT_EQ(DiffSnapshots(nullptr, cfg->BuildSchemaSnapshot(), nullptr, &report), 1);
		ASSERT_FALSE(report.HasErrors());
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		ibSchemaBuilder(nullptr).Flush();
		if (db_query->IsActiveTransaction())
			db_query->Commit();
		// A catalog item takes its code from the numbering's table - laid out as test_numberPeriodicity.cpp lays it.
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
		frame.reset();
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

	// A session of a user in the role, its runtime compiled, with a frame: a form is born against it.
	std::shared_ptr<FramedSession> SessionInRole() {
		auto made = std::make_shared<FramedSession>(wxT("clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("44444444-4444-4444-4444-444444444444");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return nullptr;
		registry->InstallUser(made.get(), user, wxEmptyString);
		frame = std::make_unique<KeyFrame>(registry->MintUnlisted(made));
		made->Attach(frame.get());
		ibSessionScope bound(made.get());
		if (made->CreateRoot(cfg.get()) == nullptr)
			return nullptr;
		try {
			if (!made->CompileRoot())
				return nullptr;
			made->EnsureConnection();   // its one connection, as a person's session holds it: a read nests in it
			return made;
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
	// A method of a value called as a module calls it: by name, with what was passed.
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
		if (on.HasRetVal(method))
			on.CallAsFunc(method, result, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
		else
			on.CallAsProc(method, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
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
	static void AddLine(const ibValue& item, int quantity) {
		const ibValue line = Call(Get(item, wxT("Lines")), wxT("Add"));
		Set(line, wxT("Quantity"), ibValue(ibNumber(quantity)));
	}
	static int Lines(const ibValue& item) { return Call(Get(item, wxT("Lines")), wxT("Count")).GetInteger(); }
	// Written: empty when it went through, else what the refusal said.
	static std::string Write(const ibValue& item) {
		try {
			Call(item, wxT("Write"));
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
	// An item written with one line, and let go: its reference.
	static ibValue Written(const ibString& description) {
		const ibValue item = Call(Manager(goods_), wxT("CreateItem"));
		Set(item, wxT("Description"), ibValue(description));
		Set(item, wxT("Note"), ibValue(ibString(wxT("as written"))));
		AddLine(item, 1);
		EXPECT_EQ(Write(item), std::string());
		return Get(item, wxT("Ref"));
	}
	// The form an object is shown in, as its owner makes one: the object is its source.
	static ibValuePtr<ibValueForm> FormOf(const ibValue& item) {
		ibValueRecordDataObjectRef* const object = item.ConvertToType<ibValueRecordDataObjectRef>();
		return ibValuePtr<ibValueForm>(new ibValueForm(ibFormRequest(), nullptr, nullptr, object));
	}
	// What a refusal of Read() said; empty when it read.
	static std::string ReadRefusal(ibValueForm* form) {
		try {
			Call(ibValue(static_cast<ibValue*>(form)), wxT("Read"));
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
};

} // namespace

TEST_F(FormRead, AnObjectSomebodyElseWrote_IsShownAsItIsInTheDatabase)
{
	ibSessionScope bound(session.get());
	const ibValue ref = Written(wxT("Bolt"));
	const ibValue item = Call(ref, wxT("GetObject"));   // the form's, read before somebody else wrote
	ASSERT_EQ(Lines(item), 1);
	{
		// Somebody else, through an object of their own: the attribute and a line more.
		const ibValue theirs = Call(ref, wxT("GetObject"));
		Set(theirs, wxT("Note"), ibValue(ibString(wxT("written by somebody else"))));
		AddLine(theirs, 2);
		ASSERT_EQ(Write(theirs), std::string());
	}
	const ibValuePtr<ibValueForm> form = FormOf(item);

	// …while the form's was changed and not written: it is behind the database.
	Set(item, wxT("Note"), ibValue(ibString(wxT("typed, not written"))));
	ASSERT_NE(Write(item).find("changed by another user"), std::string::npos);

	ASSERT_EQ(ReadRefusal(form), std::string());
	EXPECT_EQ(Get(item, wxT("Note")).GetString(), wxT("written by somebody else"));
	EXPECT_EQ(Lines(item), 2) << "the tabular section is read again with the attributes";
	EXPECT_FALSE(form->IsModified());
	EXPECT_FALSE(item.ConvertToType<ibValueRecordDataObjectRef>()->IsModified());

	// The data version was read with it: the next write from the form goes through.
	Set(item, wxT("Note"), ibValue(ibString(wxT("after reading again"))));
	EXPECT_EQ(Write(item), std::string());
}

// Every attribute that holds something of the base is read, not the main one alone; what shows a section goes on showing it.
TEST_F(FormRead, EveryObjectTheFormHolds_IsReadAgain_AndItsSectionStaysTheSame)
{
	ibSessionScope bound(session.get());
	const ibValue item = Call(Written(wxT("Bolt")), wxT("GetObject")), other = Call(Written(wxT("Washer")), wxT("GetObject"));
	const ibValuePtr<ibValueForm> form = FormOf(item);
	ASSERT_NE(form->AddAttribute(wxT("Other"), other.GetClassType(), other), nullptr);

	const ibValue lines = Get(other, wxT("Lines"));
	Set(item, wxT("Note"), ibValue(ibString(wxT("typed"))));
	Set(other, wxT("Note"), ibValue(ibString(wxT("typed too"))));
	AddLine(other, 7);
	ASSERT_EQ(Lines(other), 2);

	ASSERT_EQ(ReadRefusal(form), std::string());
	EXPECT_EQ(Get(item, wxT("Note")).GetString(), wxT("as written"));
	EXPECT_EQ(Get(other, wxT("Note")).GetString(), wxT("as written"));
	EXPECT_EQ(Call(lines, wxT("Count")).GetInteger(), 1) << "the section held before is the one read";
	EXPECT_FALSE(other.ConvertToType<ibValueRecordDataObjectRef>()->IsModified());
}

// A new object is changed by what is put in it, not by being made: its form closed untouched has nothing to ask. What is put in it before the
// form is shown - its opening's own defaults - is the object's change and not the person's.
TEST_F(FormRead, ANewObjectNobodyFilled_IsNotChanged)
{
	ibSessionScope bound(session.get());
	const ibValue item = Call(Manager(goods), wxT("CreateItem"));
	ibValueRecordDataObjectRef* const object = item.ConvertToType<ibValueRecordDataObjectRef>();
	ASSERT_NE(object, nullptr);
	EXPECT_FALSE(object->IsModified());

	const ibValuePtr<ibValueForm> form = FormOf(item);
	Set(item, wxT("Note"), ibValue(ibString(wxT("by default"))));
	EXPECT_TRUE(object->IsModified());
	EXPECT_FALSE(form->IsModified());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	EXPECT_EQ(Write(item), std::string());
	EXPECT_FALSE(object->IsModified());
}

TEST_F(FormRead, AnObjectNotWrittenYet_HasNothingToRead)
{
	ibSessionScope bound(session.get());
	const ibValue item = Call(Manager(goods), wxT("CreateItem"));
	const ibValuePtr<ibValueForm> form = FormOf(item);
	EXPECT_NE(ReadRefusal(form).find("nothing to read again"), std::string::npos);
}

TEST_F(FormRead, AFormWithNoObject_HasNothingToRead)
{
	ibSessionScope bound(session.get());
	const ibValuePtr<ibValueForm> form(new ibValueForm());
	EXPECT_NE(ReadRefusal(form).find("nothing to read again"), std::string::npos);
}

TEST_F(FormRead, AnObjectNoLongerInTheDatabase_IsSaidSo)
{
	ibSessionScope bound(session.get());
	const ibValue ref = Written(wxT("Nut"));
	const ibValue item = Call(ref, wxT("GetObject"));
	// Deleted somewhere else: the row is gone.
	db->RunQuery(wxT("%s"), wxT("DELETE FROM ") + goods->GetQueryable()->GetQueryTableName());
	const ibValuePtr<ibValueForm> form = FormOf(item);
	EXPECT_NE(ReadRefusal(form).find("no longer in the database"), std::string::npos);
}
