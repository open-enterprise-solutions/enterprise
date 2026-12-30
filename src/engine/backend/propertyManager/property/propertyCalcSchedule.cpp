#include "propertyCalcSchedule.h"
#include "backend/propertyManager/property/variant/variantCalcSchedule.h"
#include "backend/metaData.h"
#include "backend/metaCollection/partial/commonObject.h"   // the registers: their resources, dimensions and attributes

ibVariant ibPropertyCalcSchedule::CreateVariantData(ibPropertyObject* property, const ibCalcScheduleDescription& scheduleDesc)
{
	return ibVariant(new ibVariantCalcSchedule(property, scheduleDesc));
}

ibCalcScheduleDescription& ibPropertyCalcSchedule::GetValueAsScheduleDesc() const
{
	return get_cell_variant<ibVariantCalcSchedule>()->GetScheduleDesc();
}

void ibPropertyCalcSchedule::SetValue(const ibCalcScheduleDescription& val)
{
	m_propValue = CreateVariantData(m_owner, val);
}

// The family rule — see propertyRecord.cpp.
void ibPropertyCalcSchedule::DoSetValue(const ibVariant& val)
{
	if (const ibVariantCalcSchedule* carried = find_cell_variant<ibVariantCalcSchedule>(val)) {
		SetValue(carried->GetScheduleDesc());
		return;
	}

	ibProperty::DoSetValue(val);
}

// The information registers of this application: one entry per register, the metaId says WHICH, the variant is
// the schedule to place — a register chosen and nothing else of it yet.
ibPropertyChoiceMode ibPropertyCalcSchedule::GetValueList(ibPropertyChoiceList& list)
{
	const ibPropertyObject* owner = m_owner;
	const ibMetaData* metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	if (metaData == nullptr)
		return ibPropertyChoiceMode::None;

	for (const ibValueMetaObject* schedule : metaData->GetAnyArrayObject(g_metaInformationRegisterCLSID)) {
		if (schedule == nullptr || schedule->IsDeleted())
			continue;
		ibCalcScheduleDescription scheduleDesc;
		scheduleDesc.SetSchedule(schedule->GetAppMetaId(), ibAppMetaId(), ibAppMetaId());
		list.Add(schedule->GetAppMetaId(), schedule->GetName(), schedule->GetSynonym(),
			ibVariant(new ibVariantCalcSchedule(owner, scheduleDesc)),
			schedule->GetClassType());
	}

	return ibPropertyChoiceMode::Single;
}

// The schedule register a description names, or none.
const ibValueMetaObjectRegisterData* ibPropertyCalcSchedule::GetScheduleRegister(const ibCalcScheduleDescription& scheduleDesc) const
{
	const ibPropertyObject* owner = m_owner;
	const ibMetaData* metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	const ibValueMetaObjectRegisterData* schedule = metaData != nullptr && scheduleDesc.IsOk()
		? metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(scheduleDesc.GetRegister()) : nullptr;
	return schedule != nullptr && !schedule->IsDeleted() ? schedule : nullptr;
}

void ibPropertyCalcSchedule::GetScheduleValueList(const ibCalcScheduleDescription& scheduleDesc, ibPropertyChoiceList& list) const
{
	if (const ibValueMetaObjectRegisterData* schedule = GetScheduleRegister(scheduleDesc)) {
		for (const ibValueMetaObjectResource* resource : schedule->GetResourceArrayObject()) {
			if (!resource->IsDeleted() && resource->GetTypeDesc().ContainType(g_valueNumberCLSID))
				list.Add(resource->GetAppMetaId(), resource->GetName(), resource->GetSynonym(), ibVariant(resource->GetAppMetaId()), resource->GetClassType());
		}
	}
}

void ibPropertyCalcSchedule::GetScheduleDateList(const ibCalcScheduleDescription& scheduleDesc, ibPropertyChoiceList& list) const
{
	if (const ibValueMetaObjectRegisterData* schedule = GetScheduleRegister(scheduleDesc)) {
		for (const ibValueMetaObjectDimension* dimension : schedule->GetDimensionArrayObject()) {
			if (!dimension->IsDeleted() && dimension->GetTypeDesc().ContainType(g_valueDateCLSID))
				list.Add(dimension->GetAppMetaId(), dimension->GetName(), dimension->GetSynonym(), ibVariant(dimension->GetAppMetaId()), dimension->GetClassType());
		}
	}
}

void ibPropertyCalcSchedule::GetScheduleLinkList(const ibCalcScheduleDescription& scheduleDesc, ibPropertyChoiceList& list) const
{
	if (const ibValueMetaObjectRegisterData* schedule = GetScheduleRegister(scheduleDesc)) {
		for (const ibValueMetaObjectDimension* dimension : schedule->GetDimensionArrayObject()) {
			if (!dimension->IsDeleted() && dimension->GetAppMetaId() != scheduleDesc.GetDate())
				list.Add(dimension->GetAppMetaId(), dimension->GetName(), dimension->GetSynonym(), ibVariant(dimension->GetAppMetaId()), dimension->GetClassType());
		}
	}
}

