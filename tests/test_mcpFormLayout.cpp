// A form drawn in one call (form_layout): the tree of what stands in what, each control made, bound and set by the steps the
// other form verbs take one at a time, the form stored once. A control already on the form is taken to its place, itself.
// Refused anywhere, the call leaves the form as it was — the form in hand too: in a studio it is the one its editor shows.
// And a value table's columns set whole (form_set), each with its type as the caller says it.
//
// Every read below opens the form again, so what it sees is what was stored or, after a refusal, what was left in hand.
//
// The application is the one a studio session opens, as in test_mcpCommandBar.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/backend_mainFrame.h"   // a frame so the form can be born
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/mcp/mcpTool.h"
#include "frmserver/visualView/ctrl/form.h"   // ibValueForm — what the frame makes
#include "framedSession.h"                     // KeyFrame, FramedSession — a studio's session has a frame

namespace {

struct McpFormLayout : ::testing::Test {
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

bool Run(const wxChar* tool, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	const ibMcpTool* const found = ibFindMcpTool(tool);
	return found != nullptr && found->Call(params, result, refusal);
}

// An item of the tree: its words, and what stands in it.
ibDataNode Item(std::initializer_list<std::pair<const wxChar*, const wxChar*>> words, const std::vector<ibDataNode>& items = {})
{
	ibDataNode item;
	for (const auto& [word, value] : words)
		item.SetValue(ibString(word), ibString(value));
	std::vector<ibDataValue> under;
	for (const ibDataNode& one : items)
		under.push_back(ibDataValue::Child(std::make_shared<ibDataNode>(one)));
	if (!under.empty())
		item.AddField(ibT("items"), ibDataValue::Array(under));
	return item;
}

// The form as one line — each control by its name, what is in it in brackets — and the ids of all of them.
std::string TreeOf(std::int64_t formId, std::map<std::string, std::int64_t>& ids)
{
	ibDataNode params, got;
	ibString refusal;
	params.AddField(ibT("form"), ibDataValue::Int(formId));
	if (!Run(wxT("form_get"), params, got, refusal))
		return refusal.ToStdString();
	const std::function<std::string(const ibDataNode&, const ibChar*)> line = [&](const ibDataNode& node, const ibChar* key) {
		std::string said;
		const auto controls = node.FindField(ibString(key));
		if (!controls)
			return said;
		for (const ibDataValue& one : controls->AsArray()) {
			const ibDataNode control = *one.AsChild();
			const std::string name = control.GetValue<ibString>(ibT("name")).ToStdString();
			ids[name] = control.GetValue<std::int64_t>(ibT("controlId"));
			const std::string under = line(control, ibT("children"));
			said += (said.empty() ? "" : ",") + name + (under.empty() ? "" : "[" + under + "]");
		}
		return said;
	};
	return line(got, ibT("controls"));
}

} // namespace

TEST_F(McpFormLayout, ATreeIsDrawnInOneCall_AndARefusedOneLeavesTheFormAsItWas)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("mcp-form-layout"), ibSessionKind::Studio);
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

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	ibValueMetaObject* const panel = cfg->CreateMetaObject(g_metaSharedFormCLSID, root, false);
	ASSERT_NE(panel, nullptr);
	cfg->RenameMetaObject(panel, wxT("Panel"));
	ASSERT_TRUE(cfg->RunDatabase());

	const std::int64_t formId = static_cast<std::int64_t>(panel->GetMetaId());

	ibDataNode params, result;
	ibString refusal;
	params.AddField(ibT("form"), ibDataValue::Int(formId));
	params.SetValue(ibT("command"), ibString(ibT("Act")));
	ASSERT_TRUE(Run(wxT("form_add"), params, result, refusal)) << refusal.ToStdString();

	// THE TREE — a header with a button bound to the command and a caption, pages under it.
	ibDataNode layout = Item({}, {
		Item({ { wxT("class"), wxT("Layout") }, { wxT("name"), wxT("Header") }, { wxT("Grouping"), wxT("Horizontal") } }, {
			Item({ { wxT("class"), wxT("Button") }, { wxT("name"), wxT("Fill") }, { wxT("path"), wxT("Act") } }),
			Item({ { wxT("class"), wxT("Static") }, { wxT("name"), wxT("Hint") } }) }),
		Item({ { wxT("class"), wxT("Pages") }, { wxT("name"), wxT("Sections") } }, {
			Item({ { wxT("class"), wxT("Page") }, { wxT("name"), wxT("First") } }),
			Item({ { wxT("class"), wxT("Page") }, { wxT("name"), wxT("Second") } }) }) });
	layout.AddField(ibT("form"), ibDataValue::Int(formId));
	result = ibDataNode();
	ASSERT_TRUE(Run(wxT("form_layout"), layout, result, refusal)) << refusal.ToStdString();

	std::map<std::string, std::int64_t> ids;
	const std::string drawn = "Header[Fill,Hint],Sections[First,Second]";
	EXPECT_EQ(drawn, TreeOf(formId, ids));

	// …the answer is the same tree, with the ids.
	const auto placed = result.FindField(ibT("items"));
	ASSERT_TRUE(placed.has_value());
	EXPECT_EQ(ids["Header"], placed->AsArray()[0].AsChild()->GetValue<std::int64_t>(ibT("controlId")));

	// REFUSED DEEP DOWN: the caption taken and renamed, a group made, and in it a button bound to nothing. The refusal says
	// where, and nothing of the three is left — on the next read, which in a studio is of the same form in hand.
	ibDataNode taken = Item({ { wxT("name"), wxT("Moved") } });
	taken.AddField(ibT("control"), ibDataValue::Int(ids["Hint"]));
	ibDataNode refused = Item({}, { taken,
		Item({ { wxT("class"), wxT("Layout") }, { wxT("name"), wxT("Late") } }, {
			Item({ { wxT("class"), wxT("Button") }, { wxT("name"), wxT("Lost") }, { wxT("path"), wxT("NoSuchCommand") } }) }) });
	refused.AddField(ibT("form"), ibDataValue::Int(formId));
	refused.AddField(ibT("parent"), ibDataValue::Int(ids["First"]));
	result = ibDataNode();
	EXPECT_FALSE(Run(wxT("form_layout"), refused, result, refusal));
	EXPECT_TRUE(refusal.StartsWith(ibT("Late: Lost: "))) << refusal.ToStdString();
	EXPECT_EQ(drawn, TreeOf(formId, ids));

	// TAKEN TO ITS PLACE — the same control, by its id.
	const std::int64_t hint = ids["Hint"];
	ibDataNode moved = Item({}, { taken });
	moved.AddField(ibT("form"), ibDataValue::Int(formId));
	moved.AddField(ibT("parent"), ibDataValue::Int(ids["First"]));
	result = ibDataNode();
	refusal.clear();
	ASSERT_TRUE(Run(wxT("form_layout"), moved, result, refusal)) << refusal.ToStdString();
	EXPECT_EQ("Header[Fill],Sections[First[Moved],Second]", TreeOf(formId, ids));
	EXPECT_EQ(hint, ids["Moved"]);
}

