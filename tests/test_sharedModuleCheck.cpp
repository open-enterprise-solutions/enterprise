// app_check asks whether the shared modules compile, beside the questions
// it already asked. The answer is a problem whose diagnostics are the
// compiler's, and a module that was never compiled is still a problem:
// checked false, with an empty diagnostics list, is not a clean module.
//
// The application is the one a studio session opens. The compile cache
// is the one that session builds. Nothing here substitutes its own.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/scriptCheck.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "frmserver/mcp/mcpTool.h"
#include "backend/metaCollection/metaIntrospect.h"   // ibFindMetaObjectById
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/metadataApplication.h"
#include "backend/moduleManager/moduleManager.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "frmserver/docView/templates/studio/docViewModuleEdit.h"   // the tab a module is edited in
#include "protocol/protocol.h"

namespace {

struct SharedModuleCheck : ::testing::Test {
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
		// The application the studio opens lives in the base. An
		// in-memory SQLite is that base for this test.
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		m_db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!m_db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(m_db, /*maxSize=*/1, /*minIdle=*/0);
		// …and the application's tables, which a base's opening makes (ibApplicationInstance::Open) and this base
		// never went through.
		ibMetaDataApplicationStorage::CreateApplicationTable();
		ibMetaDataApplicationStorage::CreateApplicationSaveTable();
		ibMetaDataApplicationStorage::CreateApplicationSequence();
	}

	void TearDown() override {
		if (m_ownsApp && ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

struct CodeStyleRestore {
	short m_saved = ibCompileCode::GetCodeStyle();
	~CodeStyleRestore() { ibCompileCode::SetCodeStyle(m_saved); }
};

} // namespace

TEST_F(SharedModuleCheck, ApplicationCheckReportsABrokenModuleAndOneThatWasNeverCompiled)
{
	CodeStyleRestore style;
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	// The base's session, unlisted: this base has no system tables to list it in. A session of no base makes a
	// application of none. A session on the stack is not current: the scope keeps a weak pointer, and a studio
	// that is not current builds no compile cache.
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("module-check"), ibSessionKind::Studio));
	ibSession* const session = holder.Get();
	ASSERT_NE(session, nullptr);
	ibSessionScope scope(session);

	// The application a studio edits is its session's own, made as the
	// session is let in (NotifyAuthenticated → ibSession::AcquireMetaData) and
	// let go as it leaves. The base's active one is not it.
	registry->NotifyAuthenticated(session);
	struct Leave {
		ibSessionRegistry* m_registry;
		ibSession* m_session;
		~Leave() { m_registry->NotifyDisconnect(m_session); }
	} leave{ registry, session };

