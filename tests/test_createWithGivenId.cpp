// =============================================================================
// A NEW OBJECT WRITTEN UNDER A GIVEN IDENTIFIER - what a load of data that already has an identity asks for.
//
// A catalog and a document in an application in memory, on SQLite, their tables made of exactly the fields
// the metaobject lays out and keyed as the platform keys them. Everything goes the script's road: the
// manager's GetRef and creators called as a module calls them, the object's Write, the row read back by
// the identifier.
//
// What it pins: GetRef(id) is the reference of the manager's type with that identifier and reads nothing;
// a creator given an identifier - a Guid or its text - makes an ordinary NEW object whose Write inserts
// the row under it; a creator given nothing or the nil identifier mints an identity as before; an
// identifier a row is already written under is refused by the write, the table's key; and text that is
// no GUID is refused by the creator. And a reference that has read its object reads it again once the object is
// written or deleted - durably: a write refused after the reference was asked leaves it as the base holds it, and so
// does a write committed inside a transaction that is rolled back.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
#include <set>
#include <vector>

#include <wx/init.h>

#include "activeMetaDataAccess.h"
#include "backend/appData.h"
#include "backend/backend_composition.h"   // a report's schema as the text of a file
#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/objCtor.h"
#include "backend/query/columnLayout.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/settings/settingsCustom.h"
#include "backend/system/value/valueGuid.h"
#include "backend/system/value/valueMap.h"   // ibValueStructure
#include "backend/userInfo.h"

