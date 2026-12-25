// Columns a form adds to the rows of a tabular section it shows (#785).
//
// A form attribute holding an object declares columns for one of the object's tabular sections; the section is given
// them and its rows hold a cell of each while the form is open. The form fills them (its own handlers); the object
// stores nothing of them. The first cases ask the section itself — what its columns, its explorer and its rows answer
// once it has such a column; the last ones go through the form — the attribute that declares them, their saving with
// the form, and the door MCP and the studio use.

#include <gtest/gtest.h>

#include "backend/appData.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "core/clsid.h"
#include "core/serialize/dataBuilder.h"

#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"
#include "frmserver/visualView/ctrl/formAddedColumn.h"
#include "framedSession.h"

// wx/init.h brings windows.h on Windows, so it comes after the engine's headers: its GetForm macro would rename
// ibValueRecordDataObject::GetForm in them (GetFormW, unresolved at link).
#include <wx/init.h>
#include <wx/log.h>

namespace {

// Reaches the protected PrepareEmptyObject — what InitializeObject does for a new object (test_ownedHoldsOwner).
class ReceiptProbe : public ibValueRecordDataObjectDocument {
public:
	explicit ReceiptProbe(const ibValueMetaObjectDocument* meta) : ibValueRecordDataObjectDocument(meta) {}
	void Prepare() { PrepareEmptyObject(); }
};

// A form made in the test answers with the test's application, as a form opened from one does.
struct ReceiptForm : ibValueForm {
	const ibMetaData* m_metaData = nullptr;
	const ibMetaData* GetMetaData() const override { return m_metaData; }
};

ibValue Prop(ibValue& value, const ibString& name)
{
	ibValue result;
	const long number = value.FindProp(name);
	EXPECT_NE(number, ibNOT_FOUND) << name;
	if (number != ibNOT_FOUND)
		EXPECT_TRUE(value.GetPropVal(number, result)) << name;
	return result;
}

bool SetProp(ibValue& value, const ibString& name, const ibValue& to)
{
	const long number = value.FindProp(name);
	return number != ibNOT_FOUND && value.SetPropVal(number, to);
}

ibValue Func(ibValue& value, const ibString& name)
{
	ibValue result;
	const long number = value.FindMethod(name);
	EXPECT_NE(number, ibNOT_FOUND) << name;
	if (number != ibNOT_FOUND)
		EXPECT_TRUE(value.CallAsFunc(number, result, nullptr, 0)) << name;
	return result;
}

struct FormAddedColumns : ::testing::Test {
	wxInitializer                                m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite>       db;
	std::unique_ptr<ibMetaDataApplicationFile>   cfg;
	ibValueMetaObjectDocument*                   doc = nullptr;
	ibValueMetaObject*                           goods = nullptr;

	std::shared_ptr<FramedSession> session;
	std::unique_ptr<KeyFrame> frame;
	std::unique_ptr<ibSessionScope> scope;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		db = std::make_shared<ibDatabaseLayerSQLite>();
		if (!db->Open(ibT(":memory:")))
			GTEST_SKIP() << "in-memory SQLite open failed";
		pool->Init(db, /*maxSize=*/1, /*minIdle=*/0);

		cfg = std::make_unique<ibMetaDataApplicationFile>();
		ibValueMetaObjectApplication* root = cfg->GetRootMetaObject();
		ASSERT_NE(root, nullptr);

		// A document with a tabular section Goods (Item, a String; Quantity, a Number).
		doc = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(doc, nullptr);
		doc->SetName(ibT("Receipt"));
		goods = cfg->CreateMetaObject(g_metaTableCLSID, doc, false);
		ASSERT_NE(goods, nullptr);
		goods->SetName(ibT("Goods"));
		auto* item = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
		ASSERT_NE(item, nullptr);
		item->SetName(ibT("Item"));
		item->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		auto* quantity = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
		ASSERT_NE(quantity, nullptr);
		quantity->SetName(ibT("Quantity"));
		quantity->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		ASSERT_TRUE(cfg->RunDatabase());

		// A form is born against its session's frame (framedSession.h).
		session = std::make_shared<FramedSession>(ibT("form-added-columns"), ibSessionKind::Workspace);
		frame = std::make_unique<KeyFrame>(ibApplicationInstance::GetSessionRegistry()->MintUnlisted(session));
		session->Attach(frame.get());
		scope = std::make_unique<ibSessionScope>(session.get());
	}

