////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : meta-attribues
////////////////////////////////////////////////////////////////////////////

#include "metaAttributeObject.h"
#include "backend/metaData.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode — per-type DescribeData
#include "backend/metaCollection/partial/commonObject.h"   // the owners an attribute asks: generic data, a hierarchy
#include "backend/featureOption/featureOptionGate.h"   // ibFeatureOptionGate::IsAvailable — the column's IsAvailable

////////////////////////////////////////////////////////////////////////////



//***********************************************************************
//*                         Attributes                                  * 
//***********************************************************************

#include "backend/objCtor.h"

// ⭐ THE QUERY FACE, ASKING ITS OWNER — the two answers that cannot be one-liners in the header,
// because the interface hands back a REFERENCE and a detached facade has no owner to borrow one
// from. It answers with a shared empty description instead of a dangling one: a column that outlived
// its attribute has no type, which is a fact, and saying it costs nothing. (Nothing may write through
// a type description a column hands out — that is already true of every one of them.)
// See docs/private/ownership-authority.md for why the facade exists at all.
static ibTypeDescription& ibDetachedColumnTypeDesc()
{
	static ibTypeDescription s_none;
	return s_none;
}

ibTypeDescription& ibValueMetaObjectAttributeBase::ibMetaAttributeColumn::GetTypeDesc() const
{
	return m_owner != nullptr ? m_owner->GetTypeDesc() : ibDetachedColumnTypeDesc();
}

ibTypeDescription& ibValueMetaObjectAttributeBase::ibMetaAttributeColumn::GetTypeValueDesc() const
{
	return m_owner != nullptr ? m_owner->GetTypeValueDesc() : ibDetachedColumnTypeDesc();
}

// The empty answers — a field that is not chosen within anything. Statics, so the reference handed back
// outlives the call and every asker sees the same nothing (a predefined field, a shared attribute).
const ibChoiceTypeLinkDescription& ibValueMetaObjectAttributeBase::GetTypeLink() const
{
	static const ibChoiceTypeLinkDescription s_none;
	return s_none;
}

const ibChoiceParameterLinksDescription& ibValueMetaObjectAttributeBase::GetChoiceParameterLinks() const
{
	static const ibChoiceParameterLinksDescription s_none;
	return s_none;
}

const ibChoiceParametersDescription& ibValueMetaObjectAttributeBase::GetChoiceParameters() const
{
	static const ibChoiceParametersDescription s_none;
	return s_none;
}

// …and no format: a predefined field is shown as its type has it.
const ibTranslateString& ibValueMetaObjectAttributeBase::GetFormat() const
{
	static const ibTranslateString s_none;
	return s_none;
}

// …and no mask: what can be typed into a predefined field is what its type gives.
ibString ibValueMetaObjectAttributeBase::GetMask() const
{
	return ibString();
}

#include "backend/system/value/valueType.h"   // ibValueTypeDescription - what a field holds, to a script

void ibValueMetaObjectAttributeBase::FillTypeMembers(ibMemberTable& helper) const
{
	if (GetProperty(ibT("Type")) == nullptr)
		helper.AppendProp(ibT("Type"), true, false, 0);
}

// A field's Type is what the FIELD says it holds: a shared attribute's copy keeps a property of that name and answers with
// its declaration's.
bool ibValueMetaObjectAttributeBase::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (!stringUtils::IsSameAs(GetPropName(lPropNum), ibT("Type")))
		return ibValueMetaObject::GetPropVal(lPropNum, pvarPropVal);
	pvarPropVal = ibValue::CreateObjectValue<ibValueTypeDescription>(GetTypeDesc());
	return true;
}

// The field itself, or the object it stands in, may belong to a part of the system this base does not use —
// and so may every object its type can hold, which takes the field with them.
bool ibValueMetaObjectAttributeBase::IsAvailable() const
{
	return ibFeatureOptionGate::IsAvailable(this) && ibFeatureOptionGate::IsTypeAvailable(GetMetaData(), GetTypeDesc());
}

#include "backend/choiceHolder.h"   // ibChoiceHolder — what GetChoiceHolder answers

