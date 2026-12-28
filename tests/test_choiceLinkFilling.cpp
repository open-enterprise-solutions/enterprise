// =============================================================================
// A NEW OBJECT WHOSE Filling SETS A FIELD THAT GOVERNS A CHOICE LINK.
//
// A value written to a field empties what was chosen within it, so the write reads the links of its neighbours. Read in
// a running application, a link used to ask whether its neighbour was still there - of a new record of the same object,
// filled by the same Filling: the handler set the field again, and so on until the stack ran out. A link is checked
// against its neighbours where the application is edited; a running one keeps the links it was saved with.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <memory>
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
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/objCtor.h"
#include "backend/propertyManager/property/propertyChoiceLink.h"
#include "backend/propertyManager/propertyObject.h"
#include "backend/session/session.h"
#include "backend/session/sessionHolder.h"
#include "backend/session/sessionRegistry.h"
#include "backend/userInfo.h"
#include "core/description/choiceLinkDescription.h"
#include "core/serialize/dataBuilder.h"

namespace {

const ibString kFillsTheGoverningField =
	wxT("Procedure Filling(Source, StandardProcessing) {\n")
	wxT("\tCounterparty = Catalogs.Counterparties.EmptyRef();\n")
	wxT("\tThisObject.Describe();\n")
	wxT("}\n")
	wxT("Procedure Describe() Public {\n")
	wxT("\tDescription = \"filled\";\n")
	wxT("}\n");

struct ChoiceLinkFilling : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog*   counterparties = nullptr;
	ibValueMetaObjectCatalog*   contracts      = nullptr;
	ibValueMetaObjectCatalog*   orders         = nullptr;
	ibValueMetaObjectAttribute* contract       = nullptr;   // within the order's Counterparty
	ibValueMetaObjectRole*      role           = nullptr;
	std::shared_ptr<ibSession>  session;

	ibValueMetaObjectAttribute* Reference(ibValueMetaObject* owner, const ibString& name, const ibValueMetaObject* to) {
		auto* attribute = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, owner, false));
		if (attribute != nullptr) {
			attribute->SetName(name);
			attribute->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(to->GetAppMetaId(), clsid_metaclass(to->GetClassType())));
		}
		return attribute;
	}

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
		counterparties = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		contracts = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		orders = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, root, false));
		role = dynamic_cast<ibValueMetaObjectRole*>(cfg->CreateMetaObject(g_metaRoleCLSID, root, false));
		ASSERT_TRUE(counterparties != nullptr && contracts != nullptr && orders != nullptr && role != nullptr);
		counterparties->SetName(wxT("Counterparties"));
		contracts->SetName(wxT("Contracts"));
		orders->SetName(wxT("Orders"));
		role->SetName(wxT("Loader"));
		ASSERT_TRUE(root->SetRight(wxT("Administration"), role->GetAppMetaId(), false));

		ibValueMetaObjectAttribute* owner = Reference(contracts, wxT("Counterparty"), counterparties);
		ibValueMetaObjectAttribute* counterparty = Reference(orders, wxT("Counterparty"), counterparties);
		contract = Reference(orders, wxT("Contract"), contracts);
		ASSERT_TRUE(owner != nullptr && counterparty != nullptr && contract != nullptr);

		ibChoiceParameterLinksDescription links;
		ibChoiceParameterLinkDescription row;
		row.m_parameter = owner->GetAppMetaId();
		row.m_source.AppendSource(counterparty->GetMetaId());
		row.m_onChange = ibChoiceParameterOnChange::Clear;
		links.m_rows.push_back(row);
		ibDataValue node;
		ASSERT_TRUE(ibChoiceLinkDescriptionMemory::WriteNode(node, links));
		ibProperty* property = contract->GetProperty(wxT("ChoiceParameterLinks"));
		ASSERT_NE(property, nullptr);
		ASSERT_TRUE(property->SetNodeValue(node));

		const ibValueMetaObjectModule* module = orders->GetObjectModule();
		ASSERT_NE(module, nullptr);
		const_cast<ibValueMetaObjectModule*>(module)->SetModuleText(kFillsTheGoverningField);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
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
};

} // namespace

// A new object is not filled (#413): Filling runs when code asks for it with Fill, or when the object is entered from
// another one.
TEST_F(ChoiceLinkFilling, ANewObjectIsFilledOnceAndKeepsItsLinks)
{
	ibSessionScope bound(session.get());
	ibValue order;
	try {
		order = Call(Manager(orders), wxT("CreateItem"));
	}
	catch (const ibBackendException& err) {
		FAIL() << err.GetErrorDescription().ToStdString();
	}
	const long description = order.FindProp(wxT("Description"));
	ASSERT_NE(description, wxNOT_FOUND);
	ibValue filled;
	order.GetPropVal(description, filled);
	EXPECT_TRUE(filled.GetString().IsEmpty()) << "a new object is not filled";

	try {
		Call(order, wxT("Fill"), { ibValue() });
	}
	catch (const ibBackendException& err) {
		FAIL() << err.GetErrorDescription().ToStdString();
	}
	order.GetPropVal(description, filled);
	EXPECT_EQ(filled.GetString(), ibString(wxT("filled")));
	EXPECT_EQ(contract->GetChoiceParameterLinks().m_rows.size(), 1u);
}

// …AND ENTERED FROM ANOTHER ONE it is whole as Filling runs: a method of its module is called through the object, as another module
// it is handed to calls one. Its names were the module's only after the handler: "'Describe' is not in CatalogObject" (2026-12-28).
TEST_F(ChoiceLinkFilling, AnObjectEnteredOnABasisHasItsModulesMethodsAsItIsFilled)
{
	ibSessionScope bound(session.get());
	try {
		ibValue basis = Call(Manager(orders), wxT("CreateItem"));
		ibValueRecordDataObjectRef* source = nullptr;
		ASSERT_TRUE(basis.ConvertToValue(source));
		const ibValueMetaObjectRecordDataMutableRef* const kind = orders;   // as Generate enters it
		const ibValuePtr<ibValueRecordDataObjectRef> entered = kind->CreateObjectValue(source, true);
		ASSERT_NE(entered, nullptr);
		ibValue filled;
		entered->GetPropVal(entered->FindProp(wxT("Description")), filled);
		EXPECT_EQ(filled.GetString(), ibString(wxT("filled")));
	}
	catch (const ibBackendException& err) {
		FAIL() << err.GetErrorDescription().ToStdString();
	}
}
