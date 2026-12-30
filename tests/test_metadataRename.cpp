// =============================================================================
// OES Enterprise — what a rename in the object inspector does to the synonym.
//
// The inspector renames through the metaobject's property events: OnPropertyChanging asks the metadata for the rename
// (RenameMetaObject), OnPropertyChanged follows it. The synonym follows the name only while it is the one the old name
// made; a synonym somebody wrote stays - it used to be regenerated unasked, and a three-language caption came out of
// the rename as the new name's words, in no language but the name's.
//
// DB-FREE AND UI-FREE, like test_metadataMove: a fresh ibMetaDataApplicationFile, a catalog created with
// runObject=false.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT - the engine's headers include no wx

#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"   // g_metaCatalogCLSID
#include "backend/metaCollection/partial/reference/reference.h"

namespace {

// A catalog `GoodsSale` in a fresh application, renamed as the inspector renames it.
struct RenameFix {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObject* catalog = nullptr;

	RenameFix() {
		catalog = cfg.CreateMetaObject(g_metaCatalogCLSID, cfg.GetRootMetaObject(), /*runObject*/ false);
		if (catalog != nullptr)
			cfg.RenameMetaObject(catalog, wxT("GoodsSale"));
	}

	bool Rename(const ibString& name) {
		ibProperty* const property = catalog->GetProperty(wxT("Name"));
		if (property == nullptr)
			return false;
		const ibVariant was = property->GetValue();
		if (!catalog->OnPropertyChanging(property, ibVariant(name)))
			return false;
		catalog->OnPropertyChanged(property, was, property->GetValue());
		return true;
	}
};

} // namespace

TEST(MetadataRename, AGeneratedSynonymFollowsTheName)
{
	RenameFix fix;
	ASSERT_NE(fix.catalog, nullptr);
	fix.catalog->SetSynonym(wxT("Goods sale"));

	ASSERT_TRUE(fix.Rename(wxT("CustomerOrder")));

	EXPECT_EQ(fix.catalog->GetName(), ibString(wxT("CustomerOrder")));
	EXPECT_EQ(fix.catalog->GetSynonym(), ibString(wxT("Customer order")));
}

// An attribute, a standard one and a tabular section are all `Goods.Name` to a query and to a script: one name, one of them.
TEST(MetadataRename, AFieldTakesNoNameAnotherFieldHas)
{
	RenameFix fix;
	ASSERT_NE(fix.catalog, nullptr);
	ibValueMetaObject* const attribute = fix.cfg.CreateMetaObject(g_metaAttributeCLSID, fix.catalog, /*runObject*/ false);
	ibValueMetaObject* const section = fix.cfg.CreateMetaObject(g_metaTableRefCLSID, fix.catalog, /*runObject*/ false);
	ASSERT_TRUE(attribute != nullptr && section != nullptr);

	EXPECT_FALSE(fix.cfg.RenameMetaObject(attribute, wxT("code"))) << "the standard one's, in any case";
	EXPECT_TRUE(fix.cfg.RenameMetaObject(attribute, wxT("Colour")));
	EXPECT_FALSE(fix.cfg.RenameMetaObject(section, wxT("Colour")));
	EXPECT_TRUE(fix.cfg.RenameMetaObject(section, wxT("Units")));
	EXPECT_TRUE(fix.cfg.RenameMetaObject(attribute, wxT("colour"))) << "its own name, spelled anew";

	// …and a section's own field may be called as the section is
	ibValueMetaObject* const line = fix.cfg.CreateMetaObject(g_metaAttributeCLSID, section, /*runObject*/ false);
	ASSERT_NE(line, nullptr);
	EXPECT_TRUE(fix.cfg.RenameMetaObject(line, wxT("Units")));
	EXPECT_TRUE(fix.cfg.RenameMetaObject(line, wxT("Colour"))) << "the catalog's Colour is another object's field";
}

TEST(MetadataRename, AWrittenSynonymStays)
{
	RenameFix fix;
	ASSERT_NE(fix.catalog, nullptr);
	fix.catalog->SetSynonym(wxT("Sale of goods to customers"));

	ASSERT_TRUE(fix.Rename(wxT("Sales")));

	EXPECT_EQ(fix.catalog->GetName(), ibString(wxT("Sales")));
	EXPECT_EQ(fix.catalog->GetSynonym(), ibString(wxT("Sale of goods to customers")));
}

// The names a reference answers to are its catalog's, one table for all of them: a field that comes, or gets another name,
// after they were asked is answered to as well.
TEST(MetadataRename, AReferenceAnswersToTheFieldsThereAreNow)
{
	RenameFix fix;
	ASSERT_NE(fix.catalog, nullptr);
	ibValueMetaObjectRecordDataRef* catalog = nullptr;
	ASSERT_TRUE(fix.catalog->ConvertToValue(catalog));
	const ibValue reference(ibValueReferenceDataObject::Create(catalog));
	EXPECT_EQ(reference.FindProp(wxT("Weight")), ibNOT_FOUND);

	ibValueMetaObject* const field = fix.cfg.CreateMetaObject(g_metaAttributeCLSID, fix.catalog, /*runObject*/ false);
	ASSERT_NE(field, nullptr);
	ASSERT_TRUE(fix.cfg.RenameMetaObject(field, wxT("Weight")));
	EXPECT_NE(reference.FindProp(wxT("Weight")), ibNOT_FOUND);

	ASSERT_TRUE(fix.cfg.RenameMetaObject(field, wxT("Volume")));
	EXPECT_EQ(reference.FindProp(wxT("Weight")), ibNOT_FOUND);
	EXPECT_NE(reference.FindProp(wxT("Volume")), ibNOT_FOUND);
}