	ibMetaDataApplicationBase* cfg = session->GetMetaData();
	ASSERT_NE(cfg, nullptr);
	ASSERT_EQ(activeMetaData, cfg);
	if (cfg->IsOpen()) {
		ASSERT_TRUE(cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag)));
	}

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	auto* clean = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	auto* broken = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(clean, nullptr);
	ASSERT_NE(broken, nullptr);
	clean->SetModuleText(wxT("Procedure Clean()\nvar a;\na = 1;\nEndProcedure\n"));
	broken->SetModuleText(wxT("Procedure Broken()\nvar a;\na = Nope;\nEndProcedure\n"));

	ASSERT_TRUE(cfg->RunDatabase());

	auto* never = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(never, nullptr);
	never->SetModuleText(wxT("Procedure Never()\nvar a;\na = 1;\nEndProcedure\n"));

	// RunDatabase pins the application's own syntax, which is CES. The
	// modules are written with Procedure/EndProcedure, and under CES those
	// words are identifiers.
	ibCompileCode::SetCodeStyle(CODE_VES);

	const ibMcpTool* check = ibFindMcpTool(wxT("app_check"));
	ASSERT_NE(check, nullptr);
	ibDataNode params;
	ibDataNode result;
	ibString refusal;
	ASSERT_TRUE(check->Call(params, result, refusal)) << refusal.ToStdString();

	std::optional<ibDataValue> brokenProblem;
	std::optional<ibDataValue> neverProblem;
	auto problems = result.FindField(ibT("problems"));
	ASSERT_TRUE(problems);
	ASSERT_EQ(problems->Kind(), ibDataKind::Array);
	for (const ibDataValue& one : problems->AsArray()) {
		if (one.Kind() != ibDataKind::Child || !one.AsChild())
			continue;
		const ibString text = one.AsChild()->GetValue<ibString>(ibT("name"))
			+ one.AsChild()->GetValue<ibString>(ibT("says"));
		auto diagnostics = one.AsChild()->FindField(ibT("diagnostics"));
		if (diagnostics && diagnostics->Kind() == ibDataKind::Array) {
			for (const ibDataValue& line : diagnostics->AsArray()) {
				if (line.Kind() == ibDataKind::Child && line.AsChild()
					&& line.AsChild()->GetValue<ibString>(ibT("message")).Contains(wxT("Nope")))
					brokenProblem = one;
			}
		}
		if (one.AsChild()->GetValue<ibString>(ibT("name")) == never->GetName()
			|| text.Contains(never->GetName()))
			neverProblem = one;
		EXPECT_FALSE(text.Contains(clean->GetName()) && one.AsChild()->Has(ibT("diagnostics"))
			&& one.AsChild()->GetValue<ibString>(ibT("says")).Contains(wxT("does not compile")));
	}

	ASSERT_TRUE(brokenProblem);
	auto diagnostics = brokenProblem->AsChild()->FindField(ibT("diagnostics"));
	ASSERT_TRUE(diagnostics);
	EXPECT_EQ(diagnostics->Kind(), ibDataKind::Array);
	EXPECT_FALSE(diagnostics->AsArray().empty());
	EXPECT_TRUE(brokenProblem->AsChild()->GetValue<bool>(ibT("checked")));

	ASSERT_TRUE(neverProblem);
	EXPECT_FALSE(neverProblem->AsChild()->GetValue<bool>(ibT("checked")));
	auto empty = neverProblem->AsChild()->FindField(ibT("diagnostics"));
	ASSERT_TRUE(empty);
	EXPECT_TRUE(empty->Kind() == ibDataKind::Array && empty->AsArray().empty());
}

// ⭐ A REPORT WRITTEN IN CODE IS CHECKED AS IT IS WRITTEN: every member of a setting is asked of a sample, which has no setting behind it. The
// rows of a cross-table asked theirs all the same, and the studio fell while the line was being typed (2027-01-01).
TEST_F(SharedModuleCheck, EveryPartOfAReportInCodeIsReadWithNoReportBehindIt)
{
	CodeStyleRestore style;
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("global-module-check"), ibSessionKind::Studio));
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

	auto* const module = dynamic_cast<ibValueMetaObjectSharedModule*>(cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(module, nullptr);
	module->SetModuleText(wxT("Function Report() Public {\n")
		wxT("\tschema = New CompositionSchema;\n")
		wxT("\tshare = schema.Resources.Add(\"SUM(A)\", , \"Share\");\n\tshare.Appearance.Format = \"NFD=1\";\n")
		wxT("\tsettings = schema.Variants.Add(\"Matrix\", \"Matrix\").Settings;\n")
		wxT("\tmatrix = settings.Structure.Add(CompositionNodeKind.Table);\n")
		wxT("\tmatrix.Rows.Add(CompositionNodeKind.Grouping, \"Customer\").Settings.Sort.Add(\"A\", SortDirection.Descending);\n")
		wxT("\tmatrix.Columns.Add(CompositionNodeKind.Grouping, \"Warehouse\");\n")
		wxT("\tnode = settings.Structure.Add(CompositionNodeKind.Grouping, \"Customer\");\n")
		wxT("\tnode.Settings.Structure.Add(CompositionNodeKind.DetailRecords);\n")
		wxT("\tnode.Settings.Filter.AddGroup(FilterGroupKind.Or).Rows.Add(\"A\", ComparisonKind.Greater, 1);\n")
		wxT("\tnode.Settings.SelectedFields.Add(\"A\");\n")
		wxT("\trule = settings.ConditionalAppearance.Add(\"A\");\n\trule.Filter.Add(\"A\", ComparisonKind.Less, 0);\n\trule.Appearance.Format = \"NFD=2\";\n")
		wxT("\treport = New DataComposition(schema);\n\treport.Variant = report.Schema.Variants.Find(\"Matrix\");\n")
		wxT("\treport.FixedSettings.Parameters.Add(\"From\", 1);\n\treport.Settings.Structure.Add(CompositionNodeKind.Table).Rows.Add(CompositionNodeKind.Grouping, \"B\");\n")
		wxT("\tfigures = New CompositionTableOutput;\n\treport.Compose(figures);\n\treturn figures.Table;\n}\n"));
	ASSERT_TRUE(cfg->RunDatabase());

	const ibScriptCheckAnswer checked = ibCheckModule(module);
	EXPECT_EQ(checked.m_outcome, ibScriptCheckOutcome::Checked);
	EXPECT_TRUE(checked.m_diagnostics.empty())
		<< (checked.m_diagnostics.empty() ? std::string() : checked.m_diagnostics.front().m_message.ToStdString());
}

