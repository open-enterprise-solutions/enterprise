// =============================================================================
// BeforeWrite(Cancel, WriteMode, PostingMode) — THE WRITE GOES ON IN THE MODE THE HANDLER LEFT (#895).
//
// The module of a document decides what a write of it is: an order not closed yet is only written when somebody posts
// it, a closed one is posted when somebody writes it. It says so by leaving another mode in WriteMode, as it leaves
// True in Cancel. What a posting meets is asked of the mode the write goes on in: a write turned into a posting is
// refused when the document is marked for deletion and takes the moment as its date when it is posted in real time; a
// posting turned into a write is only written, marked or not, its date kept. An event handler of the event leaves the
// mode as the module does. A load is written as it is given.
//
// WHAT IS ENTERED ON A DOCUMENT'S BASIS is the group Generate, an action of it for each: none named - no group; greyed till
// the document is written.
//
// One document in an application in memory, on SQLite, laid out as test_dataExchange.cpp lays its catalogs. The caller
// hangs the mode the module is to leave on AdditionalProperties, and the one the event handler is to leave beside it.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <algorithm>
#include <memory>
#include <set>
#include <vector>

#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaEventHandlerObject.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/documentEnum.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/objCtor.h"
#include "backend/propertyManager/property/propertyType.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"
#include "framedSession.h"                    // FramedSession, KeyFrame — the frame a form is found by

