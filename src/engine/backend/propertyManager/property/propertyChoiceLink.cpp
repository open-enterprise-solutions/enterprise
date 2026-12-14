#include "propertyChoiceLink.h"
#include "backend/propertyManager/property/variant/variantChoiceLink.h"   // the value — and everything known about it

// 🛑⭐⭐ NO METAOBJECT IS PUT IN HERE, nor in the variant (Max, 2026-12-14): a field a link or a choice parameter names
// is asked of the source the field stands in (GetSourceExplorer). A form need not stand on the metadata; if you reach
// for a metaobject to make a choice work, the source does not say something - teach the source (#877), not the choice.

// ⭐ THE PROPERTY HOLDS THE VALUE, THE VALUE KNOWS ITSELF — as ibPropertyType holds an ibVariantAttribute.
// What a link or a row may name, how it is spelled and what is gone from it are the variant's
// (variantChoiceLink.cpp); the property makes it, hands it over and asks it for its lists.

ibVariant ibPropertyChoiceLink::CreateVariantData(ibPropertyObject* property, const ibChoiceTypeLinkDescription& linkDesc)
{
	return ibVariant(new ibVariantChoiceLink(property, linkDesc));
}

ibChoiceTypeLinkDescription& ibPropertyChoiceLink::GetValueAsLinkDesc() const
{
	return get_cell_variant<ibVariantChoiceLink>()->GetLinkDesc();
}

void ibPropertyChoiceLink::SetValue(const ibChoiceTypeLinkDescription& val)
{
	m_propValue = CreateVariantData(m_owner, val);
}

// The family rule — see propertyRecord.cpp.
void ibPropertyChoiceLink::DoSetValue(const ibVariant& val)
{
	if (const ibVariantChoiceLink* carried = find_cell_variant<ibVariantChoiceLink>(val)) {
		SetValue(carried->GetLinkDesc());
		return;
	}

	ibProperty::DoSetValue(val);
}

ibPropertyChoiceMode ibPropertyChoiceLink::GetValueList(ibPropertyChoiceList& list)
{
	return get_cell_variant<ibVariantChoiceLink>()->GetValueList(list);
}

bool ibPropertyChoiceLink::SetDataValue(const ibValue& varPropVal) { return false; }

bool ibPropertyChoiceLink::GetDataValue(ibValue& pvarPropVal) const
{
	const ibString name = m_propValue.GetString();
	pvarPropVal = ibValue(name);
	return true;
}

bool ibPropertyChoiceLink::ReadNodeValue(const ibDataValue& value)
{
	return ibChoiceLinkDescriptionMemory::ReadNode(value, GetValueAsLinkDesc());
}

bool ibPropertyChoiceLink::WriteNodeValue(ibDataValue& value) const
{
	return ibChoiceLinkDescriptionMemory::WriteNode(value, GetValueAsLinkDesc());
}

//*************************************************************************************************
//*                             The choice parameters — the table                                 *
//*************************************************************************************************

ibVariant ibPropertyChoiceParameters::CreateVariantData(ibPropertyObject* property, const ibChoiceParametersDescription& paramsDesc)
{
	return ibVariant(new ibVariantChoiceParameters(property, paramsDesc));
}

ibChoiceParametersDescription& ibPropertyChoiceParameters::GetValueAsParametersDesc() const
{
	return get_cell_variant<ibVariantChoiceParameters>()->GetParametersDesc();
}

void ibPropertyChoiceParameters::SetValue(const ibChoiceParametersDescription& val)
{
	m_propValue = CreateVariantData(m_owner, val);
}

void ibPropertyChoiceParameters::DoSetValue(const ibVariant& val)
{
	if (const ibVariantChoiceParameters* carried = find_cell_variant<ibVariantChoiceParameters>(val)) {
		SetValue(carried->GetParametersDesc());
		return;
	}

	ibProperty::DoSetValue(val);
}