// A global module is a bind of the module manager, in the studio as in a running application: a text sees its names,
// a broken line of it is reported under its own name, and removing it takes the names away.
TEST_F(SharedModuleCheck, AGlobalModuleIsReadWithTheTextThatBindsIt)
{
	CodeStyleRestore style;
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("global-module-check"), ibSessionKind::Studio));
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

	auto* global = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	auto* user = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(global, nullptr);
	ASSERT_NE(user, nullptr);

	ibProperty* const isGlobal = global->GetProperty(wxT("GlobalModule"));
	ASSERT_NE(isGlobal, nullptr);
	isGlobal->SetValue(ibVariant(true));
	ASSERT_TRUE(global->IsGlobalModule());

	global->SetModuleText(wxT("Function GlobalDouble(x) Public {\n\treturn x * 2;\n}\n"));
	user->SetModuleText(wxT("Function UseIt(x) Public {\n\treturn GlobalDouble(x);\n}\n"));

	ASSERT_TRUE(cfg->RunDatabase());

	const ibScriptCheckAnswer clean = ibCheckModule(user);
	EXPECT_EQ(clean.m_outcome, ibScriptCheckOutcome::Checked);
	EXPECT_TRUE(clean.m_diagnostics.empty());

	global->SetModuleText(wxT("Function GlobalDouble(x) Public {\n\treturn x +;\n}\n"));
	const ibScriptCheckAnswer broken = ibCheckModule(user);
	ASSERT_FALSE(broken.m_diagnostics.empty());
	EXPECT_TRUE(broken.m_diagnostics.front().m_moduleName.Contains(global->GetName()));
	global->SetModuleText(wxT("Function GlobalDouble(x) Public {\n\treturn x * 2;\n}\n"));

	auto* const manager = dynamic_cast<ibValueModuleManagerStudio*>(ibSession::EditModuleManagerFor(cfg));
	ASSERT_NE(manager, nullptr);
	ASSERT_TRUE(manager->RemoveSharedModule(global));

	const ibScriptCheckAnswer removed = ibCheckModule(user);
	ASSERT_FALSE(removed.m_diagnostics.empty());
	EXPECT_TRUE(removed.m_diagnostics.front().m_message.Contains(wxT("GlobalDouble")));
}

