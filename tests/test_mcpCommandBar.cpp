// A form's command bar, and a table's, changed through MCP (#723): form_add puts a command or a submenu there, and the
// other form verbs take a `bar` (the id of the control whose bar it is, 0 for the form's) and an `entry` of it by name.
// form_set sets the bar's AutoFill and an entry's properties, form_bind binds a command as a button's is bound, form_move
// moves an entry among its siblings and between submenus, form_remove takes one off, form_control reads a bar's tree and
// form_get names what the author put on the bar.
//
// Every verb reopens the form from what it stored, so each read below is the bar after a save and a load; form_get's
// `commandBar` is the bar built (BuildCommands) as a person will see it.
//
// The application is the one a studio session opens, as in test_commandDescription.cpp.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <optional>
#include <string>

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

struct McpCommandBar : ::testing::Test {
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

// One call to a form verb on the form `formId`, the arguments as given.
struct Call {
	ibDataNode params, result;
	ibString refusal;

	explicit Call(std::int64_t formId) { params.AddField(ibT("form"), ibDataValue::Int(formId)); }
	Call& Text(const wxChar* name, const ibString& value) { params.SetValue(ibString(name), value); return *this; }
	Call& Text(const wxChar* name, const wxChar* value) { return Text(name, ibString(value)); }
	Call& Whole(const wxChar* name, std::int64_t value) { params.AddField(ibString(name), ibDataValue::Int(value)); return *this; }
	Call& Flag(const wxChar* name, bool value) { params.AddField(ibString(name), ibDataValue::Bool(value)); return *this; }

	bool Run(const wxChar* tool)
	{
		const ibMcpTool* found = ibFindMcpTool(tool);
		return found != nullptr && found->Call(params, result, refusal);
	}
};

// ⭐ A TREE AS ONE LINE — each entry's name, what is under it in brackets: `Print[PrintIt],Second`. Entries without a
// name (the bar's own, AutoFill's) are left out; `under` is the key the children are said under.
std::string Tree(const ibDataNode& node, const ibChar* key, const ibChar* under)
{
	auto field = node.FindField(ibString(key));
	if (!field)
		return "<none>";
	std::string line;
	for (const ibDataValue& one : field->AsArray()) {
		if (one.Kind() != ibDataKind::Child)
			continue;
		const ibDataNode entry = *one.AsChild();
		if (!entry.Has(ibT("name")))
			continue;
		if (!line.empty())
			line += ",";
		line += entry.GetValue<ibString>(ibT("name")).ToStdString();
		if (entry.Has(ibString(under)))
			line += "[" + Tree(entry, under, under) + "]";
	}
	return line;
}

// The control form_get lists by `name`, among the form's top level.
std::optional<ibDataNode> ControlNamed(const ibDataNode& got, const wxChar* name)
{
	auto controls = got.FindField(ibT("controls"));
	if (!controls)
		return std::nullopt;
	for (const ibDataValue& one : controls->AsArray())
		if (one.Kind() == ibDataKind::Child && one.AsChild()->GetValue<ibString>(ibT("name")) == name)
			return one.AsChild();
	return std::nullopt;
}

// The flag form_control says a boolean property holds: "on", "off", or "<none>" when it says none.
std::string FlagSaid(const ibDataNode& read, const wxChar* name)
{
	auto properties = read.FindField(ibT("properties"));
	if (!properties)
		return "<none>";
	for (const ibDataValue& one : properties->AsArray())
		if (one.Kind() == ibDataKind::Child && one.AsChild()->GetValue<ibString>(ibT("name")) == name) {
			auto value = one.AsChild()->FindField(ibT("value"));
			if (!value)
				return "<none>";
			const bool on = value->Kind() == ibDataKind::Bool ? value->AsBool() : value->AsString() == wxT("true");
			return on ? "on" : "off";
		}
	return "<none>";
}

} // namespace