void ibPropertyChoiceParameters::GetParameterList(const ibClassId& ofType, ibPropertyChoiceList& list) const
{
	get_cell_variant<ibVariantChoiceParameters>()->GetParameterList(ofType, list);
}

bool ibPropertyChoiceParameters::SetDataValue(const ibValue& varPropVal) { return false; }

bool ibPropertyChoiceParameters::GetDataValue(ibValue& pvarPropVal) const
{
	const ibString names = m_propValue.GetString();
	pvarPropVal = ibValue(names);
	return true;
}

bool ibPropertyChoiceParameters::ReadNodeValue(const ibDataValue& value)
{
	return ibChoiceLinkDescriptionMemory::ReadNode(value, GetValueAsParametersDesc());
}

bool ibPropertyChoiceParameters::WriteNodeValue(ibDataValue& value) const
{
	return ibChoiceLinkDescriptionMemory::WriteNode(value, GetValueAsParametersDesc());
}

////////////////////////////////////////////////////////////////////////

#include "protocol/protocolStudio.h"         // ibProtocol::ibSchema::ibProperties — the row's keys
#include "backend/backend_picture.h"   // ibBackendPicture::SendPicture — a type's, a field's picture, by its id
#include "backend/metaData.h"          // GetIdObjectFromMetaId — the class a target's reference is registered under
#include "backend/choiceLinkResolver.h" // CanGovern — which fields beside it may govern a link
#include "backend/backend_type.h"       // ibBackendTypeDescriptionMemory — a parameter's type, as the window reads it
#include "backend/metaCollection/attribute/metaAttributeObject.h"   // ibValueMetaObjectAttributeBase — a parameter's type
#include "backend/propertyManager/property/propertyChoices.h"       // ibIsChoiceType — a value set without data

#include <algorithm>   // std::all_of — every class of a parameter's type

namespace {

// One item — its Id, its Title (a name, as the desktop's windows named it) and its Picture.
ibDataNode& AppendItem(ibDataNode& parent, const ibPropertyChoiceList& list, unsigned int index, const ibMetaData* metaData)
{
	const ibMetaId place = static_cast<ibMetaId>(parent.Children().size() + 1);
	ibDataNode& item = parent.AddChild(0, place);
	item.SetValue(ibProtocol::ibSchema::ibProperties::Id, list.GetId(index));   // 64 bits: the application's metaId
	item.SetValue(ibProtocol::ibSchema::ibProperties::Title, list.GetName(index));
	const ibPictureDescription& picture = list.GetPicture(index);
	if (!picture.IsEmptyPicture())
		item.SetValue(ibProtocol::ibSchema::ibProperties::Picture, ibBackendPicture::SendPicture(picture, metaData));
	return item;
}

// THE FIELD'S REFERENCE TYPES — what both windows name a target by; for the parameters, each its fields.
void AppendTargets(ibDataNode& row, const ibPropertyObject* owner, const ibPropertyChoiceParameters* parameters)
{
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	auto targets = std::make_shared<ibDataNode>();
	ibPropertyChoiceList types;
	ibFieldReferenceTypes(owner, types);
	for (unsigned int index = 0; index < types.GetCount(); ++index) {
		ibDataNode& target = AppendItem(*targets, types, index, metaData);
		const ibClassId clsid = metaData != nullptr ? metaData->GetIdObjectFromMetaId(
			types.GetId(index), ibCtorObjectMetaType::ibCtorObjectMetaType_Reference) : 0;   // the application's metaId (ibFieldReferenceTypes)
		target.SetValue(ibProtocol::ibSchema::ibProperties::Type, ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid)));
		if (parameters == nullptr || clsid == 0)
			continue;
		ibPropertyChoiceList fields;
		parameters->GetParameterList(clsid, fields);
		for (unsigned int field = 0; field < fields.GetCount(); ++field) {
			ibDataNode& item = AppendItem(target, fields, field, metaData);
			// ⭐ …EACH ITS TYPE WHERE A ROW MAY FIX ITS VALUE (#773) — what the window's Value cell is typed by: a type whose
			// every class a value is set for without data (ibIsChoiceType — the switch's items' set). One holding a
			// reference to data has its value from a field beside this one.
			const ibValueMetaObjectAttributeBase* parameter = ibChoiceTargetField(owner, fields.GetId(field));
			if (parameter == nullptr)
				continue;
			const ibTypeDescription& typeDesc = parameter->GetTypeDesc();
			if (typeDesc.GetClsidList().empty()
				|| !std::all_of(typeDesc.GetClsidList().begin(), typeDesc.GetClsidList().end(), ibIsChoiceType))
				continue;
			ibDataValue type;
			ibBackendTypeDescriptionMemory::WriteNode(type, typeDesc, metaData);
			item.SetProperty(ibProtocol::ibSchema::ibProperties::Type, type);
		}
	}
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Targets, ibDataValue::Child(targets));
}