// A member the receiver has not got is the check's to say, not the run's (#646): `Catalogs.Products.CreateElement()`
// compiled, and failed only when it ran, with "Aggregate object field not found"; `Goods.CurrentRow` — a table's word said
// of an object's section — as the form opened. A method called, a property read, a property written.
TEST_F(SharedModuleCheck, AMemberTheReceiverHasNotGotIsReported)
{
	CodeStyleRestore style;
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("method-call-check"), ibSessionKind::Studio));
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

	ibValueMetaObject* const products = cfg->CreateMetaObject(g_metaCatalogCLSID, root, false);
	auto* user = dynamic_cast<ibValueMetaObjectSharedModule*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(products, nullptr);
	ASSERT_NE(user, nullptr);
	products->SetName(wxT("Products"));
	ibValueMetaObject* const parts = cfg->CreateMetaObject(g_metaTableCLSID, products, false);
	ASSERT_NE(parts, nullptr);
	parts->SetName(wxT("Parts"));
	user->SetModuleText(wxT("Procedure Make() {\n\tvar item = Catalogs.Products.CreateItem();\n}\n"));

	ASSERT_TRUE(cfg->RunDatabase());

	const ibScriptCheckAnswer clean = ibCheckModule(user);
	EXPECT_EQ(clean.m_outcome, ibScriptCheckOutcome::Checked);
	EXPECT_TRUE(clean.m_diagnostics.empty())
		<< (clean.m_diagnostics.empty() ? std::string() : clean.m_diagnostics.front().m_message.ToStdString());

	user->SetModuleText(wxT("Procedure Make() {\n\tvar item = Catalogs.Products.CreateElement();\n}\n"));
	const ibScriptCheckAnswer wrong = ibCheckModule(user);
	ASSERT_EQ(wrong.m_diagnostics.size(), 1u);
	EXPECT_EQ(wrong.m_diagnostics.front().m_line, 2u);
	EXPECT_TRUE(wrong.m_diagnostics.front().m_message.Contains(wxT("CreateElement")))
		<< wrong.m_diagnostics.front().m_message.ToStdString();

	// …and of a report parameter's expression, which stands in no module: it compiled, and the report was refused only as it was
	// composed (2026-12-29).
	EXPECT_TRUE(ibCheckExpression(wxT("Catalogs.Products.CreateItem()"), cfg).empty());
	const std::vector<ibDiagnostic> expression = ibCheckExpression(wxT("Catalogs.Products.CreateElement()"), cfg);
	ASSERT_EQ(expression.size(), 1u);
	EXPECT_TRUE(expression.front().m_message.Contains(wxT("CreateElement"))) << expression.front().m_message.ToStdString();
	// …a shared module's function among them, by the module's name: what it exports is there, what it keeps to itself and what
	// nobody wrote is not - in a module as in an expression.
	auto* const maker = dynamic_cast<ibValueMetaObjectSharedModule*>(cfg->CreateMetaObject(g_metaSharedModuleCLSID, root, false));
	ASSERT_NE(maker, nullptr);
	maker->SetName(wxT("Maker"));
	maker->SetModuleText(wxT("Function Goods(x) Public {\n\treturn Kept(x);\n}\nFunction Kept(x) {\n\treturn x;\n}\n"));
	ASSERT_TRUE(cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag)));
	ASSERT_TRUE(cfg->RunDatabase());
	EXPECT_TRUE(ibCheckExpression(wxT("Maker.Goods(&From)"), cfg).empty());
	const std::vector<ibDiagnostic> nobody = ibCheckExpression(wxT("Maker.Nobody(&From)"), cfg);
	ASSERT_EQ(nobody.size(), 1u);
	EXPECT_TRUE(nobody.front().m_message.Contains(wxT("Maker"))) << nobody.front().m_message.ToStdString();
	EXPECT_EQ(ibCheckExpression(wxT("Maker.Kept(&From)"), cfg).size(), 1u);
	user->SetModuleText(wxT("Function Given(Maker) {\n\treturn Maker.Anything();\n}\nProcedure Make() {\n\tvar a = Maker.Goods(1);\n\ta = Maker.Nobody(1);\n}\n"));
	const ibScriptCheckAnswer shared = ibCheckModule(user);
	ASSERT_EQ(shared.m_diagnostics.size(), 1u) << "a parameter of the module's name is not the module";
	EXPECT_EQ(shared.m_diagnostics.front().m_line, 6u);

	// …a value of the platform's enumeration by its name: one it has not got failed as the message was being said (2026-12-30).
	user->SetModuleText(wxT("Procedure Tell() {\n\tMessage(\"a\", StatusMessage.Error);\n}\n"));
	const ibScriptCheckAnswer told = ibCheckModule(user);
	EXPECT_TRUE(told.m_diagnostics.empty())
		<< (told.m_diagnostics.empty() ? std::string() : told.m_diagnostics.front().m_message.ToStdString());
	user->SetModuleText(wxT("Procedure Tell() {\n\tMessage(\"a\", StatusMessage.Attention);\n}\n"));
	const ibScriptCheckAnswer mistold = ibCheckModule(user);
	ASSERT_EQ(mistold.m_diagnostics.size(), 1u);
	EXPECT_TRUE(mistold.m_diagnostics.front().m_message.Contains(wxT("Attention"))) << mistold.m_diagnostics.front().m_message.ToStdString();

	// …and of the object's own module: its attribute, its section, a method of the section — there; the rest is not, each
	// said once, on its line.
	const auto* const catalog = products->ConvertToType<ibValueMetaObjectCatalog>();
	ASSERT_NE(catalog, nullptr);
	ibValueMetaObject* const found = ibFindMetaObjectById(cfg, catalog->GetObjectModule()->GetAppMetaId());
	ASSERT_NE(found, nullptr);
	auto* const module = found->ConvertToType<ibValueMetaObjectModuleBase>();
	ASSERT_NE(module, nullptr);

	module->SetModuleText(wxT("Procedure Fine() {\n\tThisObject.Description = \"a\";\n\tvar code = ThisObject.Code;\n"
		"\tvar count = ThisObject.Parts.Count();\n}\n"));
	const ibScriptCheckAnswer fine = ibCheckModule(module);
	EXPECT_EQ(fine.m_outcome, ibScriptCheckOutcome::Checked);
	EXPECT_TRUE(fine.m_diagnostics.empty())
		<< (fine.m_diagnostics.empty() ? std::string() : fine.m_diagnostics.front().m_message.ToStdString());

	module->SetModuleText(wxT("Procedure Wrong() {\n\tvar row = ThisObject.Parts.CurrentRow;\n\tvar count = ThisObject.Parts.Count;\n"
		"\tThisObject.Parts.Caption = \"a\";\n\tThisObject.Descripton = \"a\";\n}\n"));
	const ibScriptCheckAnswer missing = ibCheckModule(module);
	ASSERT_EQ(missing.m_diagnostics.size(), 4u);
	const wxChar* const said[] = { wxT("CurrentRow"), wxT("is a method of"), wxT("Caption"), wxT("Descripton") };
	for (size_t i = 0; i < 4; ++i) {
		EXPECT_EQ(missing.m_diagnostics[i].m_line, static_cast<unsigned int>(i + 2));
		EXPECT_TRUE(missing.m_diagnostics[i].m_message.Contains(said[i])) << missing.m_diagnostics[i].m_message.ToStdString();
	}
}

