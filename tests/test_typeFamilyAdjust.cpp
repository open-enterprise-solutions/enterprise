// =============================================================================
// A value written into an attribute whose type is a FAMILY — `DocumentRef`, `AnyRef`, `CatalogRef` —
// (#157).
//
// A family names no single type: it creates nothing and its gate (AllowValue) admits every member.
// ibValueTypeDescription::AdjustValue compared the value's class with the declaration's, missed (the
// value's class is the CONCRETE reference, `DocumentRef.Other`, not the family's id) and asked the
// factory for a `DocumentRef`, which "cannot be created without arguments". So every assignment of a
// reference to an attribute of a generic type raised.
//
// It asks the declared type's gate now, the same one a typed variable is checked by, and the value door
// answers a type with nothing of its own to make with the empty value instead of a refusal.
//
// No database and no application: the families are registered by the platform itself, and a member's
// class id is all the gate looks at, so a probe value that answers a class id stands in for a reference.
// =============================================================================

#include <gtest/gtest.h>
#include <wx/init.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include <algorithm>
#include <vector>

#include "backend/appData.h"                   // the environment an application is run in
#include "backend/backend_type.h"              // GetTypesByFilter — what the reference shape offers
#include "backend/compiler/compileCode.h"      // the code style an application brings
#include "backend/compiler/value.h"
#include "backend/metaCtor.h"                  // ib_find_meta_any_kind / ibCtorMetaAnyKind
#include "backend/metaCollection/metaObject.h" // g_metaDocumentCLSID / g_metaCatalogCLSID — the metaclasses the ids carry
#include "backend/metadataApplication.h"       // an application whose references a family opens to
#include "backend/objCtor.h"                   // ibOpenBarriers
#include "backend/system/value/valueType.h"    // ibValueTypeDescription::AdjustValue
#include "core/description/typeDescription.h"           // ibTypeDescription

namespace {

// Stands in for a reference to some object: answers the class id it is given.
class ibReferenceProbe : public ibValue {
public:
	explicit ibReferenceProbe(const ibClassId& clsid)
		: ibValue(ibValueTypes::TYPE_VALUE, false), m_clsid(clsid) {}
	ibClassId GetClassType() const override { return m_clsid; }
private:
	ibClassId m_clsid;
};

// A value that holds a reference to a heap probe — the shape an object's `Ref` has: TYPE_REFFER, and
// GetClassType() answers the referenced object's class.
ibValue ReferenceTo(const ibClassId& clsid) {
	return ibValue(static_cast<ibValue*>(new ibReferenceProbe(clsid)));
}

ibTypeDescription Declares(const ibClassId& clsid) {
	return ibTypeDescription(std::vector<ibClassId>{ clsid });
}

// A document's reference and a catalog's — the metaclass is in the id (clsid.h), which is all a family's gate
// reads: the metaclass's own id, as the platform registers it.
const ibClassId kMember   = reference_to_clsid(ibAppMetaId(0, 4242), clsid_metaclass(g_metaDocumentCLSID));
const ibClassId kStranger = reference_to_clsid(ibAppMetaId(0, 4243), clsid_metaclass(g_metaCatalogCLSID));

} // namespace

// ---- AnyRef: every reference passes ---------------------------------------------------------------