namespace {

const ibString kKnownId = wxT("3f2504e0-4f89-41d3-9a0c-0305e82c3301");
const ibString kOtherId = wxT("3f2504e0-4f89-41d3-9a0c-0305e82c3302");

// The products' object module: a write the caller marks is refused by OnWrite - after the row went in, before the
// commit - once the handler has asked the object's reference what it says.
const ibString kModuleRefusesMarked =
	wxT("Procedure OnWrite(Cancel) {\n")
	wxT("\tif (AdditionalProperties.Get(\"Refuse\") == true) {\n")
	wxT("\t\tAdditionalProperties.Insert(\"Seen\", Ref.Description);\n")
	wxT("\t\tCancel = true;\n")
	wxT("\t}\n")
	wxT("}\n");

struct CreateWithGivenIdFix : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog*  products = nullptr;
	ibValueMetaObjectDocument* order    = nullptr;
	ibValueMetaObjectRole*     role     = nullptr;
	std::shared_ptr<ibSession> session;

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
		order    = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		role     = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_NE(products, nullptr);
		ASSERT_NE(order, nullptr);
		ASSERT_NE(role, nullptr);
		products->SetName(wxT("Products"));
		order->SetName(wxT("Order"));
		role->SetName(wxT("Loader"));
		// A role with administration grants everything and filters nothing.
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		const ibValueMetaObjectModule* module = products->GetObjectModule();
		ASSERT_NE(module, nullptr);
		const_cast<ibValueMetaObjectModule*>(module)->SetModuleText(kModuleRefusesMarked);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		for (const ibValueMetaObjectRecordDataMutableRef* object :
			std::vector<const ibValueMetaObjectRecordDataMutableRef*>{ products, order })
			db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + object->GetQueryable()->GetQueryTableName()
				+ wxT(" (") + FieldList(object) + wxT(")"));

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

	// Every field a read of the object selects, declared by what it holds, as the platform's own DDL declares them,
	// and the table's key over the fields of the object's own reference: one row per identifier.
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
	std::shared_ptr<ibSession> SessionInRole() {
		auto made = std::make_shared<ibSession>(wxT("loader"), ibSessionKind::Workspace);
		ibUserInfo user;
		user.m_strUserGuid = wxT("22222222-2222-2222-2222-222222222222");
		user.m_strUserName = wxT("loader");
		ibUserInfo::ibUserRole membership;
		membership.m_miRoleId = role->GetAppMetaId();
		membership.m_strRoleName = wxT("Loader");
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

	// What code reaches as `Catalogs.Products` / `Documents.Order`.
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

	// What code writes as `New Guid(id)` - the unique identifier GetRef and the creators take.
	static ibValue GuidValue(const ibString& id) {
		return ibValue(new ibValueGuid(ibGuid(id)));
	}

	ibValue RefOf(const ibValueMetaObjectRecordDataMutableRef* of, const ibString& id) const {
		return Call(Manager(of), wxT("GetRef"), { GuidValue(id) });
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

	// What the refusal said, or nothing when the call went through. The database's own reason travels up as the
	// core's refusal, the engine's as its own: both are asked here.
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

TEST_F(CreateWithGivenIdFix, GetRef_Identifier_IsTheReferenceOfThisTypeWithIt)
{
	ibSessionScope bound(session.get());

	const ibValue ref = RefOf(products, kKnownId);
	ibValueReferenceDataObject* reference = nullptr;
	ASSERT_TRUE(ref.ConvertToValue(reference));
	ASSERT_NE(reference, nullptr);
	EXPECT_EQ(reference->GetMetaObjectRef(), products);
	EXPECT_FALSE(reference->IsEmptyRef());
	EXPECT_EQ(GuidOf(Call(ref, wxT("GetGuid"))), ibGuid(kKnownId));

	// The identifier's text reads the same as the Guid value.
	const ibValue byText = Call(Manager(products), wxT("GetRef"), { ibValue(kKnownId) });
	EXPECT_TRUE(byText == ref);

	EXPECT_EQ(RowsUnder(products, kKnownId), 0) << "naming a reference writes nothing";
}

TEST_F(CreateWithGivenIdFix, GetRef_NilIdentifier_IsTheEmptyReference)
{
	ibSessionScope bound(session.get());

	const ibValue ref = Call(Manager(products), wxT("GetRef"), { GuidValue(ibString()) });
	EXPECT_TRUE(Call(ref, wxT("IsEmpty")).GetBoolean());
	EXPECT_TRUE(ref == Call(Manager(products), wxT("EmptyRef")));
}

TEST_F(CreateWithGivenIdFix, CreateItem_IdentifierGiven_WritesTheRowUnderIt)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kKnownId) });
	ASSERT_FALSE(item.IsEmpty());
	EXPECT_TRUE(Call(item, wxT("IsNew")).GetBoolean()) << "it is a new object until written";
	EXPECT_TRUE(Call(Get(item, wxT("Ref")), wxT("IsEmpty")).GetBoolean()) << "a new object's Ref is empty, as ever";
	EXPECT_FALSE(Get(item, wxT("IsFolder")).GetBoolean());

	Set(item, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	std::string refused = Refusal([&] { Call(item, wxT("Write")); });
	ASSERT_EQ(refused, std::string());

	const ibValue ref = RefOf(products, kKnownId);
	EXPECT_FALSE(Call(item, wxT("IsNew")).GetBoolean());
	EXPECT_TRUE(Get(item, wxT("Ref")) == ref) << "written, the object's Ref is the reference with the identifier given";
	EXPECT_EQ(RowsUnder(products, kKnownId), 1);

	// ...and the reference now opens that object.
	ibValue opened = Call(ref, wxT("GetObject"));
	EXPECT_EQ(Get(opened, wxT("Description")).GetString(), ibString(wxT("Bolt")));

	// A second write is a rewrite of the same row, not another one.
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt M6"))));
	refused = Refusal([&] { Call(item, wxT("Write")); });
	ASSERT_EQ(refused, std::string());
	EXPECT_EQ(RowsUnder(products, kKnownId), 1);
}