	void TearDown() override {
		scope.reset();
		frame.reset();
		session.reset();
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
	}

	// A new receipt, held by the value handed back, not modified.
	ibValue NewReceipt(ReceiptProbe** raw = nullptr) {
		auto* object = new ReceiptProbe(doc);
		ibValue held(object);
		object->Prepare();
		object->Modify(false);
		if (raw != nullptr)
			*raw = object;
		return held;
	}

	static ibValueTabularSectionDataObjectBase* SectionOf(ibValue& goodsValue) {
		return goodsValue.ConvertToType<ibValueTabularSectionDataObjectBase>();
	}

	// A column of `type` named `name`, as a form attribute declares one, with the form's number `number`.
	ibValuePtr<ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo> Column(const ibChar* name,
		const ibTypeDescription& type, std::int32_t number) {
		auto* column = new ibFormAddedColumn(cfg.get(), goods->GetAppMetaId(), ibFormId(0, number), ibString(name));
		column->SetColumnType(type);
		return ibValuePtr<ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo>(column);
	}

	// A form holding `object` as its main attribute (as a document's form does).
	ReceiptForm* NewForm(ibValue& formValue, ibValue& object) {
		auto* form = new ReceiptForm();
		formValue = ibValue(static_cast<ibValue*>(form));
		form->m_metaData = cfg.get();
		ibSourceDataObject* source = nullptr;
		EXPECT_TRUE(object.ConvertToValue(source));
		form->AddMainAttribute(ibT("Object"), source->GetSourceClassType(), source);
		return form;
	}
};

} // namespace

// The section's attributes first, the added column after them — in its column collection and in its explorer, which a
// table box binds through; its id is none of an attribute's.
TEST_F(FormAddedColumns, ASectionOffersAnAddedColumnAfterItsAttributes)
{
	ibValue receipt = NewReceipt();
	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValueTabularSectionDataObjectBase* section = SectionOf(goodsValue);
	ASSERT_NE(section, nullptr);
	const unsigned int attributes = section->GetColumnCollection()->GetColumnCount();

	section->SetAddedColumns({ Column(ibT("Shelf"), ibTypeDescription(g_valueStringCLSID), 7) });

	const auto* columns = section->GetColumnCollection();
	ASSERT_EQ(columns->GetColumnCount(), attributes + 1);
	const auto* added = columns->GetColumnInfo(attributes);
	ASSERT_NE(added, nullptr);
	EXPECT_EQ(added->GetColumnName(), ibString(ibT("Shelf")));
	EXPECT_LT(added->GetColumnId(), 0);
	EXPECT_EQ(columns->GetColumnByName(ibT("Shelf")), added);

	bool found = false;
	const ibSourceExplorer* explorer = section->GetSourceExplorer();
	for (unsigned int idx = 0; explorer != nullptr && idx < explorer->GetHelperCount(); ++idx)
		found = found || explorer->GetHelper(idx)->GetSourceId() == added->GetColumnId();
	EXPECT_TRUE(found);
}

// A row given no value of it yet reads its type's empty value; a value written is taken as its type, and read back.
TEST_F(FormAddedColumns, ARowReadsTheEmptyValueAndThenWhatWasWrittenAsTheColumnsType)
{
	ibValue receipt = NewReceipt();
	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValue row = Func(goodsValue, ibT("Add"));   // a row made before the column

	SectionOf(goodsValue)->SetAddedColumns({ Column(ibT("Discrepancy"), ibTypeDescription(g_valueNumberCLSID), 3),
		Column(ibT("Shelf"), ibTypeDescription(g_valueStringCLSID), 4) });

	ibValue empty = Prop(row, ibT("Discrepancy"));
	EXPECT_EQ(empty.GetType(), ibValueTypes::TYPE_NUMBER);
	EXPECT_TRUE(empty.IsEmpty());

	EXPECT_TRUE(SetProp(row, ibT("Discrepancy"), ibValue(ibNumber(5))));
	EXPECT_EQ(Prop(row, ibT("Discrepancy")).GetInteger(), 5);
	EXPECT_TRUE(SetProp(row, ibT("Shelf"), ibValue(ibNumber(12))));
	ibValue shelf = Prop(row, ibT("Shelf"));
	EXPECT_EQ(shelf.GetType(), ibValueTypes::TYPE_STRING);
	EXPECT_EQ(shelf.GetString(), ibString(ibT("12")));

	// …and a row made after the column has its cell from the start.
	ibValue next = Func(goodsValue, ibT("Add"));
	EXPECT_EQ(Prop(next, ibT("Discrepancy")).GetType(), ibValueTypes::TYPE_NUMBER);
}

