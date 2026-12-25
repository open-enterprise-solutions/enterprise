// =============================================================================
// A constant's BeforeWrite MEETS THE VALUE BEING WRITTEN, and a refused write leaves the object the value it had.
//
// Constants.Rate.Set(value) writes through the constant's record module: its BeforeWrite reads `Value` and may cancel
// the write or change what is written, as an object's handler meets the object as it is about to be written. It met
// the value already stored, and what it left in `Value` was overwritten by the one passed. A refused write put "the
// value before" back into the object from a reference to the member itself, so the object kept the refused one.
//
// One constant in an application in memory, on SQLite, laid out as test_beforeWriteMode.cpp lays its document.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <set>
#include <vector>

#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/metaStoredValueObject.h"
#include "backend/metaCollection/partial/constant.h"
#include "backend/objCtor.h"
#include "backend/query/columnLayout.h"
#include "backend/query/queryable.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"
#include "framedSession.h"                    // FramedSession, KeyFrame — the frame a form is found by

namespace {

// Cancels an "eight", and writes a "ten" for a "nine".
const ibString kModule =
	wxT("Procedure BeforeWrite(Cancel) {\n")
	wxT("\tif (Value == \"eight\") {\n")
	wxT("\t\tCancel = True;\n")
	wxT("\t}\n")
	wxT("\tif (Value == \"nine\") {\n")
	wxT("\t\tValue = \"ten\";\n")
	wxT("\t}\n")
	wxT("}\n");

struct ConstantWriteFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectConstant* rate = nullptr;   // a string; its record module is kModule
	ibValueMetaObjectRole*     role = nullptr;
	std::shared_ptr<FramedSession> session;   // framed only while a test shows a form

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

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		rate = dynamic_cast<ibValueMetaObjectConstant*>(cfg->CreateMetaObject(g_metaConstantCLSID, root, false));
		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(rate, nullptr);
		ASSERT_NE(role, nullptr);
		rate->SetName(wxT("Rate"));
		role->SetName(wxT("Clerk"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		const ibValueMetaObjectModule* module = rate->GetObjectModule();
		ASSERT_NE(module, nullptr);
		const_cast<ibValueMetaObjectModule*>(module)->SetModuleText(kModule);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		// The constants' table: its key and the constant's column.
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + rate->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(*rate->GetQueryable()) + wxT(")"));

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
	}