// A column's type is said by a name, by an object with its TypeDesc, or by the description form_control gives — and a type
// nobody knows is refused with the column's name, not taken: a wrong id came back String and a name alone held nothing,
// both answered as done (2026-12-26).
TEST_F(McpFormLayout, AColumnTakesItsTypeAsItIsSaid_AndAnUnknownOneIsRefused)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("mcp-form-layout"), ibSessionKind::Studio);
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

	ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
	ASSERT_NE(root, nullptr);
	ibValueMetaObject* const panel = cfg->CreateMetaObject(g_metaSharedFormCLSID, root, false);
	ASSERT_NE(panel, nullptr);
	cfg->RenameMetaObject(panel, wxT("Panel"));
	ASSERT_TRUE(cfg->RunDatabase());

	const std::int64_t formId = static_cast<std::int64_t>(panel->GetMetaId());

	ibDataNode params, result;
	ibString refusal;
	params.AddField(ibT("form"), ibDataValue::Int(formId));
	params.SetValue(ibT("attribute"), ibString(ibT("Sums")));
	params.SetValue(ibT("type"), ibString(ibT("ValueTable")));
	ASSERT_TRUE(Run(wxT("form_add"), params, result, refusal)) << refusal.ToStdString();

	// One column, Total, its Type as given; the node of the type it holds then, null when refused.
	const auto setType = [&](const ibDataValue& type) -> std::optional<ibDataNode> {
		auto column = std::make_shared<ibDataNode>();
		column->SetValue(ibT("Name"), ibString(ibT("Total")));
		column->AddField(ibT("Type"), type);
		ibDataNode columns, answer;
		columns.AddField(ibT("form"), ibDataValue::Int(formId));
		columns.SetValue(ibT("attribute"), ibString(ibT("Sums")));
		columns.SetValue(ibT("property"), ibString(ibT("Columns")));
		columns.AddField(ibT("value"), ibDataValue::Array(std::vector<ibDataValue>{ ibDataValue::Child(column) }));
		refusal.clear();
		if (!Run(wxT("form_set"), columns, answer, refusal))
			return std::nullopt;
		return answer.FindField(ibT("value"))->AsArray()[0].AsChild()->FindField(ibT("Type"))->AsChild();
	};
	const auto entry = [](const ibString& name, const ibString& id) {
		auto one = std::make_shared<ibDataNode>();
		if (!name.IsEmpty())
			one->SetValue(ibT("TypeDesc"), name);
		if (!id.IsEmpty())
			one->SetValue(ibT("TypeId"), id);
		return ibDataValue::Child(one);
	};
	const auto shape = [](const ibDataValue& type, std::int32_t precision) {
		auto whole = std::make_shared<ibDataNode>();
		whole->AddField(ibT("Types"), ibDataValue::Array(std::vector<ibDataValue>{ type }));
		if (precision > 0)
			whole->SetValue(ibT("Precision"), precision);
		return ibDataValue::Child(whole);
	};
	const auto idOf = [](const ibDataNode& type) {
		const std::vector<ibDataValue> types = type.FindField(ibT("Types"))->AsArray();
		return types.size() == 1 ? types[0].AsChild()->GetValue<ibString>(ibT("TypeId")) : ibString();
	};
	const ibString number = ibString::Format(ibT("%llu"), static_cast<unsigned long long>(g_valueNumberCLSID));
	const ibString string = ibString::Format(ibT("%llu"), static_cast<unsigned long long>(g_valueStringCLSID));

	// Every way of saying Number.
	for (const ibDataValue& said : { ibDataValue::String(ibString(ibT("Number"))), entry(ibT("Number"), ibString()),
			shape(ibDataValue::String(ibString(ibT("Number"))), 0), shape(entry(ibT("Number"), ibString()), 0),
			shape(entry(ibString(), number), 0), shape(entry(ibT("Number"), number), 0) }) {
		ASSERT_TRUE(setType(ibDataValue::String(ibString(ibT("String"))))) << refusal.ToStdString();
		const std::optional<ibDataNode> held = setType(said);
		ASSERT_TRUE(held) << refusal.ToStdString();
		EXPECT_EQ(idOf(*held), number);
	}

	// What is said of its digits is taken, and what is not said stays.
	std::optional<ibDataNode> held = setType(shape(entry(ibT("Number"), number), 15));
	ASSERT_TRUE(held) << refusal.ToStdString();
	EXPECT_EQ(held->GetValue<std::int32_t>(ibT("Precision")), 15);
	held = setType(shape(entry(ibT("Number"), number), 0));
	ASSERT_TRUE(held) << refusal.ToStdString();
	EXPECT_EQ(held->GetValue<std::int32_t>(ibT("Precision")), 15);

	// Refused, by the column's name: an id of no type, an id and a name of two types, a name of none, an entry of nothing.
	for (const ibDataValue& said : { shape(entry(ibT("Number"), ibT("1")), 0), shape(entry(ibT("Number"), string), 0),
			shape(entry(ibT("NoSuchType"), ibString()), 0), shape(entry(ibString(), ibString()), 0),
			ibDataValue::String(ibString(ibT("NoSuchType"))) }) {
		EXPECT_FALSE(setType(said));
		EXPECT_NE(refusal.Find(ibT("Total")), ibNOT_FOUND) << refusal.ToStdString();
	}
	// …and the column holds what it held: read as it is stored, not as the refused call left it.
	ibDataNode asked, got;
	asked.AddField(ibT("form"), ibDataValue::Int(formId));
	asked.SetValue(ibT("attribute"), ibString(ibT("Sums")));
	ASSERT_TRUE(Run(wxT("form_control"), asked, got, refusal)) << refusal.ToStdString();
	for (const ibDataValue& property : got.FindField(ibT("properties"))->AsArray())
		if (property.AsChild()->GetValue<ibString>(ibT("name")).IsSameAs(ibT("Columns")))
			EXPECT_EQ(idOf(*property.AsChild()->FindField(ibT("value"))->AsArray()[0].AsChild()->FindField(ibT("Type"))->AsChild()), number);
}
