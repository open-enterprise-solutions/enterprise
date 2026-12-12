#ifndef __PROPERTY_MEMBERS_H__
#define __PROPERTY_MEMBERS_H__

#include "backend/compiler/value.h"
#include "backend/propertyManager/propertyObject.h"

// ⭐ AN OBJECT'S PROPERTIES AS A SCRIPT READS THEM — one member per property, under the property's name; `writable`
// says whether a script may assign it, `alias` tells these members from the value's others, and each member's data is
// the property's index, read back through GetProperty(idx). The one loop a control, a metaobject, a form attribute
// and a form command list their properties with.
inline void ibAppendPropertyMembers(ibValue::ibMemberTable& helper, const ibPropertyObject& object, bool writable,
	const long alias = ibNOT_FOUND)
{
	for (unsigned int idx = 0; idx < object.GetPropertyCount(); idx++) {
		if (const ibProperty* property = object.GetProperty(idx))
			helper.AppendProp(property->GetName(), true, writable, idx, alias);
	}
}

// …AND ONE OF THEM AS A SCRIPT WRITES IT — through the one door (ibPropertyGate), as the inspector and MCP write it: the
// script's value read as the property holds one (SetDataValue), the one before it put back, and the value read handed to
// the door — its owner asked first, set, told. False, with the owner's words in `refusal`, when the owner refused it.
inline bool ibSetPropertyMember(ibProperty* property, const ibValue& value, ibString* refusal)
{
	const ibVariant oldValue = property->GetValue();
	property->SetDataValue(value);
	const ibVariant newValue = property->GetValue();
	property->SetValue(oldValue);
	return ibPropertyGate::SetValue(nullptr, property, newValue, refusal);
}

#endif