TEST_F(CreateWithGivenIdFix, CreateFolder_IdentifierGiven_WritesAFolderUnderIt)
{
	ibSessionScope bound(session.get());

	ibValue folder = Call(Manager(products), wxT("CreateFolder"), { GuidValue(kKnownId) });
	ASSERT_FALSE(folder.IsEmpty());
	EXPECT_TRUE(Get(folder, wxT("IsFolder")).GetBoolean());
	Set(folder, wxT("Code"), ibValue(ibString(wxT("F-1"))));
	Set(folder, wxT("Description"), ibValue(ibString(wxT("Fasteners"))));
	const std::string refused = Refusal([&] { Call(folder, wxT("Write")); });
	ASSERT_EQ(refused, std::string());
	const ibValue ref = RefOf(products, kKnownId);
	EXPECT_TRUE(Get(folder, wxT("Ref")) == ref);

	// An item written under ITS identifier - given as text this time - names the folder by the folder's: no table of
	// identities between.
	ibValue item = Call(Manager(products), wxT("CreateItem"), { ibValue(kOtherId) });
	Set(item, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	Set(item, wxT("Parent"), RefOf(products, kKnownId));
	const std::string itemRefused = Refusal([&] { Call(item, wxT("Write")); });
	ASSERT_EQ(itemRefused, std::string());
	ibValue opened = Call(RefOf(products, kOtherId), wxT("GetObject"));
	EXPECT_TRUE(Get(opened, wxT("Parent")) == ref);
}

TEST_F(CreateWithGivenIdFix, CreateDocument_IdentifierGiven_WritesTheRowUnderIt)
{
	ibSessionScope bound(session.get());

	ibValue document = Call(Manager(order), wxT("CreateDocument"), { GuidValue(kKnownId) });
	ASSERT_FALSE(document.IsEmpty());
	EXPECT_TRUE(Call(document, wxT("IsNew")).GetBoolean());
	Set(document, wxT("Number"), ibValue(ibString(wxT("ORD-1"))));
	Set(document, wxT("Date"), ibValue(ibDateTime(2025, 7, 1, 10, 0, 0)));
	const std::string refused = Refusal([&] { Call(document, wxT("Write")); });
	ASSERT_EQ(refused, std::string());
	EXPECT_TRUE(Get(document, wxT("Ref")) == RefOf(order, kKnownId));
	EXPECT_EQ(RowsUnder(order, kKnownId), 1);
}

TEST_F(CreateWithGivenIdFix, CreateItem_NothingOrNilGiven_MintsAnIdentityOfItsOwn)
{
	ibSessionScope bound(session.get());

	std::vector<ibValue> items = {
		Call(Manager(products), wxT("CreateItem")),
		Call(Manager(products), wxT("CreateItem"), { GuidValue(ibString()) }),
		Call(Manager(products), wxT("CreateItem"), { ibValue(ibString()) }),
	};
	std::set<ibString> minted;
	for (std::size_t n = 0; n < items.size(); ++n) {
		ASSERT_FALSE(items[n].IsEmpty());
		Set(items[n], wxT("Code"), ibValue(ibString::Format(wxT("P-%d"), static_cast<int>(n + 1))));
		Set(items[n], wxT("Description"), ibValue(ibString(wxT("Bolt"))));
		const std::string refused = Refusal([&] { Call(items[n], wxT("Write")); });
		ASSERT_EQ(refused, std::string());
		const ibValue ref = Get(items[n], wxT("Ref"));
		EXPECT_FALSE(Call(ref, wxT("IsEmpty")).GetBoolean());
		minted.insert(GuidOf(Call(ref, wxT("GetGuid"))).str());
	}
	EXPECT_EQ(minted.size(), items.size()) << "each one an identity of its own";
}

TEST_F(CreateWithGivenIdFix, Write_IdentifierTaken_IsRefusedByTheKey)
{
	ibSessionScope bound(session.get());

	ibValue first = Call(Manager(products), wxT("CreateItem"), { GuidValue(kKnownId) });
	Set(first, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(first, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	ASSERT_EQ(Refusal([&] { Call(first, wxT("Write")); }), std::string());

	// A creator makes the object - nothing is read for it; the write inserts, and the key holds one row per identifier.
	for (const wxChar* creator : { wxT("CreateItem"), wxT("CreateFolder") }) {
		ibValue second = Call(Manager(products), creator, { GuidValue(kKnownId) });
		ASSERT_FALSE(second.IsEmpty()) << creator;
		Set(second, wxT("Code"), ibValue(ibString(wxT("P-2"))));
		Set(second, wxT("Description"), ibValue(ibString(wxT("Nut"))));
		const std::string refused = Refusal([&] { Call(second, wxT("Write")); });
		EXPECT_NE(refused, std::string()) << creator << ": a second row under a taken identifier";
		EXPECT_TRUE(Call(second, wxT("IsNew")).GetBoolean()) << creator << ": a refused write leaves the object new";
	}
	EXPECT_EQ(RowsUnder(products, kKnownId), 1);
	ibValue opened = Call(RefOf(products, kKnownId), wxT("GetObject"));
	EXPECT_EQ(Get(opened, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the row written first is as it was";
}

TEST_F(CreateWithGivenIdFix, CreateItem_TextThatIsNoGuid_IsRefused)
{
	ibSessionScope bound(session.get());

	for (const ibValue& given : { ibValue(ibString(wxT("P-1"))), ibValue(42) }) {
		const std::string refused = Refusal([&] { Call(Manager(products), wxT("CreateItem"), { given }); });
		EXPECT_NE(refused.find("is neither a reference nor a GUID"), std::string::npos) << refused;
	}
}

// A SKIPPED OWNER IS NO OWNER: GetForm("Name", , id) names the form's key alone. Undefined was converted to a control there
// and refused as a value of the wrong type, so a key could not be given without an owner (2026-12-30).
TEST_F(CreateWithGivenIdFix, GetForm_OwnerSkipped_IsAskedForByItsKeyAlone)
{
	ibSessionScope bound(session.get());

	const std::string refused = Refusal([&] { Call(Manager(products), wxT("GetForm"), { ibValue(ibString(wxT("NoSuchForm"))), ibValue(), GuidValue(kKnownId) }); });
	EXPECT_NE(refused.find("NoSuchForm"), std::string::npos) << "the form is what is missing: " << refused;
}

// A REFERENCE THAT HAS READ ITS OBJECT READS IT AGAIN ONCE THE OBJECT IS WRITTEN (#846). The session keeps one
// reference per object, and the one that read the row kept it: every holder, and every reference to the same
// object made afterwards, went on reading the values from before the write until the session let it go.
TEST_F(CreateWithGivenIdFix, Write_AReferenceThatReadTheObject_ReadsWhatWasWritten)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kKnownId) });
	Set(item, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());

	const ibValue ref = RefOf(products, kKnownId);
	ASSERT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the reference has read the row";

	// The object opened from that reference, changed and written, as a module does it.
	ibValue opened = Call(ref, wxT("GetObject"));
	Set(opened, wxT("Description"), ibValue(ibString(wxT("Bolt M6"))));
	ASSERT_EQ(Refusal([&] { Call(opened, wxT("Write")); }), std::string());

	EXPECT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt M6")))
		<< "the reference held across the write";
	EXPECT_EQ(Get(RefOf(products, kKnownId), wxT("Description")).GetString(), ibString(wxT("Bolt M6")))
		<< "a reference made after the write";
	EXPECT_EQ(ref.GetString(), ibString(wxT("Bolt M6"))) << "what the reference says of itself";
}

// …and not before the write is durable. OnWrite runs after the row went in and before the commit: a reference asked
// there, the write then refused, must not go on holding the row that never was.
TEST_F(CreateWithGivenIdFix, Write_RefusedAfterTheReferenceWasAsked_ItReadsWhatTheBaseHolds)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kKnownId) });
	Set(item, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());

	const ibValue ref = RefOf(products, kKnownId);
	ASSERT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the reference has read the row";

	ibValue opened = Call(ref, wxT("GetObject"));
	Set(opened, wxT("Description"), ibValue(ibString(wxT("Bolt M6"))));
	Call(Get(opened, wxT("AdditionalProperties")), wxT("Insert"), { ibValue(ibString(wxT("Refuse"))), ibValue(true) });
	ASSERT_NE(Refusal([&] { Call(opened, wxT("Write")); }), std::string()) << "OnWrite refused the write";
	EXPECT_EQ(Call(Get(opened, wxT("AdditionalProperties")), wxT("Get"), { ibValue(ibString(wxT("Seen"))) }).GetString(),
		ibString(wxT("Bolt"))) << "the handler asked the reference before the commit: what it had read";

	EXPECT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the reference held across the refusal";
	EXPECT_EQ(Get(RefOf(products, kKnownId), wxT("Description")).GetString(), ibString(wxT("Bolt")))
		<< "a reference made after the refusal";
}