// ⭐ ONE FIELD BESIDE IT — its Id (which row of the list: a number says no more, two fields reached through the dot may
// end in one id), Title, Picture and its Value, the path a row or a link naming it stores (#616) — by the path's own
// serialiser, as the link's value carries it (choiceLinkDescription.cpp), not a spelling of the hops of its own.
ibDataNode& AppendSource(ibDataNode& sources, const ibMetaId& id, const ibChoiceHolderField& field,
	const ibMetaData* metaData)
{
	ibDataNode& source = sources.AddChild(0, id);
	source.SetValue(ibProtocol::ibSchema::ibProperties::Id, id);
	source.SetValue(ibProtocol::ibSchema::ibProperties::Title, field.m_spelled);
	const ibPictureDescription picture = field.m_column->GetColumnPicture();
	if (!picture.IsEmptyPicture())
		source.SetValue(ibProtocol::ibSchema::ibProperties::Picture, ibBackendPicture::SendPicture(picture, metaData));

	ibDataValue path;
	ibSourceDescriptionMemory::WriteNode(path, field.m_path);
	source.AddField(ibProtocol::ibSchema::ibProperties::Value, path);
	return source;
}

} // namespace

// The link's Sources are the fields that may govern it — what its list offers, by the resolver's own rule (CanGovern),
// each with the path it stores.
bool ibPropertyChoiceLink::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	AppendTargets(row, m_owner, nullptr);
	const ibPropertyObject* const owner = m_owner;   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;

	auto sources = std::make_shared<ibDataNode>();
	sources->SetValue(ibProtocol::ibSchema::ibProperties::Title, ibChoiceHolderName(m_owner));
	ibMetaId id = 0;
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(m_owner)) {
		if (ibChoiceLinkResolver::CanGovern(field.m_column->GetTypeDesc()))
			AppendSource(*sources, ++id, field, metaData);
	}
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Sources, ibDataValue::Child(sources));
	return true;
}

bool ibPropertyChoiceParameters::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	AppendTargets(row, m_owner, this);
	const ibPropertyObject* const owner = m_owner;   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;   // the fields beside it are of its application

	auto sources = std::make_shared<ibDataNode>();
	sources->SetValue(ibProtocol::ibSchema::ibProperties::Title, ibChoiceHolderName(m_owner));
	ibMetaId id = 0;
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(m_owner)) {
		ibDataNode& source = AppendSource(*sources, ++id, field, metaData);
		std::vector<ibAppMetaId> fits;   // the application's, as a row holds its parameter
		ibAppMetaId obvious;
		ibChoiceParametersForSource(m_owner, field, fits, &obvious);
		if (obvious.IsOk())
			source.SetValue(ibProtocol::ibSchema::ibProperties::Default, obvious);
		for (const ibAppMetaId& fit : fits) {
			const ibMetaId place = static_cast<ibMetaId>(source.Children().size() + 1);
			ibDataNode& item = source.AddChild(0, place);
			item.SetValue(ibProtocol::ibSchema::ibProperties::Id, fit);
		}
	}
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Sources, ibDataValue::Child(sources));
	return true;
}
