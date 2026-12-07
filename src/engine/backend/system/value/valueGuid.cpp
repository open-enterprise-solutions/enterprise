////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value guid
////////////////////////////////////////////////////////////////////////////

#include "valueGuid.h"

#include "backend/backend_exception.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode — the packed form

ibValueGuid::ibValueGuid() : ibValue(ibValueTypes::TYPE_VALUE, true), m_guid() {}

ibValueGuid::ibValueGuid(const ibGuid& guid) : ibValue(ibValueTypes::TYPE_VALUE, true), m_guid(guid) {}

bool ibValueGuid::Init()
{
	m_guid = ibNewUniqueGuid;
	return true;
}

bool ibValueGuid::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;

	if (paParams[0]->GetType() == ibValueTypes::TYPE_STRING) {
		// The nil GUID is a GUID: New Guid("00000000-0000-0000-0000-000000000000") is that identity.
		// Only text that is not a GUID is refused.
		const ibString text = paParams[0]->GetString();
		if (!ibGuid::parse(text, m_guid))
			ibBackendRuntimeException::Error(_("New Guid: '%s' is not a GUID"), text);
		return true;
	}
	return false;
}

ibGuid GuidOf(const ibValue& value)
{
	if (const ibValueGuid* const guidValue = dynamic_cast<const ibValueGuid*>(value.GetRef()))
		return (ibGuid)*guidValue;

	// The text road — for a value that really does carry a guid's spelling.
	const ibString text = value.GetString();
	ibGuid parsed;

	// ⚠ AN UNREADABLE IDENTITY IS REFUSED. Empty is a legitimate answer (an unset key, an empty
	// reference), but TEXT THAT IS NOT A GUID is not: it means something upstream handed identity
	// over in a form it does not hold. Taken as the nil guid, it was looked up, found nowhere and read
	// as an empty table with no word of why — a typed command handed a print query the document OBJECT
	// as `&Ref` (2026-11-26).
	if (!ibGuid::parse(text, parsed) && !text.IsEmpty())
		ibBackendRuntimeException::Error(_("%s '%s' is neither a reference nor a GUID"), value.GetClassName(), text);

	return parsed;
}

bool ibValueGuid::DoSerialize(ibDataNode& node) const
{
	node.SetValue(kValueFieldData, m_guid);   // its 16 bytes — a text form writes the text (ibDataKind::Guid)
	return true;
}

bool ibValueGuid::DoDeserialize(const ibDataNode& node)
{
	// The guid, or its text where a text form carried it (the JSON view) — a text that is no guid raises (AsGuid).
	// Anything else is not this value's contents.
	const auto stored = node.FindField(kValueFieldData);
	if (!stored || (stored->Kind() != ibDataKind::Guid && stored->Kind() != ibDataKind::String))
		return false;
	m_guid = stored->AsGuid();
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueGuid, "Guid", value_to_clsid("VL_GUID"));