namespace {

// Nothing hung on it - an order the list's command opens for itself - and the mode stays.
const ibString kModule =
	wxT("Procedure BeforeWrite(Cancel, WriteMode, PostingMode) {\n")
	wxT("\tif (!AdditionalProperties.Property(\"Leaves\")) {\n")
	wxT("\t\treturn;\n")
	wxT("\t}\n")
	wxT("\tif (AdditionalProperties.Leaves != Undefined) {\n")
	wxT("\t\tWriteMode = AdditionalProperties.Leaves;\n")
	wxT("\t}\n")
	wxT("}\n")
	wxT("Procedure Posting(Cancel, PostingMode) {\n")
	wxT("\tAdditionalProperties.Insert(\"Ran\", true);\n")
	wxT("}\n");

// An event handler of the documents' BeforeWrite: the same arguments, Source before them.
const ibString kSubscription =
	wxT("Procedure BeforeWrite(Source, Cancel, WriteMode, PostingMode) {\n")
	wxT("\tif (!Source.AdditionalProperties.Property(\"SubscriberLeaves\")) {\n")
	wxT("\t\treturn;\n")
	wxT("\t}\n")
	wxT("\tif (Source.AdditionalProperties.SubscriberLeaves != Undefined) {\n")
	wxT("\t\tWriteMode = Source.AdditionalProperties.SubscriberLeaves;\n")
	wxT("\t}\n")
	wxT("}\n");

struct WriteModeFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument*     orders       = nullptr;   // its BeforeWrite leaves the mode the caller hung on it
	ibValueMetaObjectDocument*     receipts     = nullptr;   // entered on the basis of an order, where the order names it
	ibValueMetaObjectEventHandler* subscription = nullptr;   // …and so does the event handler of its BeforeWrite
	ibValueMetaObjectRole*         role         = nullptr;
	std::shared_ptr<FramedSession> session;   // framed only while a test shows a form

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(wxT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);
		orders       = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		subscription = dynamic_cast<ibValueMetaObjectEventHandler*>(cfg->CreateMetaObject(g_metaEventHandlerCLSID, root, false));
		role         = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		receipts     = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(orders, nullptr);
		ASSERT_NE(receipts, nullptr);
		ASSERT_NE(subscription, nullptr);
		ASSERT_NE(role, nullptr);
		orders->SetName(wxT("Orders"));
		receipts->SetName(wxT("Receipts"));
		subscription->SetName(wxT("OrdersBeforeWrite"));
		role->SetName(wxT("Clerk"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		const ibValueMetaObjectModule* module = orders->GetObjectModule();
		ASSERT_NE(module, nullptr);
		const_cast<ibValueMetaObjectModule*>(module)->SetModuleText(kModule);

		// The event handler: the orders' object (its id made as objCtor.h makes it), BeforeWrite, its code.
		auto* const source = dynamic_cast<ibPropertyType*>(subscription->GetProperty(wxT("Source")));
		ASSERT_NE(source, nullptr);
		source->SetValue(ibTypeDescription(std::vector<ibClassId>{
			object_to_clsid(orders->GetAppMetaId(), clsid_metaclass(orders->GetClassType())) }));
		subscription->GetProperty(wxT("Event"))->SetValue(
			ibVariant(static_cast<long>(ibValueMetaObjectEventHandler::EventId(wxT("BeforeWrite")))));
		ASSERT_NE(subscription->GetHandlerModule(), nullptr);
		const_cast<ibValueMetaObjectManagerModule*>(subscription->GetHandlerModule())->SetModuleText(kSubscription);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + orders->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + FieldList(orders) + wxT(")"));
		// A document takes its number from the numbering's table - laid out as test_numberPeriodicity.cpp lays it.
		db->RunQuery(wxT("%s"),
			wxT("CREATE TABLE sys_sequence (interval INTEGER, meta_guid TEXT, prefix TEXT, number INTEGER)"));
		db->RunQuery(wxT("%s"),
			wxT("CREATE UNIQUE INDEX sequence_index ON sys_sequence (interval, meta_guid, prefix)"));

		session = SessionInRole();
		ASSERT_NE(session, nullptr);
	}
	void TearDown() override {
		if (session) {
			ibSessionScope bound(session.get());
			session->ClearRoot();
		}
		session.reset();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// Every field a read of the object selects, declared by what it holds, and the table's key over the fields of
	// the object's own reference - as test_createWithGivenId.cpp declares them.
	static ibString FieldList(const ibValueMetaObjectRecordDataMutableRef* object) {
		ibString list;
		std::set<ibString> seen;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetQueryColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				if (seen.insert(field).second)
					list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
		ibString key;
		for (const std::shared_ptr<const ibBackendQueryColumn>& column : object->GetQueryable()->GetPrimaryKeyColumns())
			for (const ibString& field : ColumnFieldNames(*column))
				key << (key.IsEmpty() ? wxT("") : wxT(", ")) << field;
		if (!key.IsEmpty())
			list << wxT(", PRIMARY KEY (") << key << wxT(")");
		return list;
	}
	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" INTEGER");   // _TYPE, _RTRef, _B
	}

	// A session of a user in the role, its runtime compiled: an object's module runs in one.
	std::shared_ptr<FramedSession> SessionInRole() {
		auto made = std::make_shared<FramedSession>(wxT("clerk"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
		user.m_strUserName = wxT("clerk");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Clerk");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return nullptr;
		registry->InstallUser(made.get(), user);

		ibSessionScope bound(made.get());
		if (made->CreateRoot(cfg.get()) == nullptr)
			return nullptr;
		try {
			if (!made->CompileRoot())
				return nullptr;
		}
		catch (const ibBackendException& err) {
			ADD_FAILURE() << err.GetErrorDescription().ToStdString();
			return nullptr;
		}
		return made;
	}

	// What code reaches as `Catalogs.Products`.
	static ibValue Manager(const ibValueMetaObjectRecordDataMutableRef* of) {
		const ibCtorMetaValueType* managerType = of->GetTypeCtor(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
		return managerType != nullptr ? ibValue(managerType->CreateObject()) : ibValue();
	}

	// A function of a value called as a module calls it: by name, with what was passed.
	static ibValue Call(ibValue on, const ibString& name, std::vector<ibValue> passed = {}) {
		const long method = on.FindMethod(name);
		if (method == wxNOT_FOUND) {
			ADD_FAILURE() << "no method " << name.ToStdString();
			return ibValue();
		}
		std::vector<ibValue*> frame;
		for (ibValue& value : passed)
			frame.push_back(&value);
		// The call frame is as wide as the method declares: a parameter not passed is an empty slot.
		ibValue notPassed;
		while (static_cast<long>(frame.size()) < on.GetNParams(method))
			frame.push_back(&notPassed);
		ibValue result;
		on.CallAsFunc(method, result, frame.empty() ? nullptr : frame.data(), static_cast<long>(passed.size()));
		return result;
	}
	static void Set(ibValue on, const ibString& name, const ibValue& to) {
		const long prop = on.FindProp(name);
		ASSERT_NE(prop, wxNOT_FOUND) << name.ToStdString();
		on.SetPropVal(prop, to);
	}
	static ibValue Get(ibValue on, const ibString& name) {
		const long prop = on.FindProp(name);
		ibValue value;
		if (prop == wxNOT_FOUND)
			ADD_FAILURE() << "no property " << name.ToStdString();
		else
			on.GetPropVal(prop, value);
		return value;
	}

	// A new order, what its module and its event handler are to leave in WriteMode hung on it when there is one.
	ibValue Order(const ibValue& leaves = ibValue(), const ibValue& subscriberLeaves = ibValue()) {
		ibValue order = Call(Manager(orders), wxT("CreateDocument"));
		EXPECT_FALSE(order.IsEmpty());
		Call(Get(order, wxT("AdditionalProperties")), wxT("Insert"), { ibValue(ibString(wxT("Leaves"))), leaves });
		Call(Get(order, wxT("AdditionalProperties")), wxT("Insert"), { ibValue(ibString(wxT("SubscriberLeaves"))), subscriberLeaves });
		return order;
	}
	static ibValue Mode(ibDocumentWriteMode mode) {
		return ibValue::CreateEnumObject<ibValueEnumDocumentWriteMode>(mode);
	}
	static ibValue Mode(ibDocumentPostingMode mode) {
		return ibValue::CreateEnumObject<ibValueEnumDocumentPostingMode>(mode);
	}
	static bool PostingRan(const ibValue& order) {
		return Call(Get(order, wxT("AdditionalProperties")), wxT("Property"), { ibValue(ibString(wxT("Ran"))) }).GetBoolean();
	}

	// What the refusal said, or nothing when the call went through.
	template <typename Fn>
	static std::string Refusal(Fn&& call) {
		try {
			call();
		}
		catch (const ibCoreException& err) {
			return err.GetErrorDescription().ToStdString();
		}
		return std::string();
	}
};

} // namespace

TEST_F(WriteModeFix, APostingTheHandlerTurnsIntoAWrite_OnlyWrites)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Write));
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	EXPECT_FALSE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_FALSE(PostingRan(order)) << "the Posting handler is not called";
	EXPECT_FALSE(Call(order, wxT("IsNew")).GetBoolean()) << "and the order is written";
}

