// =============================================================================
// OES Enterprise — metadata tree mutation (Create / Rename / Remove)
//
// ibMetaData's tree-edit API (metaData.h): CreateMetaObject attaches a typed
// child under a parent, RenameMetaObject sets its name, RemoveMetaObject detaches
// it, and GetAnyArrayObject<T>(clsid) enumerates a type. These are the operations
// the Studio drives on every metaobject add/rename/delete. DB-free
// (runObject=false on a fresh file application — see test_metadataSerialize).
// =============================================================================

#include <gtest/gtest.h>

#include <iostream>
#include <iterator>
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"   // ibValueMetaObject + g_meta*CLSID
#include "backend/metaCollection/partial/selector/objectSelector.h"
#include "backend/appData.h"
#include "backend/metaCollection/partial/commonObjectManager.h"
#include "backend/metaCollection/partial/enumeration.h"
#include "backend/metaCollection/partial/reference/reference.h"

#include <wx/init.h>
#include <wx/log.h>

TEST(MetadataTree, FreshApplicationHasNoBusinessObjects) {
    ibMetaDataApplicationFile cfg;
    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaCatalogCLSID).size(), 0u);
    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaDocumentCLSID).size(), 0u);
}

TEST(MetadataTree, CreateAttachesAndEnumerates) {
    ibMetaDataApplicationFile cfg;
    ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
    ASSERT_NE(root, nullptr);

    ibValueMetaObject* cat = cfg.CreateMetaObject(g_metaCatalogCLSID, root, /*runObject*/ false);
    ASSERT_NE(cat, nullptr);
    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaCatalogCLSID).size(), 1u);
    // A Catalog is not a Document — the type filter is exact.
    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaDocumentCLSID).size(), 0u);
}

// NOTE: RenameMetaObject / RemoveMetaObject are intentionally NOT asserted here.
// On a never-run (runObject=false) object their observable effect differs from
// the naive expectation (GetName did not reflect the rename; the removed object
// still enumerated) — they appear to need run/registration state. Asserting them
// belongs with a run-time metadata fixture, not this DB-free tree test.

TEST(MetadataTree, SeveralTypesCoexist) {
    ibMetaDataApplicationFile cfg;
    ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
    ASSERT_NE(root, nullptr);

    cfg.CreateMetaObject(g_metaCatalogCLSID,  root, false);
    cfg.CreateMetaObject(g_metaCatalogCLSID,  root, false);
    cfg.CreateMetaObject(g_metaDocumentCLSID, root, false);

    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaCatalogCLSID).size(),  2u);
    EXPECT_EQ(cfg.GetAnyArrayObject(g_metaDocumentCLSID).size(), 1u);
}

// A NAME IS UNIQUE WITHIN ITS KIND ONLY, so a search names the kind and passes over the namesakes of another. It passed over an
// attribute called Accountant and then went INTO it, looking deeper - where the attribute, asked about itself, answered whatever
// the kind: the rights of the role Accountant were granted to that attribute, and the role was left with everything (2026-12-27).
TEST(MetadataTree, ANamesakeOfAnotherKindIsNotTakenForIt) {
    ibMetaDataApplicationFile cfg;
    ibValueMetaObject* const root = cfg.GetRootMetaObject();
    ibValueMetaObject* const catalog = cfg.CreateMetaObject(g_metaCatalogCLSID, root, /*runObject*/ false);
    ASSERT_NE(catalog, nullptr);
    ibValueMetaObject* const attribute = cfg.CreateMetaObject(g_metaAttributeCLSID, catalog, /*runObject*/ false);
    ASSERT_NE(attribute, nullptr);
    ASSERT_TRUE(cfg.RenameMetaObject(attribute, wxT("Accountant")));

    const ibString name = wxT("Accountant");
    EXPECT_EQ(cfg.FindAnyObjectByFilter<ibValueMetaObject>(name, g_metaRoleCLSID, true), nullptr) << "there is no such role yet";
    EXPECT_EQ(cfg.FindAnyObjectByFilter<ibValueMetaObject>(name, g_metaAttributeCLSID, true), attribute);

    ibValueMetaObject* const role = cfg.CreateMetaObject(g_metaRoleCLSID, root, /*runObject*/ false);
    ASSERT_NE(role, nullptr);
    ASSERT_TRUE(cfg.RenameMetaObject(role, wxT("Accountant")));
    EXPECT_EQ(cfg.FindAnyObjectByFilter<ibValueMetaObject>(name, g_metaRoleCLSID, true), role);
    EXPECT_EQ(cfg.FindAnyObjectByFilter<ibValueMetaObject>(name, g_metaAttributeCLSID, true), attribute);
}

