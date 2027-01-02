#include "variantChoiceLink.h"
#include "backend/choiceHolder.h"                          // the fields beside this one and of what it refers to — named, found
#include "backend/choiceLinkResolver.h"                    // CanGovern — the reading this offer must agree with
#include "backend/metaData.h"                              // …and the counter an application moves when something is removed
#include "backend/metadataSerialization.h"                 // ibDeserializeValue — a row's fixed value, ibSerializeValue — held
#include "backend/backend_exception.h"                     // ibCoreException — a fixed value of a type the application lacks
#include "backend/system/value/valueType.h"                // ibValueTypeDescription::AdjustValue — to the parameter's qualifiers
#include "backend/system/valuePredefined.h"   // ibMaterializePredefinedValue — a declared value's type

#include <algorithm>   // a row naming a field that is gone out of the table

// ⭐ THE THREE VALUES OF A CHOICE, AND ONLY THEM — the link by type, the links' table and the parameters' table. What
// stands beside the field and what it refers to are the holder's to say (choiceHolder.h), one road each, asked here as
// every other caller asks them; the metaobject this file used to ask them of is the holder's debt, not the value's.

namespace {

// ⭐ ONE REFRESH, ON THE COUNTER A TYPE DESCRIPTION IS ASKED ON (ibVariantAttribute::DoRefreshTypeDesc): it moves when
// a type comes or goes and when anything is removed, so an application that stands still is judged once. One at a time,
// the version asked again inside the lock — read by every session of the base (ibVariantAttribute, the same counter and
// the same race). Three values wrote it out three times.
//
// 🛑⭐ AND ONLY WHERE THE APPLICATION IS EDITED — its metadata keeps a compile cache there (ibMetaData::GetCompileCache).
// A running application loses no field: it reads the rows the studio wrote, refreshed (WriteNodeValue reads them through
// here). Asked at run time, the neighbours came from a record of what declares the field, and a record made there is a
// NEW object that runs its Filling: a Filling that wrote the field read its links again and made another, until the stack
// ran out (#900). Behind the counter, so the holder is asked once a change, not at every read of the rows.
template <typename Refresh>
void RefreshOnChange(const ibMetaData* metaData, std::atomic<unsigned int>& version, std::mutex& mutex, Refresh&& refresh)
{
	if (metaData == nullptr || metaData->GetCompileCache() == nullptr)
		return;

	const unsigned int object_version = metaData->GetFactoryCountChanges();
	if (object_version == version.load(std::memory_order_acquire))
		return;

	const std::lock_guard<std::mutex> lock(mutex);
	if (object_version == version.load(std::memory_order_relaxed))
		return;
	refresh();
	version.store(object_version, std::memory_order_release);
}

// THE ROWS, NAMED RATHER THAN COUNTED. "3 parameters" tells a reader nothing they can act on, while the names are what
// they came to see — and the row is one line, so a long list is shortened rather than hidden: the first three, each as
// `say` names it.
template <typename Row, typename Say>
ibString FirstThree(const std::vector<Row>& rows, Say&& say)
{
	ibString shown;
	unsigned int named = 0;
	for (const Row& row : rows) {
		if (named == 3) {
			shown += ibT(", ...");
			break;
		}
		if (named > 0)
			shown += ibT(", ");
		shown += say(row);
		named++;
	}
	return shown;
}

}

//*************************************************************************************************
//*                                   The link by type                                            *
//*************************************************************************************************

// A field of this type holds a KIND of characteristic and nothing else — an item that declares the type of a value.
static bool IsKind(const ibTypeDescription& type)
{
	return type.GetClsidCount() == 1 && IsReference(type.GetFirstClsid())
		&& clsid_metaclass(type.GetFirstClsid()) == clsid_metaclass(g_metaChartOfCharacteristicTypesCLSID);
}

// What is gone is asked with the questions already here — a source by its neighbour's name, empty only when the field
// is genuinely gone. A field standing in no holder has no neighbours to ask about, and is left as it is.
void ibVariantChoiceLink::RefreshLinkDesc() const
{
	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	if (!m_linkDesc.IsOk())
		return;

	RefreshOnChange(metaData, m_object_version, m_refreshMutex, [this]() {
		if (ibChoiceHolderName(m_ownerProperty).IsEmpty())
			return;
		if (ibChoiceHolderFieldName(m_ownerProperty, m_linkDesc.m_source).IsEmpty())
			m_linkDesc = ibChoiceTypeLinkDescription();
	});
}

