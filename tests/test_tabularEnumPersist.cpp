// =============================================================================
// OES Enterprise — issue #482: an EnumRef value in a tabular-section cell is
// not persisted, while the same EnumRef type on a header attribute round-trips
// normally.
//
// The backend write path (SaveData -> ibDataQueryBuilder::SetValue ->
// ExecuteWrite -> BindValue/DriveSpread) is IDENTICAL for a header attribute
// and a tabular-section attribute — same functions, same codec, confirmed by
// reading tabularSectionQuery.cpp / commonObjectRefQuery.cpp / dbTableProvider.cpp
// side by side. Schema contribution (DDL columns) is likewise identical
// (commonObjectSchema.cpp: `t.Add(object->GetQueryColumn())` for both).
//
// The actual defect is in how a GRID commits an edited cell:
// ibComposerNode::SetValue(ibModelId col, const ibVariant& variant, bool)
// (tabularModel.h) resolves the editor's committed text to a real value via
// FindValue, then called `cValue.SetValue(cFoundedValue)` to store it. For a
// reference-kind cell (TYPE_REFFER — any EnumRef/CatalogRef/DocumentRef),
// ibValue::SetValue(const ibValue&) FORWARDS into the referenced object
// (`m_pRef->SetValue(...)`) rather than repointing the wrapper — and that
// object is unconditionally constructed read-only
// (ibValueReferenceDataObject : ibValueDynamicMembers(TYPE_VALUE, /*readOnly*/ true)),
// so the write raised "Attempt to assign a value to a write-denied variable"
// on every reference/enum pick made through a tabular grid, and the edit
// never reached the row. A header attribute's form control never goes
// through this path — it builds the chosen value and calls
// SetValueByMetaId(id, value) directly, which is why the identical type
// worked there. Fixed by assigning (`cValue = cFoundedValue`), which
// repoints the wrapper instead of mutating the read-only referenced object.
//
// This test exercises exactly that grid-commit path against a real,
// programmatically-built Enumeration (no Document/TabularSection metaobject
// needed — ibComposerNode is model-free, keyed by a raw column id).
// =============================================================================

#include <gtest/gtest.h>

#include <wx/filename.h>
#include <wx/init.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"   // ibCompileCode::GetCodeStyle — put back as it was found
#include "backend/tabularModel.h"   // ibValueModel::ibComposerNode
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/partial/enumeration.h"
#include "backend/metaCollection/enumeration/metaEnumObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/query/dataQueryBuilder.h"
#include "backend/query/columnLayout.h"
#include "backend/query/provider/database/columnCodec.h"
#include "backend/metadataSerialization.h"        // ibDeserializeValue - a switch's item, as its row stores it
#include "backend/propertyManager/property/propertyChoices.h"
#include "backend/propertyManager/property/propertyEnum.h"
#include "core/clsid.h"
#include "core/serialize/dataBuilder.h"

#include "frmserver/mcp/mcpTool.h"                // ibMcpSetProperty - a switch's items set as MCP sets them
#include "frmserver/visualView/ctrl/field.h"
#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "protocol/protocolStudio.h"              // what the Choices row brings its window
#include "framedSession.h"

using ibComposerNode = ibValueModel::ibComposerNode;

