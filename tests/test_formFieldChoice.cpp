// =============================================================================
// OES Enterprise — what is chosen into a form's field (issue #259).
//
// A form is a SOURCE over its own attributes (ibValueForm : ibSourceDataObject): its explorer is made of them, and a
// hop is an attribute's id. A form's own attribute carries no link — one reached through the dot could not be given
// any — so a link on a form lives on its CONTROL, a field or a table column, and the form is the source its paths are
// read in. These pin:
//
//   * a control's own rows are read off the form (ibChoiceLinkResolver::ResolveParameters, the form as the holder);
//   * they are offered what the form reaches — never the field the control is bound to;
//   * a value written through a control empties the controls whose own rows name its field, unless the row says
//     Keep, on a change only (ibTypeControlFactory::ClearLinked);
//   * a choice parameter holds a fixed value (#773) and narrows by it where no link filled its field (written and read
//     over MCP: test_choiceLinkClear.cpp).
//   * the object a form edits offers its own reference, and a choice is narrowed to what belongs to that item (#877).
//
// An Input field's own word and own links, saved and loaded: test_formField.cpp.
//
// DB-FREE AND UI-FREE: a fresh ibMetaDataApplicationFile that is never run, a form made in the test on a session with
// a frame (framedSession.h). The last part runs its application over an empty base in memory: an object is made there.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/init.h>
#include <wx/log.h>                                  // wxLogStderr — a warning must not become a modal box

#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/choiceLinkResolver.h"
#include "backend/propertyManager/property/propertyChoiceLink.h"
#include "backend/choiceHolder.h"   // ibChoiceHolderFields — what a row may read
#include "backend/propertyManager/property/propertyOwner.h"
#include "backend/compiler/compileCode.h"         // the code style RunDatabase sets - put back as it was found
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/partial/catalog.h"
#include "backend/query/columnLayout.h"          // ColumnFieldNames — a table's columns
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/appData.h"                      // the environment a form is made in
#include "core/serialize/dataBuilder.h"
#include "backend/metadataSerialization.h"           // ibSerializeValue — a row's fixed value

#include "frmserver/visualView/ctrl/frame.h"         // ibControlFrame — what a value is written through
#include "frmserver/visualView/ctrl/typeControl.h"
#include "frmserver/visualView/ctrl/field.h"         // g_controlFieldCLSID
#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "frmserver/mcp/mcpTool.h"                   // ibMcpSetProperty — a row written as MCP writes it
#include "framedSession.h"                           // KeyFrame, FramedSession — the frame a form is born against

#include <algorithm>
#include <memory>

namespace {

// A row: `parameter` (a field of what is chosen) takes its value from `source` (an attribute of the form).
ibChoiceParameterLinkDescription Row(const ibAppMetaId& parameter, const ibFormId& source,
	ibChoiceParameterOnChange onChange = ibChoiceParameterOnChange::Clear)
{
	ibChoiceParameterLinkDescription row;
	row.m_parameter = parameter;
	row.m_source.AppendSource(source);
	row.m_onChange = onChange;
	return row;
}

// A form made in the test answers with the test's application, as a form opened from one does.
struct ChoiceForm : ibValueForm {
	const ibMetaData* m_metaData = nullptr;
	const ibMetaData* GetMetaData() const override { return m_metaData; }
	// The class of a form: this subclass is registered nowhere, and a choice names the place it reads in by its class.
	ibClassId GetClassType() const override { return g_controlFormCLSID; }
};

// The contracts catalog, whose Counterparty and Organisation a contract's choice is narrowed by — and a form with a
// counterparty, an organisation and a contract of its own.
struct FormAttributeChoice : ::testing::Test {
	wxInitializer m_wxInit;
	const short m_codeStyle = ibCompileCode::GetCodeStyle();   // RunDatabase sets the application's; the binary runs on in its own
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibMetaDataApplicationFile cfg;

	ibValueMetaObject* contracts = nullptr;
	ibTypeDescription contractRef;   // what a contract's field chooses: a parameter is named by its fields
	ibValueMetaObjectAttributeBase* contractCounterparty = nullptr;   // parameters: fields of the chosen contract
	ibValueMetaObjectAttributeBase* contractOrganisation = nullptr;