// ⭐ WHERE AN ATTRIBUTE STANDS — in a record of what declares it: an object, or a register's record set, by the type the
// application has for it, asked by the attribute's path — its own id, or for a column of a tabular section the section's
// and then its own. No record is open in the studio: the one its module is compiled into answers, and where there is
// none, one is made and held by the holder.
ibChoiceHolder ibValueMetaObjectAttributeBase::GetChoiceHolder() const
{
	const ibMetaData* metaData = GetMetaData();
	std::vector<ibSourceId> path{ GetAppMetaId() };
	for (const ibValueMetaObject* above = GetParent(); metaData != nullptr && above != nullptr; above = above->GetParent()) {
		const ibCtorMetaValueType* ctor = metaData->GetTypeCtor(above, ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
		if (ctor == nullptr)
			ctor = metaData->GetTypeCtor(above, ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet);
		if (ctor == nullptr) {
			path.insert(path.begin(), above->GetAppMetaId());   // a tabular section stands between
			continue;
		}

		ibSourceDataObject* source = nullptr;
		const ibCompileValueCache* cache = metaData->GetCompileCache();
		const ibValueMetaObject* module = ctor->GetEventModule();
		ibValue made;
		const bool compiled = cache != nullptr && module != nullptr && cache->FindCompileModule(module, source);
		if (!compiled) {
			made = ctor->CreateObject();
			if (!made.ConvertToValue(source))
				break;
		}
		ibChoiceHolder holder = source->GetChoiceHolderByPath(ibSourceDescription(path));
		if (!compiled)
			holder.m_held = made;   // it holds what its path reached
		return holder;
	}
	return ibChoiceHolder();
}

// WHAT A VALUE HERE MAY BE — the type factory's answer (backend_type.cpp: a characteristic stands for its
// chart's types). Overridden here only because an attribute is both a type factory and a source column,
// and each base declares the question: one overrider answers for both, with the factory's answer.
ibTypeDescription& ibValueMetaObjectAttributeBase::GetTypeValueDesc() const
{
	return ibBackendTypeApplicationFactory::GetTypeValueDesc();
}

// …and through the type property, which stands a barrier (`AnyRef`, `CatalogRef`) for its members as it
// refreshes. A characteristic stays the factory's answer — its chart's list.
ibTypeDescription& ibValueMetaObjectAttribute::GetTypeValueDesc() const
{
	const ibTypeDescription& declared = GetTypeDesc();
	if (declared.GetClsidCount() == 1 && declared.ContainKind(ibClassKind_Characteristic))
		return ibValueMetaObjectAttributeBase::GetTypeValueDesc();
	return m_propertyType->GetValueAsTypeValueDesc();
}

bool ibValueMetaObjectAttributeBase::ContainType(const ibValueTypes& valType) const
{
	return GetTypeDesc().ContainType(valType);
}

bool ibValueMetaObjectAttributeBase::ContainType(const ibClassId& clsid) const
{
	return GetTypeDesc().ContainType(clsid);
}

bool ibValueMetaObjectAttributeBase::EqualType(const ibClassId& clsid, const ibTypeDescription& rhs) const
{
	return GetTypeDesc().EqualType(clsid, rhs);
}

/////////////////////////////////////////////////////////////////////////

ibItemMode ibValueMetaObjectAttribute::GetItemMode() const {
	ibValueMetaObjectRecordDataHierarchyMutableRef* metaObject =
		dynamic_cast<ibValueMetaObjectRecordDataHierarchyMutableRef*>(m_parent);
	if (metaObject != nullptr)
		return m_propertyItemMode->GetValueAsEnum();
	return ibItemMode::ibItemMode_Item;
}

ibSelectMode ibValueMetaObjectAttribute::GetSelectMode() const
{
	if (GetTypeDesc().GetClsidCount() > 1)
		return ibSelectMode::ibSelectMode_Items;
	const ibCtorMetaValueType* so = m_metaData->GetTypeCtor(GetTypeDesc().GetFirstClsid());
	if (so != nullptr) {
		const ibValueMetaObjectRecordDataHierarchyMutableRef* metaObject = dynamic_cast<const ibValueMetaObjectRecordDataHierarchyMutableRef*>(so->GetMetaObject());
		if (so->GetMetaTypeCtor() == ibCtorObjectMetaType::ibCtorObjectMetaType_Reference && metaObject != nullptr)
			return (ibSelectMode)m_propertySelectMode->GetValueAsInteger();
		return ibSelectMode::ibSelectMode_Items;
	}
	return ibSelectMode::ibSelectMode_Items;
}

/////////////////////////////////////////////////////////////////////////

ibSelectorDataType ibValueMetaObjectAttributeBase::GetFilterDataType() const
{
	ibValueMetaObjectGenericData* metaObject = dynamic_cast<ibValueMetaObjectGenericData*>(m_parent);
	if (metaObject != nullptr) return metaObject->GetFilterDataType();
	return ibSelectorDataType::ibSelectorDataType_reference;
}

/////////////////////////////////////////////////////////////////////////

ibValue ibValueMetaObjectAttributeBase::CreateValue() const
{
	if (m_defValue.IsEmpty())
		return ibBackendTypeApplicationFactory::CreateValue();
	return m_defValue;
}

//***********************************************************************
//*								Events								    *
//***********************************************************************

bool ibValueMetaObjectAttributeBase::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	return ibValueMetaObject::OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectAttributeBase::OnDeleteMetaObject()
{
	return ibValueMetaObject::OnDeleteMetaObject();
}

// A FIELD IS TOLD FROM THE OTHERS OF ITS OWNER BY THE NAME: an attribute, a standard one, a dimension, a resource and a tabular
// section are each `Object.Name` in a query and in a script. A second `Code` beside the standard one was made without a word,
// and the name meant two fields (2026-12-29).
bool ibValueMetaObjectAttributeBase::OnRenameMetaObject(const ibString& newName)
{
	if (const ibValueMetaObject* const owner = GetParent()) {
		const ibValueMetaObject* const field = owner->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(newName);
		const ibValueMetaObject* const section = owner->FindAnyObjectByFilter<ibValueMetaObjectTableData>(newName);
		if ((field != nullptr && field != this) || (section != nullptr && section != owner))   // a section's own field may be called as it is
			return false;
	}
	return ibValueMetaObject::OnRenameMetaObject(newName);
}

bool ibValueMetaObjectAttributeBase::OnReloadMetaObject()
{
	ibValueMetaObject* metaObject = GetParent();
	ibASSERT(metaObject);
	if (metaObject->OnReloadMetaObject())
		return ibValueMetaObject::OnReloadMetaObject();
	return false;
}

///////////////////////////////////////////////////////////////////////////

bool ibValueMetaObjectAttributeBase::OnBeforeRunMetaObject(int flags)
{
	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectAttributeBase::OnAfterRunMetaObject(int flags)
{
	if ((flags & newObjectFlag) != 0 || (flags & pasteObjectFlag) != 0) OnReloadMetaObject();
	return ibValueMetaObject::OnAfterRunMetaObject(flags);
}

//***********************************************************************
//*                               Data				                    *
//***********************************************************************

// Per-type data = the attribute's properties, each serializing ITSELF into the
// node (self-naming via GetName(), typed where the property type overrides SaveTo):
// FillCheck is a readable Bool; ItemMode/Select/Type ride the base Binary bridge
// until their property types override (enum -> Int, Type -> Child sub-node).

// 🛑🛑 THIS LIST IS THE WHOLE OF WHAT SURVIVES. There is no generic walk of an object's properties:
// ibPropertyObject::ReadProperty / WriteProperty only route to attached objects, and every metatype
// names its own by hand. A property added to the class, given a variant, an editor, a dialog and a
// tool — and NOT added here — works perfectly in the session that set it and is gone at the next
// start. Nothing refuses, nothing warns; a read-back in the same session shows it set.
//
// MEASURED 2026-09-23: the link by type and the choice parameters were set, saved, applied, and read
// back EMPTY after the studio was restarted — so every battery over them narrowed nothing and
// cleared nothing, and it looked like the mechanism being broken rather than the value being absent.
// Whenever a property is added above, it is added HERE in the same change.
bool ibValueMetaObjectAttribute::ReadData(const ibDataNode& node)
{
	m_propertyType->SetNodeValue(node.GetProperty(m_propertyType->GetName()));
	m_propertyFillCheck->SetNodeValue(node.GetProperty(m_propertyFillCheck->GetName()));
	m_propertyIndexingMode->SetNodeValue(node.GetProperty(m_propertyIndexingMode->GetName()));
	m_propertyLeading->SetNodeValue(node.GetProperty(m_propertyLeading->GetName()));
	m_propertyItemMode->SetNodeValue(node.GetProperty(m_propertyItemMode->GetName()));
	m_propertySelectMode->SetNodeValue(node.GetProperty(m_propertySelectMode->GetName()));
	m_propertyFormat->SetNodeValue(node.GetProperty(m_propertyFormat->GetName()));
	m_propertyMask->SetNodeValue(node.GetProperty(m_propertyMask->GetName()));
	m_propertyTypeLink->SetNodeValue(node.GetProperty(m_propertyTypeLink->GetName()));
	m_propertyChoiceForm->SetNodeValue(node.GetProperty(m_propertyChoiceForm->GetName()));
	m_propertyChoiceParameterLinks->SetNodeValue(node.GetProperty(m_propertyChoiceParameterLinks->GetName()));
	m_propertyChoiceParameters->SetNodeValue(node.GetProperty(m_propertyChoiceParameters->GetName()));
	return true;
}
bool ibValueMetaObjectAttribute::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyType->GetName(),       m_propertyType->GetNodeValue());
	node.SetProperty(m_propertyFillCheck->GetName(),  m_propertyFillCheck->GetNodeValue());
	node.SetProperty(m_propertyIndexingMode->GetName(),   m_propertyIndexingMode->GetNodeValue());
	node.SetProperty(m_propertyLeading->GetName(),    m_propertyLeading->GetNodeValue());
	node.SetProperty(m_propertyItemMode->GetName(),   m_propertyItemMode->GetNodeValue());
	node.SetProperty(m_propertySelectMode->GetName(), m_propertySelectMode->GetNodeValue());
	node.SetProperty(m_propertyFormat->GetName(),     m_propertyFormat->GetNodeValue());
	node.SetProperty(m_propertyMask->GetName(),       m_propertyMask->GetNodeValue());
	node.SetProperty(m_propertyTypeLink->GetName(),   m_propertyTypeLink->GetNodeValue());
	node.SetProperty(m_propertyChoiceForm->GetName(), m_propertyChoiceForm->GetNodeValue());
	node.SetProperty(m_propertyChoiceParameterLinks->GetName(), m_propertyChoiceParameterLinks->GetNodeValue());
	node.SetProperty(m_propertyChoiceParameters->GetName(), m_propertyChoiceParameters->GetNodeValue());
	return true;
}


