// value_pack MAKES A MEMBER OR A PREDEFINED ITEM BY ITS NAME (#725) — `Goods`, as it says one back
// (`EnumerationRef.WarehouseKinds.Goods`) or as a query writes it (`Enumeration.WarehouseKinds.Goods`), read by the
// one reader of such a name the tools share (ibMcpReadDeclared: a choice parameter's value, a report filter's). A name
// the object does not have, or a path to another object, is refused; an empty text is still the empty reference.
//
// The application is the one a studio session opens, as in test_mcpReportSelect.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metaCollection/partial/enumeration.h"
#include "backend/metaCollection/enumeration/metaEnumObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metadataApplication.h"
#include "backend/metadataSerialization.h"   // ibDeserializeValue — the packed value read back
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"

namespace {

struct McpValuePack : ::testing::Test {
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

// value_pack of `value` as `type`: the value it packed, read back — or the refusal.
bool Packed(const wxChar* type, const wxChar* value, const ibMetaData* metaData, ibValue& made, ibString& refusal)
{
	const ibMcpTool* tool = ibFindMcpTool(wxT("value_pack"));
	if (tool == nullptr) {
		refusal = ibT("value_pack is not registered");
		return false;
	}
	ibDataNode params, result;
	params.SetValue(ibT("type"), ibString(type));
	params.SetValue(ibT("value"), ibString(value));
	if (!tool->Call(params, result, refusal))
		return false;
	const std::optional<ibDataValue> packed = result.FindField(ibT("packed"));
	if (!packed.has_value() || packed->Kind() != ibDataKind::Child) {
		refusal = ibT("no packed node in the answer");
		return false;
	}
	made = ibDeserializeValue(*packed->AsChild(), metaData);
	return true;
}

} // namespace

TEST_F(McpValuePack, AMemberIsMadeByItsName_AStrangeNameAndAnotherObjectAreRefused)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("value-pack"), ibSessionKind::Studio));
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

	ibValueMetaObjectEnumeration* kinds = nullptr;
	ASSERT_TRUE(cfg->CreateMetaObject(g_metaEnumerationCLSID, cfg->GetRootMetaObject(), false)->ConvertToValue(kinds));
	kinds->SetName(wxT("WarehouseKinds"));
	ibValueMetaObjectEnum* goods = nullptr;
	ibValueMetaObjectEnum* materials = nullptr;
	ASSERT_TRUE(cfg->CreateMetaObject(g_metaEnumCLSID, kinds, false)->ConvertToValue(goods));
	ASSERT_TRUE(cfg->CreateMetaObject(g_metaEnumCLSID, kinds, false)->ConvertToValue(materials));
	goods->SetName(wxT("Goods"));
	materials->SetName(wxT("Materials"));
	ibValueMetaObjectEnumeration* units = nullptr;
	ASSERT_TRUE(cfg->CreateMetaObject(g_metaEnumerationCLSID, cfg->GetRootMetaObject(), false)->ConvertToValue(units));
	units->SetName(wxT("Units"));
	ASSERT_TRUE(cfg->RunDatabase());

	const ibValue goodsRef(ibValueReferenceDataObject::Create(kinds, goods->GetGuid()));
	const ibValue materialsRef(ibValueReferenceDataObject::Create(kinds, materials->GetGuid()));
	const ibValue emptyRef(ibValueReferenceDataObject::Create(kinds));

	// BY ITS NAME, and by the path a query writes — the same member either way, in any case of letters.
	ibValue made;
	ibString refusal;
	ASSERT_TRUE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("Goods"), cfg, made, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(made == goodsRef);
	ASSERT_TRUE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("Enumeration.WarehouseKinds.materials"), cfg, made, refusal))
		<< refusal.ToStdString();
	EXPECT_TRUE(made == materialsRef);

	// The empty reference — by the name a query gives it, and by an empty text, as before.
	ASSERT_TRUE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("EmptyRef"), cfg, made, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(made == emptyRef);
	ASSERT_TRUE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT(""), cfg, made, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(made == emptyRef);

	// A name the enumeration does not have, and a path to another object, are refused — not packed as empty.
	refusal.clear();
	EXPECT_FALSE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("Tools"), cfg, made, refusal));
	EXPECT_TRUE(refusal.Contains(ibT("'Tools'"))) << refusal.ToStdString();
	refusal.clear();
	EXPECT_FALSE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("Enumeration.Units.Goods"), cfg, made, refusal));
	EXPECT_TRUE(refusal.Contains(ibT("'Enumeration.Units.Goods'"))) << refusal.ToStdString();

	// …and as value_pack says it back (`text`), which every tool here reads a declared value in (ibMcpReadDeclared).
	ASSERT_TRUE(Packed(wxT("EnumerationRef.WarehouseKinds"), wxT("EnumerationRef.WarehouseKinds.Goods"), cfg, made, refusal))
		<< refusal.ToStdString();
	EXPECT_TRUE(made == goodsRef);
}