	// A form is born against its session's frame (framedSession.h).
	std::shared_ptr<FramedSession> session;
	std::unique_ptr<KeyFrame> frame;
	std::unique_ptr<ibSessionScope> scope;

	ChoiceForm* form = nullptr;
	ibValue formValue;   // holds the form
	ibFormAttributeValue* counterparty = nullptr;
	ibFormAttributeValue* organisation = nullptr;
	ibFormAttributeValue* contract = nullptr;

	ibValueMetaObjectAttributeBase* Attribute(ibValueMetaObject* owner, const wxString& name) {
		auto* attribute = dynamic_cast<ibValueMetaObjectAttributeBase*>(cfg.CreateMetaObject(g_metaAttributeCLSID, owner, false));
		if (attribute != nullptr)
			attribute->SetName(name);
		return attribute;
	}

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());
		if (ibApplicationInstance::Get() == nullptr && !ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";

		contracts = cfg.CreateMetaObject(g_metaCatalogCLSID, cfg.GetRootMetaObject(), /*runObject*/ false);
		ASSERT_NE(contracts, nullptr);
		contracts->SetName(wxT("Contracts"));
		contractCounterparty = Attribute(contracts, wxT("Counterparty"));
		contractOrganisation = Attribute(contracts, wxT("Organisation"));
		ASSERT_TRUE(contractCounterparty && contractOrganisation);

		// The application runs in memory, so a reference to the contracts is a type it makes: what is chosen names
		// the parameter (ibChoiceTargetFieldName), and an unmade type names nothing.
		ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
		ASSERT_NE(pool, nullptr);
		db = std::make_shared<ibDatabaseLayerSQLite>();
		ASSERT_TRUE(db->Open(wxT(":memory:")));
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);
		ASSERT_TRUE(cfg.RunDatabase()) << "the application in memory did not run";
		contractRef.SetDefaultMetaType(reference_to_clsid(contracts->GetAppMetaId(), clsid_metaclass(contracts->GetClassType())));

		session = std::make_shared<FramedSession>(wxT("form-attribute-choice"), ibSessionKind::Workspace);
		frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
		session->Attach(frame.get());
		scope = std::make_unique<ibSessionScope>(session.get());

		form = new ChoiceForm();
		formValue = ibValue(static_cast<ibValue*>(form));
		form->m_metaData = &cfg;
		counterparty = form->AddAttribute(wxT("Counterparty"), g_valueStringCLSID, ibValue(ibString(wxT("Acme"))));
		organisation = form->AddAttribute(wxT("Organisation"), g_valueStringCLSID, ibValue(ibString(wxT("Our firm"))));
		contract = form->AddAttribute(wxT("Contract"), g_valueStringCLSID, ibValue(ibString(wxT("No. 7"))));
		ASSERT_TRUE(counterparty && organisation && contract);
	}

	void TearDown() override {
		formValue = ibValue();
		scope.reset();
		frame.reset();
		session.reset();
		cfg.CloseDatabase();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	ibString ValueOf(const ibFormAttributeValue* attribute) const {
		ibValue value;
		attribute->GetValueByPath({}, value);
		return value.GetString();
	}
};

} // namespace

// The form lists its attributes, and a control's own rows naming them are read off it — the form is their source.
TEST_F(FormAttributeChoice, TheFormIsTheSourceAControlsRowsAreReadIn)
{
	const ibSourceDataObject::ibSourceExplorer* fields = form->GetSourceExplorer();
	ASSERT_NE(fields, nullptr);
	EXPECT_EQ(fields->GetHelperCount(), 3u);
	ASSERT_NE(fields->FindById(contract->GetId()), nullptr);
	EXPECT_TRUE(fields->FindById(contract->GetId())->GetSourceName() == wxT("Contract"));

	ibChoiceParameterLinksDescription rows;
	rows.SetRow(Row(contractCounterparty->GetAppMetaId(), counterparty->GetId()));
	rows.SetRow(Row(contractOrganisation->GetAppMetaId(), organisation->GetId()));

	ibChoiceCondition condition;
	ibChoiceLinkResolver::ResolveParameters(rows, ibChoiceHolder(form), contractRef, condition);

	ASSERT_EQ(condition.m_parameters.size(), 2u);
	EXPECT_TRUE(condition.m_parameters.at(wxT("Counterparty")).GetString() == wxT("Acme"));
	EXPECT_TRUE(condition.m_parameters.at(wxT("Organisation")).GetString() == wxT("Our firm"));
}