// …and a write committed inside a transaction that is then rolled back: its commit only counted the level down, so
// the reference that read the written row inside goes back to what the base holds once the transaction is gone.
TEST_F(CreateWithGivenIdFix, Write_InATransactionRolledBack_TheReferenceReadsWhatTheBaseHolds)
{
	ibSessionScope bound(session.get());

	ibValue item = Call(Manager(products), wxT("CreateItem"), { GuidValue(kKnownId) });
	Set(item, wxT("Code"), ibValue(ibString(wxT("P-1"))));
	Set(item, wxT("Description"), ibValue(ibString(wxT("Bolt"))));
	ASSERT_EQ(Refusal([&] { Call(item, wxT("Write")); }), std::string());

	const ibValue ref = RefOf(products, kKnownId);
	ASSERT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the reference has read the row";

	// Nothing between the two ends the test early: the transaction is rolled back whatever was found inside it.
	ses_query->BeginTransaction();
	ibValue opened = Call(ref, wxT("GetObject"));
	Set(opened, wxT("Description"), ibValue(ibString(wxT("Bolt M6"))));
	EXPECT_EQ(Refusal([&] { Call(opened, wxT("Write")); }), std::string());
	EXPECT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt M6"))) << "inside, the row as written";
	ses_query->RollBack();

	EXPECT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt"))) << "the transaction gave the row back";
	EXPECT_EQ(Get(RefOf(products, kKnownId), wxT("Description")).GetString(), ibString(wxT("Bolt")))
		<< "a reference made after the rollback";

	// Committed, the outer transaction keeps the write, and the reference reads it.
	ses_query->BeginTransaction();
	opened = Call(ref, wxT("GetObject"));
	Set(opened, wxT("Description"), ibValue(ibString(wxT("Bolt M8"))));
	EXPECT_EQ(Refusal([&] { Call(opened, wxT("Write")); }), std::string());
	ses_query->Commit();

	EXPECT_EQ(Get(ref, wxT("Description")).GetString(), ibString(wxT("Bolt M8"))) << "the transaction kept the row";
}

