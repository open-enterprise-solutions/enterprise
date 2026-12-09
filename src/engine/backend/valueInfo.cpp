#include "valueInfo.h"

//////////////////////////////////////////////////////////////////////
//               ibValueDataObject — what it holds by id              //
//////////////////////////////////////////////////////////////////////

bool ibValueDataObject::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	ibValue* const field = std::get_if<ibValue>(m_listObjectValue.find_value(id));
	if (field == nullptr)
		return false;   // nothing by this id, or an owned value: a section's rows are written, it is not assigned
	*field = varMetaVal;
	return true;
}

bool ibValueDataObject::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	const auto* const held = m_listObjectValue.find_value(id);
	if (held == nullptr)
		return false;
	// The copy counts what it holds: an owned value handed out holds this object.
	pvarMetaVal = std::visit([](const ibValue& value) -> const ibValue& { return value; }, *held);
	return true;
}

void ibValueDataObject::SetObjectValue(const ibAppMetaId& id, const ibValue& value)
{
	m_listObjectValue.insert_or_assign(id, value);
}

const ibValue& ibValueDataObject::GetObjectValue(const ibAppMetaId& id) const
{
	static const ibValue s_absent;
	const auto* const held = m_listObjectValue.find_value(id);
	return held != nullptr ? std::visit([](const ibValue& value) -> const ibValue& { return value; }, *held) : s_absent;
}

void ibValueDataObject::ClearAll()
{
	m_listObjectValue.clear();
}
