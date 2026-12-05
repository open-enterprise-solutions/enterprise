// The designer's compile cache holds one value per form, and the form editor and an assistant's form step both edit that
// value (ibFormDesignView::LoadForm, the form verbs' OpenForm). A commit used to drop it whatever was saved, so each
// form step rebuilt the whole form from the blob the step before had just written - four fifths of a step's time on a
// large form. Saved from the cache's own value, the entry now stays; saved from another copy, it is rebuilt as before.
//
// The application is the one a studio session opens, as in test_commandDescription.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_mainFrame.h"   // a frame so the form can be born
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/mcp/mcpTool.h"
#include "frmserver/visualView/ctrl/form.h"   // ibValueForm - what the frame makes
#include "framedSession.h"                     // KeyFrame, FramedSession - a studio's session has a frame

namespace {

struct FormCompileCache : ::testing::Test {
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

bool CallTool(const wxChar* name, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	const ibMcpTool* tool = ibFindMcpTool(name);
	return tool != nullptr && tool->Call(params, result, refusal);
}

} // namespace

TEST_F(FormCompileCache, AFormStepKeepsTheValueItSaved_AnotherCopySavedRebuildsIt)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("form-compile-cache"), ibSessionKind::Studio);
	ibSession* const session = framed.get();
	KeyFrame frame(registry->MintUnlisted(framed));
	framed->Attach(&frame);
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

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	auto* creator = dynamic_cast<ibValueMetaObjectFormBase*>(cfg->CreateMetaObject(g_metaSharedFormCLSID, root, false));
	ASSERT_NE(creator, nullptr);
	cfg->RenameMetaObject(creator, wxT("Panel"));
	ASSERT_TRUE(cfg->RunDatabase());

	ibCompileValueCache* const cache = cfg->GetCompileCache();
	ASSERT_NE(cache, nullptr);

	const std::int64_t formId = (std::int64_t)creator->GetMetaID();

	// A button, then its title: two form steps, each stored.
	std::int64_t buttonId = 0;
	{
		ibDataNode params, result;
		params.AddField(ibT("form"), ibDataValue::Int(formId));
		params.SetValue(ibT("class"), ibString(wxT("Button")));
		params.SetValue(ibT("name"), ibString(wxT("Act")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("form_add"), params, result, refusal)) << refusal.ToStdString();
		buttonId = result.GetValue<std::int32_t>(ibT("controlId"));
	}
	ASSERT_GT(buttonId, 0);

	// The value the step edited is the one the cache still holds - the form just stored, not one rebuilt from it.
	ibValueForm* held = nullptr;
	ASSERT_TRUE(cache->FindCompileModule(creator, held));
	ASSERT_NE(held->FindControlByID((ibFormID)buttonId), nullptr);
	const ibValuePtr<ibValueForm> keep(held);   // held here too, so a value rebuilt later cannot take its address

	{
		ibDataNode params, result;
		params.AddField(ibT("form"), ibDataValue::Int(formId));
		params.AddField(ibT("control"), ibDataValue::Int(buttonId));
		params.SetValue(ibT("property"), ibString(wxT("Name")));
		params.SetValue(ibT("value"), ibString(wxT("Run")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("form_set"), params, result, refusal)) << refusal.ToStdString();
	}

	ibValueForm* again = nullptr;
	ASSERT_TRUE(cache->FindCompileModule(creator, again));
	EXPECT_EQ(again, held);

	// …and what it holds is what was stored: a form read from the blob has the same button by the same name.
	const ibValuePtr<ibValueForm> stored(new ibValueForm(ibFormRequest(), creator, nullptr));
	ASSERT_TRUE(creator->LoadFormData(stored));
	const ibValueFrame* const button = stored->FindControlByID((ibFormID)buttonId);
	ASSERT_NE(button, nullptr);
	EXPECT_EQ(button->GetControlName(), ibString(wxT("Run")));
	EXPECT_EQ(again->FindControlByID((ibFormID)buttonId)->GetControlName(), ibString(wxT("Run")));

	// A form saved from ANOTHER copy - not the one the cache lent - leaves the cache's value behind: it is rebuilt.
	ASSERT_TRUE(creator->SaveFormData(stored));
	ibValueForm* rebuilt = nullptr;
	ASSERT_TRUE(cache->FindCompileModule(creator, rebuilt));
	EXPECT_NE(rebuilt, held);
	ASSERT_NE(rebuilt->FindControlByID((ibFormID)buttonId), nullptr);
}