namespace {

constexpr unsigned int kCellCol = 777;   // arbitrary — ibComposerNode is keyed by raw ibMetaId, no real attribute needed

struct TabularEnumPersist : ::testing::Test {
	wxInitializer m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite> db;
	ibString dbPath;
	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectEnumeration* vatRates = nullptr;
	ibValueMetaObjectEnum* vat10 = nullptr;
	ibValueMetaObjectEnum* vat20 = nullptr;
	// RunDatabase sets this thread's code style to the application's. The binary runs VES (test_compiler.cpp), so
	// TearDown puts it back, as the other fixtures that run an application do (AcceptanceCatalogs, FiberTrust).
	const short m_codeStyle = ibCompileCode::GetCodeStyle();

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		dbPath = wxFileName::CreateTempFileName(wxT("oesenum"));
		if (!db->Open(dbPath))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*maxSize=*/4, /*minIdle=*/0);

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);

		vatRates = dynamic_cast<ibValueMetaObjectEnumeration*>(
			cfg->CreateMetaObject(g_metaEnumerationCLSID, root, /*runObject*/ false));
		ASSERT_NE(vatRates, nullptr);
		vatRates->SetName(wxT("VatRates"));

		vat10 = dynamic_cast<ibValueMetaObjectEnum*>(
			cfg->CreateMetaObject(g_metaEnumCLSID, vatRates, false));
		vat20 = dynamic_cast<ibValueMetaObjectEnum*>(
			cfg->CreateMetaObject(g_metaEnumCLSID, vatRates, false));
		ASSERT_NE(vat10, nullptr);
		ASSERT_NE(vat20, nullptr);
		vat10->SetName(wxT("Vat10"));
		vat20->SetName(wxT("Vat20"));

		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";

		CreateTable();
		SeedRows();
	}

	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
		if (!dbPath.IsEmpty()) {
			if (wxFileExists(dbPath)) wxRemoveFile(dbPath);
			if (wxFileExists(dbPath + wxT("-wal"))) wxRemoveFile(dbPath + wxT("-wal"));
			if (wxFileExists(dbPath + wxT("-shm"))) wxRemoveFile(dbPath + wxT("-shm"));
		}
	}

	static ibString SqliteTypeOf(const ibString& field) {
		if (field.EndsWith(wxT("_RRRef"))) return wxT(" BLOB");
		if (field.EndsWith(wxT("_D")) || field.EndsWith(wxT("_S"))) return wxT(" TEXT");
		if (field.EndsWith(wxT("_N"))) return wxT(" NUMERIC");
		return wxT(" INTEGER");
	}

	void CreateTable() {
		ibString list;
		std::set<ibString> seen;
		for (const ibValueMetaObjectAttributeBase* attribute : vatRates->GetGenericAttributeArrayObject()) {
			if (attribute == nullptr || attribute->GetQueryColumn() == nullptr)
				continue;
			for (const ibString& field : ColumnFieldNames(*attribute->GetQueryColumn())) {
				if (!seen.insert(field).second)
					continue;
				list << (list.IsEmpty() ? wxT("") : wxT(", ")) << field << SqliteTypeOf(field);
			}
		}
		ASSERT_FALSE(list.IsEmpty());
		db->RunQuery(wxT("%s"), wxT("CREATE TABLE ") + vatRates->GetQueryable()->GetQueryTableName()
			+ wxT(" (") + list + wxT(")"));
	}

	void Assign(std::vector<ibDmlAssign>& out, const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value) const {
		const std::vector<ibString> fields = ColumnFieldNames(*column);
		ibQueryStatement capture(ibQueryStatement::Kind::Delete, ibString(), fields);
		int position = 1;
		ibColumnCodec::WriteValue(*column, cfg.get(), value, &capture, position);
		const std::vector<ibQueryExprPtr>& consts = capture.CapturedValues();
		for (size_t i = 0; i < fields.size(); ++i)
			out.push_back(ibDmlAssign{ fields[i], (i < consts.size() && consts[i]) ? consts[i] : ibConst(ibValue()) });
	}

	void SeedRows() {
		int position = 0;
		for (ibValueMetaObjectEnum* member : vatRates->GetEnumObjectArray()) {
			std::vector<ibDmlAssign> row;
			const ibValue ref(ibValueReferenceDataObject::Create(vatRates, member->GetGuid(), ibReferenceLoad::OnDemand));
			Assign(row, vatRates->GetDataReference()->GetQueryColumn(), ref);
			Assign(row, vatRates->GetDataOrder()->GetQueryColumn(), ibValue(position++));
			ibDatabaseQueryBuilder insert;
			ASSERT_GE(insert.Execute(ibInsert(vatRates->GetQueryable()->GetQueryTableName(), row)), 0);
		}
	}
};

} // namespace

// Sanity: the backend can resolve a member by name directly (no grid involved) —
// this is the "header-correct" path and MUST pass, or the fixture itself is broken.
TEST_F(TabularEnumPersist, ResolveQueryConstant_FindsTheMemberDirectly) {
	ibValue resolved;
	ASSERT_TRUE(vatRates->ResolveQueryConstant(wxT("Vat10"), resolved));
	EXPECT_FALSE(resolved.IsEmpty());
}