TEST_F(McpCommandBar, TheFormVerbsBuildAFormsAndATablesBar_AndTheBarReadsBackAsBuilt)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry();
	ASSERT_NE(registry, nullptr);
	auto framed = std::make_shared<FramedSession>(wxT("mcp-command-bar"), ibSessionKind::Studio);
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
	auto* creator = dynamic_cast<ibValueMetaObjectFormBase*>(cfg->CreateMetaObject(g_metaSharedFormCLSID, root, false));
	ASSERT_NE(creator, nullptr);
	cfg->RenameMetaObject(creator, wxT("Panel"));
	ASSERT_TRUE(cfg->RunDatabase());

	const std::int64_t formId = (std::int64_t)creator->GetMetaId();

	// A form command to run, and a table: a control with a bar of its own, as form_get says.
	{
		Call add(formId);
		ASSERT_TRUE(add.Text(wxT("command"), wxT("Act")).Run(wxT("form_add"))) << add.refusal.ToStdString();
	}
	std::int64_t tableId = 0;
	{
		Call add(formId);
		ASSERT_TRUE(add.Text(wxT("class"), wxT("Table")).Text(wxT("name"), wxT("Rows")).Run(wxT("form_add")))
			<< add.refusal.ToStdString();
		tableId = add.result.GetValue<std::int32_t>(ibT("controlId"));
		// …bound to nothing yet, it is not shown: said where it is added, and not of a control that needs no source
		EXPECT_FALSE(add.result.GetValue<ibString>(ibT("note")).IsEmpty());
		Call group(formId);
		ASSERT_TRUE(group.Text(wxT("class"), wxT("Layout")).Run(wxT("form_add"))) << group.refusal.ToStdString();
		EXPECT_TRUE(group.result.GetValue<ibString>(ibT("note")).IsEmpty());
	}
	ASSERT_GT(tableId, 0);
	{
		Call get(formId);
		ASSERT_TRUE(get.Run(wxT("form_get"))) << get.refusal.ToStdString();
		const std::optional<ibDataNode> table = ControlNamed(get.result, wxT("Rows"));
		ASSERT_TRUE(table.has_value());
		const auto bar = table->FindField(ibT("commandBar"));
		ASSERT_TRUE(bar.has_value());
		EXPECT_EQ(bar->Kind(), ibDataKind::Array);
	}

	// A submenu on the form's bar, a command in it.
	{
		Call add(formId);
		ASSERT_TRUE(add.Text(wxT("class"), wxT("CommandBarSubmenu")).Text(wxT("name"), wxT("Print"))
			.Run(wxT("form_add"))) << add.refusal.ToStdString();
		EXPECT_EQ(add.result.GetValue<ibString>(ibT("name")).ToStdString(), "Print");
	}
	{
		Call add(formId);
		ASSERT_TRUE(add.Text(wxT("class"), wxT("CommandBarItem")).Text(wxT("submenu"), wxT("Print"))
			.Text(wxT("name"), wxT("PrintIt")).Text(wxT("path"), wxT("Form.Close")).Run(wxT("form_add")))
			<< add.refusal.ToStdString();
		EXPECT_EQ(add.result.GetValue<ibString>(ibT("submenu")).ToStdString(), "Print");
	}
	// …bound anew, to the form command.
	{
		Call bind(formId);
		ASSERT_TRUE(bind.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("PrintIt")).Text(wxT("path"), wxT("Act"))
			.Run(wxT("form_bind"))) << bind.refusal.ToStdString();
		EXPECT_TRUE(bind.result.GetValue<bool>(ibT("bound")));
		EXPECT_EQ(bind.result.GetValue<ibString>(ibT("entry")).ToStdString(), "PrintIt");
	}
	// …and one more, on the bar itself, named by the bar: the next CommandN.
	ibString second;
	{
		Call add(formId);
		ASSERT_TRUE(add.Text(wxT("class"), wxT("CommandBarItem")).Text(wxT("path"), wxT("Act")).Run(wxT("form_add")))
			<< add.refusal.ToStdString();
		second = add.result.GetValue<ibString>(ibT("name"));
	}
	EXPECT_EQ(second.ToStdString(), "Command1");

	// Hidden, it is no entry a person sees, and the tree the studio shows has it. The bar built: the submenu a group with
	// its command in it, each by its name.
	{
		Call set(formId);
		ASSERT_TRUE(set.Whole(wxT("bar"), 0).Text(wxT("entry"), second).Text(wxT("property"), wxT("Visible"))
			.Flag(wxT("value"), false).Run(wxT("form_set"))) << set.refusal.ToStdString();
	}
	{
		Call get(formId);
		ASSERT_TRUE(get.Run(wxT("form_get"))) << get.refusal.ToStdString();
		EXPECT_EQ(Tree(get.result, ibT("commandBar"), ibT("submenu")), "Print[PrintIt]");
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), 0).Run(wxT("form_control"))) << read.refusal.ToStdString();
		EXPECT_EQ(Tree(read.result, ibT("entries"), ibT("entries")), "Print[PrintIt],Command1");
		EXPECT_EQ(FlagSaid(read.result, wxT("AutoFill")), "on");
	}

	// A name is one on the whole bar: taken, it is refused — by form_add and by form_set — and nothing is stored.
	const ibMemoryBuffer before = creator->GetFormData();
	{
		Call add(formId);
		EXPECT_FALSE(add.Text(wxT("class"), wxT("CommandBarItem")).Text(wxT("path"), wxT("Act"))
			.Text(wxT("name"), wxT("PrintIt")).Run(wxT("form_add")));
		EXPECT_FALSE(add.refusal.IsEmpty());
	}
	{
		Call set(formId);
		EXPECT_FALSE(set.Whole(wxT("bar"), 0).Text(wxT("entry"), second).Text(wxT("property"), wxT("Name"))
			.Text(wxT("value"), wxT("Print")).Run(wxT("form_set")));
		EXPECT_FALSE(set.refusal.IsEmpty());
	}
	{
		const ibMemoryBuffer after = creator->GetFormData();
		ASSERT_EQ(after.GetDataLen(), before.GetDataLen());
		EXPECT_EQ(0, memcmp(after.GetData(), before.GetData(), before.GetDataLen()));
	}
	// …and a free one is taken.
	{
		Call set(formId);
		ASSERT_TRUE(set.Whole(wxT("bar"), 0).Text(wxT("entry"), second).Text(wxT("property"), wxT("Name"))
			.Text(wxT("value"), wxT("Fill")).Run(wxT("form_set"))) << set.refusal.ToStdString();
	}

	// Refusals name what was asked for.
	{
		Call move(formId);
		EXPECT_FALSE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("PrintIt")).Text(wxT("submenu"), wxT("Fill"))
			.Whole(wxT("position"), 0).Run(wxT("form_move")));
		EXPECT_TRUE(move.refusal.Contains(wxT("not a submenu"))) << move.refusal.ToStdString();
	}
	{
		Call set(formId);
		EXPECT_FALSE(set.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Nothing")).Text(wxT("property"), wxT("Caption"))
			.Text(wxT("value"), wxT("x")).Run(wxT("form_set")));
		EXPECT_TRUE(set.refusal.Contains(wxT("PrintIt"))) << set.refusal.ToStdString();
	}
	{
		Call set(formId);
		EXPECT_FALSE(set.Whole(wxT("bar"), 9999).Text(wxT("property"), wxT("AutoFill")).Flag(wxT("value"), false)
			.Run(wxT("form_set")));
		EXPECT_TRUE(set.refusal.Contains(wxT("9999"))) << set.refusal.ToStdString();
	}
	{
		Call bind(formId);
		EXPECT_FALSE(bind.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Print")).Text(wxT("path"), wxT("Act"))
			.Run(wxT("form_bind")));
		EXPECT_TRUE(bind.refusal.Contains(wxT("submenu"))) << bind.refusal.ToStdString();
	}

	// The table's bar: AutoFill off — it holds only what is put on it — and a command there, greyed.
	{
		Call set(formId);
		ASSERT_TRUE(set.Whole(wxT("bar"), tableId).Text(wxT("property"), wxT("AutoFill")).Flag(wxT("value"), false)
			.Run(wxT("form_set"))) << set.refusal.ToStdString();
	}
	{
		Call add(formId);
		ASSERT_TRUE(add.Whole(wxT("parent"), tableId).Text(wxT("class"), wxT("CommandBarItem")).Text(wxT("name"), wxT("Extra"))
			.Text(wxT("path"), wxT("Act")).Run(wxT("form_add"))) << add.refusal.ToStdString();
		EXPECT_EQ(add.result.GetValue<ibString>(ibT("bar")).ToStdString(), "Rows");
	}
	{
		Call set(formId);
		ASSERT_TRUE(set.Whole(wxT("bar"), tableId).Text(wxT("entry"), wxT("Extra")).Text(wxT("property"), wxT("Enabled"))
			.Flag(wxT("value"), false).Run(wxT("form_set"))) << set.refusal.ToStdString();
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), tableId).Run(wxT("form_control"))) << read.refusal.ToStdString();
		EXPECT_EQ(Tree(read.result, ibT("entries"), ibT("entries")), "Extra");
		EXPECT_EQ(FlagSaid(read.result, wxT("AutoFill")), "off");
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), tableId).Text(wxT("entry"), wxT("Extra")).Run(wxT("form_control")))
			<< read.refusal.ToStdString();
		EXPECT_EQ(read.result.GetValue<ibString>(ibT("class")).ToStdString(), "CommandBarItem");
	}

	// Moved: among its siblings, out of the submenu onto the bar, into the submenu again; never into itself.
	{
		Call move(formId);
		ASSERT_TRUE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Fill")).Whole(wxT("position"), 0)
			.Run(wxT("form_move"))) << move.refusal.ToStdString();
		EXPECT_TRUE(move.result.GetValue<bool>(ibT("moved")));
	}
	{
		Call move(formId);
		ASSERT_TRUE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("PrintIt")).Text(wxT("submenu"), wxT(""))
			.Whole(wxT("position"), 1).Run(wxT("form_move"))) << move.refusal.ToStdString();
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), 0).Run(wxT("form_control"))) << read.refusal.ToStdString();
		EXPECT_EQ(Tree(read.result, ibT("entries"), ibT("entries")), "Fill,PrintIt,Print[]");
	}
	{
		Call move(formId);
		ASSERT_TRUE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Fill")).Text(wxT("submenu"), wxT("Print"))
			.Whole(wxT("position"), 0).Run(wxT("form_move"))) << move.refusal.ToStdString();
	}
	{
		Call move(formId);
		EXPECT_FALSE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Print")).Text(wxT("submenu"), wxT("Print"))
			.Whole(wxT("position"), 0).Run(wxT("form_move")));
		EXPECT_TRUE(move.refusal.Contains(wxT("itself"))) << move.refusal.ToStdString();
	}
	{
		Call move(formId);
		EXPECT_FALSE(move.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("PrintIt")).Whole(wxT("position"), 5)
			.Run(wxT("form_move")));
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), 0).Run(wxT("form_control"))) << read.refusal.ToStdString();
		EXPECT_EQ(Tree(read.result, ibT("entries"), ibT("entries")), "PrintIt,Print[Fill]");
	}

	// Taken off: a submenu with what it holds.
	{
		Call remove(formId);
		ASSERT_TRUE(remove.Whole(wxT("bar"), 0).Text(wxT("entry"), wxT("Print")).Run(wxT("form_remove")))
			<< remove.refusal.ToStdString();
		EXPECT_EQ(remove.result.GetValue<ibString>(ibT("name")).ToStdString(), "Print");
	}
	{
		Call remove(formId);
		EXPECT_FALSE(remove.Whole(wxT("bar"), 0).Run(wxT("form_remove")));
	}
	{
		Call get(formId);
		ASSERT_TRUE(get.Run(wxT("form_get"))) << get.refusal.ToStdString();
		EXPECT_EQ(Tree(get.result, ibT("commandBar"), ibT("submenu")), "PrintIt");
	}
	{
		Call read(formId);
		ASSERT_TRUE(read.Whole(wxT("bar"), tableId).Text(wxT("entry"), wxT("Extra")).Run(wxT("form_control")))
			<< read.refusal.ToStdString();
		EXPECT_EQ(FlagSaid(read.result, wxT("Enabled")), "off");
	}
}
