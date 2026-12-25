// app_apply says what it carried (#311). Its answer counted the restructure
// ledger - the CREATE / ALTER / DROP an apply needed - and called that `changes`.
// A data tool, a report, a module or a form lives in no table, so an apply
// of only those came back as `changes: 0` with an empty ledger while
// database_diff had listed every one of them a moment before and was empty a
// moment after: the caller could not tell whether its work got in.
//
// `changes` and `objects` are now the objects the apply carried - the list
// database_diff gave just before it - and the ledger is kept beside them as
// `structureChanges`.
//
// The application is the one a studio session opens, as in
// test_mcpPictureSet.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <optional>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"

namespace {

struct McpAppApply : ::testing::Test {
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

bool Apply(ibDataNode& result, ibString& refusal)
{
	ibDataNode params;
	params.AddField(ibT("confirm"), ibDataValue::Bool(true));
	return CallTool(wxT("app_apply"), params, result, refusal);
}

std::int64_t Whole(const ibDataNode& node, const ibDataKey& name)
{
	auto field = node.FindField(name);
	return field && field->Kind() == ibDataKind::Number ? field->AsInt() : -1;
}

// The entry `objects` gives for the object by this name, or null.
std::optional<ibDataNode> Listed(const ibDataNode& result, const wxChar* name)
{
	auto objects = result.FindField(ibT("objects"));
	if (!objects || objects->Kind() != ibDataKind::Array)
		return std::nullopt;
	for (const ibDataValue& line : objects->AsArray()) {
		if (line.Kind() == ibDataKind::Child && line.AsChild()->GetValue<ibString>(ibT("name")) == name)
			return line.AsChild();
	}
	return std::nullopt;
}

} // namespace

TEST_F(McpAppApply, AnApplyOfObjectsWithNoTableCountsThem_AndKeepsTheLedgerApart)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("application-apply"), ibSessionKind::Studio));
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
	ASSERT_NE(cfg->GetApplication(), nullptr) << "the studio's application has the base's copy beside it";

	ASSERT_TRUE(cfg->RunDatabase());

	// The base takes the application as it is first, so what follows is one change and nothing else.
	{
		ibDataNode result;
		ibString refusal;
		ASSERT_TRUE(Apply(result, refusal)) << refusal.ToStdString();
		ASSERT_TRUE(result.GetValue<bool>(ibT("applied")));
	}

	// A data tool: an object of the application, and not a table.
	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	ibValueMetaObject* const loader = cfg->CreateMetaObject(g_metaDataToolCLSID, root, false);
	ASSERT_NE(loader, nullptr);
	cfg->RenameMetaObject(loader, wxT("Loader"));

	ibDataNode result;
	ibString refusal;
	ASSERT_TRUE(Apply(result, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(result.GetValue<bool>(ibT("applied")));

	// It is what the apply carried, in database_diff's words...
	EXPECT_GE(Whole(result, ibT("changes")), 1);
	const std::optional<ibDataNode> entry = Listed(result, wxT("Loader"));
	ASSERT_TRUE(entry.has_value()) << "the data tool is named among the objects applied";
	EXPECT_EQ(entry->GetValue<ibString>(ibT("status")), wxT("added"));

	// ...and the ledger stays the structure, which a data tool does not touch.
	auto ledger = result.FindField(ibT("ledger"));
	ASSERT_TRUE(ledger);
	ASSERT_EQ(ledger->Kind(), ibDataKind::Array);
	std::int64_t lines = 0;
	for (const ibDataValue& line : ledger->AsArray()) {
		(void)line;
		++lines;
	}
	EXPECT_EQ(Whole(result, ibT("structureChanges")), lines);

	// The base now holds it: nothing differs, and applying again carries nothing.
	{
		ibDataNode diff;
		ibString said;
		ASSERT_TRUE(CallTool(wxT("database_diff"), ibDataNode(), diff, said)) << said.ToStdString();
		EXPECT_EQ(Whole(diff, ibT("differences")), 0);
	}
	{
		ibDataNode again;
		ibString said;
		ASSERT_TRUE(Apply(again, said)) << said.ToStdString();
		EXPECT_EQ(Whole(again, ibT("changes")), 0);
	}
}

// A CATALOG'S CODE IS AN ATTRIBUTE OF ITS OWN, and metadata_set does not write it whole. metadata_get says it as the
// type it holds, with its id beside it; sent back through metadata_set, that type was taken for the attribute's whole
// node - no Id, no Guid - and the next apply dropped the column and added it anew, every code empty (2026-12-21). It is
// refused with the verb that sets it, and the attribute stays the one it was, its id and its guid with it. (Not asked
// through an apply: a catalog's table is a change of the structure, which takes the base to itself through the session
// registry, and this fixture runs none.)
TEST_F(McpAppApply, ACatalogsCodeIsNotWrittenWholeBySet)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("application-apply"), ibSessionKind::Studio));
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
	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	ibValueMetaObjectCatalog* const goods =
		dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
	ASSERT_NE(goods, nullptr);
	cfg->RenameMetaObject(goods, wxT("Goods"));
	ASSERT_TRUE(cfg->RunDatabase());
	const ibValueMetaObjectAttributePredefined* const code = goods->GetDataCode();
	ASSERT_NE(code, nullptr);
	const ibMetaId codeId = code->GetMetaId();
	const ibGuid codeGuid = code->GetGuid().GetGuid();

	ibDataNode params;
	params.AddField(ibT("id"), ibDataValue::Int((std::int64_t)goods->GetMetaId()));
	params.SetValue(ibT("property"), ibString(wxT("Code")));
	params.Child(ibT("value")).AddField(ibT("Length"), ibDataValue::Int(12));
	ibDataNode result;
	ibString refusal;
	EXPECT_FALSE(CallTool(wxT("metadata_set"), params, result, refusal));
	EXPECT_NE(refusal.Find(wxT("metadata_set_type")), wxNOT_FOUND) << refusal.ToStdString();

	ASSERT_EQ(goods->GetDataCode(), code);
	EXPECT_EQ(code->GetMetaId(), codeId);
	EXPECT_TRUE(code->GetGuid() == codeGuid);
}