namespace {

// A field on the form, bound to `attribute`, as the studio's add makes one.
ibTypeControlFactory* BoundField(ibValueForm* form, const ibFormAttributeValue* attribute)
{
	ibTypeControlFactory* control = dynamic_cast<ibTypeControlFactory*>(form->NewObject(g_controlFieldCLSID, form));
	if (control != nullptr)
		control->SetDefaultSourceType(ibSourceDescription(attribute->GetId()));
	return control;
}

ibPropertyChoiceParameterLinks* OwnRows(ibTypeControlFactory* control)
{
	ibPropertyObject* frame = dynamic_cast<ibPropertyObject*>(control);
	return frame != nullptr ? dynamic_cast<ibPropertyChoiceParameterLinks*>(frame->GetProperty(wxT("ChoiceParameterLinks"))) : nullptr;
}

} // namespace

// A control's own rows are offered what the form reaches — never the field it is bound to.
TEST_F(FormAttributeChoice, AControlIsOfferedWhatTheFormReaches)
{
	ibTypeControlFactory* control = BoundField(form, contract);
	ASSERT_NE(control, nullptr);
	ASSERT_NE(OwnRows(control), nullptr);

	const std::vector<ibChoiceHolderField> sources = ibChoiceHolderFields(OwnRows(control)->GetPropertyObject());
	ASSERT_EQ(sources.size(), 2u);
	EXPECT_TRUE(sources[0].m_spelled == wxT("Counterparty"));
	EXPECT_TRUE(sources[1].m_spelled == wxT("Organisation"));
	EXPECT_EQ(sources[1].m_path.GetHopCount(), 1u);
}

// Another organisation is typed into ITS field: the contract field, whose OWN row reads the organisation, is emptied
// through its own door — the attribute itself declares nothing. The same organisation again, and a row that says Keep,
// empty nothing.
TEST_F(FormAttributeChoice, AControlsOwnRowEmptiesItsFieldWhenTheFieldItNamesChanges)
{
	ibTypeControlFactory* contractField = BoundField(form, contract);
	ibControlFrame* organisationField = dynamic_cast<ibControlFrame*>(BoundField(form, organisation));
	ASSERT_NE(contractField, nullptr);
	ASSERT_NE(organisationField, nullptr);
	ASSERT_NE(OwnRows(contractField), nullptr);

	ibChoiceParameterLinksDescription clear;
	clear.SetRow(Row(contractOrganisation->GetAppMetaId(), organisation->GetId()));
	OwnRows(contractField)->SetValue(clear);

	organisationField->SetControlValue(ibValue(ibString(wxT("Another firm"))));
	EXPECT_TRUE(ValueOf(contract).IsEmpty());

	contract->SetValueByPath({}, ibValue(ibString(wxT("No. 9"))));
	organisationField->SetControlValue(ibValue(ibString(wxT("Another firm"))));
	EXPECT_TRUE(ValueOf(contract) == wxT("No. 9"));

	ibChoiceParameterLinksDescription keep;
	keep.SetRow(Row(contractOrganisation->GetAppMetaId(), organisation->GetId(), ibChoiceParameterOnChange::Keep));
	OwnRows(contractField)->SetValue(keep);
	organisationField->SetControlValue(ibValue(ibString(wxT("Our firm"))));
	EXPECT_TRUE(ValueOf(contract) == wxT("No. 9"));
}

