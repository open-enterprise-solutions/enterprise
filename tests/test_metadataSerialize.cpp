// =============================================================================
// OES Enterprise — metadata serialization round-trip (Step 0 linchpin)
//
// The metadata tree is serialized by hand-maintained POSITIONAL, UNTAGGED
// field lists: SaveMeta/LoadMeta on the node, SaveData/LoadData per type, and
// the node walk SaveSubtree/LoadSubtree. Reorder one line in a Save body
// without the mirror edit in the matching Load body and every object of that
// type silently corrupts on the next reload — no other test catches it.
//
// This is the regression guard the serialization arc mandates BEFORE any
// further step (see docs/private/metadata-serialization-arc.md, "Step 0"). It proves
// the format is a fixed point: load(save(x)) re-serializes to the identical
// bytes. Any drift between a Save body and its Load mirror flips the
// byte-equality assertion.
//
// DB-free by construction:
//   * ibMetaDataApplicationFile has a public ctor (the standalone file-application
//     holder; the appData-owned subclasses are private + friend ibApplicationInstance).
//   * SaveApplicationToBuffer serializes with saveToFileFlag, which makes SaveSubtree
//     skip OnSaveMetaObject (the only DB-touching hook on the save path).
//   * A freshly-built File is never "run" (IsOpen() == false), so
//     LoadApplicationFromBuffer skips CloseDatabase; the create/load hooks for the
//     default tree (Application + Language) only set guid/id/m_metaData.
// So the round-trip needs no live ibDatabaseLayer / appData.
// =============================================================================

#include <gtest/gtest.h>

#include <cstring>

#include <wx/filename.h>   // wxFileName::CreateTempFileName
#include <wx/filefn.h>     // wxRemoveFile

#include "backend/metadataApplication.h"
#include "backend/backend_exception.h"   // ibBackendException - a node that cannot be read is refused
#include "backend/metaCollection/metaObject.h"   // g_metaCatalogCLSID
#include "backend/metaCollection/metaObjectMetadata.h"   // ibValueMetaObjectApplication — the root Metadata names
#include "backend/moduleManager/moduleManager.h"   // the Metadata global code reads
#include "core/build.h"   // version_generate, version_oes_last
#include "core/clsid.h"   // metadata_to_clsid("MD_CAT")

namespace {

bool BuffersEqual(const ibMemoryBuffer& a, const ibMemoryBuffer& b) {
	if (a.GetDataLen() != b.GetDataLen())
		return false;
	if (a.GetDataLen() == 0)
		return true;
	return std::memcmp(a.GetData(), b.GetData(), a.GetDataLen()) == 0;
}

// Save -> load (into a fresh holder) -> save again; true iff the two blobs are
// byte-identical (the serialization fixed-point property).
::testing::AssertionResult RoundTripsByteEqual(ibMetaDataApplicationFile& cfg) {
	ibMemoryBuffer b1;
	if (!cfg.SaveApplicationToBuffer(b1))       return ::testing::AssertionFailure() << "first save failed";
	ibMetaDataApplicationFile cfg2;
	if (!cfg2.LoadApplicationFromBuffer(b1))    return ::testing::AssertionFailure() << "load failed";
	ibMemoryBuffer b2;
	if (!cfg2.SaveApplicationToBuffer(b2))      return ::testing::AssertionFailure() << "re-save failed";
	if (b1.GetDataLen() != b2.GetDataLen())     return ::testing::AssertionFailure() << "length drift";
	if (!BuffersEqual(b1, b2))                  return ::testing::AssertionFailure() << "byte drift";
	return ::testing::AssertionSuccess();
}

} // namespace

