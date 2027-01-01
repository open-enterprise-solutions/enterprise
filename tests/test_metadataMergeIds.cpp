// A data tool read from its file INTO an application (the studio's "read from file", ReadExternal) cannot keep
// the file's ids: they would collide with the application's own. #578: the objects were renumbered, but what HOLDS
// their ids inside a form was not — a button still named the file's command id, a field the file's attribute id, the
// form's main attribute the file's root. In the same application the file was saved from, those are the ids of the
// ORIGINAL data tool, so the copy's form quietly bound the original's command.
//
// ReadExternal reads the file on its own and pastes it in, as a copy made in the studio is pasted; the steps are
// taken here as it takes them. The data tool is built through the MCP tools, saved to a file and read back into
// the same application, and the copy's form — taken as the studio's editor takes it, from the compile cache — is
// asked what it holds. The application is the one a studio session opens, as in test_commandDescription.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <filesystem>
#include <fstream>
#include <memory>

#include <wx/init.h>

#include "framedSession.h"   // KeyFrame / FramedSession — a studio's session has a frame, and a form is born against it

#include "backend/appData.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metadataApplication.h"
#include "backend/metadataDataTool.h"
#include "backend/metadataReport.h"
#include "backend/propertyManager/property/propertyCommandSource.h"
#include "backend/propertyManager/property/propertySource.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "core/description/commandDescription.h"
#include "core/description/sourceDescription.h"
#include "core/description/typeDescription.h"
#include "core/fileSystem.h"   // ibTextOf
#include "core/memory/memoryStream.h"   // ibWriterMemory / ibReaderMemory — the copy's payload
#include "core/serialize/dataBuilder.h"
#include "frmserver/mcp/mcpTool.h"
#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"

namespace {

struct MetadataMergeIds : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> m_db;
	bool m_ownsApp = false;
	std::filesystem::path m_file;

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
		m_file = std::filesystem::temp_directory_path() / "oes_test_metadataMergeIds.otl";
	}

	void TearDown() override {
		std::error_code ec;
		std::filesystem::remove(m_file, ec);
		if (m_ownsApp && ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}
};

bool CallTool(const wxChar* name, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	const ibMcpTool* tool = ibFindMcpTool(name);
	return tool != nullptr && tool->Call(params, result, refusal);
}

ibAppMetaId Create(const wxChar* kind, const wxChar* name, const ibAppMetaId& parent = ibAppMetaId(), const wxChar* formType = nullptr)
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
	ibString refusal;
	EXPECT_TRUE(CallTool(wxT("metadata_create"), params, result, refusal)) << refusal.ToStdString();
	return result.GetValue<ibAppMetaId>(ibT("id"));   // an MCP id is the application's metaId (core/appMetaId.h)
}

ibValueMetaObject* ChildNamed(ibValueMetaObject* parent, const ibClassId& clsid, const wxChar* name)
{
	for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {
		ibValueMetaObject* child = parent->GetChild(idx);
		if (child != nullptr && child->GetClassType() == clsid && child->GetName() == ibString(name))
			return child;
	}
	return nullptr;
}

bool NamesMetaId(const ibTypeDescription& type, const ibAppMetaId& id)
{
	for (const ibClassId clsid : type.GetClsidList())
		if (IsMetaValue(clsid) && clsid_appMetaId(clsid) == id)
			return true;
	return false;
}

// An external file as SaveRootTree lays it out: the header (sign, version, guid), then the tree under an id.
ibMemoryBuffer ExternalFile(std::uint64_t sign, std::uint64_t treeId)
{
	ibWriterMemory header;
	header.w_u64(sign);
	header.w_u32(1);
	header.w_stringZ(ibString());
	ibWriterMemory tree;
	tree.w_u32(0);
	ibWriterMemory file;
	file.w_chunk(ibMetaData::eHeaderBlock, header.pointer(), header.size());
	file.w_chunk(treeId, tree.pointer(), tree.size());
	return ibMemoryBuffer(file.pointer(), file.size());
}