namespace {

// The FullTextSearch entry metadata_get says for an object, or nothing.
std::optional<bool> SaidFullText(const ibDataNode& result)
{
	const auto said = result.FindField(ibT("properties"));
	if (!said || said->Kind() != ibDataKind::Array)
		return std::nullopt;
	for (const ibDataValue& one : said->AsArray()) {
		if (one.Kind() != ibDataKind::Child)
			continue;
		const auto name = one.AsChild()->FindField(ibT("name"));
		if (name && name->AsString() == ibString(wxT("FullTextSearch")))
			return one.AsChild()->FindField(ibT("value"))->AsBool();
	}
	return std::nullopt;
}

} // namespace

// A DESCRIPTION'S FULL-TEXT FLAG OVER MCP, AS IN THE INSPECTOR. The field has no property for it - the flag is the
// owner's, in the field's node beside its type - so metadata_set on the field's id refused it as a property it has not.
// Now metadata_get on that id says it and metadata_set writes it where the inspector does; the field is then indexed.
TEST_F(McpAppApply, ADescriptionsFullTextFlagIsReadAndSetOnItsId)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("full-text-flag"), ibSessionKind::Studio));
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
	ibValueMetaObjectCatalog* const goods =
		dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, cfg->GetRootMetaObject(), false));
	ASSERT_NE(goods, nullptr);
	cfg->RenameMetaObject(goods, wxT("Goods"));
	ASSERT_TRUE(cfg->RunDatabase());
	const ibValueMetaObjectAttributePredefined* const description = goods->GetDataDescription();
	ASSERT_NE(description, nullptr);
	const std::int64_t id = static_cast<std::int64_t>(description->GetMetaId());

	ibDataNode get;
	get.AddField(ibT("id"), ibDataValue::Int(id));
	ibDataNode read;
	ibString refusal;
	ASSERT_TRUE(CallTool(wxT("metadata_get"), get, read, refusal)) << refusal.ToStdString();
	ASSERT_EQ(SaidFullText(read), std::optional<bool>(false));

	ibDataNode set;
	set.AddField(ibT("id"), ibDataValue::Int(id));
	set.SetValue(ibT("property"), ibString(wxT("FullTextSearch")));
	set.AddField(ibT("value"), ibDataValue::Bool(true));
	ibDataNode written;
	ASSERT_TRUE(CallTool(wxT("metadata_set"), set, written, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(goods->GetDataDescription()->GetFullTextSearch());
	EXPECT_TRUE(goods->GetDataDescription()->IsFullTextSearch()) << "a string field with the flag is indexed";

	ibDataNode again;
	ASSERT_TRUE(CallTool(wxT("metadata_get"), get, again, refusal)) << refusal.ToStdString();
	EXPECT_EQ(SaidFullText(again), std::optional<bool>(true));

	ibDataNode word;
	word.AddField(ibT("id"), ibDataValue::Int(id));
	word.SetValue(ibT("property"), ibString(wxT("FullTextSearch")));
	word.SetValue(ibT("value"), ibString(wxT("yes")));
	ibDataNode refused;
	EXPECT_FALSE(CallTool(wxT("metadata_set"), word, refused, refusal));
	EXPECT_NE(refusal.Find(wxT("true or false")), wxNOT_FOUND) << refusal.ToStdString();

	// Anything else keeps its sentence: the owner has no such property.
	ibDataNode other;
	other.AddField(ibT("id"), ibDataValue::Int(static_cast<std::int64_t>(goods->GetMetaId())));
	other.SetValue(ibT("property"), ibString(wxT("FullTextSearch")));
	other.AddField(ibT("value"), ibDataValue::Bool(true));
	ibDataNode no;
	EXPECT_FALSE(CallTool(wxT("metadata_set"), other, no, refusal));
	EXPECT_NE(refusal.Find(wxT("metadata_get lists")), wxNOT_FOUND) << refusal.ToStdString();
}
