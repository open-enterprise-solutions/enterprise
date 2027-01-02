// =============================================================================
// OES Enterprise — issue #650: a column chosen within a field of the object above it is emptied when
// that field changes, in every row.
//
// A column of a tabular section may carry a choice-parameter row whose source is a field of the
// object: `Goods.Contract`, filtered by the header's `Counterparty`, on change: Clear. The object's own
// write (ibValueRecordDataObject::SetValueByMetaId) asked ibChoiceLinkResolver::ClearLinked to empty
// what was chosen within the changed field, and that pass walked only the object's own fields — the
// header changed and every line kept a contract with the previous counterparty. Between two header
// fields, and between two cells of one row, the same link worked.
//
// Built the way a person builds it: an application in memory, the parameter row written through the
// attribute's own `ChoiceParameters` property (what the studio writes), and the values set through
// the object's and the section's own write — the road a form and a module both take.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <wx/init.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/propertyManager/propertyObject.h"
#include "core/description/choiceLinkDescription.h"
#include "core/serialize/dataBuilder.h"
#include "core/serialize/provider/jsonProvider.h"   // a tool's arguments, as they arrive
#include "backend/metadataSerialization.h"           // ibDeserializeValue — a row's fixed value
#include "backend/propertyManager/property/propertyChoiceLink.h"
#include "frmserver/mcp/mcpTool.h"                   // ibMcpReadChoiceParameters, ibMcpSayChoiceParameters

#include <cstring>
#include <optional>

namespace {

struct ChoiceLinkClear : ::testing::Test {
	wxInitializer                          m_wxInit;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES
	// (test_compiler.cpp), so TearDown puts it back, as the other fixtures that run an application do.
	const short                            m_codeStyle = ibCompileCode::GetCodeStyle();
	std::shared_ptr<ibDatabaseLayerSQLite> db;

	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObject*            counterparties = nullptr;
	ibValueMetaObject*            contracts      = nullptr;
	ibValueMetaObjectRecordData*  invoice        = nullptr;
	ibValueMetaObjectAttribute*   counterparty   = nullptr;   // header
	ibValueMetaObjectAttribute*   comment        = nullptr;   // header, governs nothing in the lines
	ibValueMetaObjectAttribute*   sample         = nullptr;   // header, a number or a string: gives Figure its type
	ibValueMetaObjectAttribute*   figure         = nullptr;   // header, linked by type to Sample
	ibValueMetaObject*            goods          = nullptr;   // tabular section
	ibValueMetaObjectAttribute*   contract       = nullptr;   // column: Owner from the header's Counterparty, Clear
	ibValueMetaObjectAttribute*   contractOwner  = nullptr;   // a contract's Counterparty: a reference to data
	ibValueMetaObjectAttribute*   contractClosed = nullptr;   // a contract's Closed: a Boolean, a row may hold (#773)
	ibValueMetaObject*            kinds          = nullptr;   // an enumeration, its empty reference held by a row (#876)
	ibValueMetaObjectAttribute*   contractKind   = nullptr;   // a contract's Kind: of that enumeration

	ibValuePtr<ibValueRecordDataObject> object;
	ibValueTabularSectionDataObjectBase* lines = nullptr;