// The crux: an EMPTY, PROPERLY-TYPED cell (what a freshly-added tabular row starts
// with, same as object->CreateValue() would hand it) committed through the GRID's
// generic ibValue path. Before the fix this THREW ("Attempt to assign a value to
// a write-denied variable") instead of silently no-opping, because the cell's
// referenced object is read-only by construction and the old code tried to mutate
// it in place rather than repoint the wrapper — see the file header.
TEST_F(TabularEnumPersist, GridCommit_ActuallySetsTheChosenMember) {
	ibComposerNode node;
	const ibValue empty(ibValueReferenceDataObject::Create(vatRates));   // empty, typed — what a new row cell starts as
	node.AppendTableValue(kCellCol) = empty;

	ASSERT_TRUE(node.GetTableValue(kCellCol).IsEmpty()) << "fixture sanity: cell starts empty";

	// What the dataview grid calls when a person commits an edited cell.
	bool committed = false;
	ASSERT_NO_THROW(committed = node.SetValue(kCellCol, ibVariant(ibT("Vat10")), /*notify*/ false))
		<< "committing a reference/enum pick in a tabular grid must not throw (#482)";
	EXPECT_TRUE(committed);

	const ibValue& afterEdit = node.GetTableValue(kCellCol);
	ASSERT_FALSE(afterEdit.IsEmpty())
		<< "the cell is still empty after committing \"Vat10\" — issue #482's persistence symptom, "
		   "reproduced at the ibComposerNode level.";
	EXPECT_EQ(afterEdit.GetString(), wxT("Vat10"));
}

// Narrower still: isolate FindValue itself, bypassing SetValue's own bookkeeping. This half of the
// mechanism was never broken — FindValue correctly resolves an empty-but-typed EnumRef cell by name;
// the defect was entirely in what SetValue did with the match it got back.
TEST_F(TabularEnumPersist, FindValue_OnAnEmptyTypedEnumCell_FindsTheMemberByName) {
	const ibValue empty(ibValueReferenceDataObject::Create(vatRates));
	std::vector<ibValue> candidates;
	const bool found = empty.FindValue(wxT("Vat10"), ibChoiceCondition(), candidates);
	ASSERT_TRUE(found) << "ibValue::FindValue found nothing for an empty-but-typed EnumRef cell";
	ASSERT_FALSE(candidates.empty());
	EXPECT_EQ(candidates.front().GetString(), wxT("Vat10"));
}

// …and one the table does not hold yet: added to the application after its rows were written, as a member is in the
// studio until the application is applied (the #773 run, 2026-12-15: "'Goods' is not a EnumerationRef.TmpKinds"). The
// members are declared, so they are found among the declarations (GenerateDataDesc), and the name the author wrote
// comes before a member it is only a part of.
TEST_F(TabularEnumPersist, FindValue_AMemberTheTableDoesNotHoldYet_IsFoundByItsName) {
	ibValueMetaObjectEnum* vat1 = dynamic_cast<ibValueMetaObjectEnum*>(
		cfg->CreateMetaObject(g_metaEnumCLSID, vatRates, false));
	ASSERT_NE(vat1, nullptr);
	vat1->SetName(wxT("Vat1"));

	const ibValue empty(ibValueReferenceDataObject::Create(vatRates));
	std::vector<ibValue> candidates;
	ASSERT_TRUE(empty.FindValue(wxT("Vat1"), ibChoiceCondition(), candidates))
		<< "a member the table does not hold was looked for in the table";
	ASSERT_EQ(candidates.size(), 2u) << "Vat1 by its name, then Vat10 it is a part of";
	EXPECT_TRUE(candidates[0].CompareValueEQ(ibValue(ibValueReferenceDataObject::Create(vatRates, vat1->GetGuid()))));
	EXPECT_TRUE(candidates[1].CompareValueEQ(ibValue(ibValueReferenceDataObject::Create(vatRates, vat10->GetGuid()))));
}


// =============================================================================
// #876: a switch over an enumeration whose first item is "All" - the type's empty value, which turns a filter off.
// The members are in the base here, as in an application: an empty text looked for among them found the first.
// =============================================================================