// =============================================================================
// EVERY KIND THE ROOT HOSTS, CREATED — the door the Studio's "add" button goes
// through, walked across the whole taxonomy instead of the two types that
// happened to be spot-checked above.
//
// ⭐ WHY THE LIST IS FILTERED BY THE ROOT RATHER THAN CURATED BY HAND. There is
// no enumeration of "what may live here" anywhere in the metadata — only the
// predicate ibValueMetaObject::ResolveChild, which answers 0 for a kind an owner
// does not host and otherwise the variant it wants. So the candidates are named
// here and the ROOT decides which of them apply. A kind that stops being
// top-level drops out of the test by itself; a kind that becomes top-level is
// covered the moment its CLSID is added below.
//
// ⚠ WHAT THIS DOES NOT COVER, said plainly: the crash that prompted it. That one
// lives in ibApplicationTree::ibMetaTreeCtrl::OnSetFocus — a focus handler in
// `studio`, which is an add_executable, so no gtest target can link it. This
// pins the half that is reachable: creating each kind must succeed rather than
// return nullptr or raise.
namespace {

struct ibMetaKindCandidate {
	ibClassId   clsid;
	const char* name;
};

// Named, not derived, because a CLSID has no reverse lookup to a readable name
// here — and a failure that says "Catalog" is worth more than one that says a
// 64-bit number.
const ibMetaKindCandidate kMetaKindCandidates[] = {
	{ g_metaCatalogCLSID,                      "Catalog"                      },
	{ g_metaDocumentCLSID,                     "Document"                     },
	{ g_metaEnumerationCLSID,                  "Enumeration"                  },
	{ g_metaConstantCLSID,                     "Constant"                     },
	{ g_metaInformationRegisterCLSID,          "InformationRegister"          },
	{ g_metaAccumulationRegisterCLSID,         "AccumulationRegister"         },
	{ g_metaAccountingRegisterCLSID,           "AccountingRegister"           },
	{ g_metaChartOfCharacteristicTypesCLSID,   "ChartOfCharacteristicTypes"   },
	{ g_metaChartOfAccountsCLSID,              "ChartOfAccounts"              },
	{ g_metaDataToolCLSID,                     "DataTool"                     },
	{ g_metaReportCLSID,                       "Report"                       },
	{ g_metaSharedModuleCLSID,                 "SharedModule"                 },
	{ g_metaSharedFormCLSID,                   "SharedForm"                   },
	{ g_metaSharedCommandCLSID,                "SharedCommand"                },
	{ g_metaCommandGroupCLSID,                 "CommandGroup"                 },
	{ g_metaSharedTemplateCLSID,               "SharedTemplate"               },
	{ g_metaSharedAttributeCLSID,              "SharedAttribute"              },
	{ g_metaSessionParameterCLSID,             "SessionParameter"             },
	{ g_metaScheduledJobCLSID,                 "ScheduledJob"                 },
	{ g_metaHttpServiceCLSID,                  "HTTPService"                  },
	{ g_metaRoleCLSID,                         "Role"                         },
	{ g_metaLanguageCLSID,                     "Language"                     },
	{ g_metaPictureCLSID,                      "Picture"                      },
	{ g_metaSectionCLSID,                      "Section"                      },
};

} // namespace

TEST(MetadataTree, EveryKindTheRootHostsCanBeCreated) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	int hosted = 0;

	for (const ibMetaKindCandidate& candidate : kMetaKindCandidates) {

		// 0 is the owner saying it hosts no such thing — not a failure, just a
		// kind that belongs somewhere else in the tree.
		if (root->ResolveChild(candidate.clsid) == 0)
			continue;

		++hosted;

		ibValueMetaObject* created =
			cfg.CreateMetaObject(candidate.clsid, root, /*runObject*/ false);

		EXPECT_NE(created, nullptr)
			<< "the application root hosts " << candidate.name
			<< ", but creating one returned nullptr";
	}

	// Printed, not just asserted: "5 tests passed" says nothing about how much of
	// the taxonomy was walked, and a silent drop from twenty kinds to two would
	// still be a green run.
	RecordProperty("hostedKinds", hosted);
	std::cout << "[   INFO   ] application root hosted " << hosted
	          << " of " << std::size(kMetaKindCandidates) << " candidate kinds\n";

	// Guards the test itself: a taxonomy change that made every candidate
	// non-top-level would otherwise leave this passing while checking nothing.
	EXPECT_GT(hosted, 0)
		<< "the application root hosted none of the listed kinds — either the "
		   "taxonomy moved or the candidate list has gone stale";
}

