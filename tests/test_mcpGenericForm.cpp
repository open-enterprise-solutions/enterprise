// A generic form over MCP (#823): one not bound to its owner's object, such as a dialog of parameters a document asks
// before it prints. metadata_create and metadata_set take it as they take the other kinds, and nobody is asked in the
// middle of a tool call: the kind's window is the person's Create's alone (ibSchemaMetaData).

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <functional>
#include <memory>
#include <vector>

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
#include "frmserver/client/clientFrameStudio.h"       // the studio's frame - what the person is asked goes through it
#include "frmserver/docView/docManager.h"
#include "frmserver/mcp/mcpTool.h"
#include "frmserver/schema/clientSchema.h"
#include "protocol/protocol.h"
#include "protocol/protocolStudio.h"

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

// The studio's window with a person at it: asked, they answer `m_kind` - or cancel.
struct AnsweringStudio : ibClientFrameStudio {
	AnsweringStudio() : ibClientFrameStudio(ibSessionHolder(), nullptr) {}
	bool DoRequest(const ibDataNode& request, ibDataNode& response) override {
		++m_asked;
		if (m_whenAsked)
			m_whenAsked();
		if (!m_answers)
			return false;
		response.SetValue(ibProtocol::ibRequest::ibObjectKind::Id, m_kind);
		response.SetValue(ibProtocol::ibRequest::ibObjectKind::Name, ibString(ibT("Asked")));
		return true;
	}
	// The tree's New - the command the client sends for it.
	void New(ibSession& session, const ibClassId& clsid, const ibAppMetaId& parent) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibSchema::ibMetaData::Type, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid)));
		args.SetValue(ibProtocol::ibSchema::ibMetaData::Parent, parent);
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		const std::function<void()> act = GetDocumentManager()->FindSchema(ibProtocol::ibSchema::ibKind::MetaData)->Command(session,
			static_cast<std::int32_t>(ibProtocol::ibSchema::ibMetaData::ibCommand::Create), args, refusal, error);
		ASSERT_TRUE(static_cast<bool>(act)) << error.ToStdString();
		act();
	}
	// The tree's Paste - `dragged` the object a drag carries, none for Ctrl+V. No file is uploaded, so what is let in is
	// refused after all, by the file: NotFound.
	ibProtocol::ibRefusal Paste(ibSession& session, const ibClassId& clsid, const ibAppMetaId& parent, const ibAppMetaId& dragged, ibString& error) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibSchema::ibMetaData::Type, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid)));
		args.SetValue(ibProtocol::ibSchema::ibMetaData::Parent, parent);
		if (dragged.IsOk())
			args.SetValue(ibProtocol::ibSchema::ibMetaData::Id, dragged);
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		GetDocumentManager()->FindSchema(ibProtocol::ibSchema::ibKind::MetaData)->Command(session,
			static_cast<std::int32_t>(ibProtocol::ibSchema::ibMetaData::ibCommand::Paste), args, refusal, error);
		return refusal;
	}
	int m_asked = 0;
	bool m_answers = true;
	std::int32_t m_kind = defaultFormType;
	std::function<void()> m_whenAsked;
};

std::vector<ibValueMetaObject*> ChildrenOf(const ibValueMetaObject* owner, const ibClassId& clsid)
{
	std::vector<ibValueMetaObject*> children;
	for (unsigned int idx = 0; idx < owner->GetChildCount(); idx++)
		if (ibValueMetaObject* const child = owner->GetChild(idx); child != nullptr && !child->IsDeleted() && child->GetClassType() == clsid)
			children.push_back(child);
	return children;
}

ibValueMetaObjectForm* FormOf(ibMetaData* metaData, const ibAppMetaId& id)
{
	ibValueMetaObject* object = ibFindMetaObjectById(metaData, id);
	return object != nullptr ? object->ConvertToType<ibValueMetaObjectForm>() : nullptr;
}

} // namespace

TEST_F(McpGenericForm, MetadataCreate_AGenericForm_IsMade)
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

TEST_F(McpGenericForm, MetadataSet_AnObjectForm_IsMadeGeneric)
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
}

TEST_F(McpGenericForm, GetGenericForm_OpensItByItsName_BoundToNothing)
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
	const ibValueMetaObjectDocument* const owner = found->ConvertToType<ibValueMetaObjectDocument>();
	ASSERT_NE(owner, nullptr);

	const ibFormPtr<ibBackendValueForm> opened = owner->GetGenericForm(ibFormRequest(ibString(wxT("PrintParameters"))));
	ASSERT_TRUE(static_cast<bool>(opened));
	EXPECT_EQ(opened->GetSourceObject(), nullptr);
	EXPECT_EQ(static_cast<const ibValueMetaObject*>(opened->GetFormMetaObject()), ibFindMetaObjectById(cfg, form));
}

