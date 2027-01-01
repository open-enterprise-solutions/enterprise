////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-tables
////////////////////////////////////////////////////////////////////////////

#include "metaTableObject.h"
#include "core/serialize/dataBuilder.h"
#include "backend/metaData.h"


//***********************************************************************
//*                         Attributes                                  * 
//***********************************************************************

#include "backend/objCtor.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/moduleManager/metaObjectCollection.h"   // ibValueMetaObjectCollection - the attributes to a script

//***********************************************************************
//*                  ibTabularSourceDescriptor                          *
//***********************************************************************

ibTabularSourceDescriptor::ibTabularSourceDescriptor(ibValueMetaObjectTableDataRef* meta)
	: m_meta(meta), m_queryable(std::make_shared<ibTabularQueryable>(meta))
{
}

ibString ibTabularSourceDescriptor::GetNamespace() const
{
	// parent-qualified: the tabular section's namespace is its parent record/document's kind.
	ibValueMetaObject* parent = m_meta->GetParent();
	return parent != nullptr ? ibValue::GetNameObjectFromId(parent->GetClassType()) : ibString();
}

ibString ibTabularSourceDescriptor::GetName() const
{
	// "<Parent>.<Section>" — reached as the 3-segment source Document.Expense.Goods.
	ibValueMetaObject* parent = m_meta->GetParent();
	return parent != nullptr ? (parent->GetName() + ibT(".") + m_meta->GetName()) : m_meta->GetName();
}

ibString ibTabularQueryable::GetQuerySynonym() const
{
	const ibValueMetaObject* const parent = m_meta->GetParent();
	return parent != nullptr ? parent->GetSynonym() + ibT(".") + m_meta->GetSynonym() : m_meta->GetSynonym();
}

// The object the section belongs to: its table is the one the section lives in.
std::shared_ptr<const ibBackendQueryable> ibTabularSourceDescriptor::GetOwnerQueryable() const
{
	const ibValueMetaObjectRecordDataRef* owner = m_meta->GetParentAsType<ibValueMetaObjectRecordDataRef>();
	return owner != nullptr ? owner->GetQueryable() : nullptr;
}

// A table takes no arguments: its own queryable, shared without owning.
std::shared_ptr<const ibBackendQueryable> ibTabularSourceDescriptor::CreateQueryable(ibValue** /*paParams*/, long /*lSizeArray*/,
	const std::vector<ibQueryPredicatePtr>& /*conditions*/, const ibQueryReadColumns& /*read*/)
{
	return m_queryable;
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibTabularSourceDescriptor::GetQueryColumns(const std::vector<ibValue>& /*args*/) const
{
	// What its queryable reads — the owner first, then the section's own attributes (ibTabularQueryable::GetQueryColumns).
	return m_meta != nullptr ? m_queryable->GetQueryColumns() : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();
}

void ibTabularSourceDescriptor::FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const
{
	// The section AS a source of its own: its columns at the root.
	if (m_meta == nullptr)
		return;
	for (const ibValueMetaObjectAttributeBase* attribute : m_meta->GetGenericAttributeArrayObject())
		if (attribute != nullptr)
			explorer.AppendColumn(attribute, attribute->GetColumnId());
}

void ibValueMetaObjectTableData::FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const
{
	ibSourceDataObject::ibSourceExplorer& table = explorer.AppendTable(GetName(), GetSynonym(), GetAppMetaId(), GetTypeDesc());
	for (const ibValueMetaObjectAttributeBase* attribute : GetGenericAttributeArrayObject())
		if (attribute != nullptr)
			table.AppendColumn(attribute, attribute->GetColumnId());

	// …then its totals in it: a FIELD each, not a column of its rows — the section adds the column up. Not its row
	// number: the platform counts the rows with it, a sum of it says nothing.
	for (const ibValueMetaObjectAttributeBase* attribute : GetGenericAttributeArrayObject()) {
		if (attribute == nullptr || !attribute->IsAllowed() || IsLineNumber(attribute->GetAppMetaId()))
			continue;
		const ibTypeDescription& type = attribute->GetTypeDesc();
		if (type.GetClsidList().size() == 1 && type.ContainType(ibValueTypes::TYPE_NUMBER))
			table.AppendField(ibT("Total") + attribute->GetName(), ibString::Format(_("Total %s"), attribute->GetSynonym()),
				SyntheticId(ibSyntheticKind::Total, attribute->GetColumnId()), type);
	}
}

ibTypeDescription ibValueMetaObjectTableData::GetTypeDesc() const
{
	const ibCtorMetaValueType* typeCtor = m_metaData->GetTypeCtor(this, ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection);
	ibASSERT(typeCtor);
	if (typeCtor != nullptr) return ibTypeDescription(typeCtor->GetClassType());
	return ibTypeDescription();
}

////////////////////////////////////////////////////////////////////////////

ibString ibValueMetaObjectTableData::GetFullName() const
{
	const ibValueMetaObject* const parent = GetParent();
	return parent != nullptr ? parent->GetFullName() + ibT(".") + GetName() : GetName();
}

////////////////////////////////////////////////////////////////////////////

ibValueMetaObjectTableData::ibValueMetaObjectTableData() : ibValueMetaObjectCompositeData()
{
	m_members.Bind(this, &ibValueMetaObjectTableData::FillFieldMembers);
}

ibValueMetaObjectTableData::~ibValueMetaObjectTableData()
{
	//wxDELETE(m_numberLine);
}

void ibValueMetaObjectTableData::FillFieldMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Attributes"), true, false, 0);
}