namespace {

// A choice parameter of `parameter` holding `value`.
ibChoiceParameterDescription Fixed(const ibAppMetaId& parameter, const ibValue& value)
{
	ibChoiceParameterDescription row;
	row.m_parameter = parameter;
	ibSerializeValue(value, row.m_value);
	return row;
}

} // namespace

// A choice parameter narrows by the value it holds, beside a link reading a field of the form: only the contracts not
// closed, of this counterparty (#773).
TEST_F(FormAttributeChoice, AChoiceParameterNarrowsByItsValue)
{
	ibValueMetaObjectAttributeBase* closed = Attribute(contracts, wxT("Closed"));
	ASSERT_NE(closed, nullptr);
	closed->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_BOOLEAN);

	ibChoiceParameterLinksDescription links;
	links.SetRow(Row(contractCounterparty->GetAppMetaId(), counterparty->GetId()));
	ibChoiceParametersDescription params;
	params.SetRow(Fixed(closed->GetAppMetaId(), ibValue(false)));

	ibChoiceCondition condition;
	ibChoiceLinkResolver::ResolveParameters(links, ibChoiceHolder(form), contractRef, condition);
	ibChoiceLinkResolver::ResolveParameters(params, ibChoiceHolder(form), contractRef, condition);

	ASSERT_EQ(condition.m_parameters.size(), 2u);
	EXPECT_TRUE(condition.m_parameters.at(wxT("Counterparty")).GetString() == wxT("Acme"));
	const ibValue held = condition.m_parameters.at(wxT("Closed"));
	EXPECT_EQ(held.GetType(), ibValueTypes::TYPE_BOOLEAN);
	EXPECT_FALSE(held.GetBoolean());
}

// A link wins where its field is filled: a choice parameter of the same field stands aside — and stands where nothing
// filled it (#773, as the links and the parameters are read for one word).
TEST_F(FormAttributeChoice, ALinkWinsOverAChoiceParameterWhereItsFieldIsFilled)
{
	ibChoiceParameterLinksDescription links;
	links.SetRow(Row(contractCounterparty->GetAppMetaId(), counterparty->GetId()));
	ibChoiceParametersDescription params;
	params.SetRow(Fixed(contractCounterparty->GetAppMetaId(), ibValue(ibString(wxT("Fixed")))));

	ibChoiceCondition filled;
	ibChoiceLinkResolver::ResolveParameters(links, ibChoiceHolder(form), contractRef, filled);
	ibChoiceLinkResolver::ResolveParameters(params, ibChoiceHolder(form), contractRef, filled);
	ASSERT_EQ(filled.m_parameters.size(), 1u);
	EXPECT_TRUE(filled.m_parameters.at(wxT("Counterparty")).GetString() == wxT("Acme"));

	ibChoiceCondition alone;
	ibChoiceLinkResolver::ResolveParameters(params, ibChoiceHolder(form), contractRef, alone);
	ASSERT_EQ(alone.m_parameters.size(), 1u);
	EXPECT_TRUE(alone.m_parameters.at(wxT("Counterparty")).GetString() == wxT("Fixed"));
}

//*************************************************************************************************
//*                            What belongs to the item being edited (#877)                       *
//*************************************************************************************************

namespace {

// A company and the accounts it owns: the company's form has its Default account, which is one of its own accounts.
struct CompanyForm : ::testing::Test {
	wxInitializer m_wxInit;
	const short m_codeStyle = ibCompileCode::GetCodeStyle();   // RunDatabase sets the application's; the binary runs on in its own
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectCatalog* companies = nullptr;
	ibValueMetaObjectCatalog* accounts = nullptr;
	ibValueMetaObjectAttribute* defaultAccount = nullptr;

	std::shared_ptr<FramedSession> session;
	std::unique_ptr<KeyFrame> frame;
	std::unique_ptr<ibSessionScope> scope;
	ChoiceForm* form = nullptr;
	ibValue formValue, fieldValue;

