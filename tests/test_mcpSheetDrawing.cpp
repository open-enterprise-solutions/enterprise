// sheet_get READS A DRAWING BACK IN THE WORDS sheet_drawing TOOK IT: its type, its corners, how its picture fills its box,
// the picture's own size and its name - the name `remove` asks for. An area lists the drawings whose top left corner
// stands in it.
//
// The application is the one a studio session opens, as in test_mcpSheetCell.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <functional>
#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metaCollection/metaTemplateObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"

namespace {

struct McpSheetDrawing : ::testing::Test {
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

// A blue box 64 x 32, as an SVG's text in base64 - what `data` takes.
const wxChar* const kBox = wxT("PHN2ZyB4bWxucz0iaHR0cDovL3d3dy53My5vcmcvMjAwMC9zdmciIHZpZXdCb3g9IjAgMCA2NCAzMiI+PHJlY3Qgd2lkdGg9")
	wxT("IjY0IiBoZWlnaHQ9IjMyIiBmaWxsPSIjMmI2Y2IwIi8+PC9zdmc+");

// The drawings sheet_get answers with, in `area` when one is named; none - an empty list.
std::vector<ibDataValue> DrawingsOf(std::int64_t id, const ibString& area = ibString())
{
	ibDataNode params, result;
	params.AddField(ibT("id"), ibDataValue::Int(id));
	if (!area.IsEmpty())
		params.SetValue(ibT("area"), area);
	ibString refusal;
	EXPECT_TRUE(CallTool(wxT("sheet_get"), params, result, refusal)) << refusal.ToStdString();
	const auto drawings = result.FindField(ibT("drawings"));
	if (!drawings.has_value())
		return std::vector<ibDataValue>();
	const auto items = drawings->AsArray();
	return std::vector<ibDataValue>(items.begin(), items.end());
}

} // namespace

TEST_F(McpSheetDrawing, DrawingIsReadBackInTheWordsItWasPutWithAndRemovedByItsName)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("sheet-drawing"), ibSessionKind::Studio));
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

	ibValueMetaObject* report = cfg->CreateMetaObject(g_metaReportCLSID, cfg->GetRootMetaObject(), false);
	ASSERT_NE(report, nullptr);
	ibValueMetaObject* created = cfg->CreateMetaObject(g_metaTemplateCLSID, report, false);
	ibValueMetaObjectTemplate* sheet = nullptr;
	ASSERT_TRUE(created != nullptr && created->ConvertToValue(sheet));
	sheet->SetTemplateDesc(ibTemplateDescription(ibTemplateType::Spreadsheet));
	ASSERT_TRUE(cfg->RunDatabase());
	const std::int64_t id = (std::int64_t)sheet->GetMetaId();

	// A LOGO in the header's rows, kept in proportion, and a SEAL's box below them - empty, as one put in the editor.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("type"), ibString(wxT("picture")));
		params.AddField(ibT("row"), ibDataValue::Int(1));
		params.AddField(ibT("col"), ibDataValue::Int(4));
		params.AddField(ibT("rowOffset"), ibDataValue::Int(2));
		params.AddField(ibT("colOffset"), ibDataValue::Int(5));
		params.AddField(ibT("toRow"), ibDataValue::Int(3));
		params.AddField(ibT("toCol"), ibDataValue::Int(6));
		params.AddField(ibT("toColOffset"), ibDataValue::Int(7));
		params.SetValue(ibT("sizing"), ibString(wxT("proportional")));
		params.SetValue(ibT("name"), ibString(wxT("Logo")));
		params.SetValue(ibT("data"), ibString(kBox));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_drawing"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_EQ(result.GetValue<std::int32_t>(ibT("drawing")), 1);
		EXPECT_EQ(result.GetValue<ibString>(ibT("name")), ibString(wxT("Logo")));
	}
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(5));
		params.AddField(ibT("col"), ibDataValue::Int(1));
		params.AddField(ibT("toRow"), ibDataValue::Int(7));
		params.AddField(ibT("toCol"), ibDataValue::Int(2));
		params.SetValue(ibT("name"), ibString(wxT("Seal")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_drawing"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_EQ(result.GetValue<ibString>(ibT("type")), ibString(wxT("picture"))) << "the type when none is said";
	}
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("name"), ibString(wxT("Header")));
		params.AddField(ibT("start"), ibDataValue::Int(1));
		params.AddField(ibT("end"), ibDataValue::Int(3));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_area"), params, result, refusal)) << refusal.ToStdString();
	}

	// READ BACK as it was put: the type, the corners counted from 1, the offsets, the fill's word, the picture's own size.
	const std::vector<ibDataValue> all = DrawingsOf(id);
	ASSERT_EQ(all.size(), 2u);
	const auto logo = all[0].AsChild();
	ASSERT_TRUE(logo);
	EXPECT_EQ(logo->GetValue<ibString>(ibT("type")), ibString(wxT("picture")));
	EXPECT_EQ(logo->GetValue<ibString>(ibT("name")), ibString(wxT("Logo")));
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("row")), 1);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("col")), 4);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("rowOffset")), 2);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("colOffset")), 5);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("toRow")), 3);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("toCol")), 6);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("toRowOffset")), 0);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("toColOffset")), 7);
	EXPECT_EQ(logo->GetValue<ibString>(ibT("sizing")), ibString(wxT("proportional")));
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("width")), 64);
	EXPECT_EQ(logo->GetValue<std::int32_t>(ibT("height")), 32);
	const auto seal = all[1].AsChild();
	ASSERT_TRUE(seal);
	EXPECT_EQ(seal->GetValue<ibString>(ibT("sizing")), ibString(wxT("stretch")));
	EXPECT_EQ(seal->GetValue<std::int32_t>(ibT("width")), 0) << "an empty box has no picture's size";

	// AN AREA lists the drawings that start in it - the ones it takes out with it.
	const std::vector<ibDataValue> header = DrawingsOf(id, wxT("Header"));
	ASSERT_EQ(header.size(), 1u);
	EXPECT_EQ(header[0].AsChild()->GetValue<ibString>(ibT("name")), ibString(wxT("Logo")));

	// REMOVED by the name read back: the other one stays.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("name"), logo->GetValue<ibString>(ibT("name")));
		params.AddField(ibT("remove"), ibDataValue::Bool(true));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_drawing"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_EQ(result.GetValue<std::int32_t>(ibT("removed")), 1);
	}
	const std::vector<ibDataValue> left = DrawingsOf(id);
	ASSERT_EQ(left.size(), 1u);
	EXPECT_EQ(left[0].AsChild()->GetValue<ibString>(ibT("name")), ibString(wxT("Seal")));

	// A LINE AND A RECTANGLE (#813), their pen and ground read back in the words they are put in; a picture's bytes are none
	// of theirs.
	const auto put = [id](const ibString& type, const std::function<void(ibDataNode&)>& more, ibString& refusal) {
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("type"), type);
		for (const ibChar* const corner : { ibT("row"), ibT("col") })
			params.AddField(corner, ibDataValue::Int(2));
		for (const ibChar* const corner : { ibT("toRow"), ibT("toCol") })
			params.AddField(corner, ibDataValue::Int(4));
		more(params);
		return CallTool(wxT("sheet_drawing"), params, result, refusal);
	};
	ibString refusal;
	EXPECT_TRUE(put(wxT("line"), [](ibDataNode& params) {
		params.AddField(ibT("lineWidth"), ibDataValue::Int(3));
		params.AddField(ibT("rising"), ibDataValue::Bool(true));
	}, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(put(wxT("rectangle"), [](ibDataNode& params) { params.SetValue(ibT("background"), ibString(wxT("255,235,156"))); }, refusal))
		<< refusal.ToStdString();
	EXPECT_FALSE(put(wxT("line"), [](ibDataNode& params) { params.SetValue(ibT("data"), ibString(kBox)); }, refusal));
	const std::vector<ibDataValue> shapes = DrawingsOf(id);
	ASSERT_EQ(shapes.size(), 3u);
	const auto line = shapes[1].AsChild(), rectangle = shapes[2].AsChild();
	EXPECT_EQ(line->GetValue<ibString>(ibT("type")), ibString(wxT("line")));
	EXPECT_EQ(line->GetValue<std::int32_t>(ibT("lineWidth")), 3);
	EXPECT_TRUE(line->GetValue<bool>(ibT("rising")));
	EXPECT_FALSE(line->FindField(ibT("sizing")).has_value()) << "it shows no picture";
	EXPECT_EQ(rectangle->GetValue<ibString>(ibT("type")), ibString(wxT("rectangle")));
	EXPECT_EQ(rectangle->GetValue<std::int32_t>(ibT("lineWidth")), 1) << "a pen from the first";
	EXPECT_EQ(rectangle->GetValue<ibString>(ibT("background")), ibString(wxT("255,235,156")));
}