// …and once the object is deleted, it no longer reads the row that is gone. A document: deleting a catalog item also
// clears the parent column of its children, which is a write of its own and not what this pins.
TEST_F(CreateWithGivenIdFix, Delete_AReferenceThatReadTheObject_NoLongerFindsIt)
{
	ibSessionScope bound(session.get());

	ibValue document = Call(Manager(order), wxT("CreateDocument"), { GuidValue(kKnownId) });
	Set(document, wxT("Number"), ibValue(ibString(wxT("ORD-1"))));
	Set(document, wxT("Date"), ibValue(ibDateTime(2025, 7, 1, 10, 0, 0)));
	ASSERT_EQ(Refusal([&] { Call(document, wxT("Write")); }), std::string());

	const ibValue ref = RefOf(order, kKnownId);
	ASSERT_EQ(Get(ref, wxT("Number")).GetString(), ibString(wxT("ORD-1"))) << "the reference has read the row";

	ASSERT_EQ(Refusal([&] { Call(Call(ref, wxT("GetObject")), wxT("Delete")); }), std::string());
	ASSERT_EQ(RowsUnder(order, kKnownId), 0);

	EXPECT_NE(Get(ref, wxT("Number")).GetString(), ibString(wxT("ORD-1"))) << "the reference still reads the deleted row";
}