	// Every field a read selects, and the table's key - as test_beforeWriteMode.cpp declares them.
	static ibString FieldList(const ibBackendQueryable& queryable) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : queryable.GetPrimaryKeyColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << wxT(" TEXT");
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : queryable.GetQueryColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
		ibString key;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : queryable.GetPrimaryKeyColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				key << (key.IsEmpty() ? wxT("") : wxT(", ")) << field;
		if (!key.IsEmpty())
			list << wxT(", PRIMARY KEY (") << key << wxT(")");
		return list;
	}
	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" TEXT");
	}

	// A session of a user in the role, its runtime compiled: the constant's module runs in one.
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
		registry->InstallUser(made.get(), user);

		ibSessionScope bound(made.get());
		if (made->CreateRoot(cfg.get()) == nullptr)
			return nullptr;
		try {
			if (!made->CompileRoot())
				return nullptr;
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return nullptr;
		}
		return made;
	}

	// What code reaches as `Constants.Rate`.
	ibValue Manager() const {
		const ibCtorMetaValueType* managerType = cfg->GetTypeCtor(rate, ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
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
		ibValue result;
		on.CallAsFunc(method, result, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
		return result;
	}

	// Constants.Rate.Set(text), and what the refusal said - nothing when the write went through.
	std::string Set(const wxChar* text) {
		try {
			Call(Manager(), wxT("Set"), { ibValue(ibString(text)) });
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
	std::string Stored() {
		return Call(Manager(), wxT("Get")).GetString().ToStdString();
	}
};

} // namespace

// …and from outside of its module the record answers for the value as an event handler asks it, `Source.Value` (2026-12-30).
TEST_F(ConstantWriteFix, TheRecordShowsItsValueAfterADot)
{
	ibSessionScope bound(session.get());
	ASSERT_EQ(Set(wxT("five")), std::string());
	const ibValuePtr<ibValueRecordDataObjectConstant> record = rate->CreateRecordDataObjectValue();
	ASSERT_TRUE(record);
	const long value = record->FindProp(wxT("Value"));
	ASSERT_NE(value, wxNOT_FOUND);
	ibValue seen;
	ASSERT_TRUE(record->GetPropVal(value, seen));
	EXPECT_EQ(seen.GetString().ToStdString(), "five");
}

TEST_F(ConstantWriteFix, BeforeWrite_MeetsTheValueBeingWritten)
{
	ibSessionScope bound(session.get());
	ASSERT_EQ(Set(wxT("five")), std::string());
	ASSERT_EQ(Stored(), "five");
	// The stored "five" is not what BeforeWrite is asked about: the "eight" is, and it is cancelled.
	EXPECT_NE(Set(wxT("eight")), std::string()) << "BeforeWrite met the value being written";
	EXPECT_EQ(Stored(), "five");
	// An "eight" stored would have cancelled every write after it, when BeforeWrite met the stored value.
	ASSERT_EQ(Set(wxT("seven")), std::string());
	EXPECT_EQ(Stored(), "seven");
}

TEST_F(ConstantWriteFix, WhatBeforeWriteLeavesInValue_IsWritten)
{
	ibSessionScope bound(session.get());
	ASSERT_EQ(Set(wxT("nine")), std::string());
	EXPECT_EQ(Stored(), "ten");
}

TEST_F(ConstantWriteFix, ARefusedWrite_LeavesTheObjectTheValueItHad)
{
	ibSessionScope bound(session.get());
	ASSERT_EQ(Set(wxT("five")), std::string());

	const ibValuePtr<ibValueRecordDataObjectConstant> record = rate->CreateRecordDataObjectValue();
	ASSERT_TRUE(record);
	bool refused = false;
	try {
		record->SetConstValue(ibValue(ibString(wxT("eight"))));
	}
	catch (const ibCoreException&) {
		refused = true;
	}
	EXPECT_TRUE(refused);
	ibValue held;
	ASSERT_TRUE(record->GetValueByMetaId(rate->GetAppMetaId(), held));
	EXPECT_EQ(held.GetString().ToStdString(), "five") << "the refused value is not left in the object";
}

// =============================================================================
// THE FORM THAT SHOWS THE CONSTANT IS ASKED FIRST (#1005): its BeforeWrite before the write's transaction opens, so it
// may ask the person, and before the constant's own; a Cancel it sets leaves the value the constant had. The form
// stands here as what the write asks of it: it records whether a transaction was open, and cancels when told to.
// =============================================================================

namespace {

struct AskedForm : ibValueForm {
	mutable std::vector<std::string> m_heard;
	bool m_cancel = false;

	virtual void ExecAsEvent(const ibString& strEventName, ibValue** paParams, const long lSizeArray) const override {
		m_heard.push_back(strEventName.ToStdString()
			+ (ibSession::Current()->Holder()->IsActiveTransaction() ? ", in the transaction" : ""));
		if (strEventName == wxT("BeforeWrite") && lSizeArray > 0 && m_cancel)
			*paParams[0] = ibValue(true);
	}
};

// A frame showing one form, whatever key is asked about - attached to the session for the scope, gone with it.
struct Showing : KeyFrame {
	explicit Showing(FramedSession& session) : KeyFrame(ibSessionHolder()), m_session(session) {
		m_session.Attach(this);
		m_form = new AskedForm();   // made once the frame is there: a form takes its key from its session's frame
	}
	~Showing() {
		m_form = nullptr;   // the form goes before its frame
		m_session.Attach(nullptr);
	}
	virtual ibBackendValueForm* FindFormByUniqueKey(const ibUniqueKey&) override {
		AskedForm* const shown = m_form;
		return shown;
	}
	FramedSession& m_session;
	ibValuePtr<AskedForm> m_form;
};

} // namespace

TEST_F(ConstantWriteFix, TheForm_IsAskedBeforeTheTransactionOpens)
{
	ibSessionScope bound(session.get());
	Showing shown(*session);
	ASSERT_EQ(Set(wxT("five")), std::string());
	EXPECT_EQ(shown.m_form->m_heard,
		(std::vector<std::string>{ "BeforeWrite", "OnWrite, in the transaction", "AfterWrite" }));
	EXPECT_EQ(Stored(), "five");
}

TEST_F(ConstantWriteFix, ACancelInTheFormsBeforeWrite_WritesNothing)
{
	ibSessionScope bound(session.get());
	ASSERT_EQ(Set(wxT("five")), std::string());
	Showing shown(*session);
	shown.m_form->m_cancel = true;
	EXPECT_NE(Set(wxT("seven")).find("BeforeWrite"), std::string::npos);
	EXPECT_EQ(shown.m_form->m_heard, (std::vector<std::string>{ "BeforeWrite" }));
	EXPECT_EQ(Stored(), "five");
}