// The default application (Application root + English Language) saved by a fresh
// holder, reloaded into a second holder, then re-saved — bytes must match.
// This exercises SaveMeta/LoadMeta (guid, id, name/synonym/comment props,
// interface, roles, help) and the SaveSubtree/LoadSubtree child walk.
TEST(MetadataSerialize, DefaultApplication_RoundTrip_BytesEqual) {
	ibMetaDataApplicationFile cfg1;

	ibMemoryBuffer buf1;
	ASSERT_TRUE(cfg1.SaveApplicationToBuffer(buf1));
	ASSERT_GT(buf1.GetDataLen(), 0u) << "save produced an empty blob";

	ibMetaDataApplicationFile cfg2;
	ASSERT_TRUE(cfg2.LoadApplicationFromBuffer(buf1));

	ibMemoryBuffer buf2;
	ASSERT_TRUE(cfg2.SaveApplicationToBuffer(buf2));

	ASSERT_EQ(buf1.GetDataLen(), buf2.GetDataLen())
		<< "re-serialized blob has a different length — a Save/Load mirror drifted";
	EXPECT_TRUE(BuffersEqual(buf1, buf2))
		<< "re-serialized blob differs byte-for-byte — Save/Load mirror drift";
}

// Same round-trip guard, now with a REAL business object in the tree for EVERY
// business metaobject type, added under the application root (DB-free —
// runObject=false, never run). Extends the Save/Load mirror coverage from the
// default Application + Language nodes to each type's own field list, so a
// Save/Load drift in any one type's SaveData/LoadData body is caught.
TEST(MetadataSerialize, EveryBusinessObjectType_RoundTrip_BytesEqual) {
	struct Case { const char* clsid; const wxChar* name; };
	const Case cases[] = {
		{ "MD_CAT",  wxT("Cat1")   },   // Catalog
		{ "MD_DOC",  wxT("Doc1")   },   // Document
		{ "MD_ENM",  wxT("Enum1")  },   // Enumeration
		{ "MD_CONS", wxT("Const1") },   // Constant
		{ "MD_INFR", wxT("Info1")  },   // InformationRegister
		{ "MD_ACCR", wxT("Accum1") },   // AccumulationRegister
		{ "MD_DTL",  wxT("Proc1")  },   // DataTool
		{ "MD_RPT",  wxT("Rep1")   },   // Report
		{ "MD_CHRC", wxT("Char1")  },   // ChartOfCharacteristicTypes
		{ "MD_CHOA", wxT("Acco1")  },   // ChartOfAccounts
	};

	for (const Case& c : cases) {
		ibMetaDataApplicationFile cfg1;
		ibValueMetaObjectApplication* root = cfg1.GetRootMetaObject();
		ASSERT_NE(root, nullptr) << "fresh application has no root for " << c.clsid;

		ibValueMetaObject* obj = cfg1.CreateMetaObject(
			metadata_to_clsid(ibString::FromUTF8(c.clsid)), root, /*runObject*/ false);
		ASSERT_NE(obj, nullptr) << "CreateMetaObject failed for " << c.clsid;
		cfg1.RenameMetaObject(obj, ibString(c.name));

		ibMemoryBuffer buf1;
		ASSERT_TRUE(cfg1.SaveApplicationToBuffer(buf1)) << "save failed for " << c.clsid;

		ibMetaDataApplicationFile cfg2;
		ASSERT_TRUE(cfg2.LoadApplicationFromBuffer(buf1)) << "load failed for " << c.clsid;

		ibMemoryBuffer buf2;
		ASSERT_TRUE(cfg2.SaveApplicationToBuffer(buf2)) << "re-save failed for " << c.clsid;

		ASSERT_EQ(buf1.GetDataLen(), buf2.GetDataLen()) << "length drift for " << c.clsid;
		EXPECT_TRUE(BuffersEqual(buf1, buf2))           << "byte drift for "   << c.clsid;
	}
}

// ⭐ A SCHEDULED JOB SAVES (2026-11-15). Its default schedule and its row's own requisite were both written as
// `Schedule` into one node, and since a node holds one field of a name the save refused — every apply after it too.
// The default is stored as `DefaultSchedule` now; saved, read and saved again it is the same bytes.
TEST(MetadataSerialize, ScheduledJob_RoundTrip_BytesEqual) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	ibValueMetaObject* job = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_SJOB")), root, /*runObject*/ false);
	ASSERT_NE(job, nullptr);
	cfg.RenameMetaObject(job, wxT("Cleanup"));

	EXPECT_TRUE(RoundTripsByteEqual(cfg));
}

