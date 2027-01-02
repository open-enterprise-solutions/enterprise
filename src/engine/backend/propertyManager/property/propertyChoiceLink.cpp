#include "propertyChoiceLink.h"
#include "backend/propertyManager/property/variant/variantChoiceLink.h"   // the value — and everything known about it
#include "backend/choiceHolder.h"   // the fields beside the field and of what it refers to, the types

// 🛑⭐⭐ NO METAOBJECT IS PUT IN HERE, nor in the variant (Max, 2026-12-14): a field a link or a choice parameter names
// is asked of the source the field stands in (GetSourceExplorer). A form need not stand on the metadata; if you reach
// for a metaobject to make a choice work, the source does not say something - teach the source (#877), not the choice.
// A parameter's type is its column's, the one the source of what is chosen lists (ibChoiceTargetField): #773 asked the
// attribute metaobject for it here, and the include it took was the first thing to give that away.

// ⭐ THE PROPERTY HOLDS THE VALUE, THE VALUE KNOWS ITSELF — as ibPropertyType holds an ibVariantAttribute.
// What is gone from a link or a row is the variant's (variantChoiceLink.cpp); what they may name and how it is spelled,
// the holder's (choiceHolder.h). The property makes the value, hands it over and asks the holder for its lists.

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

ibVariant ibPropertyChoiceParameterLinks::CreateVariantData(ibPropertyObject* property, const ibChoiceParameterLinksDescription& paramsDesc)
{
	return ibVariant(new ibVariantChoiceParameterLinks(property, paramsDesc));
}

ibChoiceParameterLinksDescription& ibPropertyChoiceParameterLinks::GetValueAsParameterLinksDesc() const
{
	return get_cell_variant<ibVariantChoiceParameterLinks>()->GetParametersDesc();
}

void ibPropertyChoiceParameterLinks::SetValue(const ibChoiceParameterLinksDescription& val)
{
	m_propValue = CreateVariantData(m_owner, val);
}

void ibPropertyChoiceParameterLinks::DoSetValue(const ibVariant& val)
{
	if (const ibVariantChoiceParameterLinks* carried = find_cell_variant<ibVariantChoiceParameterLinks>(val)) {
		SetValue(carried->GetParametersDesc());
		return;
	}

	ibProperty::DoSetValue(val);
}

bool ibPropertyChoiceParameterLinks::SetDataValue(const ibValue& varPropVal) { return false; }

bool ibPropertyChoiceParameterLinks::GetDataValue(ibValue& pvarPropVal) const
{
	const ibString names = m_propValue.GetString();
	pvarPropVal = ibValue(names);
	return true;
}

bool ibPropertyChoiceParameterLinks::ReadNodeValue(const ibDataValue& value)
{
	return ibChoiceLinkDescriptionMemory::ReadNode(value, GetValueAsParameterLinksDesc());
}

bool ibPropertyChoiceParameterLinks::WriteNodeValue(ibDataValue& value) const
{
	return ibChoiceLinkDescriptionMemory::WriteNode(value, GetValueAsParameterLinksDesc());
}

//*************************************************************************************************
//*                             The choice parameters — the fixed values                           *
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

bool ibPropertyChoiceParameters::SetDataValue(const ibValue& varPropVal) { return false; }

