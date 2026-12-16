// What an object owns holds the object (#645).
//
// A tabular section speaks through its object on every write (AppendRow marks the object modified), and a
// document's RegisterRecords holder through its document (it builds its record sets from the document's
// reference). Both kept a raw pointer to the owner, so one that outlived the owner wrote through freed
// memory: `Ref.GetObject().Goods.Add()` let go of the object as soon as `.Goods` was read.
//
// The first cases let go of every hold on the object except the one through what it owns, then use that.
// Before the fix that was a use-after-free; the sanitizer build (OES_SANITIZE=address) names it, and a plain
// build usually crashes in AppendRow. The last two count the object's end (DocumentProbe): it ends when
// nobody holds its section, and when the section is held, it ends with the last hold — once, either way.

#include <gtest/gtest.h>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/procUnit.h"
#include "backend/compiler/value.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/resource/metaResourceObject.h"
#include "backend/metaCollection/partial/accumulationRegister.h"
#include "backend/metaCollection/partial/document.h"
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "core/clsid.h"

// After the engine's headers: on Windows wx/init.h brings windows.h, whose GetForm macro would rename
// ibValueRecordDataObject::GetForm in them (GetFormW, unresolved at link).
#include <wx/init.h>

namespace {

// Reaches the protected PrepareEmptyObject — what InitializeObject does for a new object, without the
// module and the runtime around it, which these cases do not need — and counts its own end.
class DocumentProbe : public ibValueRecordDataObjectDocument {
public:
	explicit DocumentProbe(const ibValueMetaObjectDocument* meta, int* ended = nullptr)
		: ibValueRecordDataObjectDocument(meta), m_ended(ended) {}
	~DocumentProbe() override {
		if (m_ended != nullptr)
			++*m_ended;
	}
	void Prepare() { PrepareEmptyObject(); }
private:
	int* m_ended;   // how many times this object ended, for a case that asks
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

ibValue Func(ibValue& value, const ibString& name)
{
	ibValue result;
	const long number = value.FindMethod(name);
	EXPECT_NE(number, ibNOT_FOUND) << name;
	if (number != ibNOT_FOUND)
		EXPECT_TRUE(value.CallAsFunc(number, result, nullptr, 0)) << name;
	return result;
}

struct OwnedHoldsOwner : ::testing::Test {
	wxInitializer                                m_wxInit;
	std::shared_ptr<ibDatabaseLayerSQLite>       db;
	std::unique_ptr<ibMetaDataApplicationFile> cfg;
	ibValueMetaObjectDocument*                   doc = nullptr;

	void SetUp() override {
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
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

		// A document with a tabular section Goods (one string column, Item)…
		doc = dynamic_cast<ibValueMetaObjectDocument*>(cfg->CreateMetaObject(g_metaDocumentCLSID, root, false));
		ASSERT_NE(doc, nullptr);
		doc->SetName(ibT("Receipt"));
		ibValueMetaObject* goods = cfg->CreateMetaObject(g_metaTableCLSID, doc, false);
		ASSERT_NE(goods, nullptr);
		goods->SetName(ibT("Goods"));
		auto* item = dynamic_cast<ibValueMetaObjectAttribute*>(cfg->CreateMetaObject(g_metaAttributeCLSID, goods, false));
		ASSERT_NE(item, nullptr);
		item->SetName(ibT("Item"));
		item->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);

		// …and an accumulation register Stock it posts to.
		auto* reg = dynamic_cast<ibValueMetaObjectAccumulationRegister*>(
			cfg->CreateMetaObject(g_metaAccumulationRegisterCLSID, root, false));
		ASSERT_NE(reg, nullptr);
		reg->SetName(ibT("Stock"));
		auto* dimension = dynamic_cast<ibValueMetaObjectDimension*>(cfg->CreateMetaObject(g_metaDimensionCLSID, reg, false));
		auto* resource = dynamic_cast<ibValueMetaObjectResource*>(cfg->CreateMetaObject(g_metaResourceCLSID, reg, false));
		ASSERT_NE(dimension, nullptr);
		ASSERT_NE(resource, nullptr);
		dimension->SetName(ibT("Item"));
		dimension->GetTypeDesc().SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		resource->SetName(ibT("Quantity"));
		reg->GetRegisterRecorder()->GetTypeDesc().AppendMetaType(
			reference_to_clsid(doc->GetAppMetaId(), clsid_metaclass(doc->GetClassType())));
		doc->GetRecordDescription(ibRecorderWrites::Movements).AppendMetaType(reg->GetAppMetaId());

		ASSERT_TRUE(cfg->RunDatabase());
	}