// What a reader of the kind says opening the bytes as a file of that name (its door, LoadFromFile); empty when it said
// nothing.
template<typename T>
std::string RefusalOf(const ibMemoryBuffer& bytes, const char* name)
{
	const std::filesystem::path file = std::filesystem::temp_directory_path() / name;
	{
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		out.write(static_cast<const char*>(bytes.GetData()), static_cast<std::streamsize>(bytes.GetDataLen()));
	}
	std::string refusal;
	try {
		ibMetaData::MakeShared<T>()->LoadFromFile(ibTextOf(file));
	}
	catch (const ibBackendException& err) {
		refusal = err.GetErrorDescription().ToStdString();
	}
	std::error_code ec;
	std::filesystem::remove(file, ec);
	return refusal;
}

} // namespace

TEST_F(MetadataMergeIds, ADataToolReadIntoTheApplication_ItsFormHoldsTheNewIds)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("metadata-merge-ids"), ibSessionKind::Studio);
	ibSession* const session = framed.get();
	KeyFrame frame(registry->MintUnlisted(framed));
	framed->Attach(&frame);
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
	ASSERT_TRUE(cfg->RunDatabase());

	// The original: an attribute, a command, an object form with a field on the attribute and a button on the command.
	const ibAppMetaId toolId = Create(wxT("DataTool"), wxT("Mover"));
	ASSERT_TRUE(toolId.IsOk());
	const ibAppMetaId amountId = Create(wxT("Attribute"), wxT("Amount"), toolId);
	const ibAppMetaId actId = Create(wxT("Command"), wxT("Act"), toolId);
	const ibAppMetaId formId = Create(wxT("Form"), wxT("Main"), toolId, wxT("FormDataTool"));
	ASSERT_TRUE(amountId.IsOk());
	ASSERT_TRUE(actId.IsOk());
	ASSERT_TRUE(formId.IsOk());

	auto add = [&](const wxChar* cls) {
		ibDataNode params, result;
		params.SetValue(ibT("form"), formId);
		params.SetValue(ibT("class"), ibString(cls));
		ibString refusal;
		EXPECT_TRUE(CallTool(wxT("form_add"), params, result, refusal)) << refusal.ToStdString();
		return result.GetValue<std::int32_t>(ibT("controlId"));
	};
	auto bind = [&](std::int64_t control, const wxChar* property, const wxChar* path) {
		ibDataNode params, result;
		params.SetValue(ibT("form"), formId);
		params.AddField(ibT("control"), ibDataValue::Int(control));
		params.SetValue(ibT("property"), ibString(property));
		params.SetValue(ibT("path"), ibString(path));
		ibString refusal;
		EXPECT_TRUE(CallTool(wxT("form_bind"), params, result, refusal)) << refusal.ToStdString();
	};
	const std::int64_t buttonId = add(wxT("Button"));
	const std::int64_t fieldId = add(wxT("Field"));
	ASSERT_GT(buttonId, 0);
	ASSERT_GT(fieldId, 0);
	bind(buttonId, wxT("Command"), wxT("Act"));
	bind(fieldId, wxT("Source"), wxT("Amount"));

	ibValueMetaObjectDataTool* original = nullptr;
	ibValueMetaObject* const root = cfg->GetRootMetaObject();
	for (unsigned int idx = 0; idx < root->GetChildCount() && original == nullptr; idx++)
		if (root->GetChild(idx)->GetAppMetaId() == toolId)   // an MCP id is the application's metaId (core/appMetaId.h)
			original = dynamic_cast<ibValueMetaObjectDataTool*>(root->GetChild(idx));
	ASSERT_NE(original, nullptr);

	// A role's word is said of it, and it stands in no section: the one is carried without the other.
	ASSERT_GT(original->GetRoleCount(), 0u);
	ASSERT_TRUE(original->SetRight(original->GetRole(0u), ibAppMetaId(0, 77), false));

	// Written to its file, as the studio's "save to file" does…
	ASSERT_TRUE(std::make_shared<ibMetaDataDataTool>(cfg, original)->SaveToFile(ibTextOf(m_file)));

	// …and read back into the same application, as "read from file" does (ReadExternal): read on its own, copied, and
	// pasted under the application's root.
	ibWriterMemory copied;
	{
		const std::shared_ptr<ibMetaDataDataTool> reader = ibMetaData::MakeShared<ibMetaDataDataTool>();
		ASSERT_TRUE(reader->LoadFromFile(ibTextOf(m_file)));
		ASSERT_TRUE(reader->CopyMetaObject(reader->GetDataTool(), copied));
	}
	ibReaderMemory pasted(copied.pointer(), copied.size());
	ibValueMetaObject* const copy = cfg->PasteMetaObject(g_metaDataToolCLSID, cfg->GetRootMetaObject(), pasted);
	ASSERT_NE(copy, nullptr);

	EXPECT_TRUE(copy->CompareRights(*original)) << "the copy lost what a role says of the original";

	// Every object of the copy has an id of its own: the root, the parts, the predefined children (its modules).
	EXPECT_NE(copy->GetAppMetaId(), toolId);
	ibValueMetaObject* const amount = ChildNamed(copy, g_metaAttributeCLSID, wxT("Amount"));
	ibValueMetaObject* const act = ChildNamed(copy, g_metaCommandCLSID, wxT("Act"));
	auto* const form = dynamic_cast<ibValueMetaObjectFormBase*>(ChildNamed(copy, g_metaFormCLSID, wxT("Main")));
	ASSERT_NE(amount, nullptr);
	ASSERT_NE(act, nullptr);
	ASSERT_NE(form, nullptr);
	EXPECT_NE(amount->GetAppMetaId(), amountId);
	EXPECT_NE(act->GetAppMetaId(), actId);
	for (unsigned int idx = 0; idx < copy->GetChildCount(); idx++) {
		ibValueMetaObject* const child = copy->GetChild(idx);
		for (unsigned int other = 0; other < original->GetChildCount(); other++)
			EXPECT_NE(child->GetMetaId(), original->GetChild(other)->GetMetaId())
				<< "the copy's '" << child->GetName().ToStdString() << "' kept an id of the original";
	}

	// And its form holds them — taken as the studio's editor takes it (ibFormDesignView::LoadForm): from the compile
	// cache, built over its object.
	ibCompileValueCache* const cache = cfg->GetCompileCache();
	ASSERT_NE(cache, nullptr);
	ibValueForm* valueForm = nullptr;
	ASSERT_TRUE(cache->FindCompileModule(form, valueForm));
	ASSERT_NE(valueForm, nullptr);

	// The button runs the copy's command — not the original's, whose id the file carried.
	ibValueFrame* const button = valueForm->FindControlById(buttonId);
	ASSERT_NE(button, nullptr);
	auto* const command = dynamic_cast<ibPropertyCommandSource*>(button->GetProperty(ibT("Command")));
	ASSERT_NE(command, nullptr);
	const ibCommandDescription& commandDesc = command->GetValueAsCommandDesc();
	ASSERT_EQ(commandDesc.m_listCommand.size(), 1u);
	EXPECT_EQ(commandDesc.m_listCommand[0].m_id, act->GetAppMetaId());   // a command's hop is its application metaId

	// The field shows the copy's attribute: the head hop is the form's own attribute and stays, the next is Amount.
	ibValueFrame* const field = valueForm->FindControlById(fieldId);
	ASSERT_NE(field, nullptr);
	auto* const source = dynamic_cast<ibPropertySource*>(field->GetProperty(ibT("Source")));
	ASSERT_NE(source, nullptr);
	const ibSourceDescription& sourceDesc = source->GetValueAsSourceDesc();
	ASSERT_EQ(sourceDesc.m_listSource.size(), 2u);
	EXPECT_EQ(sourceDesc.m_listSource[1].m_id, amount->GetAppMetaId());   // a field's hop is its application metaId

	// The main attribute is typed by the copy itself: an object form's main is made from its object.
	ibFormAttributeValue* const main = valueForm->GetMainAttribute();
	ASSERT_NE(main, nullptr);
	EXPECT_TRUE(NamesMetaId(main->GetTypeDesc(), copy->GetAppMetaId()));
	EXPECT_FALSE(NamesMetaId(main->GetTypeDesc(), toolId));
}