// The object does not store it, so writing it does not change the object — an attribute of the row does.
TEST_F(FormAddedColumns, WritingAnAddedColumnDoesNotModifyTheObject)
{
	ReceiptProbe* object = nullptr;
	ibValue receipt = NewReceipt(&object);
	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValue row = Func(goodsValue, ibT("Add"));
	SectionOf(goodsValue)->SetAddedColumns({ Column(ibT("Discrepancy"), ibTypeDescription(g_valueNumberCLSID), 3) });
	object->Modify(false);

	EXPECT_TRUE(SetProp(row, ibT("Discrepancy"), ibValue(ibNumber(2))));
	EXPECT_FALSE(object->IsModified());

	EXPECT_TRUE(SetProp(row, ibT("Quantity"), ibValue(ibNumber(2))));
	EXPECT_TRUE(object->IsModified());
}

// A copied row shows what the original shows; a column given no more takes its cells and its name with it.
TEST_F(FormAddedColumns, ACopyKeepsTheCellAndAColumnGivenNoMoreGoes)
{
	ibValue receipt = NewReceipt();
	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValueTabularSectionDataObjectBase* section = SectionOf(goodsValue);
	ibValue row = Func(goodsValue, ibT("Add"));
	section->SetAddedColumns({ Column(ibT("Discrepancy"), ibTypeDescription(g_valueNumberCLSID), 3) });
	ASSERT_TRUE(SetProp(row, ibT("Discrepancy"), ibValue(ibNumber(9))));

	section->CopyValue(section->GetItem(0));
	ASSERT_EQ(Func(goodsValue, ibT("Count")).GetInteger(), 2);
	ibValue copied;
	ASSERT_TRUE(goodsValue.GetAt(ibValue(1), copied));
	EXPECT_EQ(Prop(copied, ibT("Discrepancy")).GetInteger(), 9);

	section->SetAddedColumns({});
	EXPECT_EQ(section->GetColumnCollection()->GetColumnByName(ibT("Discrepancy")), nullptr);
	EXPECT_EQ(copied.FindProp(ibT("Discrepancy")), ibNOT_FOUND);
}

// Through the form: the attribute holding the object declares the column, and the object's section has it at once.
TEST_F(FormAddedColumns, AFormAttributeGivesItsColumnToTheSectionOfItsObject)
{
	ibValue receipt = NewReceipt();
	ibValue formValue;
	ReceiptForm* form = NewForm(formValue, receipt);
	ibFormAttributeValue* main = form->GetMainAttribute();
	ASSERT_NE(main, nullptr);

	ibFormAddedColumn* added = main->AddColumnToSection(goods->GetAppMetaId(), ibT("Shelf"));
	ASSERT_NE(added, nullptr);
	EXPECT_EQ(main->FindAddedColumn(added->GetColumnId()), added);

	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValue row = Func(goodsValue, ibT("Add"));
	EXPECT_TRUE(SetProp(row, ibT("Shelf"), ibValue(ibString(ibT("A-1")))));
	EXPECT_EQ(Prop(row, ibT("Shelf")).GetString(), ibString(ibT("A-1")));

	// A name a column of the section has is not taken twice: the second is numbered.
	ibFormAddedColumn* another = main->AddColumnToSection(goods->GetAppMetaId(), ibT("Item"));
	ASSERT_NE(another, nullptr);
	EXPECT_EQ(another->GetColumnName(), ibString(ibT("Item1")));

	// …and a section the object has not is refused.
	EXPECT_EQ(main->AddColumnToSection(doc->GetAppMetaId(), ibT("Nothing")), nullptr);

	// Removed, it goes from the section too (and the column with it: nobody holds it any more).
	const ibModelId shelf = added->GetColumnId();
	EXPECT_TRUE(main->RemoveAddedColumn(shelf));
	EXPECT_EQ(SectionOf(goodsValue)->GetColumnCollection()->GetColumnByName(ibT("Shelf")), nullptr);
	EXPECT_EQ(main->FindAddedColumn(shelf), nullptr);
	EXPECT_FALSE(main->RemoveAddedColumn(shelf));
}

