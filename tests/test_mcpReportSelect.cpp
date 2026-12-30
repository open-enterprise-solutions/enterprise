// report_select HANGS THE FIELDS IN GROUPS (docs/private/selected-field-groups.md §5.8): a group added, a row moved
// into it by its position, re-placed and retitled, taken out — and the answer's `shows` is the tree; a group's title is a
// caption, written in every language the application declares. The rows here are
// moved and changed, never added by path, so no query has to offer a field: the composer's table is set first, as a
// settings window would have left it.
//
// The application is the one a studio session opens, as in test_mcpPictureSet.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <algorithm>
#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_composition.h"   // ibStoredValue - a parameter's value, read back
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "core/description/compositionDescription.h"   // a composition said by hand — what the complaints read
#include "backend/metaCollection/metaTemplateObject.h"   // a report's composer — a template of that kind
#include "backend/metaCollection/metaLanguageObject.h"   // the languages a caption is written in
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"

namespace {

struct McpReportSelect : ::testing::Test {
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

// THE TABLE AS THE TOOL LEFT IT — the composer's variant zero, the one it edits when no variant is named.
std::vector<ibSelectedFieldDescription> Selected(const ibValueMetaObjectTemplate* composer)
{
	return composer->GetTemplateDesc().GetCompositionDesc().m_variants[0].m_settings.m_selected;
}

} // namespace

TEST_F(McpReportSelect, AGroupIsAdded_ARowMovedIntoIt_RePlaced_TakenOut_TitledInEveryLanguage)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("report-select"), ibSessionKind::Studio));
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
	ibValueMetaObjectTemplate* composer = nullptr;
	ASSERT_TRUE(created != nullptr && created->ConvertToValue(composer));
	composer->SetTemplateDesc(ibTemplateDescription(ibTemplateType::Composer));
	ASSERT_TRUE(cfg->RunDatabase());

	// The table a settings window would have left: two fields.
	ibCompositionDescription composition = composer->GetTemplateDesc().GetCompositionDesc();
	composition.m_variants[0].m_settings.m_selected = { ibSelectedFieldDescription::Field(wxT("Code")),
	                                                    ibSelectedFieldDescription::Field(wxT("Sum")) };
	composer->SetTemplateDesc(composition);
	const std::int64_t id = (std::int64_t)composer->GetMetaId();

	// A GROUP — at the end of the top level, laid side by side.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("group"), ibString(wxT("Amounts")));
		params.SetValue(ibT("placement"), ibString(wxT("horizontal")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("report_select"), params, result, refusal)) << refusal.ToStdString();
	}
	std::vector<ibSelectedFieldDescription> rows = Selected(composer);
	ASSERT_EQ(3u, rows.size());
	ASSERT_TRUE(rows[2].IsGroup());
	EXPECT_EQ(wxT("Amounts"), rows[2].m_title);
	EXPECT_EQ(ibColumnGroupHorizontal, rows[2].m_placement);

	// ROW 2 MOVED INTO THE GROUP that stood after it — the group's position read against the tree without the row.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2")));
		params.SetValue(ibT("into"), ibString(wxT("3")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("report_select"), params, result, refusal)) << refusal.ToStdString();
	}
	rows = Selected(composer);
	ASSERT_EQ(2u, rows.size());
	EXPECT_EQ(wxT("Code"), rows[0].m_path);
	ASSERT_TRUE(rows[1].IsGroup());
	ASSERT_EQ(1u, rows[1].m_children.size());
	EXPECT_EQ(wxT("Sum"), rows[1].m_children[0].m_path);

	// RE-PLACED AND RETITLED by its position — an empty title is a choice: no heading band.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2")));
		params.SetValue(ibT("group"), ibString());
		params.SetValue(ibT("placement"), ibString(wxT("incell")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("report_select"), params, result, refusal)) << refusal.ToStdString();
	}
	rows = Selected(composer);
	ASSERT_EQ(2u, rows.size());
	EXPECT_EQ(ibColumnGroupInCell, rows[1].m_placement);
	EXPECT_TRUE(rows[1].m_title.IsEmpty());

	// A FIELD HAS NO PLACEMENT, and a group never goes into itself — each refused, the table as it was.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("1")));
		params.SetValue(ibT("placement"), ibString(wxT("vertical")));
		ibString refusal;
		EXPECT_FALSE(CallTool(wxT("report_select"), params, result, refusal));
		EXPECT_FALSE(refusal.IsEmpty());
	}
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2")));
		params.SetValue(ibT("into"), ibString(wxT("2")));
		ibString refusal;
		EXPECT_FALSE(CallTool(wxT("report_select"), params, result, refusal));
		EXPECT_FALSE(refusal.IsEmpty());
	}
	EXPECT_EQ(rows, Selected(composer));

	// A ROW INSIDE A GROUP TAKEN OUT by its dotted position — and `shows` answers the tree: the field by its path, the
	// group as what it is and what it holds.
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2.1")));
		params.SetValue(ibT("remove"), true);
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("report_select"), params, result, refusal)) << refusal.ToStdString();

		auto shows = result.FindField(ibT("shows"));
		ASSERT_TRUE(shows);
		ASSERT_EQ(ibDataKind::Array, shows->Kind());
		const ibDataRange<ibDataValue> shown = shows->AsArray();
		ASSERT_EQ(2u, shown.size());
		ASSERT_EQ(ibDataKind::String, shown[0].Kind());
		EXPECT_EQ(wxT("Code"), shown[0].AsString());
		ASSERT_EQ(ibDataKind::Child, shown[1].Kind());
		EXPECT_EQ(wxT("incell"), shown[1].AsChild()->GetValue<ibString>(ibT("placement")));
		auto held = shown[1].AsChild()->FindField(ibT("rows"));
		ASSERT_TRUE(held);
		EXPECT_TRUE(held->AsArray().empty());
	}
	rows = Selected(composer);
	ASSERT_EQ(2u, rows.size());
	EXPECT_TRUE(rows[1].m_children.empty());

	// …AND ONCE THE APPLICATION SPEAKS TWO LANGUAGES, A TITLE IS A CAPTION LIKE ANY OTHER: written in one it is refused —
	// it would leave the other blank — and written in both it is kept as written (ibMcpCaptionInEveryLanguage).
	for (const wxChar* code : { wxT("en"), wxT("uk") }) {
		ibValueMetaObject* declared = cfg->CreateMetaObject(g_metaLanguageCLSID, cfg->GetRootMetaObject(), false);
		ibValueMetaObjectLanguage* language = nullptr;
		ASSERT_TRUE(declared != nullptr && declared->ConvertToValue(language));
		language->SetLangCode(code);
	}
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2")));
		params.SetValue(ibT("group"), ibString(wxT("Amounts")));
		ibString refusal;
		EXPECT_FALSE(CallTool(wxT("report_select"), params, result, refusal));
		EXPECT_FALSE(refusal.IsEmpty());
	}
	EXPECT_TRUE(Selected(composer)[1].m_title.IsEmpty());
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("row"), ibString(wxT("2")));
		params.SetValue(ibT("group"), ibString(wxT("en = 'Amounts'; uk = 'Sumy';")));
		ibString refusal;
		ASSERT_TRUE(CallTool(wxT("report_select"), params, result, refusal)) << refusal.ToStdString();
	}
	EXPECT_EQ(wxT("en = 'Amounts'; uk = 'Sumy';"), Selected(composer)[1].m_title);
}