bool ibPropertyChoiceParameters::GetDataValue(ibValue& pvarPropVal) const
{
	pvarPropVal = ibValue(m_propValue.GetString());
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
#include "backend/backend_type.h"       // ibBackendTypeDescriptionMemory — a parameter's type, as the window reads it
#include "backend/propertyManager/property/propertyChoices.h"       // ibAppendChoiceValues — what a parameter's type lists
#include "backend/system/value/valueType.h"    // ibValueTypeDescription::AdjustValue — a parameter's type's empty value
#include "backend/metadataSerialization.h"     // ibSerializeValue — …as a row stores it
#include "backend/metaCollection/metaFormObject.h"   // ibValueMetaObjectFormBase — a form the choice form offers

#include <algorithm>   // a row's deep path told from the listed ones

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

// ⭐ A FIELD OF WHAT IS CHOSEN, ITS TYPE WHERE A VALUE IS HELD FOR IT (#773) — what the parameters window's Value cell is
// typed by: a type a row holds a fixed value of (ibIsChoiceParameterType — a reference's a value the application
// declares, picked in the studio's own window); and the values it lists, named — the cell names the one a row holds by
// them (an enumeration's member has no word of its own on the client). Any other field has no Type.
void AppendFieldType(ibDataNode& item, const ibPropertyObject* owner, const ibAppMetaId& id, const ibMetaData* metaData)
{
	ibValue held;
	const ibBackendSourceColumn* parameter = ibChoiceTargetField(owner, id, held);
	if (parameter == nullptr || !ibIsChoiceParameterType(parameter->GetTypeDesc()))
		return;
	ibDataValue type;
	ibBackendTypeDescriptionMemory::WriteNode(type, parameter->GetTypeDesc(), metaData);
	item.SetProperty(ibProtocol::ibSchema::ibProperties::Type, type);
	ibAppendChoiceValues(item, parameter->GetTypeDesc(), metaData);

	// …AND ITS EMPTY VALUE, as the switch's row writes one (ibPropertyChoices): a reference's says itself only as the server
	// writes it — `EnumerationRef.WarehouseKinds.EmptyRef` — and the window has no word for one it was not given, so a row
	// given nothing showed the type cut out of it (Max, 2026-12-16). A primitive's the client makes itself.
	const ibValue none = ibValueTypeDescription::AdjustValue(parameter->GetTypeDesc(), metaData);
	if (IsReference(none.GetClassType())) {
		auto empty = std::make_shared<ibDataNode>();
		ibSerializeValue(none, *empty);
		// ⚠ …WITH THE WORDS IT READS BY: a value of the server's is named on the client by the Presentation its node carries
		// (ibValue::FromNode) — written as the settings windows write a reference's empty value (ibWriteSettingsReferences).
		// Without it the value came over nameless, and the row still showed the type alone (Max, 2026-12-16, again).
		empty->SetValue(ibProtocol::ibRequest::ibListSettings::Presentation, ibString(none.GetString()));
		item.SetProperty(ibProtocol::ibSchema::ibProperties::EmptyValue, ibDataValue::Child(empty));
	}
}

// …A FIELD OF A TARGET, AS EACH TABLE'S WINDOW READS IT — a link's by its name; a choice parameter's with its type too
// (AppendFieldType). Told apart by the table asking, as an overload, not by a test of its class.
void AppendField(ibDataNode& target, const ibPropertyChoiceParameterLinks&, const ibPropertyChoiceList& fields,
	unsigned int field, const ibPropertyObject*, const ibMetaData* metaData)
{
	AppendItem(target, fields, field, metaData);
}

void AppendField(ibDataNode& target, const ibPropertyChoiceParameters&, const ibPropertyChoiceList& fields,
	unsigned int field, const ibPropertyObject* owner, const ibMetaData* metaData)
{
	AppendFieldType(AppendItem(target, fields, field, metaData), owner, fields.GetId(field), metaData);
}

// THE FIELD'S REFERENCE TYPES — what the windows name a target by; for the links and the parameters, each its fields
// (ibChoiceParameterList, the same for both, each table reading them its way — AppendField); none asking (the link by
// type) — the types alone.
template <class TParameters>
void AppendTargets(ibDataNode& row, const ibPropertyObject* owner, const TParameters* parameters)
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
		ibChoiceParameterList(owner, ibAppMetaId(types.GetId(index)), fields);
		for (unsigned int field = 0; field < fields.GetCount(); ++field)
			AppendField(target, *parameters, fields, field, owner, metaData);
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

// …A FIELD THAT MAY GOVERN A LINK OF THE TABLE, with the parameters it fits — the one the server finds obvious its
// Default (ibChoiceParametersForSource): the window offers it by them.
void AppendGoverning(ibDataNode& sources, const ibMetaId& id, const ibChoiceHolderField& field,
	const ibPropertyObject* owner, const ibMetaData* metaData)
{
	ibDataNode& source = AppendSource(sources, id, field, metaData);
	std::vector<ibAppMetaId> fits;   // the application's, as a row holds its parameter
	ibAppMetaId obvious;
	ibChoiceParametersForSource(owner, field, fits, &obvious);
	if (obvious.IsOk())
		source.SetValue(ibProtocol::ibSchema::ibProperties::Default, obvious);
	for (const ibAppMetaId& fit : fits) {
		const ibMetaId place = static_cast<ibMetaId>(source.Children().size() + 1);
		source.AddChild(0, place).SetValue(ibProtocol::ibSchema::ibProperties::Id, fit);
	}
}

// ⭐ THE ROWS NAMING A FIELD DEEPER THAN THE LIST — reached through a reference by the dot, written by MCP: each is a
// source of its own, named and matched as a listed one, so the window shows it under its name rather than as gone. A path
// that names nothing now (a hop deleted on the way) is left out: the row is gone, as a listed field's.
void AppendDeepSources(ibDataNode& sources, ibMetaId& id, const ibPropertyObject* owner,
	const ibChoiceParameterLinksDescription& links, const std::vector<ibChoiceHolderField>& listed, const ibMetaData* metaData)
{
	std::vector<ibSourceDescription> added;
	for (const ibChoiceParameterLinkDescription& row : links.m_rows) {
		const ibSourceDescription& path = row.m_source;
		if (path.GetHopCount() < 2 || std::find(added.begin(), added.end(), path) != added.end()
			|| std::any_of(listed.begin(), listed.end(), [&path](const ibChoiceHolderField& field) { return field.m_path == path; }))
			continue;
		std::vector<ibValue> held;
		const ibChoiceHolderField field = ibChoiceHolderFieldNamed(owner, path, held);
		if (field.m_column == nullptr)
			continue;
		added.push_back(path);
		AppendGoverning(sources, ++id, field, owner, metaData);
	}
}

} // namespace