	ibValueMetaObjectAttribute* Attribute(ibValueMetaObject* owner, const ibString& name) {
		ibValueMetaObjectAttribute* attribute =
			dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, owner, /*runObject*/ false));
		if (attribute != nullptr)
			attribute->SetName(name);
		return attribute;
	}
	static ibClassId ReferenceTo(const ibValueMetaObject* catalog) {
		return reference_to_clsid(catalog->GetAppMetaId(), clsid_metaclass(catalog->GetClassType()));
	}
	ibValue NewReference(const ibValueMetaObject* catalog) const {
		return ibValue(ibValueReferenceDataObject::Create(cfg.get(), catalog->GetAppMetaId(), ibGuid::newGuid()));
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

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);

		counterparties = cfg->CreateMetaObject(g_metaCatalogCLSID, root, false);
		contracts = cfg->CreateMetaObject(g_metaCatalogCLSID, root, false);
		ASSERT_NE(counterparties, nullptr);
		ASSERT_NE(contracts, nullptr);
		counterparties->SetName(wxT("Counterparties"));
		contracts->SetName(wxT("Contracts"));
		contractOwner = Attribute(contracts, wxT("Counterparty"));
		ASSERT_NE(contractOwner, nullptr);
		contractOwner->GetTypeDesc().SetDefaultMetaType(ReferenceTo(counterparties));
		contractClosed = Attribute(contracts, wxT("Closed"));
		ASSERT_NE(contractClosed, nullptr);
		contractClosed->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_BOOLEAN);
		kinds = cfg->CreateMetaObject(g_metaEnumerationCLSID, root, false);
		ASSERT_NE(kinds, nullptr);
		kinds->SetName(wxT("Kinds"));
		contractKind = Attribute(contracts, wxT("Kind"));
		ASSERT_NE(contractKind, nullptr);
		contractKind->GetTypeDesc().SetDefaultMetaType(ReferenceTo(kinds));

		// The object: a data tool holds its values in memory, through the same object write a
		// document's header goes through (ibValueRecordDataObject::SetValueByMetaId).
		invoice = dynamic_cast<ibValueMetaObjectRecordData*>(cfg->CreateMetaObject(g_metaDataToolCLSID, root, false));
		ASSERT_NE(invoice, nullptr);
		invoice->SetName(wxT("Invoice"));

		counterparty = Attribute(invoice, wxT("Counterparty"));
		comment = Attribute(invoice, wxT("Comment"));
		ASSERT_NE(counterparty, nullptr);
		ASSERT_NE(comment, nullptr);
		counterparty->GetTypeDesc().SetDefaultMetaType(ReferenceTo(counterparties));
		comment->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);

		sample = Attribute(invoice, wxT("Sample"));
		figure = Attribute(invoice, wxT("Figure"));
		ASSERT_NE(sample, nullptr);
		ASSERT_NE(figure, nullptr);
		for (ibValueMetaObjectAttribute* const either : { sample, figure })
			either->GetTypeDesc().SetDefaultMetaType(std::vector<ibClassId>{ g_valueNumberCLSID, g_valueStringCLSID });
		ibChoiceTypeLinkDescription typed;
		typed.m_source.AppendSource(sample->GetMetaId());
		ibDataValue link;
		ASSERT_TRUE(ibChoiceLinkDescriptionMemory::WriteNode(link, typed));
		ASSERT_TRUE(figure->GetProperty(wxT("TypeLink"))->SetNodeValue(link));

		goods = cfg->CreateMetaObject(g_metaTableCLSID, invoice, false);
		ASSERT_NE(goods, nullptr);
		goods->SetName(wxT("Goods"));
		contract = Attribute(goods, wxT("Contract"));
		ASSERT_NE(contract, nullptr);
		contract->GetTypeDesc().SetDefaultMetaType(ReferenceTo(contracts));

		// The parameter row, written as the studio writes it — through the attribute's own property.
		ibChoiceParameterLinksDescription params;
		ibChoiceParameterLinkDescription row;
		row.m_parameter = contractOwner->GetAppMetaId();
		row.m_source.AppendSource(counterparty->GetMetaId());
		row.m_onChange = ibChoiceParameterOnChange::Clear;
		params.m_rows.push_back(row);
		ibDataValue node;
		ASSERT_TRUE(ibChoiceLinkDescriptionMemory::WriteNode(node, params));
		ibProperty* property = contract->GetProperty(wxT("ChoiceParameterLinks"));
		ASSERT_NE(property, nullptr);
		ASSERT_TRUE(property->SetNodeValue(node));
		ASSERT_EQ(contract->GetChoiceParameterLinks().m_rows.size(), 1u);

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		object = invoice->CreateRecordDataObjectValue();
		ASSERT_TRUE(object);
		lines = dynamic_cast<ibValueTabularSectionDataObjectBase*>(object->GetTableByMetaId(goods->GetAppMetaId()));
		ASSERT_NE(lines, nullptr);
	}

	void TearDown() override {
		lines = nullptr;
		object = ibValuePtr<ibValueRecordDataObject>();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
	}

	// The header set to A, and three lines with a contract of A each.
	void FillWithContractsOf(const ibValue& counterpartyA) {
		ASSERT_TRUE(object->SetValueByMetaId(counterparty->GetAppMetaId(), counterpartyA));
		for (int i = 0; i < 3; ++i) {
			const ibDataViewItem item = lines->GetItem(lines->AppendRow());
			ASSERT_TRUE(item.IsOk());
			ASSERT_TRUE(lines->SetValueByMetaId(item, contract->GetAppMetaId(), NewReference(contracts)));
		}
		ASSERT_EQ(lines->GetRowCount(), 3);
	}

	ibValue ContractIn(long row) const {
		ibValue value;
		EXPECT_TRUE(lines->GetValueByMetaId(lines->GetItem(row), contract->GetAppMetaId(), value));
		return value;
	}
};

} // namespace

