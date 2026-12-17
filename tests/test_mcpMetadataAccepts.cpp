// metadata_accepts asked of a KIND builds a sample under the parent, asks it and takes it out. Standing under a
// register, the sample is among the columns the register's record set is rebuilt with; taken out, it must not stay
// there: the next sample's question walks those columns (2026-12-17, an Attribute and then a Dimension asked under a
// calculation register took the studio down).

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <cstdint>
#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"

namespace {

struct McpMetadataAccepts : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> m_db;
	bool m_ownsApp = false;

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
	}

	void TearDown() override {
		if (m_ownsApp && ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

bool Accepts(const wxChar* kind, std::int64_t parentId, ibDataNode& result, ibString& refusal)
{
	const ibMcpTool* tool = ibFindMcpTool(wxT("metadata_accepts"));
	if (tool == nullptr)
		return false;
	ibDataNode params;
	params.SetValue(ibT("kind"), ibString(kind));
	params.AddField(ibT("parentId"), ibDataValue::Int(parentId));
	return tool->Call(params, result, refusal);
}

} // namespace

TEST_F(McpMetadataAccepts, KindsAskedOneAfterAnotherUnderARegister_LeaveItAsItWas)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("metadata-accepts"), ibSessionKind::Studio));
	ibSession* const session = holder.Get();
	ASSERT_NE(session, nullptr);
	ibSessionScope scope(session);

	registry->NotifyAuthenticated(session);
	struct Leave {
		ibSessionRegistry* m_registry;
		ibSession* m_session;
		~Leave() { m_registry->NotifyDisconnect(m_session); }
	} leave{ registry, session };

	ibMetaDataApplicationBase* cfg = session->GetMetaData();
	ASSERT_NE(cfg, nullptr);
	if (cfg->IsOpen()) {
		ASSERT_TRUE(cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag)));
	}
	ASSERT_TRUE(cfg->RunDatabase());

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	for (const ibClassId kind : { g_metaCalculationRegisterCLSID, g_metaInformationRegisterCLSID }) {
		ibValueMetaObject* const reg = cfg->CreateMetaObject(kind, root, false);
		ASSERT_NE(reg, nullptr);
		ASSERT_NE(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false), nullptr);
		const std::int64_t id = (std::int64_t)reg->GetMetaId();
		const unsigned int children = reg->GetChildCount();

		// Every kind a register holds, twice over: each sample's question walks the columns the one before it stood among.
		for (int round = 0; round < 2; ++round) {
			for (const wxChar* asked : { wxT("Attribute"), wxT("Dimension"), wxT("Resource") }) {
				ibDataNode result;
				ibString refusal;
				ASSERT_TRUE(Accepts(asked, id, result, refusal)) << refusal.ToStdString();
				EXPECT_EQ(result.GetValue<ibString>(ibT("kind")), ibString(asked));
			}
		}
		EXPECT_EQ(reg->GetChildCount(), children) << "a sample is a question: the register holds what it held";
	}
}