// A family's members come in the order of their ids, whatever order they were registered in: an application edited and the
// same one loaded are compared list by list, and an order of its own on each side made one module's text a change of structure.
TEST(TypeFamilyAdjust, AFamilysMembersAreInTheOrderOfTheirIds)
{
	wxInitializer wx;
	if (!wx.IsOk() || !ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
		GTEST_SKIP() << "no application environment headless";
	// RunDatabase sets this thread's code style to the application's; the binary runs its own (test_compiler.cpp)
	struct Leave {
		const short m_codeStyle = ibCompileCode::GetCodeStyle();
		~Leave() { ibCompileCode::SetCodeStyle(m_codeStyle); ibApplicationInstance::DestroyAppDataEnv(); }
	} leave;
	ibMetaDataApplicationFile application;
	for (const wchar_t* name : { L"One", L"Two", L"Three" })
		for (const ibClassId& kind : { g_metaDocumentCLSID, g_metaCatalogCLSID }) {
			ibValueMetaObject* const object = application.CreateMetaObject(kind, application.GetRootMetaObject(), false);
			ASSERT_NE(object, nullptr);
			object->SetName(name);
		}
	ASSERT_TRUE(application.RunDatabase());
	std::vector<ibClassId> registered;
	for (const ibCtorMetaValueType* reference : application.GetListCtorsByType(ibCtorObjectMetaType::ibCtorObjectMetaType_Reference))
		registered.push_back(reference->GetClassType());
	ASSERT_FALSE(std::is_sorted(registered.begin(), registered.end())) << "registered in that order already: nothing is tried here";
	const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(wxT("AnyRef"));
	ASSERT_NE(anyRef, nullptr);
	const std::vector<ibClassId> members = ibOpenBarriers(ibTypeDescription(anyRef->GetClassType()), &application).GetClsidList();
	EXPECT_EQ(members.size(), registered.size());
	EXPECT_TRUE(std::is_sorted(members.begin(), members.end()));
	application.CloseDatabase();
}

TEST(TypeFamilyAdjust, AnyRef_AReference_PassesAsItIs)
{
	const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(wxT("AnyRef"));
	ASSERT_NE(anyRef, nullptr);

	const ibValue reference = ReferenceTo(kMember);
	const ibValue result = ibValueTypeDescription::AdjustValue(Declares(anyRef->GetClassType()), reference, nullptr);

	EXPECT_EQ(result.GetClassType(), kMember) << "a reference written into an AnyRef attribute is kept";
}

TEST(TypeFamilyAdjust, AnyRef_NotAReference_BecomesEmpty)
{
	const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(wxT("AnyRef"));
	ASSERT_NE(anyRef, nullptr);

	const ibValue result = ibValueTypeDescription::AdjustValue(Declares(anyRef->GetClassType()), ibValue(5), nullptr);

	EXPECT_TRUE(result.IsEmpty()) << "a number is not a reference; the family has no empty one to hand back";
}

// ---- DocumentRef: only the members of THIS metatype pass -------------------------------------------

TEST(TypeFamilyAdjust, DocumentRef_AMember_PassesAsItIs_AStrangerDoesNot)
{
	ibCtorMetaAnyKind* family = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
	ASSERT_NE(family, nullptr) << "the DocumentRef family is registered with the Document metatype";

	const ibTypeDescription declared = Declares(family->GetClassType());

	const ibValue member = ibValueTypeDescription::AdjustValue(declared, ReferenceTo(kMember), nullptr);
	EXPECT_EQ(member.GetClassType(), kMember) << "a document's reference is kept in a DocumentRef attribute";

	const ibValue stranger = ibValueTypeDescription::AdjustValue(declared, ReferenceTo(kStranger), nullptr);
	EXPECT_TRUE(stranger.IsEmpty()) << "a reference to something that is not a document is not kept";
}

// …and says it fit: AdjustOutValue answers by the same gate AdjustValue passed the value by, or a caller
// watching for a value going in and not coming out would report one that did.
TEST(TypeFamilyAdjust, DocumentRef_AMember_IsReportedAsFitting)
{
	ibCtorMetaAnyKind* family = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
	ASSERT_NE(family, nullptr);

	ibValueTypeDescription declared(Declares(family->GetClassType()));
	ibValue out;
	EXPECT_TRUE(declared.AdjustOutValue(ReferenceTo(kMember), out));
	EXPECT_EQ(out.GetClassType(), kMember);

	EXPECT_FALSE(declared.AdjustOutValue(ReferenceTo(kStranger), out));
	EXPECT_TRUE(out.IsEmpty());
}

TEST(TypeFamilyAdjust, DocumentRef_EmptyValue_StaysEmpty)
{
	ibCtorMetaAnyKind* family = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
	ASSERT_NE(family, nullptr);

	const ibValue result = ibValueTypeDescription::AdjustValue(Declares(family->GetClassType()), ibValue(), nullptr);

	EXPECT_TRUE(result.IsEmpty());
}

// ---- the empty value of a family --------------------------------------------------------------------

// What a new object's attribute starts as. It used to raise "cannot be created without arguments" and
// have that swallowed by the caller; it is now simply empty.
TEST(TypeFamilyAdjust, DefaultValueOfAFamily_IsEmpty_AndDoesNotThrow)
{
	ibCtorMetaAnyKind* family = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
	ASSERT_NE(family, nullptr);

	ibValue result;
	EXPECT_NO_THROW(result = ibValueTypeDescription::AdjustValue(Declares(family->GetClassType()), nullptr));
	EXPECT_TRUE(result.IsEmpty());
}

// ---- a type that admits only itself is untouched -----------------------------------------------------

// The empty value is not put to the gate — every gate lets it through — so a declared Number still turns
// Undefined into the number 0, the typed empty a column is read by, and not into Undefined.
TEST(TypeFamilyAdjust, Number_Undefined_BecomesZero)
{
	const ibCtorAbstractType* number = ibValue::GetAvailableCtor(wxT("Number"));
	ASSERT_NE(number, nullptr);

	const ibValue result = ibValueTypeDescription::AdjustValue(Declares(number->GetClassType()), ibValue(), nullptr);

	EXPECT_EQ(result.GetType(), ibValueTypes::TYPE_NUMBER);
	EXPECT_TRUE(result.GetNumber().IsZero());
}

// ---- a family is declared and stored as what it admits -------------------------------------------

// A field declared `CatalogRef` or `AnyRef` holds a reference, and the column layout reads that off the
// declared type's KIND (columnSpread) — so a family is of its members' kind: the `_RTRef` / `_RRRef` pair
// is there with no second question asked.
TEST(TypeFamilyAdjust, AFamilyIsOfItsMembersKind)
{
	const ibCtorMetaAnyKind* catalogRef = ib_find_meta_any_kind(wxT("Catalog"), ibCtorObjectMetaType_Reference);
	const ibCtorMetaAnyKind* documentObject = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Object);
	const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(wxT("AnyRef"));
	ASSERT_NE(catalogRef, nullptr);
	ASSERT_NE(documentObject, nullptr);
	ASSERT_NE(anyRef, nullptr);

	EXPECT_TRUE(IsReference(catalogRef->GetClassType()));
	EXPECT_TRUE(IsObject(documentObject->GetClassType()));
	EXPECT_TRUE(IsReference(anyRef->GetClassType()));
}