// ⭐ A LEVEL IS FILTERED BY WHAT ITS HEADINGS HAVE - report_filter refuses a field of their records with what they do have, and
// keeps nothing; the detail records and the report itself take any field (2026-12-30).
TEST_F(McpReportSelect, AFilterOfALevelByAFieldOfItsRecordsIsRefused)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(std::make_shared<ibSession>(wxT("report-filter"), ibSessionKind::Studio));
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
	ibValueMetaObjectTemplate* composer = nullptr;
	ASSERT_TRUE(created != nullptr && created->ConvertToValue(composer));
	composer->SetTemplateDesc(ibTemplateDescription(ibTemplateType::Composer));
	ASSERT_TRUE(cfg->RunDatabase());

	// Counterparties under their accounts, and the records under them.
	ibCompositionDescription composition = composer->GetTemplateDesc().GetCompositionDesc();
	composition.m_query = wxT("SELECT T.Account AS Account, T.Kind AS Kind, T.Who AS Who, T.Amount AS Amount FROM &Lines AS T");
	composition.m_resources.push_back({ wxT("SUM"), wxT("Amount") });
	composition.m_resources.push_back({ ibString(), wxT("SUM(Amount) * 2"), wxT("Twice") });
	ibOutputDescription output;
	output.m_name = wxT("Main");
	for (const wxChar* key : { wxT("Account"), wxT("Who") }) {
		ibLevelDescription level;
		level.m_settings.m_group.Append(key);
		output.m_rowGroups.push_back(level);
	}
	output.m_rowGroups.emplace_back().m_kind = ibCompositionLevelKind::Details;
	composition.m_variants[0].m_settings.m_structure = { output };
	composer->SetTemplateDesc(composition);

	const auto filter = [&](const wxChar* level, const wxChar* path, ibString& refusal) {
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int((std::int64_t)composer->GetMetaId()));
		if (level != nullptr)
			params.SetValue(ibT("output"), ibString(wxT("Main")));
		if (level != nullptr && *level != 0)
			params.SetValue(ibT("groupBy"), ibString(level));
		params.SetValue(ibT("path"), ibString(path));
		params.SetValue(ibT("comparison"), ibString(wxT("filled")));
		return CallTool(wxT("report_filter"), params, result, refusal);
	};
	const auto linesOf = [&](size_t level) {
		return composer->GetTemplateDesc().GetCompositionDesc().m_variants[0].m_settings.m_structure[0].m_rowGroups[level].m_settings.m_filter.m_nodes.size();
	};
	ibString refusal;
	EXPECT_FALSE(filter(wxT("Who"), wxT("Kind"), refusal));
	EXPECT_TRUE(refusal.Contains(wxT("Account, Who, Amount, Twice"))) << refusal.ToStdString();
	EXPECT_EQ(0u, linesOf(1));
	EXPECT_FALSE(filter(wxT("Account"), wxT("Who"), refusal)) << "a key below it";
	for (const wxChar* path : { wxT("Who"), wxT("Account"), wxT("Amount"), wxT("Twice") })
		EXPECT_TRUE(filter(wxT("Who"), path, refusal)) << path << ": " << refusal.ToStdString();
	EXPECT_EQ(4u, linesOf(1));
	EXPECT_FALSE(filter(nullptr, wxT("Twice"), refusal)) << "the report leaves rows out, and a row has no formula over many";
	EXPECT_TRUE(filter(wxT(""), wxT("Kind"), refusal)) << "the detail records: " << refusal.ToStdString();
	EXPECT_TRUE(filter(nullptr, wxT("Kind"), refusal)) << "the report: " << refusal.ToStdString();

	// …AND ONE THAT IS THERE ALREADY is said by the audit, by the level and the field.
	composition.m_variants[0].m_settings.m_structure[0].m_rowGroups[1].m_settings.m_filter.Append(wxT("Kind"), ibComparisonKind_Filled, ibStoreValue(ibValue()));
	std::vector<ibString> missing;
	ibMcpComposerComplaints(composition, missing);
	EXPECT_EQ(1, std::count_if(missing.begin(), missing.end(), [](const ibString& said) {
		return said.Contains(wxT("the level by Who is filtered by Kind")); }));
}

