// =============================================================================
// The base's accounts as an assistant keeps them in the studio — user_add, user_set and user_remove
// (frmserver/mcp/tools/studio/mcpToolUsers.cpp), through the doors the studio's Users list goes through
// (ibSchemaUserList::Save and Remove), and user_list reading them back:
//
//   1. an account added with its roles, its language and its password; changed — only what is given; read back, the
//      password as whether there is one; removed;
//   2. somebody left to administer the base: the first account without a role with both administration rights, the
//      administrator made a clerk, the administrator removed while a clerk stays — refused; the last account goes;
//   3. one account to a name, whatever its case — added under it, or renamed into it;
//   4. a role, a language or an account the base does not have — refused, nothing saved.
//
// The tools are called as the server calls them once their arguments passed, in a studio's session (as in
// test_mcpPersonNames.cpp).
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaLanguageObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"
#include "backend/utils/passwordHash.hpp"
#include "core/serialize/dataBuilder.h"
#include "frmserver/mcp/mcpTool.h"

namespace {

// The arguments naming an account.
ibDataNode Named(const wxChar* name)
{
	ibDataNode params;
	params.SetValue(ibT("name"), ibString(name));
	return params;
}

// …with the roles given, by name.
ibDataNode& WithRoles(ibDataNode& params, std::initializer_list<const wxChar*> roles)
{
	std::vector<ibDataValue> names;
	for (const wxChar* role : roles)
		names.push_back(ibDataValue::String(ibString(role)));
	params.AddField(ibT("roles"), ibDataValue::Array(names));
	return params;
}

// The roles an answer names.
std::vector<std::string> Roles(const ibDataNode& answer)
{
	std::vector<std::string> names;
	if (const auto roles = answer.FindField(ibT("roles"))) {
		for (const ibDataValue& role : roles->AsArray())
			names.push_back(role.AsString().ToStdString());
	}
	return names;
}

bool Call(const wxChar* name, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	const ibMcpTool* const tool = ibFindMcpTool(name);
	return tool != nullptr && tool->Call(params, result, refusal);
}

// The tool's answer; a refusal fails the test with what it said.
ibDataNode Done(const wxChar* name, const ibDataNode& params)
{
	ibDataNode result;
	ibString refusal;
	EXPECT_TRUE(Call(name, params, result, refusal)) << refusal.ToStdString();
	return result;
}

// What the tool refused with; done, it fails the test.
std::string Refused(const wxChar* name, const ibDataNode& params)
{
	ibDataNode result;
	ibString refusal;
	EXPECT_FALSE(Call(name, params, result, refusal));
	return refusal.ToStdString();
}

// THE BASE: an in-memory SQLite with the users' table, and a studio's session in it whose application has two roles —
// Admin gives both administration rights, Clerk none — and one language, Ukrainian, uk.
struct McpUsers : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> m_db;
	bool m_ownsApp = false;
	// RunDatabase sets this thread's code style to the application's.
	const short m_codeStyle = ibCompileCode::GetCodeStyle();

	ibSessionHolder m_holder;
	std::optional<ibSessionScope> m_scope;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (ibApplicationInstance::Get() == nullptr) {
			if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
				GTEST_SKIP() << "appData env unavailable headless";
			m_ownsApp = true;
		}
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		m_db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!m_db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(m_db, /*maxSize=*/1, /*minIdle=*/0);
		ibMetaDataApplicationStorage::CreateApplicationTable();
		ibMetaDataApplicationStorage::CreateApplicationSaveTable();
		ibMetaDataApplicationStorage::CreateApplicationSequence();

		// As the base makes it (ibApplicationInstance::CreateTableUser). The builder holds the pool's one connection
		// while it lives: let go before the studio is let in, whose application saves through a connection of its own.
		{
			ibDatabaseQueryBuilder q;
			q.Execute(ibCreateTable(user_table, {
				{ ibT("guid"),       ibTypeString(36),  /*notNull*/false, /*pk*/true },
				{ ibT("name"),       ibTypeString(64),  /*notNull*/true,  /*pk*/false },
				{ ibT("fullName"),   ibTypeString(128), /*notNull*/true,  /*pk*/false },
				{ ibT("changed"),    ibTypeDate(),      /*notNull*/true,  /*pk*/false },
				{ ibT("dataSize"),   ibTypeInteger(),   /*notNull*/true,  /*pk*/false },
				{ ibT("binaryData"), ibTypeBlob(),      /*notNull*/true,  /*pk*/false },
			}));
		}