TEST_F(ChoiceLinkClear, HeaderFieldChanged_ColumnChosenWithinItIsEmptiedInEveryRow)
{
	FillWithContractsOf(NewReference(counterparties));
	for (long row = 0; row < lines->GetRowCount(); ++row)
		ASSERT_FALSE(ContractIn(row).IsEmpty()) << "row " << row << " was given a contract";

	ASSERT_TRUE(object->SetValueByMetaId(counterparty->GetAppMetaId(), NewReference(counterparties)));

	for (long row = 0; row < lines->GetRowCount(); ++row) {
		const ibValue value = ContractIn(row);
		EXPECT_TRUE(value.IsEmpty()) << "row " << row << " kept the contract of the previous counterparty";
		EXPECT_EQ(value.GetClassType(), ReferenceTo(contracts)) << "emptied to the column's own empty value";
	}
}

TEST_F(ChoiceLinkClear, OtherHeaderFieldChanged_ColumnIsLeftAlone)
{
	FillWithContractsOf(NewReference(counterparties));
	std::vector<ibValue> before;
	for (long row = 0; row < lines->GetRowCount(); ++row)
		before.push_back(ContractIn(row));

	ASSERT_TRUE(object->SetValueByMetaId(comment->GetAppMetaId(), ibValue(ibString(wxT("deliver by Friday")))));

	for (long row = 0; row < lines->GetRowCount(); ++row) {
		EXPECT_FALSE(ContractIn(row).IsEmpty()) << "row " << row;
		EXPECT_TRUE(ContractIn(row) == before[static_cast<size_t>(row)]) << "row " << row;
	}
}

TEST_F(ChoiceLinkClear, SameValueWrittenAgain_ColumnIsLeftAlone)
{
	const ibValue counterpartyA = NewReference(counterparties);
	FillWithContractsOf(counterpartyA);

	ASSERT_TRUE(object->SetValueByMetaId(counterparty->GetAppMetaId(), counterpartyA));

	for (long row = 0; row < lines->GetRowCount(); ++row)
		EXPECT_FALSE(ContractIn(row).IsEmpty()) << "row " << row << " - nothing changed, nothing is stale";
}

namespace {

// A VALUE LINKED BY TYPE IS KEPT WHILE WHAT GOVERNS IT GIVES THE TYPE IT HAS - a counterparty under one account is one under the
// next - and is emptied with the type gone or with nothing to give one (2027-01-02).
TEST_F(ChoiceLinkClear, TheGoverningFieldChanged_AValueOfTheSameTypeIsKept)
{
	const auto figureNow = [this] {
		ibValue value;
		EXPECT_TRUE(object->GetValueByMetaId(figure->GetAppMetaId(), value));
		return value;
	};
	ASSERT_TRUE(object->SetValueByMetaId(sample->GetAppMetaId(), ibValue(1)));
	ASSERT_TRUE(object->SetValueByMetaId(figure->GetAppMetaId(), ibValue(5)));
	ASSERT_EQ(figureNow().GetInteger(), 5);

	ASSERT_TRUE(object->SetValueByMetaId(sample->GetAppMetaId(), ibValue(2)));
	EXPECT_EQ(figureNow().GetInteger(), 5) << "a number still";

	ASSERT_TRUE(object->SetValueByMetaId(sample->GetAppMetaId(), ibValue(ibString(wxT("words")))));
	EXPECT_TRUE(figureNow().IsEmpty()) << "a string now, and the number is none";

	ASSERT_TRUE(object->SetValueByMetaId(figure->GetAppMetaId(), ibValue(ibString(wxT("said")))));
	ASSERT_EQ(figureNow().GetString(), ibString(wxT("said")));
	ASSERT_TRUE(object->SetValueByMetaId(sample->GetAppMetaId(), ibValue()));
	EXPECT_TRUE(figureNow().IsEmpty()) << "nothing gives it a type";
}

// A tool's arguments, as the server reads them off the wire.
ibDataNode Arguments(const char* json)
{
	const ibMemoryBuffer text(json, strlen(json));
	ibReaderMemory reader(text);
	ibDataNode node;
	ibJsonProvider().Read(reader, node);
	return node;
}

} // namespace