// One level deeper: a Catalog that OWNS an attribute. Exercises the child-walk
// (SaveSubtree/LoadSubtree) plus the attribute's own field list (type descriptor
// + qualifiers), still DB-free.
TEST(MetadataSerialize, CatalogWithAttribute_RoundTrip_BytesEqual) {
	ibMetaDataApplicationFile cfg1;
	ibValueMetaObjectApplication* root = cfg1.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	ibValueMetaObject* cat =
		cfg1.CreateMetaObject(metadata_to_clsid(wxT("MD_CAT")), root, /*runObject*/ false);
	ASSERT_NE(cat, nullptr);
	cfg1.RenameMetaObject(cat, wxT("Products"));

	ibValueMetaObject* attr =
		cfg1.CreateMetaObject(metadata_to_clsid(wxT("MD_ATTR")), cat, /*runObject*/ false);
	ASSERT_NE(attr, nullptr) << "CreateMetaObject(MD_ATTR) under a catalog returned null";
	cfg1.RenameMetaObject(attr, wxT("Price"));

	ibMemoryBuffer buf1;
	ASSERT_TRUE(cfg1.SaveApplicationToBuffer(buf1));

	ibMetaDataApplicationFile cfg2;
	ASSERT_TRUE(cfg2.LoadApplicationFromBuffer(buf1));

	ibMemoryBuffer buf2;
	ASSERT_TRUE(cfg2.SaveApplicationToBuffer(buf2));

	ASSERT_EQ(buf1.GetDataLen(), buf2.GetDataLen())
		<< "Catalog+attribute re-serialized to a different length";
	EXPECT_TRUE(BuffersEqual(buf1, buf2))
		<< "Catalog+attribute re-serialized differently byte-for-byte";
}

// A Document that owns a (DB-backed) tabular section.
TEST(MetadataSerialize, DocumentWithTabularSection_RoundTrip_BytesEqual) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	ibValueMetaObject* doc = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_DOC")), root, false);
	ASSERT_NE(doc, nullptr);
	cfg.RenameMetaObject(doc, wxT("Invoice"));

	ibValueMetaObject* tab = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_TBLR")), doc, false);
	ASSERT_NE(tab, nullptr) << "CreateMetaObject(MD_TBLR) under a document returned null";
	cfg.RenameMetaObject(tab, wxT("Lines"));

	EXPECT_TRUE(RoundTripsByteEqual(cfg));
}

// Several sibling business objects in one application — exercises the sibling subtree
// walk, not just a single object.
TEST(MetadataSerialize, MultipleSiblingObjects_RoundTrip_BytesEqual) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	ibValueMetaObject* cat = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_CAT")), root, false);
	ibValueMetaObject* doc = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_DOC")), root, false);
	ibValueMetaObject* enm = cfg.CreateMetaObject(metadata_to_clsid(wxT("MD_ENM")), root, false);
	ASSERT_NE(cat, nullptr);
	ASSERT_NE(doc, nullptr);
	ASSERT_NE(enm, nullptr);
	cfg.RenameMetaObject(cat, wxT("Products"));
	cfg.RenameMetaObject(doc, wxT("Orders"));
	cfg.RenameMetaObject(enm, wxT("Status"));

	EXPECT_TRUE(RoundTripsByteEqual(cfg));
}

// Reloading the same blob a second time must reproduce it again — the format is
// a stable fixed point, not merely equal on the first pass (guards against a
// load that consumes more/less than save wrote and only diverges on re-entry).
TEST(MetadataSerialize, DefaultApplication_RoundTrip_Idempotent) {
	ibMetaDataApplicationFile cfg1;
	ibMemoryBuffer buf1;
	ASSERT_TRUE(cfg1.SaveApplicationToBuffer(buf1));

	ibMetaDataApplicationFile cfg2;
	ASSERT_TRUE(cfg2.LoadApplicationFromBuffer(buf1));
	ibMemoryBuffer buf2;
	ASSERT_TRUE(cfg2.SaveApplicationToBuffer(buf2));

	ibMetaDataApplicationFile cfg3;
	ASSERT_TRUE(cfg3.LoadApplicationFromBuffer(buf2));
	ibMemoryBuffer buf3;
	ASSERT_TRUE(cfg3.SaveApplicationToBuffer(buf3));

	EXPECT_TRUE(BuffersEqual(buf2, buf3))
		<< "second reload diverged — load does not consume exactly what save wrote";
}

