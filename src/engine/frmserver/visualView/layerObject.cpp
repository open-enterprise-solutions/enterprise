#include "layerObject.h"
#include "frmserver/visualView/ctrl/frame.h"   // ibValueFrame — owner metadata

// Layer object — shared metadata for every kind (bar and item). It hangs off the owner FRAME the
// concrete kind resolves via GetOwnerFrame().

const ibMetaData* ibValueLayerObject::GetMetaData() const
{
	// Borrow the owner form's metadata — a layer object carries none of its own; the properties
	// (picture, translate string, action) need it.
	ibValueFrame* owner = GetOwnerFrame();
	return owner != nullptr ? owner->GetMetaData() : nullptr;
}

#include "backend/propertyManager/propertyMembers.h"   // ibAppendPropertyMembers, ibSetPropertyMember
#include "frmserver/frmserver_exception.h"             // ibFrmServerException — a write the owner refused, said

void ibValueLayerObject::FillLayerProperties(ibMemberTable& helper) const
{
	ibAppendPropertyMembers(helper, *this, true);
}

bool ibValueLayerObject::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const long idx = m_members.GetPropData(lPropNum, this, &ibValueLayerObject::FillLayerProperties);
	const ibProperty* const property = idx != ibNOT_FOUND ? GetProperty(idx) : nullptr;
	return property != nullptr && property->GetDataValue(pvarPropVal);
}

bool ibValueLayerObject::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	const long idx = m_members.GetPropData(lPropNum, this, &ibValueLayerObject::FillLayerProperties);
	ibProperty* const property = idx != ibNOT_FOUND ? GetProperty(idx) : nullptr;
	if (property == nullptr)
		return false;

	// Nothing is poked, as on a control: the next frame the form writes builds the bar from what it holds now, and the
	// client receives the difference.
	ibString refusal;
	if (!ibSetPropertyMember(property, varPropVal, &refusal))
		ibFrmServerException::Error(ibT("%s"), refusal);
	return true;
}

void ibValueLayerObject::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	if (property->GetName() == ibT("Name")) {
		if (const ibValueCommandBar* const bar = GetBar())
			bar->InvalidateNames();
	}
	ibPropertyObjectHelper<ibValueLayerObject>::OnPropertyChanged(property, oldValue, newValue);
}