// A file this build cannot read is refused in words that name it. A quiet false was a report opened in the application
// with no tab and nothing said, and the studio's File → Open the same (2026-11-15): one saved before the kind-typed ids
// keeps its tree under an id this build does not look for.
TEST_F(MetadataMergeIds, AnExternalFileThisBuildCannotRead_IsRefusedInWords)
{
	const std::uint64_t unknownTree = 0x1234;   // no kind byte: no tree this build reads is kept under it

	const std::string tool = RefusalOf<ibMetaDataDataTool>(ExternalFile(sign_dataTool, unknownTree), "Old.otl");
	EXPECT_NE(std::string::npos, tool.find("cannot read")) << tool;
	EXPECT_NE(std::string::npos, tool.find("Old.otl")) << tool;

	const std::string report = RefusalOf<ibMetaDataReport>(ExternalFile(sign_dataReport, unknownTree), "Old.orp");
	EXPECT_NE(std::string::npos, report.find("cannot read")) << report;
	EXPECT_NE(std::string::npos, report.find("Old.orp")) << report;

	// A data tool's file opened as a report is not a report's at all — its header says so.
	const std::string notReport = RefusalOf<ibMetaDataReport>(ExternalFile(sign_dataTool, g_metaExternalDataToolCLSID), "DataTool.orp");
	EXPECT_NE(std::string::npos, notReport.find("cannot read")) << notReport;
}