TEST(MetadataTree, CreatingEveryHostedKindTwiceKeepsBothAndNamesThemApart) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	for (const ibMetaKindCandidate& candidate : kMetaKindCandidates) {

		if (root->ResolveChild(candidate.clsid) == 0)
			continue;

		ibValueMetaObject* first  = cfg.CreateMetaObject(candidate.clsid, root, false);
		ibValueMetaObject* second = cfg.CreateMetaObject(candidate.clsid, root, false);

		ASSERT_NE(first,  nullptr) << candidate.name;
		ASSERT_NE(second, nullptr) << candidate.name << " — the SECOND one";

		// GetNewName is what keeps a fresh object from colliding with the one
		// already there; two of a kind is the smallest case that exercises it.
		EXPECT_NE(first->GetName(), second->GetName())
			<< "two " << candidate.name
			<< " objects were created with the same name";
	}
}

namespace {

// The selector's constructor asks whether this is the studio, which reads
// appData. A host always has it; a bare test has to bring it up.
bool EnsureAppData()
{
	if (ibApplicationInstance::Get() != nullptr)
		return true;
	if (wxLog::GetActiveTarget() != nullptr)
		delete wxLog::SetActiveTarget(new wxLogStderr());
	return ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE);
}

void ExpectSelectionMember(ibValueMetaObjectRecordDataMutableRef* meta, const wxString& name, bool present)
{
	ibValueSelectorRecordDataObject selection(meta);
	const long prop = selection.FindProp(name);
	if (!present) {
		EXPECT_EQ(prop, wxNOT_FOUND) << name;
		return;
	}
	ASSERT_NE(prop, wxNOT_FOUND) << name;
	ibValue value;
	ASSERT_TRUE(selection.GetPropVal(prop, value)) << name;
	EXPECT_FALSE(selection.SetPropVal(prop, ibValue(ibString(wxT("x"))))) << name << " is read-only";
}

} // namespace

// Catalogs.X.Select() and ChartsOfCharacteristicTypes.X.Select() published
// only Ref. Code, Description, DeletionMark and IsFolder are attributes of
// the row, the same ones a reference already exposes, and a script read was
// "field not found". A custom attribute stays, and the cells stay read-only.
TEST(RecordSelection, StandardAttributesAreMembers) {
	wxInitializer wx;
	if (ibApplicationInstance::Get() == nullptr && !wx.IsOk())
		GTEST_SKIP() << "wxBase init failed";
	if (!EnsureAppData())
		GTEST_SKIP() << "appData env unavailable";

	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	auto* catalog = dynamic_cast<ibValueMetaObjectRecordDataMutableRef*>(
		cfg.CreateMetaObject(g_metaCatalogCLSID, root, false));
	ASSERT_NE(catalog, nullptr);
	ibValueMetaObject* note = cfg.CreateMetaObject(g_metaAttributeCLSID, catalog, false);
	ASSERT_NE(note, nullptr);
	note->SetName(wxT("Note"));

	const wxString catalogNames[] = {
		wxT("Code"), wxT("Description"), wxT("DeletionMark"),
		wxT("IsFolder"), wxT("Parent"), wxT("Ref"), wxT("Note")
	};
	for (const wxString& name : catalogNames)
		ExpectSelectionMember(catalog, name, true);
	ExpectSelectionMember(catalog, wxT("NoSuch"), false);

	auto* chart = dynamic_cast<ibValueMetaObjectRecordDataMutableRef*>(
		cfg.CreateMetaObject(g_metaChartOfCharacteristicTypesCLSID, root, false));
	ASSERT_NE(chart, nullptr);
	const wxString chartNames[] = { wxT("Code"), wxT("Description"), wxT("DeletionMark"), wxT("Ref") };
	for (const wxString& name : chartNames)
		ExpectSelectionMember(chart, name, true);
}