// WHAT A CALL SAYS IN A WORD (2026-12-30): a level grouped by the hierarchy of its field, in the settings' own word for it,
// and a parameter's date and a filter's written as text - the one thing JSON has no word of its own for.
TEST_F(McpReportSelect, ALevelTakesItsKind_AParameterAndAFilterTheirDateAsText)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("report-level"), ibSessionKind::Studio));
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
	ibValueMetaObject* goods = cfg->CreateMetaObject(g_metaCatalogCLSID, cfg->GetRootMetaObject(), false);
	ASSERT_NE(goods, nullptr);
	goods->SetName(wxT("Goods"));
	ibValueMetaObject* sales = cfg->CreateMetaObject(g_metaDocumentCLSID, cfg->GetRootMetaObject(), false);
	ASSERT_NE(sales, nullptr);
	sales->SetName(wxT("Sales"));
	ibValueMetaObject* report = cfg->CreateMetaObject(g_metaReportCLSID, cfg->GetRootMetaObject(), false);
	ASSERT_NE(report, nullptr);
	ibValueMetaObject* created = cfg->CreateMetaObject(g_metaTemplateCLSID, report, false);
	ibValueMetaObjectTemplate* composer = nullptr;
	ASSERT_TRUE(created != nullptr && created->ConvertToValue(composer));
	composer->SetTemplateDesc(ibTemplateDescription(ibTemplateType::Composer));
	ASSERT_TRUE(cfg->RunDatabase());

	ibCompositionDescription composition = composer->GetTemplateDesc().GetCompositionDesc();
	composition.SetQuery(wxT("SELECT G.Ref AS Item, G.Code AS Code, S.Date AS Day FROM Catalog.Goods AS G INNER JOIN Document.Sales AS S ON TRUE"));
	ibOutputDescription output;
	output.m_name = wxT("Goods");
	composition.m_variants[0].m_settings.m_structure = { output };
	composer->SetTemplateDesc(composition);
	const std::int64_t id = (std::int64_t)composer->GetMetaId();

	const auto level = [&](const wxChar* kind, ibString& refusal) {
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("output"), ibString(wxT("Goods")));
		params.SetValue(ibT("groupBy"), ibString(wxT("Item")));
		params.SetValue(ibT("kind"), ibString(kind));
		return CallTool(wxT("report_level"), params, result, refusal);
	};
	ibString refusal;
	ASSERT_TRUE(level(wxT("Hierarchy"), refusal)) << refusal.ToStdString();
	EXPECT_FALSE(level(wxT("Ladder"), refusal));
	const std::vector<ibLevelDescription> levels =
		composer->GetTemplateDesc().GetCompositionDesc().m_variants[0].m_settings.m_structure[0].m_rowGroups;
	ASSERT_EQ(1u, levels.size());
	EXPECT_EQ(ibQueryDimUnfold::Hierarchy, levels[0].m_settings.m_group.m_lines.at(0).m_kind);

	// a level across makes the output a table - as it is read back from its base, so the two copies stay equal
	{
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("output"), ibString(wxT("Goods")));
		params.SetValue(ibT("groupBy"), ibString(wxT("Day")));
		params.AddField(ibT("columns"), ibDataValue::Bool(true));
		ASSERT_TRUE(CallTool(wxT("report_level"), params, result, refusal)) << refusal.ToStdString();
		const ibOutputDescription made = composer->GetTemplateDesc().GetCompositionDesc().m_variants[0].m_settings.m_structure[0];
		EXPECT_EQ(ibCompositionOutputKind::Table, made.m_kind);
		ibDataNode node;
		ibOutputDescription back;
		ASSERT_TRUE(ibOutputDescriptionMemory::WriteNode(node, made));
		ASSERT_TRUE(ibOutputDescriptionMemory::ReadNode(node, back));
		EXPECT_TRUE(back == made);
	}

	// a form's or an object's module that hands the composition a parameter it has not is told of as it is written
	{
		ibValueMetaObject* module = nullptr;
		for (unsigned int idx = 0; idx < report->GetChildCount(); ++idx)
			if (report->GetChild(idx)->GetClassType() == g_metaModuleCLSID)
				module = report->GetChild(idx);
		ASSERT_NE(module, nullptr);
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int((std::int64_t)module->GetMetaId()));
		params.SetValue(ibT("text"), ibString(wxT("Procedure Give() {\n\t")) + composer->GetName() + ibString(wxT(".SetParameter(\"Nobody\", 1);\n}\n")));
		ASSERT_TRUE(CallTool(wxT("module_write"), params, result, refusal)) << refusal.ToStdString();
		const auto stray = result.FindField(ibT("parametersUnknown"));
		ASSERT_TRUE(stray.has_value());
		EXPECT_EQ(1u, stray->AsArray().size());
	}

	const auto parameter = [&](const wxChar* text) {
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("name"), ibString(wxT("At")));
		params.SetValue(ibT("type"), ibString(wxT("Date")));
		params.SetValue(ibT("value"), ibString(text));
		return CallTool(wxT("report_parameter"), params, result, refusal);
	};
	ASSERT_TRUE(parameter(wxT("2025-01-31"))) << refusal.ToStdString();
	EXPECT_FALSE(parameter(wxT("soon")));
	const std::vector<ibParameterDescription> declared = composer->GetTemplateDesc().GetCompositionDesc().m_parameters;
	ASSERT_EQ(1u, declared.size());
	EXPECT_EQ(ibDateTime(2025, 1, 31), ibStoredValue(declared[0].m_value, cfg).GetDate());

	// …a filter compared a date with a string, and kept it without a word
	const auto filter = [&](const wxChar* text) {
		ibDataNode params, result;
		params.AddField(ibT("id"), ibDataValue::Int(id));
		params.SetValue(ibT("path"), ibString(wxT("Day")));
		params.SetValue(ibT("value"), ibString(text));
		return CallTool(wxT("report_filter"), params, result, refusal);
	};
	ASSERT_TRUE(filter(wxT("2025-02-28"))) << refusal.ToStdString();
	EXPECT_FALSE(filter(wxT("soon")));
	const std::vector<ibFilterNodeDescription> lines = composer->GetTemplateDesc().GetCompositionDesc().m_variants[0].m_settings.m_filter.m_nodes;
	ASSERT_EQ(1u, lines.size());
	EXPECT_EQ(ibDateTime(2025, 2, 28), ibStoredValue(lines[0].m_right.m_value, cfg).GetDate());
}