		ASSERT_NO_FATAL_FAILURE(EnterStudio());
	}

	void TearDown() override {
		if (m_holder)
			ibApplicationInstance::GetSessionRegistry()->NotifyDisconnect(m_holder.Get());
		m_scope.reset();
		m_holder.Reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (m_ownsApp && ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// A session of no base makes an application of none, so it is minted as the base's, unlisted; a studio's session
	// makes its own application as it is let in.
	void EnterStudio() {
		ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
		ASSERT_NE(registry, nullptr);
		m_holder = registry->MintUnlisted(std::make_shared<ibSession>(wxT("mcp-users"), ibSessionKind::Studio));
		ASSERT_NE(m_holder.Get(), nullptr);
		m_scope.emplace(m_holder.Get());
		registry->NotifyAuthenticated(m_holder.Get());

		ibMetaDataApplicationBase* const cfg = m_holder->GetMetaData();
		ASSERT_NE(cfg, nullptr);
		if (cfg->IsOpen()) {
			ASSERT_TRUE(cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag)));
		}
		ibValueMetaObjectApplication* const root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		ibValueMetaObject* const admin = cfg->CreateMetaObject(g_metaRoleCLSID, root, false);
		ibValueMetaObject* const clerk = cfg->CreateMetaObject(g_metaRoleCLSID, root, false);
		auto* const language = dynamic_cast<ibValueMetaObjectLanguage*>(
			cfg->CreateMetaObject(g_metaLanguageCLSID, root, false));
		ASSERT_TRUE(admin != nullptr && clerk != nullptr && language != nullptr);
		ASSERT_TRUE(cfg->RenameMetaObject(admin, wxT("Admin")));
		ASSERT_TRUE(cfg->RenameMetaObject(clerk, wxT("Clerk")));
		ASSERT_TRUE(cfg->RenameMetaObject(language, wxT("Ukrainian")));
		language->SetLangCode(wxT("uk"));
		ASSERT_TRUE(root->SetRight(ibT("Administration"), admin->GetAppMetaId(), true));
		ASSERT_TRUE(root->SetRight(ibT("DataAdministration"), admin->GetAppMetaId(), true));
		// A right a role never set is the right's default, and both administration rights are allowed by default
		// (metaObjectMetadata.h): Clerk is one without them only by saying so.
		ASSERT_TRUE(root->SetRight(ibT("Administration"), clerk->GetAppMetaId(), false));
		ASSERT_TRUE(root->SetRight(ibT("DataAdministration"), clerk->GetAppMetaId(), false));
		ASSERT_TRUE(cfg->RunDatabase());
	}
};

} // namespace

TEST_F(McpUsers, AnAccount_IsAddedChangedReadBackAndRemoved)
{
	// A role by its name whatever its case, a language by its code.
	ibDataNode boss = Named(wxT("boss"));
	boss.SetValue(ibT("fullName"), ibString(wxT("The Boss")));
	boss.SetValue(ibT("password"), ibString(wxT("p1")));
	boss.SetValue(ibT("language"), ibString(wxT("uk")));
	WithRoles(boss, { wxT("admin") });
	const ibDataNode added = Done(wxT("user_add"), boss);
	EXPECT_EQ(Roles(added), (std::vector<std::string>{ "Admin" }));
	EXPECT_EQ(added.GetValue<ibString>(ibT("language")).ToStdString(), "Ukrainian");
	EXPECT_TRUE(added.GetValue<bool>(ibT("hasPassword")));

	// The password is kept hashed, and it is the one given.
	const ibUserInfo stored = ibUserInfo::Read(ibString(wxT("boss")));
	ASSERT_TRUE(stored.IsOk());
	EXPECT_NE(stored.m_strUserPassword.ToStdString(), "p1");
	EXPECT_TRUE(ibPasswordHash::Verify(ibString(wxT("p1")), stored.m_strUserPassword));

	ibDataNode clerk = Named(wxT("clerk"));
	WithRoles(clerk, { wxT("Clerk") });
	EXPECT_FALSE(Done(wxT("user_add"), clerk).GetValue<bool>(ibT("hasPassword")));

	// Only what is given changes: the roles not given are kept.
	ibDataNode change = Named(wxT("clerk"));
	change.SetValue(ibT("fullName"), ibString(wxT("A Clerk")));
	change.SetValue(ibT("language"), ibString(wxT("Ukrainian")));
	const ibDataNode changed = Done(wxT("user_set"), change);
	EXPECT_EQ(changed.GetValue<ibString>(ibT("fullName")).ToStdString(), "A Clerk");
	EXPECT_EQ(changed.GetValue<ibString>(ibT("languageCode")).ToStdString(), "uk");
	EXPECT_EQ(Roles(changed), (std::vector<std::string>{ "Clerk" }));

	// Read back — the password as whether there is one, never itself.
	ibDataNode everyone;
	everyone.SetValue(ibT("full"), true);
	const ibDataNode listed = Done(wxT("user_list"), everyone);
	const auto count = listed.FindField(ibT("count"));
	ASSERT_TRUE(count);
	EXPECT_EQ(count->AsInt(), 2);
	const ibDataNode read = Done(wxT("user_list"), Named(wxT("boss")));
	EXPECT_TRUE(read.GetValue<bool>(ibT("hasPassword")));
	EXPECT_FALSE(read.FindField(ibT("password")));

	// "" takes the password off.
	ibDataNode none = Named(wxT("boss"));
	none.SetValue(ibT("password"), ibString());
	EXPECT_FALSE(Done(wxT("user_set"), none).GetValue<bool>(ibT("hasPassword")));

	Done(wxT("user_remove"), Named(wxT("clerk")));
	EXPECT_FALSE(ibUserInfo::Read(ibString(wxT("clerk"))).IsOk());
	EXPECT_TRUE(ibUserInfo::Read(ibString(wxT("boss"))).IsOk());
}