// ⭐ A TAB SHOWS THE MODULE AS IT IS, whoever wrote it. It was handed its text once, as it was opened: what an assistant wrote since stood in the
// application and not before the person, whose next key handed the old text back over it (2027-01-01).
TEST_F(SharedModuleCheck, AnOpenTabIsDrawnTheTextSomebodyElseWrote)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	ibSessionHolder holder = registry->MintUnlisted(
		std::make_shared<ibSession>(wxT("module-tab"), ibSessionKind::Studio));
	ibSession* const session = holder.Get();
	ASSERT_NE(session, nullptr);
	ibSessionScope scope(session);
	registry->NotifyAuthenticated(session);
	struct Leave {
		ibSessionRegistry* m_registry;
		ibSession* m_session;
		~Leave() { m_registry->NotifyDisconnect(m_session); }
	} leave{ registry, session };

	ibMetaDataApplicationBase* const cfg = session->GetMetaData();
	ASSERT_NE(cfg, nullptr);
	auto* const module = dynamic_cast<ibValueMetaObjectModuleBase*>(
		cfg->CreateMetaObject(g_metaSharedModuleCLSID, cfg->GetRootMetaObject(), false));
	ASSERT_NE(module, nullptr);
	module->SetModuleText(wxT("// mine"));

	ibModuleTextDocument* const document = new ibModuleTextDocument();
	document->SetMetaObject(module);
	ibModuleTextView* const view = new ibModuleTextView();
	view->SetDocument(document);
	struct Close {
		ibDocument* m_document;
		~Close() { m_document->DeleteAllViews(); }   // …and it goes with the last of them
	} close{ document };
	namespace ibModule = ibProtocol::ibView::ibModule;
	const auto drawn = [view]() -> std::optional<ibString> {
		ibDataNode frame;
		view->OnDraw(frame);
		const ibDataNode& state = frame.Child(ibProtocol::ibView::State);
		return state.Has(ibModule::Text) ? std::optional<ibString>(state.GetValue<ibString>(ibModule::Text)) : std::nullopt;
	};
	EXPECT_EQ(drawn(), ibString(ibT("// mine")));
	EXPECT_EQ(drawn(), std::nullopt) << "said once";

	module->SetModuleText(wxT("// an assistant's"));
	EXPECT_EQ(drawn(), ibString(ibT("// an assistant's")));
	EXPECT_EQ(drawn(), std::nullopt);

	// What the tab itself hands over comes back to nobody.
	ibDataNode args;
	args.SetValue(ibModule::Text, ibString(ibT("// typed")));
	ASSERT_TRUE(view->OnClientEvent(ibProtocol::ibEvent::ibKind::Change, args));
	EXPECT_EQ(module->GetModuleText(), ibString(ibT("// typed")));
	EXPECT_EQ(drawn(), std::nullopt);
}