// WHAT AN EXTERNAL'S FIELD REFERS TO IS ITS APPLICATION'S: the reference's class, asked of the external by the object's
// id, is the application's — as its type ctors are. Asked of its own image only, a DocumentRef attribute of an external
// data tool offered no field to its choice parameters (Max, 2026-11-24: "this field refers to nothing").
TEST_F(MetadataMergeIds, AnExternalAnswersTheApplicationsReferenceByItsId)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("metadata-external-reference"), ibSessionKind::Studio);
	ibSession* const session = framed.get();
	KeyFrame frame(registry->MintUnlisted(framed));
	framed->Attach(&frame);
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
	ASSERT_TRUE(cfg->RunDatabase());

	const ibAppMetaId documentId = Create(wxT("Document"), wxT("Asset"));
	const ibAppMetaId toolId = Create(wxT("DataTool"), wxT("Mover"));
	ASSERT_TRUE(documentId.IsOk());
	ASSERT_TRUE(toolId.IsOk());

	ibValueMetaObjectDataTool* original = nullptr;
	ibValueMetaObject* const root = cfg->GetRootMetaObject();
	for (unsigned int idx = 0; idx < root->GetChildCount() && original == nullptr; idx++)
		if (root->GetChild(idx)->GetAppMetaId() == toolId)   // an MCP id is the application's metaId (core/appMetaId.h)
			original = dynamic_cast<ibValueMetaObjectDataTool*>(root->GetChild(idx));
	ASSERT_NE(original, nullptr);

	const ibClassId reference = cfg->GetIdObjectFromMetaId(documentId, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
	ASSERT_NE(reference, (ibClassId)0);

	const auto external = std::make_shared<ibMetaDataDataTool>(cfg, original);
	EXPECT_EQ(external->GetIdObjectFromMetaId(documentId, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference), reference);
}
