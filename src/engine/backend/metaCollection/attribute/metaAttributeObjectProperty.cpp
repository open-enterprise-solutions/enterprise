////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-attribues
////////////////////////////////////////////////////////////////////////////

#include "metaAttributeObject.h"

#include "backend/metaData.h"
#include "backend/objCtor.h"
#include "backend/choiceHolder.h"   // ibFieldReferenceTypes — what the field refers to; ibChoiceHolderFields — what stands beside it
#include "backend/metaCollection/partial/commonObject.h"   // the owners the full-text index is for

#include <algorithm>   // std::any_of — a neighbour of one of the owner's types

namespace {

// ⭐ THE OWNER'S ROW, WRITTEN FOR A FIELD OF A SUBORDINATE CATALOG as its type is set (choiceLinkDescription.h): the
// parameter is the catalog's Owner, the source the field beside this one that holds such an owner. The author sees it in
// the table, edits it, takes it out.
//
// Only where it is KNOWN: one field beside it of an owner's type. With two of them, or none yet, whose contracts these
// are is the author's to say - and a row the author has for the owner already is theirs.
bool GetOwnerRow(const ibValueMetaObjectAttribute* attribute, ibChoiceParameterLinkDescription& row)
{
	if (attribute->GetClsidCount() != 1)
		return false;
	const ibCtorMetaValueType* const chosen = attribute->GetMetaData()->GetTypeCtor(attribute->GetFirstClsid());
	const ibValueMetaObjectRecordDataHierarchyMutableRef* catalog = nullptr;
	if (chosen == nullptr || chosen->GetMetaTypeCtor() != ibCtorObjectMetaType::ibCtorObjectMetaType_Reference
		|| !chosen->GetMetaObject()->ConvertToValue(catalog))
		return false;
	const ibValueMetaObjectAttributePredefined* const owner = catalog->GetDataOwner();
	if (owner == nullptr || owner->GetClsidCount() == 0)
		return false;

	row.m_parameter = owner->GetAppMetaId();
	for (const ibChoiceParameterLinkDescription& held : attribute->GetChoiceParameterLinks().m_rows) {
		if (held.m_parameter == row.m_parameter)
			return false;
	}

	const std::vector<ibClassId>& owners = owner->GetTypeDesc().GetClsidList();
	unsigned int found = 0;
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(attribute)) {
		if (std::any_of(owners.begin(), owners.end(),
			[&field](const ibClassId& clsid) { return field.m_column->GetTypeDesc().ContainType(clsid); })) {
			row.m_source = field.m_path;
			++found;
		}
	}
	return found == 1;
}

// A catalog, a document or a chart - or one of their tabular sections: the records the full-text index is for.
bool IsFullTextSearchOwner(const ibValueMetaObject* parent)
{
	const ibValueMetaObjectTableData* section = nullptr;
	if (parent != nullptr && parent->ConvertToValue(section))
		parent = section->GetParent();
	const ibValueMetaObjectRecordDataMutableRef* owner = nullptr;
	return parent != nullptr && parent->ConvertToValue(owner);
}

} // namespace

bool ibValueMetaObjectAttribute::IsFullTextSearch() const
{
	return m_propertyFullTextSearch->GetValueAsBoolean() && ContainType(ibValueTypes::TYPE_STRING)
		&& IsFullTextSearchOwner(m_parent);
}

void ibValueMetaObjectAttribute::OnPropertyCreated(ibProperty* property)
{
	//if (m_propertyType == property) {
	/////	ibValueMetaObjectAttribute::SaveToVariant(m_propertyType->GetValue(), m_metaData);
	//}
}

bool ibValueMetaObjectAttribute::CanLead() const
{
	const ibValueMetaObjectRecordDataExt* owner = nullptr;
	return m_parent != nullptr && m_parent->ConvertToValue(owner);
}