// The link's Sources are the fields that may govern it — its own list (GetValueList), each with the path it stores.
bool ibPropertyChoiceLink::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	AppendTargets<ibPropertyChoiceParameterLinks>(row, m_owner, nullptr);
	const ibPropertyObject* const owner = m_owner;   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;

	auto sources = std::make_shared<ibDataNode>();
	sources->SetValue(ibProtocol::ibSchema::ibProperties::Title, ibChoiceHolderName(m_owner));
	ibPropertyChoiceList fields;
	GetValueList(fields);
	for (unsigned int idx = 0; idx < fields.GetCount(); ++idx) {
		ibDataValue path;
		ibSourceDescriptionMemory::WriteNode(path, find_cell_variant<ibVariantChoiceLink>(fields.GetValue(idx))->GetLinkDesc().m_source);
		AppendItem(*sources, fields, idx, metaData).AddField(ibProtocol::ibSchema::ibProperties::Value, path);
	}
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Sources, ibDataValue::Child(sources));
	return true;
}

bool ibPropertyChoiceParameterLinks::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	AppendTargets(row, m_owner, this);
	const ibPropertyObject* const owner = m_owner;   // CONST: the non-const GetMetaData wxFAILs
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;   // the fields beside it are of its application

	auto sources = std::make_shared<ibDataNode>();
	sources->SetValue(ibProtocol::ibSchema::ibProperties::Title, ibChoiceHolderName(m_owner));
	ibMetaId id = 0;
	const std::vector<ibChoiceHolderField> listed = ibChoiceHolderFields(m_owner);
	for (const ibChoiceHolderField& field : listed)
		AppendGoverning(*sources, ++id, field, m_owner, metaData);
	AppendDeepSources(*sources, id, m_owner, GetValueAsParameterLinksDesc(), listed, metaData);
	row.SetProperty(ibProtocol::ibSchema::ibProperties::Sources, ibDataValue::Child(sources));
	return true;
}