// ⭐⭐ A PREDEFINED ATTRIBUTE HAS NOTHING TO SERIALISE — that is what makes it predefined.
//
// The pair below used to write the type, the fill-check and the indexing, and that is INHERITED
// SHAPE, not a decision: a predefined attribute began life as a variety of the ordinary one, whose
// same three values ARE editable and therefore have to be stored. It stopped being that kind of
// attribute; the storage stayed.
//
// Its shape comes from the METATYPE: the constructor states the type, the fill-check and the
// indexing, and every application that opens tomorrow gets the same answers, because the answers
// are in the code. Writing them into the application turned the declaration into a mere INITIAL
// value — the first save froze whatever the platform said that day, and from then on the file won,
// silently, forever.
//
// It cost exactly that. `AccountType` was declared fill-checked; every application saved before
// that declaration existed simply had no `FillCheck` node, `GetValue<bool>` on a missing node is
// `false`, and the read handed that `false` straight over the top of the `true` the constructor had
// just set. An account with no side saved without a word, and no amount of looking at the write path
// could show why: the flag was correct at construction and wrong one load later.
//
// The types that DEPEND on a setting are not stored either, and never needed to be: Parent, Owner,
// Account, AccountCr and the dimension slots are all re-typed from their bindings by
// `SetDefaultMetaType` in the run phase AND at the property change (see catalogMetadata.cpp:298,
// accountingRegisterMetadata.cpp:659, chartOfAccountsMetadata.cpp:324) — which is precisely why
// those calls sit in both places. Nothing else about the attribute is editable: `SetSynonym` is
// inert, and the two owner-driven exceptions (`SetSelectMode`, `SetOwnerSynonym`) are restated by
// the owner on every load for the same reason.
//
// Old applications still carry the nodes; they are simply ignored now.
bool ibValueMetaObjectAttributePredefined::WriteData(ibDataNode& node) const
{
	return true;
}

bool ibValueMetaObjectAttributePredefined::ReadData(const ibDataNode& node)
{
	return true;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectAttribute, "Attribute", g_metaAttributeCLSID);
METADATA_TYPE_REGISTER(ibValueMetaObjectAttributePredefined, "PredefinedAttribute", g_metaPredefinedAttributeCLSID);