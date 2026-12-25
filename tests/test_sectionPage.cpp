// =============================================================================
// OES Enterprise — the page of a section, as the server sends it (the schema Sections) and as its link opens an item.
//
// A section's page has a block per subsection, and each block holds the subsection's items and those of the
// subsections under it. A subsection that holds nothing of its own and only groups others is a block all the same:
// what it groups can be reached from no other place on the page. The page asked "is there anything?" of the
// subsection's own items, before the ones under it were collected, and dropped such a subsection with everything
// under it; a level holding nothing under one that holds something was dropped the same way, with its levels.
//
// Through the door a client comes in by: a session let in to the base (ibSessionRegistry::NotifyAuthenticated), with
// the application it holds, and ibSchemaSections — its Build for the page, its Command for the link.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/init.h>

#include <memory>
#include <set>
#include <vector>

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/interfaceHelper.h"   // ibInterfaceCommandType
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaSectionObject.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/schema/workspace/sections.h"
#include "protocol/protocol.h"

namespace {

namespace sec = ibProtocol::ibSchema::ibSections;

// The base is an in-memory SQLite, and the application is the one a session let in to it holds - the session the
// schema is asked through (test_applicationCheckRegisters.cpp builds it the same way).
struct SectionPage : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibSessionHolder holder;
	ibSession* session = nullptr;
	ibMetaDataApplicationBase* cfg = nullptr;
	ibValueMetaObjectSection* warehouse = nullptr;
	bool ready = false;

	void SetUp() override
	{
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		ASSERT_NE(pool, nullptr);
		db = std::make_shared<ibDatabaseLayerSQLite>();
		ASSERT_TRUE(db->Open(wxT(":memory:")));
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);
		ibMetaDataApplicationStorage::CreateApplicationTable();
		ibMetaDataApplicationStorage::CreateApplicationSaveTable();
		ibMetaDataApplicationStorage::CreateApplicationSequence();

		ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
		ASSERT_NE(registry, nullptr);
		holder = registry->MintUnlisted(std::make_shared<ibSession>(wxT("section-page"), ibSessionKind::Studio));
		session = holder.Get();
		ASSERT_NE(session, nullptr);
		registry->NotifyAuthenticated(session);
		cfg = session->GetMetaData();
		ASSERT_NE(cfg, nullptr);
		warehouse = Section(wxT("Warehouse"), cfg->GetRootMetaObject());
		ASSERT_NE(warehouse, nullptr);
		ready = true;
	}

	void TearDown() override
	{
		if (session != nullptr)
			ibApplicationInstance::GetSessionRegistry()->NotifyDisconnect(session);
		holder.Reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	ibValueMetaObjectSection* Section(const ibString& name, ibValueMetaObject* parent)
	{
		auto* made = dynamic_cast<ibValueMetaObjectSection*>(cfg->CreateMetaObject(g_metaSectionCLSID, parent, /*runObject*/ false));
		if (made != nullptr)
			made->SetName(name);
		return made;
	}

	// An object of the application, ticked into the section - the same call section_include makes.
	ibValueMetaObject* Item(const ibClassId& kind, const ibString& name, const ibValueMetaObjectSection* into)
	{
		ibValueMetaObject* made = cfg->CreateMetaObject(kind, cfg->GetRootMetaObject(), /*runObject*/ false);
		if (made != nullptr) {
			made->SetName(name);
			made->SetInterface(into->GetAppMetaId(), true);
		}
		return made;
	}

	// The page of the warehouse, as its blocks: the block's title (empty for the section's own items) -> item ids.
	std::vector<std::pair<ibString, std::set<std::int64_t>>> Page()
	{
		ibDataNode result;
		ibDataNode args;
		ibSchemaSections().Build(*session, args, result);
		std::vector<std::pair<ibString, std::set<std::int64_t>>> page;
		const auto sections = result.FindChild(sec::Sections);
		if (!sections)
			return page;
		for (const ibDataNode& section : sections->Children()) {
			if (section.GetValue<ibString>(sec::Title) != warehouse->GetSynonym())
				continue;
			const auto blocks = section.FindChild(sec::Blocks);
			if (!blocks)
				continue;
			for (const ibDataNode& block : blocks->Children()) {
				if (block.GetValue<std::int32_t>(sec::Column) != static_cast<std::int32_t>(sec::ibColumn::Left))
					continue;
				std::set<std::int64_t> items;
				for (const ibDataNode& item : block.Children())
					items.insert(item.GetValue<ibAppMetaId>(sec::Item).GetValue());
				page.emplace_back(block.GetValue<ibString>(sec::Title), items);
			}
		}
		return page;
	}

	static std::int64_t Id(const ibValueMetaObject* object) { return object->GetAppMetaId().GetValue(); }

	static const std::set<std::int64_t>* Block(const std::vector<std::pair<ibString, std::set<std::int64_t>>>& page,
		const ibString& title)
	{
		for (const auto& block : page)
			if (block.first == title)
				return &block.second;
		return nullptr;
	}
};

} // namespace