	ibValueMetaObjectCatalog* Catalog(const wxString& name) {
		auto* catalog = dynamic_cast<ibValueMetaObjectCatalog*>(cfg->CreateMetaObject(g_metaCatalogCLSID, cfg->GetRootMetaObject(), false));
		if (catalog != nullptr)
			catalog->SetName(name);
		return catalog;
	}

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* const pool = ibApplicationInstance::GetConnectionPool();
		ASSERT_NE(pool, nullptr);
		db = std::make_shared<ibDatabaseLayerSQLite>();
		ASSERT_TRUE(db->Open(wxT(":memory:")));
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		companies = Catalog(wxT("Companies"));
		accounts = Catalog(wxT("Accounts"));
		ASSERT_TRUE(companies && accounts);
		auto* const owner = dynamic_cast<ibPropertyOwner*>(accounts->GetProperty(wxT("ListOwner")));
		ASSERT_NE(owner, nullptr);
		owner->SetValue(ibMetaDescription(companies->GetAppMetaId()));
		defaultAccount = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, companies, false));
		ASSERT_NE(defaultAccount, nullptr);
		defaultAccount->SetName(wxT("DefaultAccount"));
		defaultAccount->GetTypeDesc().SetDefaultMetaType(reference_to_clsid(accounts->GetAppMetaId(), clsid_metaclass(accounts->GetClassType())));
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
		ASSERT_GT(accounts->GetCatalogOwner()->GetClsidCount(), 0u);

		// The companies' table, empty: an item is looked for there by its guid. SQLite takes a column without a type.
		ibString columns;
		for (const ibValueMetaObjectAttributeBase* attribute : companies->GetGenericAttributeArrayObject())
			for (const ibString& column : ColumnFieldNames(*attribute->GetQueryColumn()))
				columns << (columns.IsEmpty() ? wxT("") : wxT(", ")) << column;
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + companies->GetQueryable()->GetQueryTableName() + wxT(" (") + columns + wxT(")"));

		session = std::make_shared<FramedSession>(wxT("company-form"), ibSessionKind::Workspace);
		frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
		session->Attach(frame.get());
		scope = std::make_unique<ibSessionScope>(session.get());
		ASSERT_NE(session->CreateRoot(cfg.get()), nullptr);   // an object runs its module
		ASSERT_TRUE(session->CompileRoot());
	}

	void TearDown() override {
		fieldValue = ibValue();
		formValue = ibValue();
		if (session != nullptr)
			session->ClearRoot();
		scope.reset();
		frame.reset();
		session.reset();
		if (cfg != nullptr)
			cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// The form over a company, its field bound to Object.DefaultAccount. The rows of that field.
	ibPropertyChoiceParameterLinks* Open(const ibValuePtr<ibValueRecordDataObjectRef>& company) {
		form = new ChoiceForm();
		formValue = ibValue(static_cast<ibValue*>(form));
		form->m_metaData = cfg.get();
		const ibValue held(static_cast<ibValue*>(company));
		const ibFormAttributeValue* const object = form->AddAttribute(wxT("Object"), held.GetClassType(), held);
		if (object == nullptr)
			return nullptr;
		ibValueFrame* const field = form->NewObject(g_controlFieldCLSID, form);
		fieldValue = ibValue(static_cast<ibValue*>(field));
		ibTypeControlFactory* const control = dynamic_cast<ibTypeControlFactory*>(field);
		ibSourceDescription path(object->GetId());
		path.AppendSource(defaultAccount->GetAppMetaId());
		control->SetDefaultSourceType(path);
		return OwnRows(control);
	}
};

} // namespace