// ⭐ THE CHOICE PARAMETERS OVER MCP (#773): `{"<field>": <value>}` in the field's type, read back in the same words, kept
// by the attribute's property and saved and loaded with it. A field holding a reference holds its empty one; a value of
// another type is refused with words, and so is a value written into the links.
TEST_F(ChoiceLinkClear, AChoiceParameterIsWrittenAndReadOverMcp)
{
	ibPropertyChoiceParameters* property = dynamic_cast<ibPropertyChoiceParameters*>(contract->GetProperty(wxT("ChoiceParameters")));
	ASSERT_NE(property, nullptr);

	const auto read = [&](const char* json, ibChoiceParametersDescription& desc, ibString& refusal) {
		const ibDataNode arguments = Arguments(json);
		const auto rows = arguments.FindChild(ibT("value"));
		return rows && ibMcpReadChoiceParameters(contract, wxT("Contract"), *rows, desc, refusal);
	};

	ibChoiceParametersDescription desc;
	ibString refusal;
	ASSERT_TRUE(read(R"({"value": {"Closed": false}})", desc, refusal)) << refusal.ToStdString();
	ASSERT_EQ(desc.m_rows.size(), 1u);
	EXPECT_EQ(desc.m_rows[0].m_parameter, contractClosed->GetAppMetaId());
	const ibValue held = ibDeserializeValue(desc.m_rows[0].m_value, cfg.get());
	EXPECT_EQ(held.GetType(), ibValueTypes::TYPE_BOOLEAN);
	EXPECT_FALSE(held.GetBoolean());

	// Kept by the property and said back as it was written.
	property->SetValue(desc);
	ASSERT_EQ(property->GetValueAsParametersDesc().m_rows.size(), 1u);
	ibDataNode said;
	ibMcpSayChoiceParameters(contract, property->GetValueAsParametersDesc(), said);
	const auto closed = said.FindField(ibT("Closed"));
	ASSERT_TRUE(closed);
	EXPECT_EQ(closed->Kind(), ibDataKind::Bool);
	EXPECT_FALSE(closed->AsBool());

	// An enumeration's empty reference: written as null, said as null, so what is read is written back as it is (#876).
	ibChoiceParametersDescription emptyKind;
	ASSERT_TRUE(read(R"({"value": {"Kind": null}})", emptyKind, refusal)) << refusal.ToStdString();
	ASSERT_EQ(emptyKind.m_rows.size(), 1u);
	EXPECT_TRUE(ibDeserializeValue(emptyKind.m_rows[0].m_value, cfg.get()).IsEmpty());
	ibDataNode saidEmpty;
	ibMcpSayChoiceParameters(contract, emptyKind, saidEmpty);
	const auto emptyValue = saidEmpty.FindField(ibT("Kind"));
	ASSERT_TRUE(emptyValue);
	EXPECT_EQ(emptyValue->Kind(), ibDataKind::Empty);

	// Saved and loaded with the attribute: the property's node.
	ibDataValue saved;
	ASSERT_TRUE(property->WriteNodeValue(saved));
	property->SetValue(ibChoiceParametersDescription());
	ASSERT_TRUE(property->ReadNodeValue(saved));
	ASSERT_EQ(property->GetValueAsParametersDesc().m_rows.size(), 1u);
	EXPECT_TRUE(property->GetValueAsParametersDesc().m_rows[0] == desc.m_rows[0]);

	EXPECT_FALSE(read(R"({"value": {"Closed": 5}})", desc, refusal));
	EXPECT_TRUE(refusal.Contains(wxT("Closed"))) << refusal.ToStdString();
	refusal.Clear();
	ibChoiceParametersDescription emptyCounterparty;
	EXPECT_TRUE(read(R"({"value": {"Counterparty": null}})", emptyCounterparty, refusal)) << refusal.ToStdString();
	ASSERT_EQ(emptyCounterparty.m_rows.size(), 1u);
	EXPECT_TRUE(ibDeserializeValue(emptyCounterparty.m_rows[0].m_value, cfg.get()).IsEmpty());

	// …and a value written into the links is not a link: it is said where it goes.
	const ibDataNode arguments = Arguments(R"({"value": {"Closed": {"value": false}}})");
	const auto rows = arguments.FindChild(ibT("value"));
	ASSERT_TRUE(rows);
	ibChoiceParameterLinksDescription linksDesc;
	refusal.Clear();
	EXPECT_FALSE(ibMcpReadChoiceParameterLinks(contract, wxT("Contract"), *rows, linksDesc, refusal));
	EXPECT_TRUE(refusal.Contains(wxT("choice parameter"))) << refusal.ToStdString();
}

