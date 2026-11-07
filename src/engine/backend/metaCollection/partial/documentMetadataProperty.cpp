////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-attribues
////////////////////////////////////////////////////////////////////////////

#include "document.h"
#include "backend/metaData.h"
#include "backend/objCtor.h"
#include "documentNumerator.h"

// The first entry IS the numerator — the property offers one kind and one choice.
const ibValueMetaObjectDocumentNumerator* ibValueMetaObjectDocument::GetNumerator() const
{
	const ibMetaDescription& metaDesc = m_propertyNumerator->GetValueAsMetaDesc();
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibValueMetaObject* found = m_metaData != nullptr
			? m_metaData->FindAnyObjectByFilter(metaDesc.GetByIdx(idx), g_metaDocumentNumeratorCLSID) : nullptr;
		const ibValueMetaObjectDocumentNumerator* numerator = nullptr;
		if (found != nullptr && !found->IsDeleted() && found->ConvertToValue(numerator) && numerator != nullptr)
			return numerator;
	}
	return nullptr;
}

ibNumberPeriodicity ibValueMetaObjectDocument::GetNumberPeriodicity() const
{
	if (const ibValueMetaObjectDocumentNumerator* numerator = GetNumerator())
		return numerator->GetNumberPeriodicity();
	return m_propertyNumberPeriodicity->GetValueAsEnum();
}

void ibValueMetaObjectDocument::RestateNumerator()
{
	const ibValueMetaObjectDocumentNumerator* numerator = GetNumerator();
	GetDocumentNumber()->SetOwnerTypeSource(numerator != nullptr ? numerator->GetNumberAttribute() : nullptr);
}

void ibValueMetaObjectDocument::OnPropertyRefresh()
{
	ibValueMetaObjectRecordDataRecorderRef::OnPropertyRefresh();
	const bool bound = GetNumerator() != nullptr;
	HideProperty(m_propertyNumberPeriodicity, bound);
	HideProperty(m_propertyAttributeNumber, bound);
}

void ibValueMetaObjectDocument::OnPropertyCreated(ibProperty* property)
{
	ibValueMetaObjectRecordDataMutableRef::OnPropertyCreated(property);
}

bool ibValueMetaObjectDocument::OnPropertyChanging(ibProperty* property, const ibVariant& newValue)
{
	return ibValueMetaObjectRecordDataMutableRef::OnPropertyChanging(property, newValue);
}

void ibValueMetaObjectDocument::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	// ⭐ EITHER LIST SAYS THE SAME THING TO WHAT IT NAMES: "this document writes here". The registers
	// it posts movements to and the sequences it registers in are two lists (they are two acts), and
	// what happens when one of them changes is one act — each named table's Recorder learns or
	// forgets this document's reference. Written once for both, or a sequence declared on a running
	// application would refuse to save: "no recorder" (2026-09-18).
	//
	// ⭐ BY WHAT THE LISTS SAY NOW, not by what changed between two values. The inspector writes a list IN PLACE
	// (SetNodeValue, propertyObject.cpp: "a cell read in place"), so the value before the change IS the value after
	// it, and the difference of the two was empty: a sequence bound from the inspector never learned this document
	// and refused to save — "no recorder" (2026-11-03). Every register and sequence is told by BOTH lists at once:
	// a register named in one must not lose this document because the other one changed.
	if (m_propertyRegisterRecord == property || m_propertySequenceRecord == property) {
		const ibMetaDescription& movements = GetRecordDescription(ibRecorderWrites::Movements);
		const ibMetaDescription& sequences = GetRecordDescription(ibRecorderWrites::Sequences);
		for (ibValueMetaObjectRegisterData* registerData : m_metaData->GetAnyArrayObject<ibValueMetaObjectRegisterData>()) {
			ibValueMetaObjectAttributePredefined* infoRecorder = registerData->GetRegisterRecorder();
			ibASSERT(infoRecorder);
			if (movements.ContainMetaType(registerData->GetAppMetaId()) || sequences.ContainMetaType(registerData->GetAppMetaId()))
				infoRecorder->GetTypeDesc().AppendMetaType((*m_propertyAttributeReference)->GetTypeDesc());
			else
				infoRecorder->GetTypeDesc().ClearMetaType((*m_propertyAttributeReference)->GetTypeDesc());
		}
	}

	// The Number takes the numerator's type at once — the schema the next save restructures to is the one it states.
	if (m_propertyNumerator == property)
		RestateNumerator();

	if (ibValueMetaObjectDocument::OnReloadMetaObject()) ibValueMetaObject::OnPropertyChanged(property, oldValue, newValue);
}
