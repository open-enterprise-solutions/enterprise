// A generic form over MCP (#823): one not bound to its owner's object, such as a dialog of parameters a document asks
// before it prints. metadata_create and metadata_set take it as they take the other kinds, and the form knows its kind,
// so the studio's form-kind wizard (ibMetaTreeBase::AskFormKind) is not put up for it in the middle of a tool call. A
// form the designer's own Create makes still does not know its kind: the wizard asks it, as before.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>

#include <wx/init.h>

#include "framedSession.h"   // KeyFrame / FramedSession — a studio's session has a frame, and a form is born against it

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metaCollection/metaIntrospect.h"   // ibFindMetaObjectById
#include "backend/metaCollection/partial/document.h"
#include "backend/backend_form.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/mcp/mcpTool.h"

namespace {

struct McpGenericForm : ::testing::Test {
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

// metadata_create; formType nullptr - no properties at all.
bool Create(const wxChar* kind, const wxChar* name, const ibAppMetaId& parent, const wxChar* formType,
	ibAppMetaId& id, ibString& refusal)
{
	ibDataNode params, result;
	params.SetValue(ibT("kind"), ibString(kind));
	params.SetValue(ibT("name"), ibString(name));
	if (parent.IsOk())
		params.SetValue(ibT("parentId"), parent);
	if (formType != nullptr) {
		auto properties = std::make_shared<ibDataNode>();
		properties->SetValue(ibT("FormType"), ibString(formType));
		params.AddField(ibT("properties"), ibDataValue::Child(properties));
	}
	const bool done = CallTool(wxT("metadata_create"), params, result, refusal);
	id = result.GetValue<ibAppMetaId>(ibT("id"));
	return done;
}

// A studio session over a fresh application, the way an assistant's calls find it.
struct Studio {
	std::shared_ptr<FramedSession> m_framed;
	std::unique_ptr<KeyFrame> m_frame;
	std::unique_ptr<ibSessionScope> m_scope;
	ibSessionRegistry* m_registry = nullptr;

	ibMetaDataApplicationBase* Open() {
		m_registry = ibApplicationInstance::GetSessionRegistry();
		if (m_registry == nullptr)
			return nullptr;
		m_framed = std::make_shared<FramedSession>(wxT("mcp-generic-form"), ibSessionKind::Studio);
		m_frame = std::make_unique<KeyFrame>(m_registry->MintUnlisted(m_framed));
		m_framed->Attach(m_frame.get());
		m_scope = std::make_unique<ibSessionScope>(m_framed.get());
		m_registry->NotifyAuthenticated(m_framed.get());
		ibMetaDataApplicationBase* cfg = m_framed->GetMetaData();
		if (cfg == nullptr)
			return nullptr;
		if (cfg->IsOpen())
			cfg->CloseDatabase(ibRuntimeRequest(forceCloseFlag));
		return cfg->RunDatabase() ? cfg : nullptr;
	}

	~Studio() {
		if (m_registry != nullptr && m_framed != nullptr)
			m_registry->NotifyDisconnect(m_framed.get());
	}
};

ibValueMetaObjectForm* FormOf(ibMetaData* metaData, const ibAppMetaId& id)
{
	ibValueMetaObject* object = ibFindMetaObjectById(metaData, id);
	return object != nullptr ? object->ConvertToType<ibValueMetaObjectForm>() : nullptr;
}

} // namespace

TEST_F(McpGenericForm, MetadataCreate_AGenericForm_IsMadeAndKnowsItsKind)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);

	ibAppMetaId document, form;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	// by its word, as the property lists it (formDefaultName)
	ASSERT_TRUE(Create(wxT("Form"), wxT("PrintParameters"), document, wxT("Form"), form, refusal)) << refusal.ToStdString();

	ibValueMetaObjectForm* made = FormOf(cfg, form);
	ASSERT_NE(made, nullptr);
	EXPECT_EQ(made->GetTypeForm(), defaultFormType);
	EXPECT_TRUE(made->IsKindKnown());
}