namespace {

struct EnumForm : ibValueForm {
	const ibMetaData* m_metaData = nullptr;
	const ibMetaData* GetMetaData() const override { return m_metaData; }
};

struct SwitchOnEnumeration : TabularEnumPersist {
	std::shared_ptr<FramedSession>  session;
	std::unique_ptr<KeyFrame>       frame;
	std::unique_ptr<ibSessionScope> scope;
	ibValue                         formValue, fieldValue;
	ibFormAttributeValue*           rate = nullptr;
	ibValueFrame*                   field = nullptr;
	ibPropertyChoices*              choices = nullptr;

	void SetUp() override {
		TabularEnumPersist::SetUp();
		if (IsSkipped() || HasFatalFailure())
			return;
		session = std::make_shared<FramedSession>(wxT("switch-enumeration"), ibSessionKind::Workspace);
		frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
		session->Attach(frame.get());
		scope = std::make_unique<ibSessionScope>(session.get());

		EnumForm* const form = new EnumForm();
		formValue = ibValue(static_cast<ibValue*>(form));
		form->m_metaData = cfg.get();
		const ibValue empty(ibValueReferenceDataObject::Create(vatRates));
		rate = form->AddAttribute(wxT("Rate"), empty.GetClassType(), empty);
		ASSERT_NE(rate, nullptr);

		// The field bound to it, then shown as a switch.
		field = form->NewObject(g_controlFieldCLSID, form);
		ASSERT_NE(field, nullptr);
		fieldValue = ibValue(static_cast<ibValue*>(field));
		dynamic_cast<ibTypeControlFactory&>(*field).SetDefaultSourceType(ibSourceDescription(rate->GetId()));
		ibProperty* const view = field->GetProperty(ibString(wxT("View")));
		ASSERT_NE(view, nullptr);
		const ibVariant was = view->GetValue();
		dynamic_cast<ibPropertyEnumBase&>(*view).SetValue(static_cast<int>(ibFieldView_Switch));
		field->OnPropertyChanged(view, was, view->GetValue());
		choices = dynamic_cast<ibPropertyChoices*>(field->GetProperty(ibString(wxT("Choices"))));
		ASSERT_NE(choices, nullptr) << "the field is not a switch";
	}

	void TearDown() override {
		fieldValue = ibValue();
		formValue = ibValue();
		scope.reset();
		frame.reset();
		session.reset();
		TabularEnumPersist::TearDown();
	}

	static ibDataValue Item(const ibDataValue& value, const ibString& presentation) {
		auto node = std::make_shared<ibDataNode>();
		node->AddField(ibT("value"), value);
		node->AddField(ibT("presentation"), ibDataValue::String(presentation));
		return ibDataValue::Child(node);
	}

	// The items as MCP writes them; the refusal, or nothing.
	ibString SetItems(std::vector<ibDataValue> items, ibDataNode* answer = nullptr) {
		ibDataNode params, result;
		ibString refusal;
		params.AddField(ibMcpValueArgument().Name(), ibDataValue::Array(std::move(items)));
		if (!ibMcpSetProperty(choices, params, answer != nullptr ? *answer : result, refusal))
			return refusal.IsEmpty() ? ibString(wxT("(refused without a word)")) : refusal;
		return ibString();
	}

	ibValue ItemValue(size_t place) const {
		return ibDeserializeValue(choices->GetValueAsChoicesDesc().m_rows.at(place).m_value, cfg.get());
	}

	ibValue RateValue() const {
		ibValue value;
		rate->GetValueByPath({}, value);
		return value;
	}

	// The place of the item the switch marks, -1 for none.
	int Marked() const {
		ibDataNode state;
		field->OnUpdate(state, nullptr);
		const auto items = state.FindChild(ibProtocol::ibForm::ibState::Choices);
		if (!items)
			return -1;
		for (size_t place = 0; place < items->Children().size(); ++place) {
			if (items->Children()[place].GetValue<bool>(ibProtocol::ibForm::ibState::Selected))
				return static_cast<int>(place);
		}
		return -1;
	}