// THE GOVERNING FIELD'S NAME — one word on the inspector's row, because that is the question the row
// answers: which field gives this one its type — spelled as it is offered, through the dot where it was
// reached through one.
//
// ⚠ AND A LINK THAT NAMES SOMETHING GONE SAYS SO. Leaving the row empty there would make a broken link
// look exactly like no link at all, which is the one thing a summary must never do.
ibString ibVariantChoiceLink::GetString() const
{
	const ibChoiceTypeLinkDescription& linkDesc = GetLinkDesc();
	if (!linkDesc.IsOk())
		return ibEmptyString;

	const ibString name = ibChoiceHolderFieldName(m_ownerProperty, linkDesc.m_source);
	return !name.IsEmpty() ? name : ibString(_("<the field it named is gone>"));
}

// ⚠ THE METADATA COMES FROM THE PROPERTY'S OWNER, never from the active application: several are open
// at once, and the one that matters is the one this property was created inside. Taking the active one
// answers plausibly and wrongly.
//
// ⚠ THE NUMBER ONLY SAYS WHICH ROW — a field is its PATH, carried by the row's value: a control's neighbours are
// reached through the dot, and one id is not enough to tell `Warehouse` from `Object.Warehouse`.
ibPropertyChoiceMode ibVariantChoiceLink::GetValueList(ibPropertyChoiceList& list) const
{
	const ibPropertyObject* owner = m_ownerProperty;
	const ibMetaData* metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	if (metaData == nullptr)
		return ibPropertyChoiceMode::None;

	long row = 0;
	const auto offer = [&](const ibChoiceHolderField& field) {
		// ⭐ THE SAME ANSWER THE RESOLVER READS BY. Which fields can give a type is said ONCE, beside the
		// reading itself (ibChoiceLinkResolver::CanGovern) — a second rule here is a studio that offers
		// a field the runtime cannot read, and the drift would be silent.
		if (!ibChoiceLinkResolver::CanGovern(field.m_column->GetTypeDesc()))
			return;

		ibChoiceTypeLinkDescription linkDesc;
		linkDesc.m_source = field.m_path;

		list.Add(++row, field.m_spelled, field.m_column->GetSynonym(),
			ibVariant(new ibVariantChoiceLink(owner, linkDesc)),
			field.m_column->GetColumnPicture());
	};
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(owner)) {
		offer(field);
		if (IsKind(field.m_column->GetTypeDesc()))
			continue;   // it gives the type itself

		// ⭐ …AND THE KINDS IT LEADS TO: an account gives no type, the kinds of its analytics do, each by its place —
		// `AccountDr.AccountDimensionKind1` for the first. An entry's analytics could not be tied to its account without
		// them (Max, 2027-01-02). Nothing else of what it refers to is offered: the list would be every field of everything.
		std::vector<ibValue> held;
		for (const ibChoiceHolderField& through : ibChoiceHolderFields(owner, field, held)) {
			if (IsKind(through.m_column->GetTypeDesc()))
				offer(through);
		}
	}

	return ibPropertyChoiceMode::Single;
}

//*************************************************************************************************
//*                          The choice parameter links — the table                               *
//*************************************************************************************************

// ⭐ A ROW NAMING A FIELD THAT IS GONE IS DROPPED — a parameter by the resolver's own deep find, a source by its
// neighbour's name.
void ibVariantChoiceParameterLinks::RefreshParametersDesc() const
{
	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	if (!m_paramsDesc.IsOk())
		return;

	RefreshOnChange(metaData, m_object_version, m_refreshMutex, [this, metaData]() {
		if (ibChoiceHolderName(m_ownerProperty).IsEmpty())
			return;
		std::erase_if(m_paramsDesc.m_rows, [this, metaData](const ibChoiceParameterLinkDescription& row) {
			return metaData->FindAnyObjectByFilter(row.m_parameter, true) == nullptr
				|| ibChoiceHolderFieldName(m_ownerProperty, row.m_source).IsEmpty();
		});
	});
}