bool ibValueMetaObjectTableData::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueMetaObjectTableData::FillFieldMembers) == ibNOT_FOUND)
		return ibValueMetaObjectCompositeData::GetPropVal(lPropNum, pvarPropVal);
	pvarPropVal = new ibValueMetaObjectCollection(GetAttributeArrayObject(), GetMetaData());
	return true;
}

// The per-type byte path now rides the builder: the binary provider decodes the
// stream into a node tree, ReadData applies it. Bytes are just one provider — the
// SAME node tree renders to JSON / XML through the others. WriteData/ReadData are
// the single source of truth for this object's data.

bool ibValueMetaObjectTableData::ReadData(const ibDataNode& node)
{
	m_propertyUse->SetNodeValue(node.GetProperty(m_propertyUse->GetName()));
	m_propertyLineNumber->SetNodeValue(node.GetProperty(m_propertyLineNumber->GetName()));

	return true;
}

bool ibValueMetaObjectTableData::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyUse->GetName(), m_propertyUse->GetNodeValue());
	node.SetProperty(m_propertyLineNumber->GetName(), m_propertyLineNumber->GetNodeValue());

	return true;
}

//***********************************************************************
//*								Events								    *
//***********************************************************************

bool ibValueMetaObjectTableData::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObject::OnCreateMetaObject(metaData, flags))
		return false;
	if (!(*m_propertyLineNumber)->OnCreateMetaObject(metaData, flags)) {
		return false;
	}
	return true;
}