// Written over MCP by the name it is offered under, said back under it, and the choice is of the item's own accounts.
TEST_F(CompanyForm, AChoiceIsNarrowedToWhatBelongsToTheItemEdited)
{
	const ibGuid guid = ibGuid::newGuid();
	const ibValuePtr<ibValueRecordDataObjectRef> company = companies->CreateObjectValue(ibObjectMode::OBJECT_ITEM, guid);
	ASSERT_TRUE(company);
	ibPropertyChoiceParameterLinks* const rows = Open(company);
	ASSERT_NE(rows, nullptr);

	ibDataNode params, said;
	params.Child(ibMcpValueArgument().Name()).SetValue(ibT("Owner"), ibString(wxT("Object.Ref")));
	ibString refusal;
	ASSERT_TRUE(ibMcpSetProperty(rows, params, said, refusal)) << refusal.ToStdString();
	ASSERT_EQ(rows->GetValueAsParameterLinksDesc().m_rows.size(), 1u);
	const auto row = said.FindChild(ibT("value"))->FindChild(ibT("Owner"));
	ASSERT_TRUE(row);
	EXPECT_EQ(row->GetValue<ibString>(ibT("from")), ibString(wxT("Object.Ref")));

	ibChoiceCondition condition;
	ibChoiceLinkResolver::ResolveParameters(rows->GetValueAsParameterLinksDesc(), ibChoiceHolder(form),
		accounts->GetDataReference()->GetTypeDesc(), condition);
	ASSERT_EQ(condition.m_parameters.size(), 1u);
	EXPECT_TRUE(condition.m_parameters.at(wxT("Owner")) == ibValue(company->GetSourceReference()));
	EXPECT_FALSE(condition.m_parameters.at(wxT("Owner")).IsEmpty());
}

// A company not written yet owns nothing: the choice is narrowed by the empty reference, not left whole.
TEST_F(CompanyForm, AnItemNotWrittenYetNarrowsByTheEmptyReference)
{
	const ibValuePtr<ibValueRecordDataObjectRef> company = companies->CreateObjectValue(ibObjectMode::OBJECT_ITEM);
	ASSERT_TRUE(company);
	ibPropertyChoiceParameterLinks* const rows = Open(company);
	ASSERT_NE(rows, nullptr);

	const std::vector<ibChoiceHolderField> sources = ibChoiceHolderFields(rows->GetPropertyObject());
	const auto own = std::find_if(sources.begin(), sources.end(),
		[](const ibChoiceHolderField& source) { return source.m_spelled == wxT("Object.Ref"); });
	ASSERT_NE(own, sources.end());

	ibChoiceParameterLinkDescription row;
	row.m_parameter = accounts->GetCatalogOwner()->GetAppMetaId();
	row.m_source = own->m_path;
	ibChoiceParameterLinksDescription desc;
	desc.SetRow(row);
	ibChoiceCondition condition;
	ibChoiceLinkResolver::ResolveParameters(desc, ibChoiceHolder(form), accounts->GetDataReference()->GetTypeDesc(), condition);
	ASSERT_EQ(condition.m_parameters.size(), 1u);
	EXPECT_TRUE(condition.m_parameters.at(wxT("Owner")).IsEmpty());
	EXPECT_EQ(condition.m_parameters.at(wxT("Owner")).GetClassType(), companies->GetDataReference()->GetTypeDesc().GetFirstClsid());
}

// AN ATTRIBUTE'S OWN ROW READS IT TOO - its holder's fields are the object's attributes, the reference among them.
TEST_F(CompanyForm, AnAttributesOwnRowReadsItsObjectsReference)
{
	ibDataNode params, said;
	params.Child(ibMcpValueArgument().Name()).SetValue(ibT("Owner"), ibString(wxT("Ref")));
	ibString refusal;
	ASSERT_TRUE(ibMcpSetProperty(defaultAccount->GetProperty(wxT("ChoiceParameterLinks")), params, said, refusal)) << refusal.ToStdString();

	const ibValuePtr<ibValueRecordDataObjectRef> company = companies->CreateObjectValue(ibObjectMode::OBJECT_ITEM, ibGuid::newGuid());
	ASSERT_TRUE(company);
	const ibChoiceCondition condition = ibChoiceLinkResolver::Resolve(ibChoiceHolder(static_cast<ibValueRecordDataObjectRef*>(company)),
		defaultAccount->GetAppMetaId(), defaultAccount->GetTypeDesc());
	ASSERT_EQ(condition.m_parameters.size(), 1u);
	EXPECT_TRUE(condition.m_parameters.at(wxT("Owner")) == ibValue(company->GetSourceReference()));
	EXPECT_FALSE(condition.m_parameters.at(wxT("Owner")).IsEmpty());
}