TEST_F(WriteModeFix, AWriteTheHandlerTurnsIntoAPosting_Posts)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Posting));
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_TRUE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_TRUE(PostingRan(order));
}

TEST_F(WriteModeFix, AModeTheHandlerDoesNotTouch_IsTheOneAsked)
{
	ibSessionScope bound(session.get());
	ibValue posted = Order();
	ASSERT_EQ(Refusal([&] { Call(posted, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	EXPECT_TRUE(Get(posted, wxT("Posted")).GetBoolean());
	ibValue written = Order();
	ASSERT_EQ(Refusal([&] { Call(written, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_FALSE(Get(written, wxT("Posted")).GetBoolean());
}

TEST_F(WriteModeFix, AMarkedDocument_IsNotPostedByItsHandlerEither)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Posting));
	Set(order, wxT("DeletionMark"), ibValue(true));
	EXPECT_NE(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_FALSE(PostingRan(order));
}

TEST_F(WriteModeFix, AMarkedDocumentItsHandlerOnlyWrites_IsWritten)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Write));
	Set(order, wxT("DeletionMark"), ibValue(true));
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string())
		<< "the mark refuses a posting, and no posting is made";
	EXPECT_FALSE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_FALSE(Call(order, wxT("IsNew")).GetBoolean());
}

TEST_F(WriteModeFix, ARealTimePostingTheHandlerTurnsIntoAWrite_KeepsTheDate)
{
	ibSessionScope bound(session.get());
	const ibDateTime dated(2020, 1, 1);
	ibValue order = Order(Mode(ibDocumentWriteMode_Write));
	Set(order, wxT("Date"), ibValue(dated));
	ASSERT_EQ(Refusal([&] {
		Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting), Mode(ibDocumentPostingMode_RealTime) });
	}), std::string());
	EXPECT_FALSE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_TRUE(Get(order, wxT("Date")).GetDate() == dated) << "a plain write keeps the date the document has";
}

TEST_F(WriteModeFix, AWriteTheHandlerTurnsIntoARealTimePosting_TakesTheMoment)
{
	ibSessionScope bound(session.get());
	const ibDateTime dated(2020, 1, 1);
	ibValue order = Order(Mode(ibDocumentWriteMode_Posting));
	Set(order, wxT("Date"), ibValue(dated));
	ASSERT_EQ(Refusal([&] {
		Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write), Mode(ibDocumentPostingMode_RealTime) });
	}), std::string());
	EXPECT_TRUE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_TRUE(Get(order, wxT("Date")).GetDate() > dated) << "a posting in real time is dated by the moment it is posted";
}

TEST_F(WriteModeFix, AnEventHandler_LeavesTheModeAsTheModuleDoes)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(ibValue(), Mode(ibDocumentWriteMode_Write));
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	EXPECT_FALSE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_FALSE(PostingRan(order)) << "the Posting handler is not called";
}