// Who is asked what kind a form is: the person whose New made it, once, and nobody whose tool did (#823). Cancelled, the
// form is gone; while they are asked the tree has no row for it.
TEST_F(McpGenericForm, TheKindIsAskedOfThePersonWhoCreates_BeforeAnythingIsMade)
{
	Studio studio;
	ibMetaDataApplicationBase* cfg = studio.Open();
	ASSERT_NE(cfg, nullptr);
	AnsweringStudio window;
	studio.m_framed->Attach(&window);

	ibAppMetaId document, form;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("Form"), wxT("PrintParameters"), document, wxT("Form"), form, refusal)) << refusal.ToStdString();
	EXPECT_EQ(0, window.m_asked) << "a tool says the kind itself";
	const ibValueMetaObject* const owner = ibFindMetaObjectById(cfg, document);
	ASSERT_NE(owner, nullptr);
	ASSERT_EQ(1u, ChildrenOf(owner, g_metaFormCLSID).size());

	std::size_t standing = 0;
	window.m_whenAsked = [&]() { standing = owner->GetChildCount(); };

	const std::size_t before = owner->GetChildCount();
	ASSERT_NO_FATAL_FAILURE(window.New(*studio.m_framed, g_metaFormCLSID, document));
	EXPECT_EQ(1, window.m_asked);
	EXPECT_EQ(before, standing) << "asked first: nothing is made yet";
	ASSERT_EQ(2u, ChildrenOf(owner, g_metaFormCLSID).size());
	EXPECT_EQ(ibString(ibT("Asked")), ChildrenOf(owner, g_metaFormCLSID).back()->GetName());

	// A template the same way: made of the kind answered.
	window.m_kind = static_cast<std::int32_t>(ibTemplateType::Composer);
	const std::size_t formsMade = owner->GetChildCount();
	ASSERT_NO_FATAL_FAILURE(window.New(*studio.m_framed, g_metaTemplateCLSID, document));
	EXPECT_EQ(2, window.m_asked);
	EXPECT_EQ(formsMade, standing);
	ASSERT_EQ(1u, ChildrenOf(owner, g_metaTemplateCLSID).size());
	const ibValueMetaObject* const made = ChildrenOf(owner, g_metaTemplateCLSID).back();
	EXPECT_EQ(ibString(ibT("Asked")), made->GetName());
	EXPECT_EQ(ibTemplateType::Composer, made->ConvertToType<ibValueMetaObjectTemplateBase>()->GetTemplateDesc().GetType());

	// A shared template is a spreadsheet from its birth: nobody is asked.
	const ibValueMetaObject* const root = cfg->GetRootMetaObject();
	const std::size_t shared = ChildrenOf(root, g_metaSharedTemplateCLSID).size();
	ASSERT_NO_FATAL_FAILURE(window.New(*studio.m_framed, g_metaSharedTemplateCLSID, ibAppMetaId()));
	EXPECT_EQ(2, window.m_asked);
	ASSERT_EQ(shared + 1, ChildrenOf(root, g_metaSharedTemplateCLSID).size());
	EXPECT_EQ(ibTemplateType::Spreadsheet,
		ChildrenOf(root, g_metaSharedTemplateCLSID).back()->ConvertToType<ibValueMetaObjectTemplateBase>()->GetTemplateDesc().GetType());

	// Cancelled - nothing is made, of either.
	window.m_answers = false;
	const std::size_t total = owner->GetChildCount();
	ASSERT_NO_FATAL_FAILURE(window.New(*studio.m_framed, g_metaFormCLSID, document));
	ASSERT_NO_FATAL_FAILURE(window.New(*studio.m_framed, g_metaTemplateCLSID, document));
	EXPECT_EQ(4, window.m_asked);
	EXPECT_EQ(total, owner->GetChildCount());
	studio.m_framed->Attach(studio.m_frame.get());
}

// A row let go over a group of another kind makes nothing; Ctrl+V there makes what the group holds, as before. What is the
// same kind is the owner's to say: a document's tabular section goes to a data tool, which keeps its own variant of one.
TEST_F(McpGenericForm, ARowDragged_LandsOnlyWhereItsKindGoes)
{
	Studio studio;
	ASSERT_NE(studio.Open(), nullptr);
	AnsweringStudio window;
	studio.m_framed->Attach(&window);

	ibAppMetaId document, attribute, section, tool;
	ibString refusal;
	ASSERT_TRUE(Create(wxT("Document"), wxT("Invoice"), ibAppMetaId(), nullptr, document, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("Attribute"), wxT("Amount"), document, nullptr, attribute, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("TabularSection"), wxT("Goods"), document, nullptr, section, refusal)) << refusal.ToStdString();
	ASSERT_TRUE(Create(wxT("DataTool"), wxT("Loader"), ibAppMetaId(), nullptr, tool, refusal)) << refusal.ToStdString();

	ibString error;
	EXPECT_EQ(ibProtocol::ibRefusal::BadParameter, window.Paste(*studio.m_framed, g_metaTemplateCLSID, document, document, error));
	EXPECT_NE(error.Find(ibT("Invoice")), wxNOT_FOUND) << error.ToStdString();
	EXPECT_EQ(ibProtocol::ibRefusal::BadParameter, window.Paste(*studio.m_framed, g_metaCatalogCLSID, ibAppMetaId(), document, error));

	EXPECT_EQ(ibProtocol::ibRefusal::NotFound, window.Paste(*studio.m_framed, g_metaDocumentCLSID, ibAppMetaId(), document, error));
	EXPECT_EQ(ibProtocol::ibRefusal::NotFound, window.Paste(*studio.m_framed, g_metaAttributeCLSID, tool, attribute, error));
	EXPECT_EQ(ibProtocol::ibRefusal::NotFound, window.Paste(*studio.m_framed, g_metaTableCLSID, tool, section, error));

	EXPECT_EQ(ibProtocol::ibRefusal::NotFound, window.Paste(*studio.m_framed, g_metaTemplateCLSID, document, ibAppMetaId(), error)) << "Ctrl+V";
	studio.m_framed->Attach(studio.m_frame.get());
}
