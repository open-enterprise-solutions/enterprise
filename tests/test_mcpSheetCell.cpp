// sheet_cell NAMES A CELL'S FACE (fontFace): the face goes into the cell's font beside its size and weight, the answer
// says it back, sheet_get reads it in the cell's font, and an empty face gives the cell back to the sheet's own.
//
// The application is the one a studio session opens, as in test_mcpPictureSet.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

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

struct McpSheetCell : ::testing::Test {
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

// The font of the cell at row 2, column 3 (row 1, column 2 counted from nought) as the template keeps it.
ibFont FontOf(const ibValueMetaObjectTemplate* sheet)
{
	const ibSpreadsheetDescription desc = sheet->GetTemplateDesc().GetSpreadsheetDesc();
	const ibSpreadsheetCellDescription* cell = desc.GetCell(1, 2);
	return cell != nullptr ? cell->m_style->m_font : ibFont();
}

} // namespace

TEST_F(McpSheetCell, FontFace_IsWrittenSaidBackAndReadAndAnEmptyOneIsTheSheetsOwn)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("sheet-cell-face"), ibSessionKind::Studio));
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

	// A FACE, with its size: both land in the one font, and the answer says the face.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(2));
		params.AddField(ibT("col"), ibDataValue::Int(3));
		params.SetValue(ibT("fontFace"), ibString(wxT(" Liberation Mono ")));
		params.AddField(ibT("fontSize"), ibDataValue::Int(14));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_cell"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_EQ(result.GetValue<ibString>(ibT("fontFace")), ibString(wxT("Liberation Mono")));
	}
	EXPECT_EQ(FontOf(sheet).m_faceName, ibString(wxT("Liberation Mono")));
	EXPECT_EQ(FontOf(sheet).GetPointSize(), 14);

	// Bold afterwards keeps the face: the font is changed, not replaced.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(2));
		params.AddField(ibT("col"), ibDataValue::Int(3));
		params.AddField(ibT("bold"), ibDataValue::Bool(true));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_cell"), params, result, refusal)) << refusal.ToStdString();
	}
	EXPECT_EQ(FontOf(sheet).m_faceName, ibString(wxT("Liberation Mono")));
	EXPECT_EQ(FontOf(sheet).m_weight, ibFONTWEIGHT_BOLD);

	// sheet_get reads it in the cell's font.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_get"), params, result, refusal)) << refusal.ToStdString();
		const auto cells = result.FindField(ibT("cells"));
		ASSERT_TRUE(cells.has_value());
		ASSERT_EQ(cells->Kind(), ibDataKind::Array);
		ASSERT_EQ(cells->AsArray().size(), 1u);
		const auto cell = cells->AsArray()[0].AsChild();
		ASSERT_TRUE(cell);
		EXPECT_TRUE(cell->GetValue<ibString>(ibT("font")).StartsWith(wxT("Liberation Mono,")))
			<< cell->GetValue<ibString>(ibT("font")).ToStdString();
	}

	// AN EMPTY FACE is the sheet's own: the font names none, the answer says none, the size stays.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(2));
		params.AddField(ibT("col"), ibDataValue::Int(3));
		params.SetValue(ibT("fontFace"), ibString());
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_cell"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_FALSE(result.Has(ibT("fontFace")));
	}
	EXPECT_TRUE(FontOf(sheet).m_faceName.IsEmpty());
	EXPECT_EQ(FontOf(sheet).GetPointSize(), 14);

	// A FORMAT (#730) is the cell's: written, said back, read by sheet_get; an empty one takes it away.
	const auto cellFormat = [sheet]() {
		const ibSpreadsheetDescription desc = sheet->GetTemplateDesc().GetSpreadsheetDesc();
		const ibSpreadsheetCellDescription* cell = desc.GetCell(1, 2);
		return cell != nullptr ? cell->m_format : ibString();
	};
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(2));
		params.AddField(ibT("col"), ibDataValue::Int(3));
		params.SetValue(ibT("format"), ibString(wxT("NFD=2")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_cell"), params, result, refusal)) << refusal.ToStdString();
		EXPECT_EQ(result.GetValue<ibString>(ibT("format")), ibString(wxT("NFD=2")));
	}
	EXPECT_EQ(cellFormat(), ibString(wxT("NFD=2")));
	EXPECT_EQ(FontOf(sheet).GetPointSize(), 14) << "the format leaves the rest of the cell";
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_get"), params, result, refusal)) << refusal.ToStdString();
		const auto cells = result.FindField(ibT("cells"));
		ASSERT_TRUE(cells.has_value());
		ASSERT_EQ(cells->AsArray().size(), 1u);
		const auto cell = cells->AsArray()[0].AsChild();
		ASSERT_TRUE(cell);
		EXPECT_EQ(cell->GetValue<ibString>(ibT("format")), ibString(wxT("NFD=2")));
	}
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.AddField(ibT("row"), ibDataValue::Int(2));
		params.AddField(ibT("col"), ibDataValue::Int(3));
		params.SetValue(ibT("format"), ibString());
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("sheet_cell"), params, result, refusal)) << refusal.ToStdString();
	}
	EXPECT_TRUE(cellFormat().IsEmpty());
}
