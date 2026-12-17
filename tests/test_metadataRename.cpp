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

TEST(MetadataRename, AWrittenSynonymStays)
{
	RenameFix fix;
	ASSERT_NE(fix.catalog, nullptr);
	fix.catalog->SetSynonym(wxT("Sale of goods to customers"));

	ASSERT_TRUE(fix.Rename(wxT("Sales")));

	EXPECT_EQ(fix.catalog->GetName(), ibString(wxT("Sales")));
	EXPECT_EQ(fix.catalog->GetSynonym(), ibString(wxT("Sale of goods to customers")));
}
