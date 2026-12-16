#include "backend/system/valuePredefined.h"

#include "core/serialize/dataBuilder.h"
#include "backend/compiler/typeCtor.h"                              // SYSTEM_TYPE_REGISTER
#include "backend/metaData.h"                                        // the application a declaration is built against
#include "backend/metaCollection/partial/reference/reference.h"      // …and what it is built INTO, at execution

namespace {
const ibString kPredefinedMetaId = ibT("m");    // the same two field names a reference packs itself
const ibString kPredefinedGuid   = ibT("g");    // with — this IS that pair, held rather than resolved
// How it reads — `n`, as a field's. It was `t`, the name the header gives the type (kValueFieldClsid): a read finds the
// first field of a name, so a declaration read back read as its type's id (2026-10-29).
const ibString kPredefinedText   = ibT("n");
}

bool ibValuePredefined::DoSerialize(ibDataNode& node) const
{
	node.SetValue(kPredefinedMetaId, m_metaId);
	node.SetValue(kPredefinedGuid, m_guid.str());
	node.SetValue(kPredefinedText, m_written);
	return true;
}

bool ibValuePredefined::DoDeserialize(const ibDataNode& node)
{
	m_metaId  = node.GetValue<ibAppMetaId>(kPredefinedMetaId);
	m_guid    = ibGuid(node.GetValue<ibString>(kPredefinedGuid));
	m_written = node.GetValue<ibString>(kPredefinedText);
	return true;
}

ibValue ibMaterializePredefinedValue(const ibValue& stored, const ibMetaData* metaData)
{
	ibValuePredefined* declared = nullptr;
	if (!stored.ConvertToValue(declared) || declared == nullptr || metaData == nullptr)
		return stored;   // not a declaration, or nothing to build it against

	// ⭐ AND HERE THE RUNTIME IS MADE — with every metaobject in place, which is the only moment a reference can be built
	// truthfully.
	ibValueReferenceDataObject* reference = ibValueReferenceDataObject::Create(
		metaData, declared->GetMetaId(), declared->GetGuid(), ibReferenceLoad::OnDemand);
	return reference != nullptr ? ibValue(reference) : stored;
}

// ⭐ REGISTERED TO BE NAMED, not to be created — the studio's type list renders whatever the registry can name, and this
// entry is how "one of the declared values" gets a line there beside Date and Number.
SYSTEM_TYPE_REGISTER(ibValuePredefined, "PredefinedValue", g_predefinedValueCLSID);