TEST_F(McpUsers, TheBase_IsLeftWithSomebodyToAdminister)
{
	ibDataNode clerk = Named(wxT("clerk"));
	WithRoles(clerk, { wxT("Clerk") });

	// The first account must administer.
	const std::string first = Refused(wxT("user_add"), clerk);
	EXPECT_NE(first.find("admin rights"), std::string::npos) << first;
	EXPECT_TRUE(ibUserInfo::ListAll().empty());

	ibDataNode boss = Named(wxT("boss"));
	WithRoles(boss, { wxT("Admin") });
	Done(wxT("user_add"), boss);
	Done(wxT("user_add"), clerk);

	// The administrator made a clerk: nobody would administer.
	ibDataNode demoted = Named(wxT("boss"));
	WithRoles(demoted, { wxT("Clerk") });
	const std::string made = Refused(wxT("user_set"), demoted);
	EXPECT_NE(made.find("admin rights"), std::string::npos) << made;
	EXPECT_EQ(Roles(Done(wxT("user_list"), Named(wxT("boss")))), (std::vector<std::string>{ "Admin" }));

	// …nor removed while the clerk stays.
	const std::string removed = Refused(wxT("user_remove"), Named(wxT("boss")));
	EXPECT_NE(removed.find("admin rights"), std::string::npos) << removed;
	EXPECT_TRUE(ibUserInfo::Read(ibString(wxT("boss"))).IsOk());

	// The clerk goes, then the last account: a base with none opens to anyone.
	Done(wxT("user_remove"), Named(wxT("clerk")));
	Done(wxT("user_remove"), Named(wxT("boss")));
	EXPECT_TRUE(ibUserInfo::ListAll().empty());
}

TEST_F(McpUsers, OneAccount_ToAName)
{
	ibDataNode boss = Named(wxT("boss"));
	WithRoles(boss, { wxT("Admin") });
	Done(wxT("user_add"), boss);

	ibDataNode again = Named(wxT("BOSS"));
	WithRoles(again, { wxT("Admin") });
	const std::string added = Refused(wxT("user_add"), again);
	EXPECT_NE(added.find("already exists"), std::string::npos) << added;

	Done(wxT("user_add"), Named(wxT("clerk")));
	ibDataNode renamed = Named(wxT("clerk"));
	renamed.SetValue(ibT("newName"), ibString(wxT("Boss")));
	const std::string into = Refused(wxT("user_set"), renamed);
	EXPECT_NE(into.find("already exists"), std::string::npos) << into;

	EXPECT_TRUE(ibUserInfo::Read(ibString(wxT("clerk"))).IsOk());
	EXPECT_EQ(ibUserInfo::ListAll().size(), 2u);
}

TEST_F(McpUsers, WhatTheBaseDoesNotHave_IsRefused_AndNothingSaved)
{
	ibDataNode owner = Named(wxT("boss"));
	WithRoles(owner, { wxT("Admin"), wxT("Owner") });
	const std::string role = Refused(wxT("user_add"), owner);
	EXPECT_NE(role.find("no role named 'Owner'"), std::string::npos) << role;
	EXPECT_NE(role.find("Clerk"), std::string::npos) << role;   // …and says what it has

	ibDataNode klingon = Named(wxT("boss"));
	WithRoles(klingon, { wxT("Admin") });
	klingon.SetValue(ibT("language"), ibString(wxT("Klingon")));
	const std::string language = Refused(wxT("user_add"), klingon);
	EXPECT_NE(language.find("no language named 'Klingon'"), std::string::npos) << language;
	EXPECT_NE(language.find("Ukrainian"), std::string::npos) << language;

	EXPECT_TRUE(ibUserInfo::ListAll().empty());

	const std::string nobody = Refused(wxT("user_set"), Named(wxT("nobody")));
	EXPECT_NE(nobody.find("No account named 'nobody'"), std::string::npos) << nobody;
	EXPECT_NE(Refused(wxT("user_remove"), Named(wxT("nobody"))).find("No account named 'nobody'"), std::string::npos);
}