// ⭐ A FIELD SELECTED AND PRINTED ON NO LINE IS SAID, after every report verb (ibMcpComposerComplaints). A heading prints its
// key and the resources: the asset's department, selected under Company > Asset with no detail records, stood on no line
// (2026-12-17). The detail records take it; an output stating its fields whole takes the variant's away.
TEST(McpComposerComplaints, ASelectedFieldNoLinePrintsIsSaid_TheDetailRecordsPrintIt)
{
	ibCompositionDescription composition;
	composition.m_query = wxT("SELECT Company, Asset, Department, Cost FROM AccumulationRegister.Assets");
	composition.m_resources.push_back({ wxT("SUM"), wxT("Cost") });

	ibVariantDescription variant;
	variant.m_name = wxT("Main");
	for (const wxChar* path : { wxT("Asset"), wxT("Department"), wxT("Cost") })
		variant.m_settings.m_selected.push_back(ibSelectedFieldDescription::Field(path));

	ibOutputDescription output;
	output.m_name = wxT("Assets");
	ibLevelDescription company, asset;
	company.m_settings.m_group.Append(wxT("Company"));
	asset.m_settings.m_group.Append(wxT("Asset"));
	company.m_children.push_back(asset);
	output.m_rowGroups.push_back(company);
	variant.m_settings.m_structure.push_back(output);
	composition.m_variants.front() = variant;   // a composition is born with its one variant

	// The fields the complaint names — the list between "selects" and "and no line prints it", read back whole.
	const auto saysOf = [&composition](const wxChar* field) {
		std::vector<ibString> missing;
		ibMcpComposerComplaints(composition, missing);
		for (const ibString& one : missing) {
			const size_t from = one.find(ibT(" selects ")), to = one.find(ibT(" and no line prints it"));
			if (from == ibString::npos || to == ibString::npos)
				continue;
			for (ibString rest = one.Mid(from + 9, to - from - 9); !rest.IsEmpty(); rest = rest.AfterFirst(ibT(',')).Trim(false))
				if (rest.BeforeFirst(ibT(',')).IsSameAs(field))
					return true;
		}
		return false;
	};

	EXPECT_TRUE(saysOf(wxT("Department")));
	EXPECT_FALSE(saysOf(wxT("Cost")));    // a resource — every heading prints it
	EXPECT_FALSE(saysOf(wxT("Asset")));   // a key

	// …the output states its fields whole: the variant's are not shown under it, and not said.
	ibOutputDescription& stated = composition.m_variants.front().m_settings.m_structure.front();
	stated.m_selected.push_back(ibSelectedFieldDescription::Field(wxT("Asset")));
	EXPECT_FALSE(saysOf(wxT("Department")));
	stated.m_selected.push_back(ibSelectedFieldDescription::Auto());
	EXPECT_TRUE(saysOf(wxT("Department")));

	// …and a level with no field under the asset is the records: a line each, the department on it.
	stated.m_rowGroups.front().m_children.front().m_children.push_back(ibLevelDescription());
	EXPECT_FALSE(saysOf(wxT("Department")));
}