TEST_F(McpGenericForm, MetadataCreate_AFormWithNoKind_IsStillRefusedAndNotMade)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);

	ibAppMetaId document, form;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	EXPECT_FALSE(Create(wxT("Form"), wxT("Nameless"), document, nullptr, form, refusal));
	EXPECT_NE(refusal.Find(ibT("FormType")), wxNOT_FOUND) << refusal.ToStdString();
	// …and the generic kind is among the words the refusal offers
	EXPECT_NE(refusal.Find(ibT("-1 (")), wxNOT_FOUND) << refusal.ToStdString();

	ibValueMetaObject* owner = ibFindMetaObjectById(cfg, document);
	ASSERT_NE(owner, nullptr);
	for (unsigned int idx = 0; idx < owner->GetChildCount(); idx++) {
		ibValueMetaObject* child = owner->GetChild(idx);
		EXPECT_FALSE(child != nullptr && !child->IsDeleted() && child->GetName() == ibString(wxT("Nameless")));
	}
}

TEST_F(McpGenericForm, MetadataSet_AnObjectFormMadeGeneric_KnowsItsKind)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);

	ibAppMetaId document, form;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("Form"), wxT("PrintParameters"), document, wxT("FormObject"), form, refusal)) << refusal.ToStdString();

	ibDataNode params, result;
	params.SetValue(ibT("id"), form);
	params.SetValue(ibT("property"), ibString(wxT("FormType")));
	params.AddField(ibT("value"), ibDataValue::Int(-1));   // by its id (defaultFormType)
	ASSERT_TRUE(CallTool(wxT("metadata_set"), params, result, refusal)) << refusal.ToStdString();

	ibValueMetaObjectForm* made = FormOf(cfg, form);
	ASSERT_NE(made, nullptr);
	EXPECT_EQ(made->GetTypeForm(), defaultFormType);
	EXPECT_TRUE(made->IsKindKnown());
}

TEST_F(McpGenericForm, TheDesignersOwnCreate_LeavesTheKindToBeAsked)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);

	ibAppMetaId document;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	ibValueMetaObject* owner = ibFindMetaObjectById(cfg, document);
	ASSERT_NE(owner, nullptr);

	// the road the studio's Create command takes (schema/studio/metaData.cpp), without the run: the kind is not known
	ibValueMetaObject* created = cfg->CreateMetaObject(g_metaFormCLSID, owner, /*runObject*/ false);
	ASSERT_NE(created, nullptr);
	ibValueMetaObjectForm* form = created->ConvertToType<ibValueMetaObjectForm>();
	ASSERT_NE(form, nullptr);
	EXPECT_FALSE(form->IsKindKnown());
	cfg->RemoveMetaObject(created, owner);
}

TEST_F(McpGenericForm, TheOwnersGetForm_OpensAGenericFormByItsName_BoundToNothing)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);

	ibAppMetaId document, form;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("Form"), wxT("PrintParameters"), document, wxT("Form"), form, refusal)) << refusal.ToStdString();
	ibValueMetaObject* found = ibFindMetaObjectById(cfg, document);
	ASSERT_NE(found, nullptr);
	ibValueMetaObjectDocument* owner = found->ConvertToType<ibValueMetaObjectDocument>();
	ASSERT_NE(owner, nullptr);

	// a script's Documents.Invoice.GetForm("PrintParameters"): the object form's getter, which a generic form answers
	// by its name - without the new document the object form would be bound to
	ibFormPtr<ibBackendValueForm> opened = owner->GetObjectForm(ibFormRequest(ibString(wxT("PrintParameters"))));
	ASSERT_TRUE(static_cast<bool>(opened));
	EXPECT_EQ(opened->GetSourceObject(), nullptr);
	EXPECT_EQ(static_cast<const ibValueMetaObject*>(opened->GetFormMetaObject()), ibFindMetaObjectById(cfg, form));
}

