#include "propertyChoiceLink.h"

#include "core/serialize/dataBuilder.h"   // ibDataNode — the row the lists come with
#include "core/description/typeDescription.h"   // ibTypeDescriptionMemory — a parameter's type, as the server wrote it
#include "frmclient/win/picture.h"        // ibProtocolPicture — an item's picture, as the wire names it
#include "frmclient/backend/system/value/valueType.h"   // ibValueTypeDescription::AdjustValue — an empty value the server did not write
#include "protocol/protocolStudio.h"            // ibProtocol::ibSchema::ibProperties — the row's keys, as the server's property writes them

// WHAT A FIELD'S CHOICE WINDOWS ASK, READ OFF ITS ROW — the server writes it where the desktop's windows asked the
// application (its ibPropertyChoiceLink / ibPropertyChoiceParameterLinks::GetProtocolValue): the row's Targets (the
// field's reference types, each its fields a parameter may fill) and Sources (the fields beside it, each the
// parameters it could fill).

namespace {

// The row the property came of (its GetProtocolValue); none: empty, and every list with it.
ibDataNode RowOf(const ibBackendProperty* property)
{
	ibDataNode row;
	if (property != nullptr)
		property->GetProtocolValue(row);
	return row;
}

void AddItem(ibPropertyChoiceList& list, const ibDataNode& item)
{
	const ibString title = item.GetValue<ibString>(ibProtocol::ibSchema::ibProperties::Title);
	// 64 bits: a target's and its fields' are application's metaIds (core/appMetaId.h); a source's, its row.
	const std::int64_t id = item.GetValue<std::int64_t>(ibProtocol::ibSchema::ibProperties::Id);
	list.Add(id, title, ibEmptyString, ibVariant(id),
		ibProtocolPicture(item, ibProtocol::ibSchema::ibProperties::Picture));
}

// The target of that type among the row's Targets; none: the row brings no such one.
std::optional<ibDataNode> Target(const ibDataNode& row, const ibAppMetaId& type)
{
	if (const auto targets = row.FindChild(ibProtocol::ibSchema::ibProperties::Targets)) {
		for (const ibDataNode& target : targets->Children()) {
			if (target.GetValue<ibAppMetaId>(ibProtocol::ibSchema::ibProperties::Id) == type)
				return target;
		}
	}
	return std::nullopt;
}

}

void ibFieldReferenceTypes(const ibBackendProperty* property, ibPropertyChoiceList& list)
{
	const ibDataNode row = RowOf(property);
	if (const auto targets = row.FindChild(ibProtocol::ibSchema::ibProperties::Targets)) {
		for (const ibDataNode& target : targets->Children())
			AddItem(list, target);
	}
}

ibClassId ibFieldReferenceClass(const ibBackendProperty* property, const ibAppMetaId& type)
{
	const ibDataNode row = RowOf(property);
	const auto target = Target(row, type);
	if (!target)
		return 0;
	unsigned long long clsid = 0;
	target->GetValue<ibString>(ibProtocol::ibSchema::ibProperties::Type).ToULongLong(&clsid);
	return static_cast<ibClassId>(clsid);
}

void ibChoiceParameterList(const ibBackendProperty* property, const ibAppMetaId& type, ibPropertyChoiceList& list)
{
	const ibDataNode row = RowOf(property);
	if (const auto target = Target(row, type)) {
		for (const ibDataNode& field : target->Children())
			AddItem(list, field);
	}
}

bool ibChoiceParameterType(const ibBackendProperty* property, const ibAppMetaId& type, const ibAppMetaId& parameter,
	ibTypeDescription& typeDesc, std::vector<ibValue>& values, wxArrayString& captions, ibValue& empty)
{
	const ibDataNode row = RowOf(property);
	if (const auto target = Target(row, type)) {
		for (const ibDataNode& field : target->Children()) {
			if (field.GetValue<ibAppMetaId>(ibProtocol::ibSchema::ibProperties::Id) != parameter)
				continue;
			const auto written = field.FindProperty(ibProtocol::ibSchema::ibProperties::Type);
			if (!written || !ibTypeDescriptionMemory::ReadNode(*written, typeDesc) || !typeDesc.IsOk())
				return false;
			if (const auto listed = field.FindChild(ibProtocol::ibSchema::ibProperties::Values)) {
				for (const ibDataNode& item : listed->Children()) {
					const auto value = item.FindChild(ibProtocol::ibSchema::ibProperties::Value);
					if (!value)
						continue;
					values.push_back(ibValue::FromNode(*value));
					captions.Add(item.GetValue<ibString>(ibProtocol::ibSchema::ibProperties::Presentation).ToWxString());
				}
			}
			const auto none = field.FindChild(ibProtocol::ibSchema::ibProperties::EmptyValue);
			empty = none ? ibValue::FromNode(*none) : ibValueTypeDescription::AdjustValue(typeDesc);
			return true;
		}
	}
	return false;
}

void ibChoiceSourceList(const ibBackendProperty* property, ibPropertyChoiceList& list)
{
	const ibDataNode row = RowOf(property);
	if (const auto sources = row.FindChild(ibProtocol::ibSchema::ibProperties::Sources)) {
		for (const ibDataNode& source : sources->Children())
			AddItem(list, source);
	}
}

bool ibChoiceHasLists(const ibBackendProperty* property)
{
	const ibDataNode row = RowOf(property);
	return row.FindChild(ibProtocol::ibSchema::ibProperties::Targets)
		&& row.FindChild(ibProtocol::ibSchema::ibProperties::Sources);
}

ibString ibChoiceHolderName(const ibBackendProperty* property)
{
	const ibDataNode row = RowOf(property);
	const auto sources = row.FindChild(ibProtocol::ibSchema::ibProperties::Sources);
	return sources ? sources->GetValue<ibString>(ibProtocol::ibSchema::ibProperties::Title) : ibString();
}

ibSourceDescription ibChoiceSourcePath(const ibBackendProperty* property, const std::int64_t& sourceId)
{
	ibSourceDescription path;
	const ibDataNode row = RowOf(property);
	const auto sources = row.FindChild(ibProtocol::ibSchema::ibProperties::Sources);
	if (!sources)
		return path;
	for (const ibDataNode& source : sources->Children()) {
		if (source.GetValue<std::int64_t>(ibProtocol::ibSchema::ibProperties::Id) != sourceId)
			continue;
		// The path it stores, by the path's own serialiser — as the server wrote it, and as the link's value carries it.
		if (const auto written = source.FindField(ibProtocol::ibSchema::ibProperties::Value))
			ibSourceDescriptionMemory::ReadNode(*written, path);
		return path;
	}
	return path;
}

void ibChoiceParametersForSource(const ibBackendProperty* property, const std::int64_t& sourceId,
	std::vector<ibAppMetaId>& out, ibAppMetaId* obvious)
{
	if (obvious != nullptr)
		*obvious = ibAppMetaId();
	const ibDataNode row = RowOf(property);
	const auto sources = row.FindChild(ibProtocol::ibSchema::ibProperties::Sources);
	if (!sources)
		return;
	for (const ibDataNode& source : sources->Children()) {
		if (source.GetValue<std::int64_t>(ibProtocol::ibSchema::ibProperties::Id) != sourceId)
			continue;
		for (const ibDataNode& fit : source.Children())
			out.push_back(fit.GetValue<ibAppMetaId>(ibProtocol::ibSchema::ibProperties::Id));
		if (obvious != nullptr)
			*obvious = source.GetValue<ibAppMetaId>(ibProtocol::ibSchema::ibProperties::Default);
		return;
	}
}