bool ibValueMetaObjectTableData::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyLineNumber)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectTableData::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyLineNumber)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectTableData::OnDeleteMetaObject()
{
	if (!(*m_propertyLineNumber)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObject::OnDeleteMetaObject();
}

// A section is a field of its owner by the name, as an attribute is (ibValueMetaObjectAttributeBase::OnRenameMetaObject).
bool ibValueMetaObjectTableData::OnRenameMetaObject(const ibString& newName)
{
	const ibValueMetaObject* const owner = GetParent();
	if (owner != nullptr && owner->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(newName) != nullptr)
		return false;
	return ibValueMetaObject::OnRenameMetaObject(newName);
}

bool ibValueMetaObjectTableData::OnReloadMetaObject()
{
	ibValueMetaObject* metaObject = GetParent();
	ibASSERT(metaObject);
	if (metaObject->OnReloadMetaObject())
		return ibValueMetaObject::OnReloadMetaObject();
	return false;
}

// Pure-virtual-with-body: the common run body every leaf chains to (number line + framework).
// The value-ctor registration is each leaf's own job, done in its override before this call.
bool ibValueMetaObjectTableData::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyLineNumber)->OnBeforeRunMetaObject(flags))
		return false;
	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectTableData::OnAfterRunMetaObject(int flags)
{
	if ((flags & newObjectFlag) != 0 || (flags & pasteObjectFlag) != 0)
		OnReloadMetaObject();
	return ibValueMetaObject::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectTableData::OnBeforeCloseMetaObject()
{
	return ibValueMetaObject::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectTableData::OnAfterCloseMetaObject()
{
	if (!(*m_propertyLineNumber)->OnAfterCloseMetaObject())
		return false;
	ibValueMetaObjectRecordData* metaObject = dynamic_cast<ibValueMetaObjectRecordData*>(GetParent());
	ibASSERT(metaObject);
	if (metaObject != nullptr) {
		unregisterTabularSection();
		unregisterTabularSection_String();
	}
	return ibValueMetaObject::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

//***********************************************************************
//*                  ibValueMetaObjectTableDataRam                      *
//***********************************************************************
// RAM leaf — thin; all behaviour (attributes, plain value-ctor, null queryable) is the base
// default. Only its factory identity (MD_TBL) is its own. The base itself is NOT registered.

ibValueMetaObjectTableDataRam::ibValueMetaObjectTableDataRam() : ibValueMetaObjectTableData()
{
}

ibValueMetaObjectTableDataRam::~ibValueMetaObjectTableDataRam()
{
}

bool ibValueMetaObjectTableDataRam::OnBeforeRunMetaObject(int flags)
{
	ibValueMetaObjectRecordData* metaObject = GetParentAsType<ibValueMetaObjectRecordData>();
	registerTabularSection();
	registerTabularSection_String();
	return ibValueMetaObjectTableData::OnBeforeRunMetaObject(flags);
}

METADATA_TYPE_REGISTER(ibValueMetaObjectTableDataRam, "TabularSection", g_metaTableCLSID);

//***********************************************************************
//*                  ibValueMetaObjectTableDataRef                      *
//***********************************************************************

ibValueMetaObjectTableDataRef::ibValueMetaObjectTableDataRef() : ibValueMetaObjectTableData()
{
}

ibValueMetaObjectTableDataRef::~ibValueMetaObjectTableDataRef()
{
}

bool ibValueMetaObjectTableDataRef::OnBeforeRunMetaObject(int flags)
{
	ibValueMetaObjectRecordData* metaObject = GetParentAsType<ibValueMetaObjectRecordData>();
	registerTabularSectionReference();
	registerTabularSection_String();
	return ibValueMetaObjectTableData::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectTableDataRef::OnAfterRunMetaObject(int flags)
{
	// Register the tabular section as an L4 query source (parent-qualified "<Parent>.<Section>"). Register
	// ALWAYS — the factory is PER-APPLICATION (in the metadata), so a read-only DB load (onlyLoadFlag) still
	// registers its OWN sources into its OWN factory or the section can't resolve on that application's forms.
	m_metaData->RegisterSource(&m_queryable);
	return ibValueMetaObjectTableData::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectTableDataRef::OnBeforeCloseMetaObject()   // un-resolve — mirror of OnRun's RegisterSource
{
	m_metaData->UnregisterSource(&m_queryable);
	return ibValueMetaObjectTableData::OnBeforeCloseMetaObject();
}

// Distinct registration name — the global ctor registry requires it (a duplicate name drops the
// registration, so GetAvailableCtor(MD_TBLR) would return null and break AppendGroupItem). Short
// "Ref" form (not "Reference") keeps the user-visible type name compact.
METADATA_TYPE_REGISTER(ibValueMetaObjectTableDataRef, "TabularSectionRef", g_metaTableRefCLSID);