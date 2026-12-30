// app_check asks every register what the save would refuse it for - in the save's own words, before
// anybody saves. A register the save refuses takes the WHOLE application with it, so a half-built one
// held every other change of a session behind it, and the first anybody heard of it was the refusal
// (open-enterprise-solutions/enterprise#189). A finished register, a sequence with no dimensions among
// them, is not a problem at all.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_type.h"   // ibBackendMetaDescriptionMemory - a property's value as its node
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/partial/informationRegister.h"
#include "backend/metaCollection/partial/sequence.h"
#include "backend/restructureInfo.h"


namespace {

// What app_check says about one object, by its name; empty when it says nothing.
ibString Says(const ibDataNode& result, const ibString& name)
{
	ibString says;
	auto problems = result.FindField(ibT("problems"));
	if (!problems || problems->Kind() != ibDataKind::Array)
		return says;
	for (const ibDataValue& one : problems->AsArray())
		if (one.Kind() == ibDataKind::Child && one.AsChild()
			&& one.AsChild()->GetValue<ibString>(ibT("name")) == name)
			says << one.AsChild()->GetValue<ibString>(ibT("says"));
	return says;
}

} // namespace

TEST(ApplicationCheckRegisters, NamesWhatTheSaveWouldRefuseAndOnlyThat) {
	wxInitializer wx;
	if (!wx.IsOk())
		GTEST_SKIP() << "wxBase init failed (no wxApp host)";
	if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "appData env unavailable headless";
	struct Release {
		short m_codeStyle = ibCompileCode::GetCodeStyle();
		~Release() {
			ibCompileCode::SetCodeStyle(m_codeStyle);
			ibApplicationInstance::DestroyAppDataEnv();
		}
	} release;

	// The base is an in-memory SQLite, and the application is the one its studio session edits - run, as
	// app_check finds it (test_sharedModuleCheck.cpp says why each step is there).
	ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
	ASSERT_NE(pool, nullptr);
	std::shared_ptr<ibDatabaseLayerSQLite> db = std::make_shared<ibDatabaseLayerSQLite>();
	ASSERT_TRUE(db->Open(wxT(":memory:")));
	pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);
	ibMetaDataApplicationStorage::CreateApplicationTable();
	ibMetaDataApplicationStorage::CreateApplicationSaveTable();
	ibMetaDataApplicationStorage::CreateApplicationSequence();

	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("register-check"), ibSessionKind::Studio));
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

	ibValueMetaObject* document = cfg->CreateMetaObject(g_metaDocumentCLSID, root, false);
	ASSERT_NE(document, nullptr);
	const ibClassId documentRef = reference_to_clsid(document->GetAppMetaId(), clsid_metaclass(document->GetClassType()));

	// An information register with nothing in it: its table would have no column.
	auto* empty = dynamic_cast<ibValueMetaObjectInformationRegister*>(cfg->CreateMetaObject(g_metaInformationRegisterCLSID, root, false));
	// An accumulation register with a resource and no document posting into it.
	auto* unposted = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(cfg->CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
	// A sequence no document registers in yet - and one that a document does, with no dimensions: one border.
	auto* unbound = dynamic_cast<ibValueMetaObjectSequence*>(cfg->CreateMetaObject(g_metaSequenceCLSID, root, false));
	auto* whole = dynamic_cast<ibValueMetaObjectSequence*>(cfg->CreateMetaObject(g_metaSequenceCLSID, root, false));
	ASSERT_NE(empty, nullptr);
	ASSERT_NE(unposted, nullptr);
	ASSERT_NE(unbound, nullptr);
	ASSERT_NE(whole, nullptr);
	empty->SetName(wxT("Empty"));
	unposted->SetName(wxT("Unposted"));
	unbound->SetName(wxT("Unbound"));
	whole->SetName(wxT("Whole"));

	ASSERT_NE(cfg->CreateMetaObject(g_metaResourceCLSID, unposted, false), nullptr);
	whole->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(documentRef);
	ASSERT_TRUE(whole->GetDimensionArrayObject().empty());

	// A ledger in correspondence, and a dimension kept as one value of the line, one kept per side and one of no accounting
	// kind: the first is a key of both accounts' balances, whichever of them keeps the kind (2026-12-30).
	const auto bind = [&](ibValueMetaObject* object, const ibString& property, const ibValueMetaObject* bound) {
		ibDataValue value;
		ASSERT_TRUE(ibBackendMetaDescriptionMemory::WriteNode(value, ibMetaDescription(bound->GetAppMetaId()), cfg));
		ASSERT_TRUE(object->GetProperty(property)->SetNodeValue(value));
	};
	ibValueMetaObject* const chart  = cfg->CreateMetaObject(g_metaChartOfAccountsCLSID, root, false);
	ibValueMetaObject* const kind   = cfg->CreateMetaObject(g_metaAccountingKindCLSID, chart, false);
	ibValueMetaObject* const entries = cfg->CreateMetaObject(g_metaAccountingRegisterCLSID, root, false);
	ASSERT_TRUE(chart != nullptr && kind != nullptr && entries != nullptr);
	kind->SetName(wxT("Currency"));
	ASSERT_NO_FATAL_FAILURE(bind(entries, wxT("ChartOfAccounts"), chart));
	for (const wxChar* name : { wxT("OneValue"), wxT("PerSide"), wxT("OfNoKind") }) {
		ibValueMetaObject* const dimension = cfg->CreateMetaObject(g_metaDimensionCLSID, entries, false);
		ASSERT_NE(dimension, nullptr);
		dimension->SetName(name);
		if (!dimension->GetName().IsSameAs(wxT("OfNoKind")))
			ASSERT_NO_FATAL_FAILURE(bind(dimension, wxT("AccountingKind"), kind));
		if (dimension->GetName().IsSameAs(wxT("PerSide")))
			ASSERT_TRUE(dimension->GetProperty(ibT("Balance"))->SetNodeValue(ibDataValue::Bool(false)));
	}

	ASSERT_TRUE(cfg->RunDatabase());

	const ibMcpTool* check = ibFindMcpTool(wxT("app_check"));
	ASSERT_NE(check, nullptr);
	ibDataNode params;
	ibDataNode result;
	ibString refusal;
	ASSERT_TRUE(check->Call(params, result, refusal)) << refusal.ToStdString();

	EXPECT_TRUE(Says(result, wxT("Empty")).Contains(wxT("Doesn't have any dimension"))) << Says(result, wxT("Empty")).ToStdString();
	EXPECT_TRUE(Says(result, wxT("Unposted")).Contains(wxT("no recorder"))) << Says(result, wxT("Unposted")).ToStdString();
	EXPECT_TRUE(Says(result, wxT("Unbound")).Contains(wxT("no recorder"))) << Says(result, wxT("Unbound")).ToStdString();
	EXPECT_TRUE(Says(result, wxT("OneValue")).Contains(wxT("OneValueDr and OneValueCr"))) << Says(result, wxT("OneValue")).ToStdString();
	EXPECT_FALSE(Says(result, wxT("PerSide")).Contains(wxT("one value for both accounts")));
	EXPECT_FALSE(Says(result, wxT("OfNoKind")).Contains(wxT("one value for both accounts")));
	EXPECT_TRUE(Says(result, wxT("Whole")).IsEmpty()) << "a sequence with no dimensions is one border: " << Says(result, wxT("Whole")).ToStdString();

	// …and it is the save's question, asked in the save's words: what app_check said is what the save
	// refuses with, and what it did not say is saved.
	ibRestructureInfo& ledger = ibMetaDataApplicationBase::GetRestructureInfo();
	ledger.Clear();
	EXPECT_FALSE(unposted->OnSaveMetaObject(0));
	ASSERT_TRUE(ledger.HasErrors());
	bool same = false;
	for (const ibRestructureInfo::Entry& entry : ledger)
		same = same || (entry.type == ibRestructure::error && Says(result, wxT("Unposted")).Contains(entry.descr));
	EXPECT_TRUE(same);

	ledger.Clear();
	EXPECT_TRUE(whole->OnSaveMetaObject(0));
	EXPECT_FALSE(ledger.HasErrors());

	// Once a document posts into it, the register says nothing either.
	unposted->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(documentRef);
	ibDataNode again;
	ASSERT_TRUE(check->Call(params, again, refusal)) << refusal.ToStdString();
	EXPECT_TRUE(Says(again, wxT("Unposted")).IsEmpty()) << Says(again, wxT("Unposted")).ToStdString();
}