void ibPropertyCalcSchedule::GetScheduleFieldList(const ibCalcScheduleDescription& scheduleDesc, const ibAppMetaId& dimension, ibPropertyChoiceList& list) const
{
	const ibPropertyObject* owner = m_owner;
	const ibValueMetaObjectRegisterData* calculation = dynamic_cast<const ibValueMetaObjectRegisterData*>(owner);   // the register declaring this property
	const ibValueMetaObjectRegisterData* schedule = GetScheduleRegister(scheduleDesc);
	if (calculation == nullptr || schedule == nullptr)
		return;

	// The dimension by its application's metaId — a package may add one to the schedule register.
	const ibValueMetaObjectAttributeBase* scheduleDimension = schedule->FindAnyAttributeObjectByFilter(dimension);
	if (scheduleDimension == nullptr)
		return;

	const ibTypeDescription& wanted = scheduleDimension->GetTypeDesc();
	const auto add = [&list, &wanted](const ibValueMetaObjectAttributeBase* field) {
		if (field->IsDeleted())
			return;
		for (const ibClassId& clsid : field->GetTypeDesc().GetClsidList()) {
			if (wanted.ContainType(clsid)) {
				list.Add(field->GetAppMetaId(), field->GetName(), field->GetSynonym(), ibVariant(field->GetAppMetaId()), field->GetClassType());
				return;
			}
		}
	};
	// A DIMENSION, AND AN ATTRIBUTE AFTER IT (Max, 2026-12-30). A dimension is part of what displacement compares: with
	// the calendar in one, a leave written under last month's calendar cut nothing of a salary under the new one. Kept in
	// an attribute, it says whose days are counted and nothing about who displaces whom.
	for (const ibValueMetaObjectDimension* field : calculation->GetDimensionArrayObject())
		add(field);
	for (const ibValueMetaObjectAttributeBase* field : calculation->GetAttributeArrayObject())
		add(field);
}

bool ibPropertyCalcSchedule::SetDataValue(const ibValue& varPropVal) { return false; }

bool ibPropertyCalcSchedule::GetDataValue(ibValue& pvarPropVal) const
{
	const ibString name = m_propValue.GetString();
	pvarPropVal = ibValue(name);
	return true;
}

bool ibPropertyCalcSchedule::ReadNodeValue(const ibDataValue& value)
{
	return ibCalcScheduleDescriptionMemory::ReadNode(value, GetValueAsScheduleDesc());
}

bool ibPropertyCalcSchedule::WriteNodeValue(ibDataValue& value) const
{
	return ibCalcScheduleDescriptionMemory::WriteNode(value, GetValueAsScheduleDesc());
}

#include "protocol/protocolStudio.h"            // ibProtocol::ibSchema::ibProperties — the row's keys
#include "core/serialize/dataBuilder.h"

bool ibPropertyCalcSchedule::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;

	const ibCalcScheduleDescription& desc = GetValueAsScheduleDesc();
	auto lists = std::make_shared<ibDataNode>();
	const auto append = [](ibDataNode& parent, std::int32_t kind, const ibPropertyChoiceList& list) {
		for (unsigned int index = 0; index < list.GetCount(); ++index) {
			const ibMetaId place = static_cast<ibMetaId>(parent.Children().size() + 1);
			ibDataNode& item = parent.AddChild(0, place);
			if (kind != 0)
				item.SetValue(ibProtocol::ibSchema::ibProperties::Kind, kind);
			item.SetValue(ibProtocol::ibSchema::ibProperties::Id, list.GetId(index));
			item.SetValue(ibProtocol::ibSchema::ibProperties::Title, list.GetName(index));   // names, as the desktop's cell named them
		}
	};

	ibPropertyChoiceList values, dates, links;
	GetScheduleValueList(desc, values);
	append(*lists, 1, values);
	GetScheduleDateList(desc, dates);
	append(*lists, 2, dates);
	GetScheduleLinkList(desc, links);
	for (unsigned int index = 0; index < links.GetCount(); ++index) {
		const ibMetaId place = static_cast<ibMetaId>(lists->Children().size() + 1);
		ibDataNode& link = lists->AddChild(0, place);
		link.SetValue(ibProtocol::ibSchema::ibProperties::Kind, static_cast<std::int32_t>(3));
		link.SetValue(ibProtocol::ibSchema::ibProperties::Id, links.GetId(index));
		link.SetValue(ibProtocol::ibSchema::ibProperties::Title, links.GetName(index));
		ibPropertyChoiceList fields;
		GetScheduleFieldList(desc, links.GetId(index), fields);
		append(link, 0, fields);
	}
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Schedule, ibDataValue::Child(lists));
	return true;
}