TEST_F(WriteModeFix, ALoad_IsWrittenAsItIsGiven)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Write));
	Set(Get(order, wxT("DataExchange")), wxT("Load"), ibValue(true));
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	EXPECT_TRUE(Get(order, wxT("Posted")).GetBoolean()) << "the mark it came with";
}

// WHAT IS ENTERED ON THE BASIS OF AN OBJECT is a menu of one button: an action for each object it names, of the button's
// kind (2026-12-28). It was a window of its own, asked at every press.
TEST_F(WriteModeFix, WhatIsEnteredOnItsBasisIsAGroupOfActions)
{
	ibSessionScope bound(session.get());
	ibValue order = Order();
	ibValueRecordDataObjectDocument* object = nullptr;
	ASSERT_TRUE(order.ConvertToValue(object));
	// The button's id, and the entries of its menu.
	const auto generate = [object]() {
		std::pair<ibActionId, std::vector<ibCommandItem>> found{ ibActionId(ibNOT_FOUND), {} };
		const auto actions = object->GetStandardCommands(ibFormType());
		for (unsigned int idx = 0; idx < actions.GetCount(); idx++) {
			const ibActionId id = actions.GetId(idx);
			if (const std::vector<ibCommandItem> menu = actions.GetSubMenuById(id); id != ibNOT_FOUND && !menu.empty())
				found = { id, menu };
		}
		return found;
	};
	EXPECT_EQ(generate().first, ibNOT_FOUND) << "nothing is entered on the basis of an order that names nothing";

	orders->GetGenerationDescription().AppendMetaType(receipts->GetAppMetaId());
	const auto [group, entered] = generate();
	ASSERT_NE(group, ibNOT_FOUND);
	ASSERT_EQ(entered.size(), 1u);
	EXPECT_EQ(object->GetStandardCommands(ibFormType()).GetNameById(group), ibString(wxT("Generate")));
	const ibActionId entry = entered.front().m_actionId;
	EXPECT_EQ(object->GetKindById(entry), group) << "whose menu it stands in";
	EXPECT_EQ(object->GetKindById(group), group);
	EXPECT_TRUE(orders->GetGenerationDescription().GetByIdx(object->GetIdxById(entry)) == receipts->GetAppMetaId()) << "what it enters";
	EXPECT_FALSE(object->GetStandardCommands(ibFormType()).IsEnabled(group)) << "an order not written yet";
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	EXPECT_TRUE(object->GetStandardCommands(ibFormType()).IsEnabled(group));

	// …and the list of orders offers the same, on its current row.
	std::vector<ibCommandItem> commands;
	orders->GetCommandCollection(ibFormType(), commands);
	const auto button = std::find_if(commands.begin(), commands.end(), [](const ibCommandItem& command) { return command.m_name == ibT("Generate"); });
	ASSERT_NE(button, commands.end());
	EXPECT_EQ(std::count_if(commands.begin(), commands.end(), [&button](const ibCommandItem& command) {
		return command.m_kind == button->m_actionId && command.m_actionId != button->m_actionId; }), 1);

	EXPECT_FALSE(object->Generate(group)) << "the button itself: nothing is picked";
	EXPECT_FALSE(object->Generate(object->GetIdByKind(group, 1))) << "past those it lists";
}

// WHAT A DOCUMENT DOES, each action under the number a form's button keeps; Generate goes with a menu of nothing.
TEST_F(WriteModeFix, ADocumentsActionsKeepTheirNumbers)
{
	ibSessionScope bound(session.get());
	ibValue order = Order();
	ibValueRecordDataObjectDocument* object = nullptr;
	ASSERT_TRUE(order.ConvertToValue(object));
	const auto actions = object->GetStandardCommands(ibFormType());
	ibString said;
	for (unsigned int idx = 0; idx < actions.GetCount(); idx++) {
		if (const ibActionId id = actions.GetId(idx); id != ibNOT_FOUND)
			said += ibString::Format(wxT("%s %d, "), actions.GetNameById(id), id);
	}
	EXPECT_EQ(said, ibString(wxT("PostAndClose 1, Save 7, Post 2, ClearPosting 3, Clone 5, Read 8, ")));
	EXPECT_TRUE(actions.IsDefault(1));
	EXPECT_FALSE(actions.IsEnabled(8)) << "nothing written to read again";
}