// A table box binds to an added column through the object, by the path a module writes (`Goods.Shelf`) and by the hops
// the binding keeps: the owner lays the section out from its metadata, and the section it steps into answers for the
// column its rows hold beyond that.
TEST_F(FormAddedColumns, APathThroughTheObjectReachesAnAddedColumn)
{
	ibValue receipt = NewReceipt();
	ibValue formValue;
	ReceiptForm* form = NewForm(formValue, receipt);
	ibFormAttributeValue* main = form->GetMainAttribute();
	ASSERT_NE(main, nullptr);
	ibFormAddedColumn* added = main->AddColumnToSection(goods->GetAppMetaId(), ibT("Shelf"));
	ASSERT_NE(added, nullptr);

	ibSourceDataObject* source = nullptr;
	ASSERT_TRUE(receipt.ConvertToValue(source));
	ibSourceDescription path;
	std::vector<ibValue> held;
	EXPECT_NO_THROW(source->WalkColumns(ibT("Goods.Shelf"), ibString(), path, held));
	ASSERT_EQ(path.GetHopCount(), 2u);
	EXPECT_EQ(path.GetLeaf(), added->GetColumnId());

	const ibBackendSourceColumn* leaf = nullptr;
	bool containerIsTable = false;
	EXPECT_TRUE(source->WalkColumns(path.m_listSource, 0, leaf, nullptr, nullptr, &containerIsTable));
	EXPECT_EQ(leaf, static_cast<const ibBackendSourceColumn*>(added));
	EXPECT_TRUE(containerIsTable);   // a column of the section's rows, bound into its table

	// …and a name neither the section nor the form has is still refused.
	ibSourceDescription missing;
	EXPECT_ANY_THROW(source->WalkColumns(ibT("Goods.Nothing"), ibString(), missing, held));
}

// An object that prepares itself anew makes new sections (PrepareEmptyObject, as the studio's does): read through the
// attribute again, they are given the column, and a path reaches it as before.
TEST_F(FormAddedColumns, AnObjectPreparedAnewGetsTheColumnBackWhenReadThroughTheAttribute)
{
	ReceiptProbe* raw = nullptr;
	ibValue receipt = NewReceipt(&raw);
	ibValue formValue;
	ReceiptForm* form = NewForm(formValue, receipt);
	ibFormAttributeValue* main = form->GetMainAttribute();
	ASSERT_NE(main, nullptr);
	ibFormAddedColumn* added = main->AddColumnToSection(goods->GetAppMetaId(), ibT("Shelf"));
	ASSERT_NE(added, nullptr);

	raw->Prepare();   // new sections, none of them given the column
	ibValue fresh = Prop(receipt, ibT("Goods"));
	ASSERT_NE(SectionOf(fresh), nullptr);
	EXPECT_EQ(SectionOf(fresh)->GetAddedColumn(added->GetColumnId()), nullptr);

	const ibSourceDataObject* source = main->GetSourceValue();
	ASSERT_NE(source, nullptr);
	ibSourceDescription path;
	std::vector<ibValue> held;
	EXPECT_NO_THROW(source->WalkColumns(ibT("Goods.Shelf"), ibString(), path, held));
	EXPECT_EQ(path.GetLeaf(), added->GetColumnId());
}

// Saved with the form: the main attribute is rebuilt from the object when a form is read, and takes its columns back
// from what was stored — the object the new form holds has them.
TEST_F(FormAddedColumns, TheColumnsAreSavedWithTheFormAndComeBackToItsObject)
{
	ibDataNode stored;
	{
		ibValue receipt = NewReceipt();
		ibValue formValue;
		ReceiptForm* form = NewForm(formValue, receipt);
		ibFormAddedColumn* added = form->GetMainAttribute()->AddColumnToSection(goods->GetAppMetaId(), ibT("Discrepancy"));
		ASSERT_NE(added, nullptr);
		added->SetColumnType(ibTypeDescription(g_valueNumberCLSID));
		ASSERT_TRUE(form->WriteAttributes(stored));
	}

	ibValue receipt = NewReceipt();
	ibValue formValue;
	ReceiptForm* form = NewForm(formValue, receipt);
	ASSERT_TRUE(form->ReadAttributes(stored));
	ASSERT_EQ(form->GetMainAttribute()->GetAddedColumns().size(), 1u);

	ibValue goodsValue = Prop(receipt, ibT("Goods"));
	ibValue row = Func(goodsValue, ibT("Add"));
	EXPECT_EQ(Prop(row, ibT("Discrepancy")).GetType(), ibValueTypes::TYPE_NUMBER);
}