// The parameters' Targets — the links', each field with the Type a value of it is held in and the Values it lists
// (AppendFieldType). Nothing beside the field: a value is the row's own.
bool ibPropertyChoiceParameters::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibProperty::GetProtocolValue(row, reader))
		return false;
	AppendTargets(row, m_owner, this);
	return true;
}

// ⭐ THE FORMS A CHOICE OF THIS FIELD MAY OPEN — those of the one thing it refers to, found as the links' targets are
// (ibFieldReferenceTypes, through the path the owner stands on); asked of the metaobject itself, so a kind that holds
// none lists none. Nothing for a field of several types or of none.
namespace {

std::vector<ibValueMetaObjectFormBase*> ChoiceFormsOf(const ibPropertyObject* owner)
{
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;   // CONST: the non-const wxFAILs
	ibPropertyChoiceList targets;
	ibFieldReferenceTypes(owner, targets);
	const ibValueMetaObject* const target = metaData != nullptr && targets.GetCount() == 1
		? metaData->FindAnyObjectByFilter(ibAppMetaId(targets.GetId(0))) : nullptr;
	return target != nullptr ? target->GetAnyArrayObject<ibValueMetaObjectFormBase>() : std::vector<ibValueMetaObjectFormBase*>();
}

} // namespace

ibPropertyChoiceMode ibPropertyChoiceForm::GetValueList(ibPropertyChoiceList& list)
{
	for (const ibValueMetaObjectFormBase* form : ChoiceFormsOf(m_owner))
		list.Add(form->GetAppMetaId(), form->GetName(), form->GetSynonym(), ibVariant(form->GetAppMetaId()), form->GetClassType());
	return ibPropertyChoiceMode::SingleOrNone;   // none chosen: the type's own form opens
}

ibAppMetaId ibPropertyChoiceForm::GetValueAsMetaId() const
{
	long long raw = 0;   // whole: a form's application metaId is past 2^32 in a package
	m_propValue.GetNumber().ToInt(raw);
	const std::int64_t held = raw;
	// None chosen, as nearly every field's: what it refers to is not asked - on a form that is a walk over the form's
	// sources, and every field stored asks this once (half the time of an element added to a form, 2026-12-23).
	if (!ibAppMetaId(held).IsOk())
		return ibAppMetaId();
	for (const ibValueMetaObjectFormBase* form : ChoiceFormsOf(m_owner)) {
		if (form->GetAppMetaId() == held)
			return form->GetAppMetaId();
	}
	return ibAppMetaId();
}

bool ibPropertyChoiceForm::SetDataValue(const ibValue& varPropVal)
{
	const ibString name = varPropVal.GetString();
	if (name.IsEmpty()) {
		SetValue(ibVariant(ibAppMetaId()));
		return true;
	}
	for (const ibValueMetaObjectFormBase* form : ChoiceFormsOf(m_owner)) {
		if (form->GetName().IsSameAs(name, false)) {
			SetValue(ibVariant(form->GetAppMetaId()));
			return true;
		}
	}
	return false;
}

bool ibPropertyChoiceForm::GetDataValue(ibValue& pvarPropVal) const
{
	const ibAppMetaId chosen = GetValueAsMetaId();
	pvarPropVal = ibEmptyString;
	for (const ibValueMetaObjectFormBase* form : ChoiceFormsOf(m_owner)) {
		if (form->GetAppMetaId() == chosen)
			pvarPropVal = form->GetName();
	}
	return true;
}

bool ibPropertyChoiceForm::ReadNodeValue(const ibDataValue& value)
{
	SetValue(ibVariant(ibAppMetaId(value.AsInt())));
	return true;
}

// What is written is checked against the field as it is NOW — a form of a type it no longer refers to is none.
bool ibPropertyChoiceForm::WriteNodeValue(ibDataValue& value) const
{
	value = ibDataValue::Int(GetValueAsMetaId().GetValue());
	return true;
}