// THE PARAMETERS, NAMED (FirstThree). The parameter is what the row is ABOUT; where its value comes from is the
// dialog's business, not the summary's.
//
// 🛑 A ROW WHOSE PARAMETER COULD NOT BE NAMED USED TO BE SKIPPED, and with the name looked up in the
// application at large that was EVERY predefined field — so a property with rows in it read as an
// empty property. A row that cannot be named is now shown as unnamed: "something is set here" is the
// fact the row exists to carry (Max, 2026-09-23).
ibString ibVariantChoiceParameterLinks::GetString() const
{
	const ibChoiceParameterLinksDescription& paramsDesc = GetParametersDesc();
	if (!paramsDesc.IsOk())
		return ibEmptyString;

	return FirstThree(paramsDesc.m_rows, [this](const ibChoiceParameterLinkDescription& row) {
		const ibString name = ibChoiceTargetFieldName(m_ownerProperty, row.m_parameter);
		return !name.IsEmpty() ? name : ibString(_("<gone>"));
	});
}

//*************************************************************************************************
//*                          The choice parameters — the fixed values                             *
//*************************************************************************************************

namespace {

// ⭐ A CHOICE PARAMETER'S VALUE (#773) IS OF ITS FIELD'S TYPE, as a switch's items are of their field's (OfFieldType,
// propertyChoices.cpp): a value the application no longer reads, one the field no longer holds (retyped from an
// enumeration to a string, say) or one held for a field whose type holds data is gone — kept, it would narrow the
// list by a value no record holds. What stays is held to the field's qualifiers (a number's digits, a string's
// length), as a value written in it is. Read where the table is read: one made anew (MCP's) and one met after the
// application changed. Nothing to judge by (the field out of reach, its type not set yet) — as it came.
bool OfParameterType(ibChoiceParameterDescription& row, const ibPropertyObject* owner, const ibMetaData* metaData)
{
	ibValue held;
	const ibBackendSourceColumn* parameter = ibChoiceTargetField(owner, row.m_parameter, held);
	if (parameter == nullptr || parameter->GetTypeDesc().GetClsidList().empty())
		return true;

	const ibTypeDescription& typeDesc = parameter->GetTypeDesc();
	if (!ibIsChoiceParameterType(typeDesc))
		return false;
	ibValue value;
	try {
		value = ibDeserializeValue(row.m_value, metaData);
	}
	catch (const ibCoreException&) {
		return false;   // a type this application no longer has
	}
	// A DECLARED VALUE stays the declaration it was picked as: its type is the reference it names, which the parameter
	// must hold.
	const ibValue live = ibMaterializePredefinedValue(value, metaData);
	if (!typeDesc.ContainType(live.GetClassType()))
		return false;
	if (live.GetClassType() != value.GetClassType())
		return true;

	ibDataNode adjusted;   // a node of its own: a value written into one already holding it is added to it
	ibSerializeValue(ibValueTypeDescription::AdjustValue(typeDesc, value, metaData), adjusted);
	row.m_value = std::move(adjusted);
	return true;
}

}

// ⭐ A ROW IS OF ITS PARAMETER'S TYPE, dropped by the value itself as a link's row is (OfParameterType).
void ibVariantChoiceParameters::RefreshParametersDesc() const
{
	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	if (!m_paramsDesc.IsOk())
		return;

	RefreshOnChange(metaData, m_object_version, m_refreshMutex, [this, metaData]() {
		std::vector<ibChoiceParameterDescription> kept;
		for (ibChoiceParameterDescription& row : m_paramsDesc.m_rows) {
			if (metaData->FindAnyObjectByFilter(row.m_parameter, true) != nullptr && OfParameterType(row, m_ownerProperty, metaData))
				kept.push_back(std::move(row));
		}
		m_paramsDesc.m_rows = std::move(kept);
	});
}

// The rows as the inspector shows them — each its field and its value (FirstThree); a field that cannot be named is
// shown as gone, as a link's row is.
ibString ibVariantChoiceParameters::GetString() const
{
	const ibChoiceParametersDescription& paramsDesc = GetParametersDesc();
	if (!paramsDesc.IsOk())
		return ibEmptyString;

	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	return FirstThree(paramsDesc.m_rows, [this, metaData](const ibChoiceParameterDescription& row) {
		const ibString name = ibChoiceTargetFieldName(m_ownerProperty, row.m_parameter);
		ibString value;
		try {
			value = metaData != nullptr ? ibDeserializeValue(row.m_value, metaData).GetString() : ibString();
		}
		catch (const ibCoreException&) {
			value = _("<gone>");   // a type this application no longer has
		}
		return ibString::Format(ibT("%s (%s)"), !name.IsEmpty() ? name : ibString(_("<gone>")), value);
	});
}