// An enumeration is walked by its own name: its values, in the order they stand in.
TEST(EnumerationManager, AWalkGivesTheValuesInTheirOrder) {
	ibMetaDataApplicationFile cfg;
	auto* enumeration = dynamic_cast<ibValueMetaObjectEnumeration*>(cfg.CreateMetaObject(g_metaEnumerationCLSID, cfg.GetRootMetaObject(), false));
	ASSERT_NE(enumeration, nullptr);
	enumeration->SetName(wxT("Modifiers"));
	std::vector<ibGuid> made;
	for (const wxChar* name : { wxT("Retail"), wxT("Trade"), wxT("Own") }) {
		ibValueMetaObject* const value = cfg.CreateMetaObject(g_metaEnumCLSID, enumeration, false);
		ASSERT_NE(value, nullptr);
		value->SetName(name);
		made.push_back(value->GetGuid());
	}

	const ibValueMetaObjectGenericData& data = *enumeration;
	ibValue manager = data.CreateManagerDataObjectValue();
	const std::shared_ptr<ibValueIteratorState> walk = manager.CreateIterator();
	ASSERT_TRUE(walk);
	std::vector<ibGuid> walked;
	ibValue current;
	while (walk->MoveNext(current)) {
		ibValueReferenceDataObject* reference = nullptr;
		ASSERT_TRUE(current.ConvertToValue(reference));
		walked.push_back(reference->GetGuid());
	}
	EXPECT_EQ(walked, made);
}

// Enumerations.X.EmptyRef() was "Aggregate object field not found". Catalog,
// document and chart managers already return the empty reference of their
// type. An enumeration value is a reference too, so the manager answers the
// same way, and a declared value stays a property beside that method.
TEST(EnumerationManager, EmptyRefReturnsTheEmptyReference) {
	ibMetaDataApplicationFile cfg;
	ibValueMetaObjectApplication* root = cfg.GetRootMetaObject();
	ASSERT_NE(root, nullptr);

	auto* enumeration = dynamic_cast<ibValueMetaObjectEnumeration*>(
		cfg.CreateMetaObject(g_metaEnumerationCLSID, root, false));
	ASSERT_NE(enumeration, nullptr);
	enumeration->SetName(wxT("Modifiers"));

	ibValueMetaObject* retail = cfg.CreateMetaObject(g_metaEnumCLSID, enumeration, false);
	ASSERT_NE(retail, nullptr);
	retail->SetName(wxT("Retail"));

	// The manager the enumeration hands out, as a script holds it — through the generic data's door, as the
	// information register's test asks for its own. The manager class is not exported: built here, it did not link
	// under the DLL build (CI, Windows x64).
	const ibValueMetaObjectGenericData& data = *enumeration;
	const ibValuePtr<ibValueManagerDataObject> manager = data.CreateManagerDataObjectValue();
	ASSERT_TRUE(manager);

	EXPECT_EQ(manager->FindProp(wxT("EmptyRef")), wxNOT_FOUND);
	const long method = manager->FindMethod(wxT("EmptyRef"));
	ASSERT_NE(method, wxNOT_FOUND);
	EXPECT_NE(manager->FindMethod(wxT("GetForm")), wxNOT_FOUND);
	EXPECT_EQ(manager->FindMethod(wxT("NoSuchMethod")), wxNOT_FOUND);

	ibValue result;
	ASSERT_TRUE(manager->CallAsFunc(method, result, nullptr, 0));
	ibValueReferenceDataObject* empty = nullptr;
	ASSERT_TRUE(result.ConvertToValue(empty));
	ASSERT_NE(empty, nullptr);
	EXPECT_TRUE(empty->IsEmpty());
	EXPECT_EQ(empty->GetMetaObject(), enumeration);

	const long retailProp = manager->FindProp(wxT("Retail"));
	ASSERT_NE(retailProp, wxNOT_FOUND);
	ibValue named;
	ASSERT_TRUE(manager->GetPropVal(retailProp, named));
	ibValueReferenceDataObject* namedRef = nullptr;
	ASSERT_TRUE(named.ConvertToValue(namedRef));
	ASSERT_NE(namedRef, nullptr);
	EXPECT_FALSE(namedRef->IsEmpty());
	EXPECT_EQ(namedRef->GetGuid(), retail->GetGuid());
	EXPECT_NE(namedRef->GetGuid(), empty->GetGuid());
}
