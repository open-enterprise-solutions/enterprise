// =============================================================================
// DataExchange.Load — A LOAD IS WRITTEN AS IT IS GIVEN (#352).
//
// A reference object and a record set hold a DataExchange of their own, bound as their module's export variable:
// a loader sets `Object.DataExchange.Load = True` before the write, a handler reads `DataExchange.Load`, and both
// mean one value. Set, the write stores the data with no check of its own — the fill check of the object and of its
// sections' and record sets' lines, a posting's balance — and adds nothing: no code or number is taken, a document's
// posting does not run. Data another base sent goes in as it came.
//
// Beside it the object holds AdditionalProperties - a Structure bound the same way, never stored: what the code around
// a write hangs on the object before Write, every handler of that write reads.
//
// A catalog in an application in memory, on SQLite, its table made of exactly the fields the metaobject lays out,
// as test_createWithGivenId.cpp makes it. Everything goes the script's road: the manager's creator and the object's
// Write called as a module calls them, the row counted by the identifier. The catalog's Description is required
// (the standard attribute is created with its fill check on), so an item written without one is what the check
// refuses.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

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
#include "backend/databaseLayer/connectionScope.h"   // a transaction a write finds open
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/objCtor.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/srcDataObject.h"           // the object as its form holds it
#include "backend/system/value/valueGuid.h"
#include "backend/userInfo.h"
#include "framedSession.h"                    // FramedSession, KeyFrame — the frame a form is found by