	void TearDown() override {
		if (cfg) cfg->CloseDatabase();
		cfg.reset();
		if (ibApplicationInstance::Get() != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (db) db->Close();
		db.reset();
	}

	// A new object, held only by the value handed back; `raw` is for asking it things while what it owns holds
	// it, `ended` counts its end.
	ibValue NewObject(DocumentProbe** raw, int* ended = nullptr) {
		auto* object = new DocumentProbe(doc, ended);
		ibValue held(object);
		object->Prepare();
		object->Modify(false);
		*raw = object;
		return held;
	}
};

} // namespace

// The chain from the issue: the object is a temporary, gone once `.Goods` is read; the row is added after.
TEST_F(OwnedHoldsOwner, ASectionTakenFromATemporaryObjectAddsARow)
{
	DocumentProbe* object = nullptr;
	ibValue goods;
	{
		ibValue temporary = NewObject(&object);
		goods = Prop(temporary, ibT("Goods"));
	}
	ASSERT_NE(goods.ConvertToType<ibValueTabularSectionDataObjectBase>(), nullptr);

	ibValue row = Func(goods, ibT("Add"));
	EXPECT_FALSE(row.IsEmpty());
	EXPECT_EQ(Func(goods, ibT("Count")).GetInteger(), 1);
	// The section's object is still the one it came from, and the row was written through to it.
	EXPECT_TRUE(object->IsModified());
}

// A function makes an object of its own and returns only its section; the caller adds a row.
TEST_F(OwnedHoldsOwner, ASectionReturnedFromAFunctionOutlivesTheFunctionsObject)
{
	const ibString src = ibCompileCode::GetCodeStyle() == CODE_CES
		? ibString(ibT("function TakeGoods(obj) { return obj.Goods; }\n")
		           ibT("function AddRow(goods) { goods.Add(); return goods.Count(); }\n"))
		: ibString(ibT("Function TakeGoods(Obj)\n  Return Obj.Goods;\nEndFunction\n")
		           ibT("Function AddRow(Goods)\n  Goods.Add();\n  Return Goods.Count();\nEndFunction\n"));
	ibCompileCode cc(ibT("ownedHoldsOwner"), ibT("memory"), false);
	ibString why;
	bool compiled = false;
	try { compiled = cc.Compile(src); }
	catch (const ibBackendException& err) { why = err.GetErrorDescription(); }
	ASSERT_TRUE(compiled) << why.ToStdString();
	const auto unitHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& unit = *unitHolder;
	unit.Execute(cc.m_cByteCode);

	DocumentProbe* object = nullptr;
	ibValue goods;
	{
		ibValue local = NewObject(&object);
		ASSERT_TRUE(unit.CallAsFunc(ibT("TakeGoods"), goods, local));
	}
	ibValue count;
	ASSERT_TRUE(unit.CallAsFunc(ibT("AddRow"), count, goods));
	EXPECT_EQ(count.GetInteger(), 1);
	EXPECT_TRUE(object->IsModified());
}

// The object puts its section aside (prepared again — as Read does) while somebody still holds the old
// one: that one stays usable, and keeps the object that owned it.
TEST_F(OwnedHoldsOwner, ASectionPutAsideAndStillHeldKeepsItsObject)
{
	DocumentProbe* object = nullptr;
	ibValue held = NewObject(&object);
	ibValue old = Prop(held, ibT("Goods"));
	object->Prepare();
	ibValue fresh = Prop(held, ibT("Goods"));
	ASSERT_NE(old.GetRef(), fresh.GetRef()) << "preparing again made no new section";

	held = ibValue();
	Func(old, ibT("Add"));
	EXPECT_EQ(Func(old, ibT("Count")).GetInteger(), 1);
	EXPECT_EQ(Func(fresh, ibT("Count")).GetInteger(), 0);
}

// A document's RegisterRecords holder, handed out and held after the document is let go: it still builds
// its record sets from the document, and RegisterRecords.Stock is there.
TEST_F(OwnedHoldsOwner, ARegisterRecordsHolderOutlivesItsDocument)
{
	DocumentProbe* object = nullptr;
	ibValue records;
	{
		ibValue temporary = NewObject(&object);
		records = ibValue(new ibValueRecordDataObjectRecorderRef::ibRecorderRegister(object));
	}
	auto* holder = records.ConvertToType<ibValueRecordDataObjectRecorderRef::ibRecorderRegister>();
	ASSERT_NE(holder, nullptr);
	holder->CreateRecordSet();   // reads the document's description and reference
	ibValue stock = Prop(records, ibT("Stock"));
	EXPECT_NE(stock.ConvertToType<ibValueRecordSetObject>(), nullptr);
	EXPECT_EQ(object->GetMetaObject(), doc);
}

// The object is let go and nobody else holds its section: it ends, and its sections with it. The object's
// own hold on them must not hold the object — that would be a ring nobody breaks.
TEST_F(OwnedHoldsOwner, AnObjectLetGoWithItsSectionUnheldEnds)
{
	int ended = 0;
	DocumentProbe* object = nullptr;
	{
		ibValue held = NewObject(&object, &ended);
		ibValue goods = Prop(held, ibT("Goods"));   // a hold from outside, taken and let go before the object's
		Func(goods, ibT("Add"));
	}
	EXPECT_EQ(ended, 1);
}

// The object is held only through its section: it outlives its last other hold, and ends with the section's.
TEST_F(OwnedHoldsOwner, AnObjectHeldThroughItsSectionEndsWithTheLastHold)
{
	int ended = 0;
	DocumentProbe* object = nullptr;
	ibValue goods;
	{
		ibValue held = NewObject(&object, &ended);
		goods = Prop(held, ibT("Goods"));
	}
	EXPECT_EQ(ended, 0);
	goods = ibValue();
	EXPECT_EQ(ended, 1);
}