// THE LIST'S OWN MARK, by its command as a person presses it: what is marked is unposted, and pressed again the mark goes -
// it was only ever put on, and a document marked by mistake stayed marked (2026-12-27).
TEST_F(WriteModeFix, TheListsMarkIsTakenOffByTheSameCommand)
{
	ibSessionScope bound(session.get());
	ibValue order = Order();
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Posting) }); }), std::string());
	const ibValue ref = Get(order, wxT("Ref"));
	ibValueReferenceDataObject* named = nullptr;
	ASSERT_TRUE(ref.ConvertToValue(named));

	std::vector<ibCommandItem> commands;
	orders->GetCommandCollection(ibFormType(), commands);
	const auto mark = std::find_if(commands.begin(), commands.end(), [](const ibCommandItem& one) { return one.m_name == wxT("MarkAsDelete"); });
	ASSERT_NE(mark, commands.end());
	for (const bool marked : { true, false }) {
		const ibUniqueKey key(named->GetGuid());
		orders->CallAsCommand(mark->m_actionId, ibUniqueKey(), key, { key }, nullptr);
		const ibValue now = Call(ref, wxT("GetObject"));
		EXPECT_EQ(Get(now, wxT("DeletionMark")).GetBoolean(), marked);
		EXPECT_FALSE(Get(now, wxT("Posted")).GetBoolean());
	}
}

// =============================================================================
// THE FORM THAT SHOWS THE DOCUMENT IS ASKED FIRST (#1005): its BeforeWrite before the write's transaction opens, so it
// may ask the person, and before the document's own - which meets the modes the form left and has the last word.
// The form stands here as what the write asks of it: it records whether a transaction was open, and leaves a mode.
// =============================================================================

namespace {

struct AskedForm : ibValueForm {
	mutable std::vector<std::string> m_heard;
	ibValue m_leaves;   // what its BeforeWrite leaves in WriteMode, when there is one

	virtual void ExecAsEvent(const ibString& strEventName, ibValue** paParams, const long lSizeArray) const override {
		m_heard.push_back(strEventName.ToStdString()
			+ (ibSession::Current()->Holder()->IsActiveTransaction() ? ", in the transaction" : ""));
		if (strEventName == wxT("BeforeWrite") && lSizeArray > 1 && !m_leaves.IsEmpty())
			*paParams[1] = m_leaves;
	}
};

// A frame showing one form, whatever object is asked about - attached to the session for the scope, gone with it.
struct Showing : KeyFrame {
	explicit Showing(FramedSession& session) : KeyFrame(ibSessionHolder()), m_session(session) {
		m_session.Attach(this);
		m_form = new AskedForm();   // made once the frame is there: a form takes its key from its session's frame
	}
	~Showing() {
		m_form = nullptr;   // the form goes before its frame
		m_session.Attach(nullptr);
	}
	virtual ibBackendValueForm* FindFormBySourceUniqueKey(const ibUniqueKey&) override {
		AskedForm* const shown = m_form;
		return shown;
	}
	FramedSession& m_session;
	ibValuePtr<AskedForm> m_form;
};

} // namespace

TEST_F(WriteModeFix, TheForm_IsAskedBeforeTheTransactionOpens)
{
	ibSessionScope bound(session.get());
	ibValue order = Order();
	Showing shown(*session);
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_EQ(shown.m_form->m_heard,
		(std::vector<std::string>{ "BeforeWrite", "OnWrite, in the transaction", "AfterWrite" }));
}

TEST_F(WriteModeFix, AWriteTheFormTurnsIntoAPosting_Posts)
{
	ibSessionScope bound(session.get());
	ibValue order = Order();
	Showing shown(*session);
	shown.m_form->m_leaves = Mode(ibDocumentWriteMode_Posting);
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_TRUE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_TRUE(PostingRan(order));
}

// The document's handler runs after its form's, so the mode it leaves is the one the write goes on in.
TEST_F(WriteModeFix, AModeTheFormLeaves_IsTheDocumentsHandlerToChange)
{
	ibSessionScope bound(session.get());
	ibValue order = Order(Mode(ibDocumentWriteMode_Write));
	Showing shown(*session);
	shown.m_form->m_leaves = Mode(ibDocumentWriteMode_Posting);
	ASSERT_EQ(Refusal([&] { Call(order, wxT("Write"), { Mode(ibDocumentWriteMode_Write) }); }), std::string());
	EXPECT_FALSE(Get(order, wxT("Posted")).GetBoolean());
	EXPECT_FALSE(PostingRan(order));
}