namespace {

const ibString kRefusedId = wxT("6b1c3a20-5d4e-4f60-8a71-92b3c4d5e601");
const ibString kLoadedId  = wxT("6b1c3a20-5d4e-4f60-8a71-92b3c4d5e602");
const ibString kWrittenId = wxT("6b1c3a20-5d4e-4f60-8a71-92b3c4d5e603");

// The object module of a catalog whose every object is a load: it sets the flag as the object is made.
const ibString kModuleSetsLoad =
	wxT("DataExchange.Load = true;\n");

// The object module of a catalog whose handlers read a mark the caller hangs on and hang one of their own.
const ibString kModuleReadsMarks =
	wxT("Procedure BeforeWrite(Cancel) {\n")
	wxT("\tif (AdditionalProperties.Get(\"Refuse\") == true) {\n")
	wxT("\t\tCancel = true;\n")
	wxT("\t}\n")
	wxT("}\n")
	wxT("Procedure OnWrite(Cancel) {\n")
	wxT("\tAdditionalProperties.Insert(\"Written\", true);\n")
	wxT("}\n");

struct DataExchangeFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog*  products = nullptr;   // no module: a flag only a caller sets
	ibValueMetaObjectCatalog*  loaded   = nullptr;   // its object module sets the flag
	ibValueMetaObjectCatalog*  marked   = nullptr;   // its handlers read and hang AdditionalProperties
	ibValueMetaObjectRole*     role     = nullptr;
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
		products = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		loaded   = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		marked   = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		role     = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(products, nullptr);
		ASSERT_NE(loaded, nullptr);
		ASSERT_NE(marked, nullptr);
		ASSERT_NE(role, nullptr);
		products->SetName(wxT("Products"));
		loaded->SetName(wxT("Loaded"));
		marked->SetName(wxT("Marked"));
		role->SetName(wxT("Loader"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		const ibValueMetaObjectModule* module = loaded->GetObjectModule();
		ASSERT_NE(module, nullptr);
		const_cast<ibValueMetaObjectModule*>(module)->SetModuleText(kModuleSetsLoad);
		const ibValueMetaObjectModule* markedModule = marked->GetObjectModule();
		ASSERT_NE(markedModule, nullptr);
		const_cast<ibValueMetaObjectModule*>(markedModule)->SetModuleText(kModuleReadsMarks);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		for (const ibValueMetaObjectRecordDataMutableRef* object :
			std::vector<const ibValueMetaObjectRecordDataMutableRef*>{ products, loaded, marked })
			db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + object->GetQueryable()->GetQueryTableName()
				+ wxT(" (") + FieldList(object) + wxT(")"));
		// A write that is not a load takes its code from the numbering's table - laid out as test_numberPeriodicity.cpp lays it.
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
		auto made = std::make_shared<FramedSession>(wxT("loader"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("33333333-3333-3333-3333-333333333333");
		user.m_strUserName = wxT("loader");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Loader");
		user.m_roleArray.push_back(membership);
		ibSessionRegistry* registry = ibApplicationInstance::GetSessionRegistry();
		if (registry == nullptr)
			return nullptr;
		registry->InstallUser(made.get(), user, wxEmptyString);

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

	// What code writes as `New Guid(id)`.
	static ibValue GuidValue(const ibString& id) {
		return ibValue(new ibValueGuid(ibGuid(id)));
	}

	// The rows the object's table holds under this identifier - read by the key, past any filter.
	long RowsUnder(const ibValueMetaObjectRecordDataMutableRef* of, const ibString& id) const {
		ibDataQueryBuilder rows;
		rows.From(of->GetQueryable()).WhereKey(ibGuid(id));
		rows.WithAccessPolicy(nullptr);
		ibDataQueryResult found = rows.Execute(ibReadPageRequest());
		long count = 0;
		while (found.Next())
			++count;
		return count;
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

// The flag is False until something sets it, and then the item the fill check refuses goes in as it is.
TEST_F(DataExchangeFix, Load_SetByTheCaller_WritesWhatTheFillCheckRefuses)
{
	ibSessionScope bound(session.get());

	ibValue refused = Call(Manager(products), wxT("CreateItem"), { GuidValue(kRefusedId) });
	ASSERT_FALSE(refused.IsEmpty());
	EXPECT_FALSE(Get(Get(refused, wxT("DataExchange")), wxT("Load")).GetBoolean()) << "False until something sets it";
	EXPECT_NE(Refusal([&] { Call(refused, wxT("Write")); }), std::string()) << "an empty Description is refused";
	EXPECT_EQ(RowsUnder(products, kRefusedId), 0);

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kLoadedId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(Get(item, wxT("DataExchange")), wxT("Load"), ibValue(true));
	EXPECT_TRUE(Get(Get(item, wxT("DataExchange")), wxT("Load")).GetBoolean()) << "the flag set is the object's";
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	EXPECT_EQ(RowsUnder(products, kLoadedId), 1);
}

// The module sets the flag as the object is made; the object outside reads the same value, and its write is a load.
TEST_F(DataExchangeFix, Load_SetByTheObjectModule_IsTheObjectsOwn)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(loaded), wxT("CreateItem"), { GuidValue(kLoadedId) });
	ASSERT_FALSE(item.IsEmpty());
	EXPECT_TRUE(Get(Get(item, wxT("DataExchange")), wxT("Load")).GetBoolean()) << "the module's DataExchange is the object's";
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	EXPECT_EQ(RowsUnder(loaded, kLoadedId), 1);
}

// A write takes a code for an item that has none; a load does not - its empty code is stored empty.
TEST_F(DataExchangeFix, Load_TakesNoCode)
{
	ibSessionScope bound(session.get());

	ibValue written = Call(Manager(products), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(written.IsEmpty());
	Set(written, wxT("Description"), ibValue(ibString(wxT("Written"))));
	ASSERT_EQ(Refusal([&] { Call(written, wxT("Write")); }), std::string());
	EXPECT_FALSE(Get(written, wxT("Code")).IsEmpty()) << "a write takes a code";

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kLoadedId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Loaded"))));
	Set(Get(item, wxT("DataExchange")), wxT("Load"), ibValue(true));
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	EXPECT_TRUE(Get(item, wxT("Code")).IsEmpty()) << "a load takes none";
	EXPECT_EQ(RowsUnder(products, kLoadedId), 1);
}

// AdditionalProperties is one Structure through the whole write: a mark the caller hangs on before Write is what
// BeforeWrite reads, and what OnWrite hangs on is the caller's to read after it.
TEST_F(DataExchangeFix, AdditionalProperties_LiveThroughTheWrite)
{
	ibSessionScope bound(session.get());

	ibValue refused = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kRefusedId) });
	ASSERT_FALSE(refused.IsEmpty());
	Set(refused, wxT("Description"), ibValue(ibString(wxT("Refused"))));
	Call(Get(refused, wxT("AdditionalProperties")), wxT("Insert"), { ibValue(ibString(wxT("Refuse"))), ibValue(true) });
	EXPECT_NE(Refusal([&] { Call(refused, wxT("Write")); }), std::string()) << "BeforeWrite read the caller's mark";
	EXPECT_EQ(RowsUnder(marked, kRefusedId), 0);

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Written"))));
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	EXPECT_TRUE(Call(Get(item, wxT("AdditionalProperties")), wxT("Get"), { ibValue(ibString(wxT("Written"))) }).GetBoolean())
		<< "what OnWrite hung on is the caller's to read";
	EXPECT_EQ(RowsUnder(marked, kWrittenId), 1);
}

// =============================================================================
// AN OPEN FORM HEARS ITS OBJECT'S WRITE (#770). The write raises its events on the form that shows that object too —
// the one the session's frame finds by the object's key — with the same arguments, so the Cancel the form sets is the
// one the write reads: BeforeWrite before the write's transaction opens and before the object's own, so the form may
// ask the person there (#1005); OnWrite right after the object's, inside the transaction; once the row is durable,
// the form's own AfterWrite. A form stands here as what the
// write asks of it: it records what it heard, whether the object's OnWrite had run by then (the marked catalog's
// OnWrite hangs `Written` on AdditionalProperties), and whether a transaction was open — what a question is refused in.
// =============================================================================

namespace {

struct HeardForm : ibValueForm {
	mutable ibValue m_item;
	mutable std::vector<std::string> m_heard;
	ibString m_cancel;   // the event whose Cancel it sets

