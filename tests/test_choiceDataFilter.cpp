// =============================================================================
// WHAT A CATALOG'S ChoiceDataGetProcessing IS TOLD (#838).
//
// A catalog in an application in memory, on SQLite, with a manager module whose ChoiceDataGetProcessing
// builds the list itself from Parameters. What it pins: Parameters.Filter carries the field's choice
// parameters as a structure (a field of what is chosen -> the value it must equal), the same pairs the
// selection form's list is created with; and it is there, empty, when nothing narrows the choice.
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
#include "backend/metaCollection/partial/catalog.h"
#include "backend/objCtor.h"
#include "backend/query/columnLayout.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"

namespace {

// The handler lists what it was told: each pair of Parameters.Filter as "name=value", or "no filter" when
// the key is missing - which is the refusal "'Filter' is not a member of Structure" a handler met before #838.
const ibString kManagerListsTheFilter =
	wxT("Procedure ChoiceDataGetProcessing(ChoiceData, Parameters, StandardProcessing) {\n")
	wxT("\tStandardProcessing = false;\n")
	wxT("\tFilter = Undefined;\n")
	wxT("\tif (!Parameters.Property(\"Filter\", Filter)) {\n")
	wxT("\t\tChoiceData.Add(\"no filter\");\n")
	wxT("\t\treturn;\n")
	wxT("\t}\n")
	wxT("\tChoiceData.Add(\"pairs=\" + Filter.Count());\n")
	wxT("\tforeach (Pair in Filter) {\n")
	wxT("\t\tChoiceData.Add(Pair.Key + \"=\" + Pair.Value);\n")
	wxT("\t}\n")
	wxT("}\n");

struct ChoiceDataFilterFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog*  accounts = nullptr;   // its manager builds the choice list itself
	ibValueMetaObjectRole*     role     = nullptr;
	std::shared_ptr<ibSession> session;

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
		accounts = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		role     = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(accounts, nullptr);
		ASSERT_NE(role, nullptr);
		accounts->SetName(wxT("Accounts"));
		role->SetName(wxT("Clerk"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		const ibValueMetaObjectSharedModule* manager = accounts->GetManagerModule();
		ASSERT_NE(manager, nullptr);
		const_cast<ibValueMetaObjectSharedModule*>(manager)->SetModuleText(kManagerListsTheFilter);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + accounts->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(accounts) + wxT(")"));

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

	// Every field a read of the object selects, declared by what it holds, and the table's key over the fields of
	// the object's own reference - as test_createWithGivenId.cpp declares them.
	static ibString FieldList(const ibValueMetaObjectRecordDataMutableRef* object) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetQueryColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
		ibString key;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetPrimaryKeyColumns())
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
		return wxT(" INTEGER");   // _TYPE, _RTRef, _B
	}

	// A session of a user in the role, its runtime compiled: an object's module runs in one.
	std::shared_ptr<ibSession> SessionInRole() {
		auto made = std::make_shared<ibSession>(wxT("loader"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
		user.m_strUserName = wxT("loader");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Loader");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return nullptr;
		registry->InstallUser(made.get(), user, wxEmptyString);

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

	// What code reaches as `Catalogs.Products`.
	static ibValue Manager(const ibValueMetaObjectRecordDataMutableRef* of) {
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
		// The call frame is as wide as the method declares: a parameter not passed is an empty slot.
		ibValue notPassed;
		while (static_cast<long>(frame.size()) < on.GetNParams(method))
			frame.push_back(&notPassed);
		ibValue result;
		on.CallAsFunc(method, result, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
		return result;
	}

	// What a field of the catalog's type offers for typed text under this condition - the road a field's
	// quick choice and its choice by typing take (fieldViewInput.cpp, typeControl.cpp).
	std::vector<ibString> Offered(const ibChoiceCondition& condition) const {
		const ibValue emptyRef = Call(Manager(accounts), wxT("EmptyRef"));
		std::vector<ibValue> found;
		emptyRef.FindValue(wxT("ac"), condition, found);
		std::vector<ibString> said;
		for (const ibValue& one : found)
			said.push_back(one.GetString());
		return said;
	}
};

} // namespace

TEST_F(ChoiceDataFilterFix, TheFieldsChoiceParametersArriveAsParametersFilter)
{
	ibSessionScope bound(session.get());

	ibChoiceCondition condition;
	condition.m_parameters[wxT("Owner")] = ibValue(ibString(wxT("Firm A")));
	condition.m_parameters[wxT("Cashless")] = ibValue(true);

	const std::vector<ibString> offered = Offered(condition);
	ASSERT_FALSE(offered.empty());
	EXPECT_EQ(offered.front(), ibString(wxT("pairs=2")));
	const std::set<ibString> pairs(offered.begin() + 1, offered.end());
	EXPECT_EQ(pairs.count(wxT("Owner=Firm A")), 1u);
	EXPECT_EQ(pairs.size(), 2u);
}

TEST_F(ChoiceDataFilterFix, NothingNarrowsTheChoice_ParametersFilterIsThereAndEmpty)
{
	ibSessionScope bound(session.get());

	const std::vector<ibString> offered = Offered(ibChoiceCondition());
	ASSERT_EQ(offered.size(), 1u);
	EXPECT_EQ(offered.front(), ibString(wxT("pairs=0")));
}