// The reference shape offers every metatype's family — a reference to any of its objects, the ones added
// later included — and `AnyRef` closes the list.
TEST(TypeFamilyAdjust, TheReferenceFilterOffersTheFamiliesAndAnyRef)
{
	std::vector<ibClassId> offered;
	ibBackendTypeApplicationFactory::GetTypesByFilter(ibSelectorDataType::ibSelectorDataType_reference, nullptr, offered);

	const ibCtorMetaAnyKind* catalogRef = ib_find_meta_any_kind(wxT("Catalog"), ibCtorObjectMetaType_Reference);
	const ibCtorMetaAnyKind* documentRef = ib_find_meta_any_kind(wxT("Document"), ibCtorObjectMetaType_Reference);
	const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(wxT("AnyRef"));
	ASSERT_NE(catalogRef, nullptr);
	ASSERT_NE(documentRef, nullptr);
	ASSERT_NE(anyRef, nullptr);

	EXPECT_NE(std::find(offered.begin(), offered.end(), catalogRef->GetClassType()), offered.end());
	EXPECT_NE(std::find(offered.begin(), offered.end(), documentRef->GetClassType()), offered.end());
	ASSERT_FALSE(offered.empty());
	EXPECT_EQ(offered.back(), anyRef->GetClassType()) << "AnyRef closes the list";
}

// ⭐ A SAMPLE ANSWERS FOR ITSELF. The check and the completion of a module make a value of a type with nothing behind it and ask it what it
// holds; a type that reads through what it has not been given takes the studio down with it (2027-01-01: a node of a report's structure).
TEST(TypeSample, EveryTypeCodeMakesAnswersItsPropertiesWithNothingBehindIt)
{
	const auto read = [](const auto& self, const ibValue& sample, const std::string& path, int depth) -> void {
		for (long i = 0; i < sample.GetNProps(); ++i) {
			const std::string name = path + "." + sample.GetPropName(i).ToStdString();
			SCOPED_TRACE(name);
			ibValue held = sample;
			ibValue member;
			try {
				if (held.IsPropReadable(i) && held.GetPropVal(i, member) && depth > 0)
					self(self, member, name, depth - 1);
			}
			catch (const ibCoreException&) {
				// refused in words: an answer as good as any
			}
		}
	};
	// …the types code may write New of: the others are met behind these, each with its owner.
	for (const ibCtorAbstractType* ctor : ibValue::GetListCtorsByType(ibCtorObjectType_object_value))
		read(read, ctor->CreateObject(), ctor->GetClassName().ToStdString(), 3);
}