// The defect: a subsection that only groups others was no block, and the documents it grouped were on no page.
TEST_F(SectionPage, AGroupingSubsection_IsABlockOfWhatItsSubsectionsHold)
{
	if (!ready) return;
	ibValueMetaObjectSection* directories = Section(wxT("Directories"), warehouse);
	ibValueMetaObjectSection* operations = Section(wxT("Operations"), warehouse);
	ibValueMetaObjectSection* receipts = Section(wxT("Receipts"), operations);
	ibValueMetaObjectSection* issues = Section(wxT("Issues"), operations);
	ASSERT_NE(issues, nullptr);
	ibValueMetaObject* shelves = Item(g_metaCatalogCLSID, wxT("Shelves"), directories);
	ibValueMetaObject* receipt = Item(g_metaDocumentCLSID, wxT("Receipt"), receipts);
	ibValueMetaObject* issue = Item(g_metaDocumentCLSID, wxT("Issue"), issues);
	ASSERT_NE(issue, nullptr);

	const auto page = Page();
	const auto* shown = Block(page, directories->GetSynonym());
	ASSERT_NE(shown, nullptr);
	EXPECT_EQ(*shown, (std::set<std::int64_t>{ Id(shelves) }));
	const auto* grouped = Block(page, operations->GetSynonym());
	ASSERT_NE(grouped, nullptr) << "the subsection that only groups others is a block of the page";
	EXPECT_EQ(*grouped, (std::set<std::int64_t>{ Id(receipt), Id(issue) }));
}

// …and a level that holds nothing, under one that holds something, leads on to the levels under it.
TEST_F(SectionPage, ALevelHoldingNothing_UnderOneThatHoldsSomething_LeadsToTheLevelsUnderIt)
{
	if (!ready) return;
	ibValueMetaObjectSection* marketing = Section(wxT("Marketing"), warehouse);
	ibValueMetaObjectSection* programmes = Section(wxT("Programmes"), marketing);
	ibValueMetaObjectSection* certificates = Section(wxT("Certificates"), programmes);
	ASSERT_NE(certificates, nullptr);
	ibValueMetaObject* cards = Item(g_metaCatalogCLSID, wxT("Cards"), marketing);
	ibValueMetaObject* transfer = Item(g_metaDocumentCLSID, wxT("CertificateTransfer"), certificates);
	ASSERT_NE(transfer, nullptr);

	const auto page = Page();
	const auto* shown = Block(page, marketing->GetSynonym());
	ASSERT_NE(shown, nullptr);
	EXPECT_EQ(*shown, (std::set<std::int64_t>{ Id(cards), Id(transfer) }));
}

// What the rule does not change: a subsection with nothing at any level under it is still no block.
TEST_F(SectionPage, ASubsectionHoldingNothingAtAnyLevel_IsNoBlock)
{
	if (!ready) return;
	ibValueMetaObjectSection* empty = Section(wxT("Empty"), warehouse);
	ASSERT_NE(Section(wxT("AlsoEmpty"), empty), nullptr);
	ibValueMetaObjectSection* filled = Section(wxT("Filled"), warehouse);
	ASSERT_NE(Item(g_metaCatalogCLSID, wxT("Shelves"), filled), nullptr);

	const auto page = Page();
	EXPECT_EQ(Block(page, empty->GetSynonym()), nullptr);
	EXPECT_NE(Block(page, filled->GetSynonym()), nullptr);
}

// The link opens what the page offers: an item two levels down, under a grouping subsection, is offered now.
TEST_F(SectionPage, AnItemUnderAGroupingSubsection_IsOfferedToTheLink)
{
	if (!ready) return;
	ibValueMetaObjectSection* operations = Section(wxT("Operations"), warehouse);
	ibValueMetaObjectSection* receipts = Section(wxT("Receipts"), operations);
	ASSERT_NE(receipts, nullptr);
	ibValueMetaObject* receipt = Item(g_metaDocumentCLSID, wxT("Receipt"), receipts);
	ASSERT_NE(receipt, nullptr);

	ibDataNode args;
	args.SetValue(sec::Item, receipt->GetAppMetaId());
	args.SetValue(sec::Type, static_cast<std::int32_t>(ibInterfaceCommandType_Default));
	ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
	ibString error;
	const std::function<void()> open = ibSchemaSections().Command(*session,
		static_cast<std::int32_t>(ibSchemaSectionsCommand::Open), args, refusal, error);
	EXPECT_TRUE(static_cast<bool>(open)) << error.ToStdString();
}