	void Pick(std::int32_t place) {
		ibDataNode args;
		args.SetValue(ibProtocol::ibEvent::Member, place);
		field->OnClientEvent(ibProtocol::ibEvent::ibKind::Change, args);
	}
};

} // namespace

// AN ITEM OF NOTHING IS THE TYPE'S EMPTY VALUE, said as null or as an empty text - the list taken whole, the empty
// text no member. Marked while the value is empty, and picked, it empties the value again.
TEST_F(SwitchOnEnumeration, AnItemOfNothingIsTheEmptyReference) {
	for (const ibDataValue& nothing : { ibDataValue(), ibDataValue::String(ibString()) }) {
		ASSERT_EQ(SetItems({ Item(nothing, wxT("All")), Item(ibDataValue::String(wxT("Vat10")), wxT("Ten")),
			Item(ibDataValue::String(wxT("Vat20")), wxT("Twenty")) }), ibString());
		ASSERT_EQ(choices->GetValueAsChoicesDesc().m_rows.size(), 3u);
		EXPECT_TRUE(ItemValue(0).IsEmpty()) << ItemValue(0).GetString().ToStdString();
		EXPECT_EQ(ItemValue(0).GetClassType(), RateValue().GetClassType());
		EXPECT_EQ(ItemValue(1).GetString(), wxT("Vat10"));

		EXPECT_EQ(Marked(), 0);
		Pick(2);
		EXPECT_EQ(RateValue().GetString(), wxT("Vat20"));
		EXPECT_EQ(Marked(), 2);
		Pick(0);
		EXPECT_TRUE(RateValue().IsEmpty());
		EXPECT_EQ(Marked(), 0);
	}
}

// …AND SAID BACK IN A FORM IT IS WRITTEN IN: the answer sent again sets the same items.
TEST_F(SwitchOnEnumeration, TheEmptyItemReadIsTheEmptyItemWritten) {
	ibDataNode answer;
	ASSERT_EQ(SetItems({ Item(ibDataValue(), wxT("All")), Item(ibDataValue::String(wxT("Vat10")), wxT("")) }, &answer), ibString());
	const ibChoicesDescription was = choices->GetValueAsChoicesDesc();

	const auto said = answer.FindField(ibT("value"));
	ASSERT_TRUE(said);
	std::vector<ibDataValue> items;
	for (const ibDataValue& one : said->AsArray())
		items.push_back(one);
	ASSERT_EQ(items.size(), 2u);
	ASSERT_EQ(SetItems(items), ibString());
	EXPECT_TRUE(choices->GetValueAsChoicesDesc() == was);
}

// An item that names no value at all is no item, and what is no member is still refused - the items left as they were.
TEST_F(SwitchOnEnumeration, AnItemWithoutAValueIsRefused) {
	ASSERT_EQ(SetItems({ Item(ibDataValue::String(wxT("Vat10")), wxT("Ten")) }), ibString());

	auto bare = std::make_shared<ibDataNode>();
	bare->AddField(ibT("presentation"), ibDataValue::String(wxT("All")));
	EXPECT_NE(SetItems({ ibDataValue::Child(bare) }), ibString());
	EXPECT_NE(SetItems({ Item(ibDataValue::String(wxT("Vat99")), wxT("None")) }), ibString());
	EXPECT_EQ(choices->GetValueAsChoicesDesc().m_rows.size(), 1u);
}

// THE DESIGNER'S WINDOW IS GIVEN IT TOO: the members in Values, which Fill lays in, and the empty value beside them.
TEST_F(SwitchOnEnumeration, TheWindowIsOfferedTheEmptyValue) {
	ibDataNode row;
	ASSERT_TRUE(choices->GetProtocolValue(row, ibProperty::ibReader::Cell));
	const auto values = row.FindChild(ibProtocol::ibSchema::ibProperties::Values);
	ASSERT_TRUE(values);
	EXPECT_EQ(values->Children().size(), 2u);
	const auto empty = row.FindChild(ibProtocol::ibSchema::ibProperties::EmptyValue);
	ASSERT_TRUE(empty);
	const ibValue none = ibDeserializeValue(*empty, cfg.get());
	EXPECT_TRUE(none.IsEmpty());
	EXPECT_EQ(none.GetClassType(), RateValue().GetClassType());
}