// ⭐ A NEWER PLATFORM'S COMPATIBILITY VERSION IS REFUSED, not read as this platform's newest: run so, the application
// would do what its author never saw, and saved back it would say this platform's version (ibMetaData::CheckVersion).
// Refused as any tree that does not apply is — in the journal, the load false, the tree held before left as it was.
TEST(MetadataSerialize, LoadApplication_VersionOfANewerPlatform_IsRefused) {
	ibMetaDataApplicationFile saved;
	saved.SetVersion(version_generate(99, 0, 0));
	ibMemoryBuffer buffer;
	ASSERT_TRUE(saved.SaveApplicationToBuffer(buffer));

	ibMetaDataApplicationFile loaded;
	const ibVersionId before = loaded.GetVersion();
	EXPECT_FALSE(loaded.LoadApplicationFromBuffer(buffer));
	EXPECT_EQ(before, loaded.GetVersion());
}

// …and this platform's own reads back as it was written.
TEST(MetadataSerialize, LoadApplication_VersionOfThisPlatform_ReadsBack) {
	ibMetaDataApplicationFile saved;
	ibMemoryBuffer buffer;
	ASSERT_TRUE(saved.SaveApplicationToBuffer(buffer));

	ibMetaDataApplicationFile loaded;
	ASSERT_TRUE(loaded.LoadApplicationFromBuffer(buffer));
	EXPECT_EQ(static_cast<ibVersionId>(version_oes_last), loaded.GetVersion());
}

// A blob that round-trips through file I/O (SaveApplicationToFile → LoadApplicationFromFile)
// must match the in-memory buffer save — confirms the file path funnels through
// the same SaveApplicationToBuffer/LoadApplicationFromBuffer seam with no extra framing.
TEST(MetadataSerialize, DefaultApplication_FileRoundTrip_MatchesBuffer) {
	ibMetaDataApplicationFile cfg1;
	ibMemoryBuffer bufMem;
	ASSERT_TRUE(cfg1.SaveApplicationToBuffer(bufMem));

	const ibString path = wxFileName::CreateTempFileName(wxT("oes_meta_rt_"));
	ASSERT_FALSE(path.IsEmpty());
	ASSERT_TRUE(cfg1.SaveApplicationToFile(path));

	ibMetaDataApplicationFile cfg2;
	ASSERT_TRUE(cfg2.LoadApplicationFromFile(path));
	ibMemoryBuffer bufFromFile;
	ASSERT_TRUE(cfg2.SaveApplicationToBuffer(bufFromFile));

	wxRemoveFile(path);

	EXPECT_TRUE(BuffersEqual(bufMem, bufFromFile))
		<< "file round-trip diverged from the in-memory buffer seam";
}

// Code reads the application's name, caption and version from the Metadata global, beside its kinds. The version is the
// compatibility version, a number - the one version an application has: the platform behaviour it runs in.
TEST(MetadataSerialize, MetadataNamesTheApplicationAndItsVersion) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* const root = cfg.GetRootMetaObject();
	root->SetName(wxT("Garage"));
	root->SetSynonym(wxT("Garage service"));

	ibValue metadata(new ibValueModuleManager::ibValueMetadataUnit(&cfg));
	auto read = [&](const wxChar* name) {
		const long prop = metadata.FindProp(name);
		ibValue value;
		if (prop == wxNOT_FOUND)
			ADD_FAILURE() << "Metadata has no " << wxString(name).ToStdString();
		else
			metadata.GetPropVal(prop, value);
		return value;
	};
	EXPECT_EQ(wxString(wxT("Garage")), read(wxT("Name")).GetString());
	EXPECT_EQ(wxString(wxT("Garage service")), read(wxT("Synonym")).GetString());
	EXPECT_EQ(cfg.GetVersion(), read(wxT("Version")).GetUInteger());
	EXPECT_EQ(wxString(wxT("2.0.0")), FormatVersion(version_generate(2, 0, 0)));
	EXPECT_NE(wxNOT_FOUND, metadata.FindProp(wxT("Catalogs"))) << "the kinds are still there";
}