// A leading one is searched by - its object's page is read by it, the records go by it - so it is indexed, whatever is said of that.
ibIndexingMode ibValueMetaObjectAttribute::GetIndexingMode() const
{
	const ibIndexingMode mode = m_propertyIndexingMode->GetValueAsEnum();
	return mode == ibIndexingMode::ibIndexingMode_DontIndex && IsLeading() ? ibIndexingMode::ibIndexingMode_Index : mode;
}

void ibValueMetaObjectAttribute::OnPropertyRefresh()
{
	ibValueMetaObjectAttributeBase::OnPropertyRefresh();

	HideProperty(m_propertyLeading, !CanLead() || !GetTypeDesc().ContainKind(ibClassKind_Reference));

	// SelectMode only means something for an attribute that points at ONE hierarchical
	// reference type: a multi-type attribute has no single hierarchy to choose in.
	bool selectable = false;
	if (GetClsidCount() == 1) {
		const ibCtorMetaValueType* so = GetMetaData()->GetTypeCtor(GetFirstClsid());
		selectable = so != nullptr
			&& so->GetMetaTypeCtor() == ibCtorObjectMetaType::ibCtorObjectMetaType_Reference
			&& dynamic_cast<const ibValueMetaObjectRecordDataHierarchyMutableRef*>(so->GetMetaObject()) != nullptr;
	}
	HideProperty(m_propertySelectMode, !selectable);

	// ItemMode is the OWNER's question — only a hierarchical owner has folders vs items.
	HideProperty(m_propertyItemMode,
		dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(m_parent) == nullptr);

	// The full-text index holds words, so a field that holds no string has none to give it; and it is kept for the
	// records a person looks for - a catalog's, a document's, a chart's.
	HideProperty(m_propertyFullTextSearch, !ContainType(ibValueTypes::TYPE_STRING) || !IsFullTextSearchOwner(m_parent));

	// ⭐ CHOICE PARAMETERS NARROW A LIST, so a field that refers to nothing — a number, a date — has no
	// list for them to narrow. Hidden by the same rule as the neighbours above (Max, 2026-09-23, opening
	// the editor on a Quantity: "it is completely empty here").
	ibPropertyChoiceList targets;
	ibFieldReferenceTypes(this, targets);
	HideProperty(m_propertyChoiceParameterLinks, targets.GetCount() == 0);
	HideProperty(m_propertyChoiceParameters, targets.GetCount() == 0);
	// …and a choice form is a form of ONE of them (ibPropertyChoiceForm).
	HideProperty(m_propertyChoiceForm, targets.GetCount() != 1);

	// 🛑 AND THE LINK IS *NOT* HIDDEN THE SAME WAY, though it looks like the same rule. It was, for one
	// build: the row went away where no neighbour carried a type — and that is the state an author is in
	// exactly while they are building toward it. Fields are written in the order they are thought of,
	// usually the value before the kind, so the property vanished from the field that needs it and there
	// was nowhere to learn it exists (Max, 2026-09-23: "why has the link by type disappeared at all?").
	//
	// A property whose EXISTENCE depends on the order things were created in is worse than an empty one.
	// The refusal belongs where the choice is made: the window offers <not set> and says what a link
	// would decide, which is an answer a person can read.
}

bool ibValueMetaObjectAttribute::OnPropertyChanging(ibProperty* property, const ibVariant& newValue)
{
	//if (m_propertyType == property && !ibValueMetaObjectAttribute::LoadFromVariant(newValue))
	//	return false;
	return ibValueMetaObjectAttributeBase::OnPropertyChanging(property, newValue);
}

void ibValueMetaObjectAttribute::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	ibValueMetaObject* metaObject = GetParent();
	ibASSERT(metaObject);

	if (metaObject->OnReloadMetaObject()) {
		ibChoiceParameterLinkDescription ownerRow;
		if (property == m_propertyType && GetOwnerRow(this, ownerRow)) {
			ibChoiceParameterLinksDescription links = GetChoiceParameterLinks();
			links.SetRow(ownerRow);
			m_propertyChoiceParameterLinks->SetValue(links);
		}
		ibValueMetaObject::OnPropertyChanged(property, oldValue, newValue);
	}
}