	bool ObjectWrote() const {
		ibValue props;
		const long prop = m_item.FindProp(wxT("AdditionalProperties"));
		if (prop == wxNOT_FOUND || !m_item.GetPropVal(prop, props))
			return false;
		const long get = props.FindMethod(wxT("Property"));
		ibValue key(ibString(wxT("Written"))), value, found;
		ibValue* args[] = { &key, &value };
		return get != wxNOT_FOUND && props.CallAsFunc(get, found, args, 2) && found.GetBoolean() && value.GetBoolean();
	}
	virtual void ExecAsEvent(const ibString& strEventName, ibValue** paParams, const long lSizeArray) const override {
		m_heard.push_back(strEventName.ToStdString() + (ObjectWrote() ? ", after the object's" : "")
			+ (ibSession::Current()->Holder()->IsActiveTransaction() ? ", in the transaction" : ""));
		if (lSizeArray > 0 && strEventName == m_cancel)
			*paParams[0] = ibValue(true);
	}
};

// The key a write asks its form by — the object's, as its form holds it.
ibUniqueKey KeyOf(const ibValue& item)
{
	ibSourceDataObject* source = nullptr;
	return item.ConvertToValue(source) ? source->GetSourceGuid() : ibUniqueKey();
}

// A FRAME SHOWING ONE FORM, for one object — attached to the session for the scope, gone with it. The form is the
// frame's, made once the frame is there, as a client host's is (KeyFrame::CreateNewForm): a form takes its key from
// its session's frame as it is made (ibValueForm::InitializeForm), and one made before it was refused as a server's.
struct Showing : KeyFrame {
	Showing(FramedSession& session, const ibValue& item)
		: KeyFrame(ibSessionHolder()), m_session(session), m_key(KeyOf(item)) {
		m_session.Attach(this);
		m_form = new HeardForm();
		m_form->m_item = item;
	}
	~Showing() {
		m_form = nullptr;   // the form goes before its frame
		m_session.Attach(nullptr);
	}
	virtual ibBackendValueForm* FindFormBySourceUniqueKey(const ibUniqueKey& guid) override {
		HeardForm* const shown = m_form;
		return guid == m_key ? shown : nullptr;
	}
	FramedSession& m_session;
	const ibUniqueKey m_key;
	ibValuePtr<HeardForm> m_form;
};

} // namespace

TEST_F(DataExchangeFix, FormWrite_HearsBeforeWriteAheadOfTheTransactionAndTheRestAfterTheObject)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Written"))));
	Showing shown(*session, item);
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	EXPECT_EQ(shown.m_form->m_heard,
		(std::vector<std::string>{ "BeforeWrite", "OnWrite, after the object's, in the transaction",
			"AfterWrite, after the object's" }));
	EXPECT_EQ(RowsUnder(marked, kWrittenId), 1);
}