// THE WHOLE COMPOSITION OF A REPORT GOES THROUGH A FILE and is the same one; a file of something else is refused, whatever it holds.
TEST_F(CreateWithGivenIdFix, ACompositionGoesThroughAFile)
{
	ibSessionScope bound(session.get());
	ibCompositionDescription composition;
	composition.m_query = wxT("SELECT R.Item AS Item, R.Amount AS Amount FROM AccumulationRegister.Sales.Turnovers(&From, &To) AS R");
	composition.m_parameters.emplace_back().m_name = wxT("From");
	composition.GetCompositionSettingsDesc().m_filter.Append(wxT("Item"), ibComparisonKind_Equal, ibStoreValue(ibValue(ibString(wxT("Tea")))));
	composition.m_variants.emplace_back().m_name = wxT("ByManager");

	const ibString text = ibWriteCompositionText(composition, cfg.get());
	EXPECT_TRUE(text.StartsWith(wxT("{"))) << "JSON, as any text of a value is: " << text;
	EXPECT_TRUE(ibReadCompositionText(text) == composition) << text;
	for (const ibString& other : { ibString(wxT("{}")), ibString(wxT("not JSON")), ibString(wxT("\"Tea\"")) })
		EXPECT_THROW(ibReadCompositionText(other), ibCoreException) << other;
}

// WHATEVER A PROGRAM KEEPS UNDER A NAME COMES BACK AS IT WAS, a reference as well, by itself and in a structure: its type is the
// application's, and it is the application that makes it again. The object gone, the reference is still that reference.
TEST_F(CreateWithGivenIdFix, KeptUnderAName_AReferenceIsGivenBack)
{
	ibSessionScope bound(session.get());
	db->RunQuery(wxT("%s"), wxT("CREATE TABLE sys_settings (entryKey TEXT PRIMARY KEY, category INTEGER, objectKey TEXT, settingKey TEXT DEFAULT '', ")
		wxT("userKey TEXT DEFAULT '', changed TEXT, dataSize INTEGER, binaryData BLOB)"));

	ibValue document = Call(Manager(order), wxT("CreateDocument"), { GuidValue(kKnownId) });
	Set(document, wxT("Number"), ibValue(ibString(wxT("ORD-1"))));
	Set(document, wxT("Date"), ibValue(ibDateTime(2025, 7, 1, 10, 0, 0)));
	ASSERT_EQ(Refusal([&] { Call(document, wxT("Write")); }), std::string());
	const ibValue ref = RefOf(order, kKnownId);

	const ibValuePtr<ibValueStructure> chosen(new ibValueStructure());
	chosen->Insert(ibString(wxT("Basis")), ref);
	chosen->Insert(ibString(wxT("Copies")), ibValue(2));
	ibSaveCustomSettings(wxT("Printing"), chosen);
	ibSaveCustomSettings(wxT("Last order"), ref);

	const ibValue restored = ibRestoreCustomSettings(wxT("Printing"));
	EXPECT_TRUE(Get(restored, wxT("Basis")) == ref);
	EXPECT_EQ(Get(Get(restored, wxT("Basis")), wxT("Number")).GetString(), ibString(wxT("ORD-1"))) << "it reads its object, as any reference does";
	EXPECT_EQ(Get(restored, wxT("Copies")).GetInteger(), 2);
	EXPECT_TRUE(ibRestoreCustomSettings(wxT("Last order")) == ref);

	ASSERT_EQ(Refusal([&] { Call(Call(ref, wxT("GetObject")), wxT("Delete")); }), std::string());
	EXPECT_TRUE(ibRestoreCustomSettings(wxT("Last order")) == ref) << "the object is gone, and which one it was is still known";

	ibSaveCustomSettings(wxT("Last order"), ibValue());
	EXPECT_EQ(ibRestoreCustomSettings(wxT("Last order")).GetType(), ibValueTypes::TYPE_EMPTY);
}