// ⭐ THE ATTRIBUTE'S CHOICE FORM: one of the forms of the one thing it refers to, found as the links' targets are
// (ibPropertyChoiceForm); answered for the column by the rows' source by the binding's hop, the road ChooseValue asks;
// written by its name and kept by its id; a form of a type the attribute no longer refers to is none.
TEST_F(ChoiceLinkClear, AnAttributesChoiceFormIsAFormOfWhatItRefersTo)
{
	ibValueMetaObject* const list = cfg->CreateMetaObject(g_metaFormCLSID, contracts, false);
	ibValueMetaObject* const choice = cfg->CreateMetaObject(g_metaFormCLSID, contracts, false);
	ibValueMetaObject* const other = cfg->CreateMetaObject(g_metaFormCLSID, counterparties, false);
	ASSERT_NE(list, nullptr);
	ASSERT_NE(choice, nullptr);
	ASSERT_NE(other, nullptr);
	list->SetName(wxT("ListForm"));
	choice->SetName(wxT("ChoiceForm"));
	other->SetName(wxT("CounterpartyForm"));

	ibProperty* const property = contract->GetProperty(wxT("ChoiceForm"));
	ASSERT_NE(property, nullptr);
	EXPECT_FALSE(contract->GetChoiceForm().IsOk());   // none chosen: the type's own form opens

	// Offered: the forms of Contracts, what the column refers to — not those of another catalog.
	ibPropertyChoiceList offered;
	property->GetValueList(offered);
	const auto offers = [&offered](const ibValueMetaObject* form) {
		for (unsigned int idx = 0; idx < offered.GetCount(); idx++) {
			if (form->GetAppMetaId() == offered.GetId(idx))
				return true;
		}
		return false;
	};
	EXPECT_TRUE(offers(list));
	EXPECT_TRUE(offers(choice));
	EXPECT_FALSE(offers(other));

	// Written by its name, as a script and MCP write it: the attribute answers it, and so does the column's source.
	ASSERT_TRUE(property->SetDataValue(ibValue(ibString(wxT("ChoiceForm")))));
	EXPECT_TRUE(contract->GetChoiceForm() == choice->GetAppMetaId());
	EXPECT_TRUE(lines->GetChoiceForm(contract->GetMetaId()) == choice->GetAppMetaId());
	EXPECT_FALSE(property->SetDataValue(ibValue(ibString(wxT("CounterpartyForm")))));   // no form of a contract
	EXPECT_TRUE(contract->GetChoiceForm() == choice->GetAppMetaId());

	// Saved and loaded with the attribute: the form's id.
	const ibDataValue saved = property->GetNodeValue();
	ASSERT_TRUE(property->SetDataValue(ibValue(ibString())));
	EXPECT_FALSE(contract->GetChoiceForm().IsOk());
	ASSERT_TRUE(property->SetNodeValue(saved));
	EXPECT_TRUE(contract->GetChoiceForm() == choice->GetAppMetaId());

	// Retyped to Counterparties: the form is no form of what the column refers to now — none, and written as none.
	contract->GetTypeDesc().SetDefaultMetaType(ReferenceTo(counterparties));
	EXPECT_FALSE(contract->GetChoiceForm().IsOk());
	EXPECT_FALSE(lines->GetChoiceForm(contract->GetMetaId()).IsOk());
	EXPECT_EQ(property->GetNodeValue().AsInt(), 0);
}