// The form is asked first: a write the object's own BeforeWrite refuses has asked its form by then.
TEST_F(DataExchangeFix, FormWrite_BeforeWriteIsHeardBeforeTheObjects)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kRefusedId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Refused"))));
	Call(Get(item, wxT("AdditionalProperties")), wxT("Insert"), { ibValue(ibString(wxT("Refuse"))), ibValue(true) });
	Showing shown(*session, item);
	const std::string refusal = Refusal([&] { Call(item, wxT("Write")); });
	EXPECT_NE(refusal.find("BeforeWrite"), std::string::npos) << refusal;
	EXPECT_EQ(shown.m_form->m_heard, (std::vector<std::string>{ "BeforeWrite" }));
	EXPECT_EQ(RowsUnder(marked, kRefusedId), 0);
}

// A write inside a transaction somebody else opened is still in it: the form hears so, and a question there is refused.
TEST_F(DataExchangeFix, FormWrite_InsideAnOuterTransaction_BeforeWriteIsHeardInIt)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Written"))));
	Showing shown(*session, item);
	ibConnectionScope outer = session->OpenConnectionScope();
	outer.SafeBeginTransaction();
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());
	outer.SafeCommitTransaction();
	ASSERT_FALSE(shown.m_form->m_heard.empty());
	EXPECT_EQ(shown.m_form->m_heard.front(), "BeforeWrite, in the transaction");
}

TEST_F(DataExchangeFix, FormWrite_ACancelBeforeWriteWritesNothing)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Written"))));
	Showing shown(*session, item);
	shown.m_form->m_cancel = wxT("BeforeWrite");
	const std::string refusal = Refusal([&] { Call(item, wxT("Write")); });
	EXPECT_NE(refusal.find("BeforeWrite"), std::string::npos) << refusal;
	EXPECT_EQ(shown.m_form->m_heard, (std::vector<std::string>{ "BeforeWrite" }));
	EXPECT_EQ(RowsUnder(marked, kWrittenId), 0);
}

TEST_F(DataExchangeFix, FormWrite_ACancelOnWriteRollsTheWriteBack)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(item.IsEmpty());
	Set(item, wxT("Description"), ibValue(ibString(wxT("Written"))));
	Showing shown(*session, item);
	shown.m_form->m_cancel = wxT("OnWrite");
	const std::string refusal = Refusal([&] { Call(item, wxT("Write")); });
	EXPECT_NE(refusal.find("OnWrite"), std::string::npos) << refusal;
	EXPECT_EQ(shown.m_form->m_heard,
		(std::vector<std::string>{ "BeforeWrite", "OnWrite, after the object's, in the transaction" }));
	EXPECT_EQ(RowsUnder(marked, kWrittenId), 0) << "the row the object wrote is rolled back";
}

// Another object's write while a form shows the first — code its module runs, say — reaches no form.
TEST_F(DataExchangeFix, FormWrite_AnotherObjectsWriteReachesNoForm)
{
	ibSessionScope bound(session.get());

	ibValue shownItem = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kRefusedId) });
	ibValue other = Call(Manager(marked), wxT("CreateItem"), { GuidValue(kWrittenId) });
	ASSERT_FALSE(shownItem.IsEmpty());
	ASSERT_FALSE(other.IsEmpty());
	Set(other, wxT("Description"), ibValue(ibString(wxT("Written"))));
	Showing shown(*session, shownItem);
	ASSERT_EQ(Refusal([&] { Call(other, wxT("Write")); }), std::string());
	EXPECT_TRUE(shown.m_form->m_heard.empty());
	EXPECT_EQ(RowsUnder(marked, kWrittenId), 1);
}
