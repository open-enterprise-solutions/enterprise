// =============================================================================
// A FIELD THAT LEADS - what a register's records, a data tool, a report are ABOUT: the object such a field refers to leads
// them, they stand as pages beside its form and a register's records are deleted with it (2026-12-28).
//
// Here: where the property says something, and which attributes an object leads by. DB-FREE: objects of a fresh application, not run.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT - the engine's headers include no wx

#include <vector>

#include "backend/metadataApplication.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/objCtor.h"   // reference_to_clsid
#include "backend/propertyManager/propertyObject.h"
#include "backend/system/value/valueType.h"

namespace {

struct LeadingField : ::testing::Test {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectRecordDataMutableRef* items = nullptr;
	ibValueMetaObjectRecordDataMutableRef* firms = nullptr;

	void SetUp() override {
		items = dynamic_cast<ibValueMetaObjectRecordDataMutableRef*>(Make(g_metaCatalogCLSID, cfg.GetRootMetaObject(), wxT("Items")));
		firms = dynamic_cast<ibValueMetaObjectRecordDataMutableRef*>(Make(g_metaCatalogCLSID, cfg.GetRootMetaObject(), wxT("Firms")));
		ASSERT_TRUE(items != nullptr && firms != nullptr);
	}

	ibValueMetaObject* Make(const ibClassId& kind, ibValueMetaObject* owner, const ibString& name) {
		ibValueMetaObject* const object = cfg.CreateMetaObject(kind, owner, /*runObject*/ false);
		if (object != nullptr)
			cfg.RenameMetaObject(object, name);
		return object;
	}

	static ibClassId ReferenceTo(const ibValueMetaObject* object) {
		return reference_to_clsid(object->GetAppMetaId(), clsid_metaclass(object->GetClassType()));
	}

	// …and what `object` leads `led` by.
	static std::vector<ibValueMetaObjectAttributeBase*> Leading(const ibValueMetaObject* led, const ibValueMetaObject* object) {
		std::vector<ibValueMetaObjectAttributeBase*> array = dynamic_cast<const ibValueMetaObjectCompositeData*>(led)->GetLeadingAttributeArrayObject();
		std::erase_if(array, [object](const ibValueMetaObjectAttributeBase* attribute) {
			return !ibValueTypeDescription::AllowValue(attribute->GetTypeDesc(), ReferenceTo(object), object->GetMetaData());
		});
		return array;
	}

	// An attribute of `owner`, said to lead. Its type is given once every object is there (Refer): nothing is run here, and an object made after it
	// takes a type nobody has registered back out.
	ibValueMetaObjectAttribute* Attribute(const ibClassId& kind, ibValueMetaObject* owner, const ibString& name) {
		auto* const attribute = dynamic_cast<ibValueMetaObjectAttribute*>(Make(kind, owner, name));
		EXPECT_NE(attribute, nullptr);
		EXPECT_FALSE(attribute->IsLeading()) << "it leads when it is said to";
		attribute->GetProperty(ibT("Leading"))->SetValue(ibVariant(true));
		return attribute;
	}
	static void Refer(ibValueMetaObjectAttributeBase* attribute, const ibValueMetaObject* to) {
		attribute->GetTypeDesc().SetDefaultMetaType(ReferenceTo(to));
	}
};

} // namespace

TEST_F(LeadingField, AnObjectLeadsWhatRefersToIt)
{
	ibValueMetaObject* const root = cfg.GetRootMetaObject();
	ibValueMetaObject* const prices = Make(g_metaInformationRegisterCLSID, root, wxT("Prices"));
	ibValueMetaObject* const files = Make(g_metaDataToolCLSID, root, wxT("Files"));
	ibValueMetaObjectAttributeBase* const item = Attribute(g_metaDimensionCLSID, prices, wxT("Item"));
	ibValueMetaObjectAttributeBase* const target = Attribute(g_metaAttributeCLSID, files, wxT("Target"));
	ibValueMetaObjectAttributeBase* const firm = Attribute(g_metaAttributeCLSID, files, wxT("Firm"));
	Refer(item, items);
	Refer(target, items);
	Refer(firm, firms);

	EXPECT_EQ(Leading(prices, items), (std::vector<ibValueMetaObjectAttributeBase*>{ item }));
	EXPECT_EQ(Leading(files, items), (std::vector<ibValueMetaObjectAttributeBase*>{ target }));
	EXPECT_EQ(Leading(files, firms), (std::vector<ibValueMetaObjectAttributeBase*>{ firm }));
	EXPECT_TRUE(Leading(prices, firms).empty());
}

// A subordinate catalog needs no word of its own: its owner is said.
TEST_F(LeadingField, AnOwnerLeadsItsSubordinateCatalog)
{
	auto* const contracts = dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(Make(g_metaCatalogCLSID, cfg.GetRootMetaObject(), wxT("Contracts")));
	ASSERT_NE(contracts, nullptr);
	EXPECT_TRUE(Leading(contracts, firms).empty());
	contracts->GetDataOwner()->GetTypeDesc().SetDefaultMetaType(ReferenceTo(firms));
	EXPECT_EQ(Leading(contracts, firms), (std::vector<ibValueMetaObjectAttributeBase*>{ contracts->GetDataOwner() }));
	EXPECT_TRUE(Leading(contracts, items).empty());
}

// Said where it means nothing, it says nothing.
TEST_F(LeadingField, OnlyADimensionOfAnInformationRegisterOrAnAttributeOfAToolLeads)
{
	ibValueMetaObject* const root = cfg.GetRootMetaObject();
	ibValueMetaObject* const prices = Make(g_metaInformationRegisterCLSID, root, wxT("Prices"));
	ibValueMetaObject* const stock = Make(g_metaAccumulationRegisterCLSID, root, wxT("Stock"));

	ibValueMetaObjectAttributeBase* const substitute = Attribute(g_metaResourceCLSID, prices, wxT("Substitute"));   // says nothing of whose the record is
	Attribute(g_metaDimensionCLSID, prices, wxT("Number"));                                                         // a string
	ibValueMetaObjectAttributeBase* const item = Attribute(g_metaDimensionCLSID, stock, wxT("Item"));               // a movement is its document's
	ibValueMetaObjectAttributeBase* const main = Attribute(g_metaAttributeCLSID, firms, wxT("Main"));
	Refer(substitute, items);
	Refer(item, items);
	Refer(main, items);

	EXPECT_TRUE(Leading(prices, items).empty());
	EXPECT_TRUE(Leading(stock, items).empty());
	EXPECT_TRUE(Leading(firms, items).empty());
}

// The records are looked for by it, for the page and as they go with the object.
TEST_F(LeadingField, ALeadingOneIsIndexed)
{
	ibValueMetaObject* const prices = Make(g_metaInformationRegisterCLSID, cfg.GetRootMetaObject(), wxT("Prices"));
	ibValueMetaObjectAttribute* const item = Attribute(g_metaDimensionCLSID, prices, wxT("Item"));
	EXPECT_EQ(item->GetIndexingMode(), ibIndexingMode::ibIndexingMode_Index);
	item->GetProperty(ibT("Leading"))->SetValue(ibVariant(false));
	EXPECT_EQ(item->GetIndexingMode(), ibIndexingMode::ibIndexingMode_DontIndex);
}
