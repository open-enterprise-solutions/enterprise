#include "valueValueList.h"

#include "core/serialize/dataBuilder.h"

ibString ibValueValueList::GetString() const
{
	ibString text;
	for (const ibValue& value : m_listValue)
		text += (text.IsEmpty() ? ibString() : ibString(ibT("; "))) + value.GetString();
	return text;
}

bool ibValueValueList::CompareValueEQ(const ibVariant& value) const
{
	const ibValueValueList* const other = value.ConvertToType<ibValueValueList>();
	return other != nullptr && other->m_listValue == m_listValue;
}

bool ibValueValueList::DoSerialize(ibDataNode& node) const
{
	for (const ibValue& value : m_listValue) {
		ibDataNode& item = node.AddChild(value.GetClassType(), 0);
		if (!value.Serialize(item))
			return false;
		item.SetValue(ibT("Presentation"), value.GetString());
	}
	return true;
}

bool ibValueValueList::DoDeserialize(const ibDataNode& node)
{
	m_listValue.clear();
	for (const ibDataNode& item : node.Children())
		m_listValue.push_back(ibValue::FromNode(item));
	return true;
}
