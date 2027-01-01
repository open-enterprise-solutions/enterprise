////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : common classes for catalogs, docs etc..  
////////////////////////////////////////////////////////////////////////////

#include "commonObject.h"
#include "backend/metaData.h"   // ibMetaData::RegisterSource — the metaobject registers its source into its OWN application
#include "backend/srcDataObject.h"
#include "backend/system/systemManager.h"
#include "backend/objCtor.h"
#include "backend/session/session.h"
#include "core/serialize/dataBuilder.h"   // node serialization (WriteData / ReadData)
#include "backend/choiceLinkResolver.h"      // what narrows a choice, put on the list before it is shown
#include "backend/system/value/valueArray.h" // a recorder's sets, walked
#include "backend/system/value/valueMap.h"   // AdditionalProperties is a Structure

#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/metaCollection/partial/declaredPresentation.h"   // how a reference reads in the studio
#include "backend/system/valuePredefined.h"   // ibMaterializePredefinedValue - a declared line's cell, made live
#include "backend/metadataSerialization.h"                         // ibDeserializeValue - that cell, read with its application

//***********************************************************************
//*								 metaData                               *
//***********************************************************************

//***********************************************************************
//*					ibSourceDataObject — path walk                       *
//***********************************************************************

// One traversal shared by every source kind. The first id is read off the
// source itself (GetValueByMetaId, which each kind resolves its own way —
// RAM / list / object / record set / manager). Each further id steps into the
// previous reference value by attribute name: the source's metadata resolves the
// id to its name (application-wide, so a nested reference's field is found) and member
// access reads it off the value. Read-only navigation.



//***********************************************************************
//*							ibValueMetaObjectGenericData				    *
//***********************************************************************

#pragma region _form_builder_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectGenericData::GetGenericForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	return CreateAndBuildForm(request, defaultFormType, ownerControl, nullptr);
}
#pragma endregion

// A tool's, a report's — an object that is opened: what narrows a list as it is opened is written into the fields of the object.
ibFormPtr<ibBackendValueForm> ibValueMetaObjectRecordData::GetFormByCommandType(ibInterfaceCommandType /*cmdType*/, const ibFormRequest& request) const
{
	const ibFormPtr<ibBackendValueForm> form = GetObjectForm(request);
	if (form && !request.m_create.m_condition.m_parameters.empty()) {
		ibChoiceHolder holder(form->GetSourceObject());
		ibChoiceLinkResolver::Fill(holder, request.m_create);
	}
	return form;
}

#pragma region _form_creator_h_
ibFormPtr<ibBackendValueForm> ibValueMetaObjectGenericData::CreateObjectForm(const ibValueMetaObjectFormBase* metaForm, const ibFormRequest& request) const
{
	// ⭐⭐ ONE PLACE MAKES A FORM'S SOURCE, and it is asked by the KIND of form — which is what it
	// switched on all along (`metaObject->GetTypeForm()`), so handing it the metaform was handing it a
	// question it then asked itself. Saying the kind outright is what lets the SELECT getters come
	// through here too, instead of each spelling the same `ibCreateHierarchyList(...)` a second time
	// in the same file (Max, 2026-09-23: "you gave it already — you have to change it all the way").
	const ibFormType form_id = metaForm != nullptr ? metaForm->GetTypeForm() : defaultFormType;

	const ibSourcePtr<ibSourceDataObject> source = CreateSourceObject(request.m_create, form_id);   // held across the build

	ibFormRequest formRequest = request;
	formRequest.m_formName = metaForm != nullptr ? metaForm->GetName() : ibString();
	return CreateAndBuildForm(
		formRequest,
		form_id,
		nullptr,
		source
	);
}

ibSourcePtr<ibSourceDataObject> ibValueMetaObjectGenericData::CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const
{
	return nullptr;
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectGenericData::CreateAndBuildForm(const ibFormRequest& request, const ibFormType& form_id, ibBackendControlFrame* ownerControl, ibSourceDataObject* srcObject) const
{
	const ibSourcePtr<ibSourceDataObject> sourceGuard(srcObject);   // held where the form is refused below, too

	ibValueMetaObjectFormBase* creator = nullptr;

	if (!request.m_formName.IsEmpty()) {

		creator = FindFormObjectByFilter(request.m_formName, form_id);

		if (creator == nullptr) {
			ibBackendRuntimeException::Error(_("Form not found '%s'"), request.m_formName);
			return nullptr;
		}
	}

	if (!AccessRight_Show()) {
		ibBackendAccessException::Error(ibString::Format(_("opening '%s'"), GetSynonym()));
		return nullptr;
	}

	return ibValueMetaObjectFormBase::CreateAndBuildForm(
		request,
		creator != nullptr ? creator : GetDefaultFormById(form_id),
		form_id,
		ownerControl, srcObject
	);
}

#pragma endregion
#pragma region _template_builder_h_

ibValue ibValueMetaObjectGenericData::GetTemplate(const ibString& strTemplateName) const
{
	ibValueMetaObjectTemplateBase* creator = nullptr;

	if (!strTemplateName.IsEmpty()) {

		creator = FindTemplateObjectByFilter(strTemplateName);

		if (creator == nullptr) {
			ibBackendRuntimeException::Error(_("Template not found '%s'"), strTemplateName);
			return ibValue();
		}

		// A fresh value of its kind — the provider of the kind makes it (ibTemplateProvider).
		return creator->GetTemplateProvider().GetDataValue(creator->GetTemplateDesc(), creator->GetMetaData());
	}

	ibBackendRuntimeException::Error(_("Template not found!"));
	return ibValue();
}

#pragma endregion

//***********************************************************************
//*                           ibValueMetaObjectRecordData				*
//***********************************************************************

#include "backend/moduleManager/metaObjectCollection.h"   // ibValueMetaObjectCollection - what an object consists of, to a script

namespace {

// What a record and a register consist of, to a script - the number each of their members carries (FillFieldMembers).
enum {
	enDimensions,
	enResources,
	enAttributes,
	enTabularSections,
};

} // namespace

ibValueMetaObjectRecordData::ibValueMetaObjectRecordData() : ibValueMetaObjectGenericData()
{
	m_members.Bind(this, &ibValueMetaObjectRecordData::FillFieldMembers);
}

void ibValueMetaObjectRecordData::FillFieldMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Attributes"), true, false, enAttributes);
	helper.AppendProp(ibT("TabularSections"), true, false, enTabularSections);
}

bool ibValueMetaObjectRecordData::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (m_members.GetPropData(lPropNum, this, &ibValueMetaObjectRecordData::FillFieldMembers)) {
	case enAttributes:
		pvarPropVal = new ibValueMetaObjectCollection(GetAttributeArrayObject(), GetMetaData());
		return true;
	case enTabularSections:
		pvarPropVal = new ibValueMetaObjectCollection(GetGenericTableArrayObject(), GetMetaData());
		return true;
	}
	return ibValueMetaObjectGenericData::GetPropVal(lPropNum, pvarPropVal);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordData::OnLoadMetaObject(ibMetaData* metaData)
{
	return ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordData::OnSaveMetaObject(int flags)
{
	return ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordData::OnDeleteMetaObject()
{
	return ibValueMetaObject::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordData::OnBeforeRunMetaObject(int flags)
{
	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordData::OnAfterCloseMetaObject()
{
	return ibValueMetaObject::OnAfterCloseMetaObject();
}

namespace {

// THE ORDER EVERY METATYPE FALLS BACK ON — its rows' own IDENTITY. Both sides belong to one metatype by
// the time it is asked (the reference checks), so the guid alone tells them apart, and two equal guids
// ARE the same row. But two documents may be of two types: those stand by the type first, as their stored
// references are sorted (ColumnSortFields).
//
// ⚠ FILE-LOCAL, not a member: it needs nothing but what a data object already hands out, and every
// caller is in this file. A protected helper on the base would have put it in a WIDE header for three
// call sites that never leave here.
int ibCompareByIdentity(const ibValueDataObject* lhs, const ibValueDataObject* rhs)
{
	if (lhs == nullptr || rhs == nullptr)
		return 0;
	if (const ibValueMetaObjectGenericData* const here = lhs->GetMetaObject(), * const there = rhs->GetMetaObject();
		here != there && here != nullptr && there != nullptr && here->GetAppMetaId() != there->GetAppMetaId())
		return here->GetAppMetaId().GetValue() < there->GetAppMetaId().GetValue() ? -1 : 1;
	// THE GUID AS IT LIES — the raw guid of the key each side hands out by reference. When GetGuid built
	// an ibUniqueKey BY VALUE, this asked for four of them per comparison, on the path every sort of read
	// references takes (the payroll sheet's sort before output: 15 s -> 30 s, MEASURED 2026-09-12, Debug).
	const ibGuid& l = lhs->GetGuid().GetGuid();
	const ibGuid& r = rhs->GetGuid().GetGuid();
	if (l < r) return -1;
	if (r < l) return 1;
	return 0;   // the same row
}

// …AND THE ORDER OF A FIELD, settled by identity — the one sentence every family's order is: an enumeration by
// its `Order`, a document by its date, a catalog by what it is presented by. Equal values are not "the same row",
// so the identity step settles them, and it is the only one allowed to end at 0.
//
// ⚠ NO READ HAPPENS HERE. The caller (ibValueReferenceDataObject::CompareValueLS) asks only of references told
// what they say, which hold the fields of their kind's template. A row read and not found holds none: it is a
// class of its own, before the others and among its own by identity — settled by identity against a value instead,
// three rows could order themselves in a circle.
//
// Each side by the field of its own metatype: they are one but for two documents of different kinds.
int ibCompareByAttribute(const ibValueMetaObjectAttributePredefined* attribute, const ibValueDataObject* lhs,
	const ibValueMetaObjectAttributePredefined* attributeThere, const ibValueDataObject* rhs)
{
	if (lhs == nullptr || rhs == nullptr || attribute == nullptr || attributeThere == nullptr)
		return ibCompareByIdentity(lhs, rhs);
	ibValue here, there;
	const bool hasHere = lhs->GetValueByMetaId(attribute->GetAppMetaId(), here);
	const bool hasThere = rhs->GetValueByMetaId(attributeThere->GetAppMetaId(), there);
	if (hasHere != hasThere)
		return hasHere ? 1 : -1;   // the one with nothing to say first
	if (!hasHere)
		return ibCompareByIdentity(lhs, rhs);
	const int byValue = here.CompareValueLS(there);
	return byValue != 0 ? byValue : ibCompareByIdentity(lhs, rhs);
}

} // namespace

//***********************************************************************
//*						ibValueMetaObjectRecordDataExt					*
//***********************************************************************

ibValueMetaObjectRecordDataExt::ibValueMetaObjectRecordDataExt() :
	ibValueMetaObjectRecordData()
{
}

// ⭐⭐ Every creator below holds what it made BEFORE InitializeObject: initializing runs the object's
// module, and the module may take `ThisObject` into a value and let it go again — on a raw pointer at
// refcount 0 that release deleted the object in the middle of its own initialization (issue #154).
// A refused initialization lets the holder go, and the object with it.

ibValuePtr<ibValueRecordDataObjectExt> ibValueMetaObjectRecordDataExt::CreateObjectValue() const
{
	const ibValuePtr<ibValueRecordDataObjectExt> created(CreateObjectExtValue());
	if (created != nullptr && !IsExternalCreate() && !created->InitializeObject())
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectExt> ibValueMetaObjectRecordDataExt::CreateObjectValue(ibValueRecordDataObjectExt* objSrc) const
{
	const ibValuePtr<ibValueRecordDataObjectExt> created(CreateObjectExtValue());
	if (created != nullptr && !IsExternalCreate() && !created->InitializeObject(objSrc))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObject> ibValueMetaObjectRecordDataExt::CreateRecordDataObjectValue() const
{
	return CreateObjectValue();
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordDataExt::OnBeforeRunMetaObject(int flags)
{
	if (IsExternalCreate()) {
		registerExternalObject();
		registerExternalManager();
	}
	else {
		registerObject();
		registerManager();
	}

	return ibValueMetaObjectRecordData::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataExt::OnAfterCloseMetaObject()
{
	// MIRROR OF THE RUN BRANCH ABOVE. A ctor is dropped by the identity it was filed under, and
	// the external pair is filed under a different KIND (externalObject/externalManager), so the
	// ordinary ids find nothing — UnRegisterCtor then raises "Object with id '…' is not exist",
	// out of CloseSubtree, and the external data tool never finishes closing.
	// This stayed invisible while the macros keyed on the NAME: the external ctors inherit
	// GetClassName() from their non-external bases, so both spellings resolved to the same entry.
	if (IsExternalCreate()) {
		unregisterExternalObject();
		unregisterExternalManager();
	}
	else {
		unregisterObject();
		unregisterManager();
	}

	return ibValueMetaObjectRecordData::OnAfterCloseMetaObject();
}

//***********************************************************************
//*						ibValueMetaObjectRecordDataRef					*
//***********************************************************************

ibValueMetaObjectRecordDataRef::ibValueMetaObjectRecordDataRef() : ibValueMetaObjectRecordData()
{
	m_referenceMembers.Bind(&ibValueReferenceDataObject::FillMembers, this);
}

ibValueMetaObjectRecordDataRef::~ibValueMetaObjectRecordDataRef()
{
	//wxDELETE((*m_propertyAttributeReference));
}

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

// Node form. Base ibValueMetaObjectRecordData has no data of its own, so the chain
// bottoms out HERE — no base WriteData call (it would hit the $data bridge).

bool ibValueMetaObjectRecordDataRef::ReadData(const ibDataNode& node)
{
	m_propertyQuickChoice->SetNodeValue(node.GetProperty(m_propertyQuickChoice->GetName()));
	m_propertyAttributeReference->SetNodeValue(node.GetProperty(m_propertyAttributeReference->GetName()));
	return true;
}

bool ibValueMetaObjectRecordDataRef::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyQuickChoice->GetName(), m_propertyQuickChoice->GetNodeValue());
	node.SetProperty(m_propertyAttributeReference->GetName(), m_propertyAttributeReference->GetNodeValue());
	return true;
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordDataRef::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordData::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributeReference)->OnCreateMetaObject(metaData, flags);
}

#include "backend/appData.h"
#include "backend/logger/logger.h"
#include "databaseLayer/databaseLayer.h"

bool ibValueMetaObjectRecordDataRef::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeReference)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordData::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordDataRef::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeReference)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordData::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordDataRef::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeReference)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordData::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordDataRef::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeReference)->OnBeforeRunMetaObject(flags))
		return false;

	registerReference();
	registerManager();

	const ibCtorMetaValueType* typeCtor = m_metaData->GetTypeCtor(this, ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
	if (typeCtor != nullptr)
		(*m_propertyAttributeReference)->SetDefaultMetaType(typeCtor->GetClassType());

	return ibValueMetaObjectRecordData::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataRef::OnAfterRunMetaObject(int flags)
{
	if (!ibValueMetaObjectRecordData::OnAfterRunMetaObject(flags))
		return false;
	// Register this record (catalog / document / charts / enum — subtypes chain up here) as
	// an L4 query source: it OWNS its descriptor field m_sourceDescriptor. Register ALWAYS — the factory
	// lives PER-APPLICATION in the metadata (not the old global singleton), so EVERY application, incl. a read-only DB
	// load (onlyLoadFlag), must register its OWN sources into its OWN factory or its forms can't resolve them.
	// (NOTHING IS REGISTERED HERE. "A reference" is a base to mix into, not a readable source — the
	//  KINDS below have the queryables: an enumeration, a hierarchy, a recorder. Each registers its
	//  own in its own OnAfterRun, which is also where it can be typed to itself.)
	return true;
}

bool ibValueMetaObjectRecordDataRef::OnBeforeCloseMetaObject()   // un-resolve — mirror of OnRun's registration
{
	return ibValueMetaObjectRecordData::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRecordDataRef::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeReference)->OnAfterCloseMetaObject())
		return false;

	if (m_propertyAttributeReference != nullptr)
		(*m_propertyAttributeReference)->SetDefaultMetaType(ibValueTypes::TYPE_EMPTY);

	unregisterReference();
	unregisterManager();

	return ibValueMetaObjectRecordData::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                             form events                             *
//***********************************************************************

//process choice 
bool ibValueMetaObjectRecordDataRef::ProcessChoice(ibBackendControlFrame* ownerValue, const ibFormRequest& request) const
{
	// ⭐⭐ THE REQUEST GOES TO THE MAKING, and opening stays what it always was. Getting the form is
	// where its SOURCE OBJECT is created, and a list reads its settings exactly once — when it is
	// built. Handing a narrowing to a form that already exists rewrites a description the composer
	// was made from and that nothing reads again (Max, 2026-09-23: "pass these parameters as you
	// create the form in memory, and the opening stays as it is, empty").
	//
	// Nobody keeps it either: it is an argument on the way in, and what it asks for has happened by
	// the time the call returns.
	//
	// A flat list has one select form, so the mode says nothing here — what may be picked is a question
	// its hierarchical sibling below answers, because only there is there more than one kind of row.
	const ibFormPtr<ibBackendValueForm> selectChoiceForm = GetSelectForm(request, ownerValue);
	if (!selectChoiceForm)
		return false;

	selectChoiceForm->ShowForm();
	return true;
}

ibValueReferenceDataObject* ibValueMetaObjectRecordDataRef::FindObjectValue(const ibGuid& objGuid) const
{
	if (!objGuid.isValid())
		return nullptr;
	return ibValueReferenceDataObject::Create(this, objGuid);
}

// A VALUE SAYS WHAT ITS KIND'S TEMPLATE SAYS — its fields asked of the value in hand. A field it cannot
// answer for is `false`: nothing to show, which is not the same as showing nothing.
//
// ⭐ ONE VALUE FOR THE FIELDS, THEIR TEXTS GLUED INTO ONE STRING. Each field is written into the same value
// in turn — a string written onto a string keeps its buffer (ibValue::Copy) — and its text is taken from
// there as it lies (GetString(scratch)): only a field that is not text yet, a number or a date, is made
// into the scratch. Each text is laid down before the next field is written over it.
bool ibValueMetaObjectRecordDataRef::GenerateDataDesc(const ibValueDataObject* objValue, ibString& out) const
{
	if (objValue == nullptr)
		return false;
	ibDataDescParameter parameter;
	if (!GenerateDataDesc(parameter) || parameter.m_first == nullptr)
		return false;
	ibValue field;
	if (!objValue->GetValueByMetaId(parameter.m_first->GetAppMetaId(), field))
		return false;
	const ibString& first = field.GetString();
	out = parameter.m_prefix;
	out.reserve(parameter.m_prefix.length() + first.Len() + parameter.m_separator.length());
	out.append(first.c_str(), first.Len());
	if (parameter.m_second == nullptr)
		return true;
	if (!objValue->GetValueByMetaId(parameter.m_second->GetAppMetaId(), field)) {
		out.clear();
		return false;
	}
	const ibString& second = field.GetString();
	out.append(parameter.m_separator).append(second.c_str(), second.Len());
	return true;
}

ibValue ibValueMetaObjectRecordDataRef::GenerateIdentifier(const ibNumber& counter, const ibString& prefix) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetAttributeForCode();
	if (attribute == nullptr)
		return ibValue();

	if (attribute->ContainType(ibValueTypes::TYPE_NUMBER))
		return counter;

	if (attribute->ContainType(ibValueTypes::TYPE_STRING)) {
		// "<prefix><zero-padded number>" — width derived from the attribute's length.
		// Defensive else: if length was shrunk in the studio below
		// what the prefix already takes, drop the prefix and pad the
		// number to prefix-width so the output keeps a stable size.
		// Uses ibNumber::Format directly — no int64 cap, big counters OK.
		const size_t prefLen = prefix.length();
		const size_t totLen  = (size_t)attribute->GetTypeDesc().GetLength();
		ibNumber::Format fmt;
		fmt.minIntDigits = (int)((prefLen < totLen) ? totLen - prefLen : prefLen);
		return (prefLen < totLen ? prefix : ibString()) + counter.ToString(fmt);
	}

	ibASSERT_MSG(false, "m_metaAttribute->GetClsidList() != ibValueTypes::TYPE_NUMBER"
		"|| m_metaAttribute->GetClsidList() != ibValueTypes::TYPE_STRING");

	return ibEmptyValue;
}

//***********************************************************************
//*						ibValueMetaObjectRecordDataEnumRef					*
//***********************************************************************

///////////////////////////////////////////////////////////////////////////////////////////////

ibValueMetaObjectRecordDataEnumRef::ibValueMetaObjectRecordDataEnumRef() : ibValueMetaObjectRecordDataRef()
{
	m_members.Bind(this, &ibValueMetaObjectRecordDataEnumRef::FillValueMembers);
}

ibValueMetaObjectRecordDataEnumRef::~ibValueMetaObjectRecordDataEnumRef()
{
	//wxDELETE((*m_propertyAttributeOrder));
}

void ibValueMetaObjectRecordDataEnumRef::FillValueMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Values"), true, false, 0);
}

bool ibValueMetaObjectRecordDataEnumRef::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueMetaObjectRecordDataEnumRef::FillValueMembers) == ibNOT_FOUND)
		return ibValueMetaObjectRecordDataRef::GetPropVal(lPropNum, pvarPropVal);
	pvarPropVal = new ibValueMetaObjectCollection(GetEnumObjectArray(), GetMetaData());
	return true;
}

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectRecordDataEnumRef::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeOrder->GetName(), m_propertyAttributeOrder->GetNodeValue());
	return ibValueMetaObjectRecordDataRef::WriteData(node);
}

bool ibValueMetaObjectRecordDataEnumRef::ReadData(const ibDataNode& node)
{
	m_propertyAttributeOrder->SetNodeValue(node.GetProperty(m_propertyAttributeOrder->GetName()));
	return ibValueMetaObjectRecordDataRef::ReadData(node);
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordDataEnumRef::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributeOrder)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectRecordDataEnumRef::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeOrder)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordDataEnumRef::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeOrder)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordDataEnumRef::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeOrder)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordDataEnumRef::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeOrder)->OnBeforeRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataRef::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataEnumRef::OnAfterRunMetaObject(int flags)
{
	// THE KIND REGISTERS ITS OWN SOURCE. An enumeration reads through a queryable typed to this kind,
	// and registering it here is what makes a query resolve `Enum.<name>` through that one and no other.
	m_metaData->RegisterSource(&m_queryable);
	return ibValueMetaObjectRecordDataRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataEnumRef::OnBeforeCloseMetaObject()
{
	m_metaData->UnregisterSource(&m_queryable);
	return ibValueMetaObjectRecordDataRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRecordDataEnumRef::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeOrder)->OnAfterCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataRef::OnAfterCloseMetaObject();
}

// ⭐ AN ENUMERATION MEMBER IS DECLARED, NOT STORED — in the studio it reads as it is written,
// `EnumRef.Kinds.Retail`, and at run time as the synonym a person put on it. A guid that names no
// member is `false`: there is nothing to read, which is not the same as reading as nothing.
bool ibValueMetaObjectRecordDataEnumRef::GenerateDataDesc(const ibValueDataObject* objValue,
	ibString& out) const
{
	if (objValue == nullptr)
		return false;

	const bool studio = appData->StudioMode();
	if (studio) {
		const ibString empty = ibDeclaredEmptyRef(this, objValue->GetGuid());
		if (!empty.IsEmpty()) {
			out = empty;
			return true;
		}
	}

	for (auto obj : GetEnumObjectArray()) {
		if (obj != nullptr && objValue->GetGuid() == obj->GetGuid()) {
			out = studio
				? ibDeclaredTypeName(this) + ibT(".") + obj->GetName()
				: obj->GetSynonym();
			return true;
		}
	}
	return false;
}

// …SAID BY NO FIELD, and the members it says are the ones written, in that order — a value of it is found among these
// (ibValueReferenceDataObject::FindValue). Its table holds the same rows, written from this list when the application
// is applied (ContributeTables), and in the studio it holds the application last applied: a member just added was
// found by no name until then (the #773 run, 2026-12-15).
bool ibValueMetaObjectRecordDataEnumRef::GenerateDataDesc(ibDataDescParameter& out) const
{
	for (const auto obj : GetEnumObjectArray()) {
		if (obj != nullptr)
			out.m_declared.push_back(obj->GetGuid());
	}
	return false;
}

// …AND ITS ORDER, WHICH IS THE ONE THE AUTHOR DECLARED. Read off the predefined `Order` attribute — the
// very field the enumeration's own list is built with (`ibCreateList(GetQueryable(), GetDataOrder())`) and
// its query source orders by (ibEnumQueryable::GetSortParts) — so a sorted column, a grouping and that list
// all agree without anyone restating the sequence.
int ibValueMetaObjectRecordDataEnumRef::CompareDataValues(const ibValueDataObject* lhs,
	const ibValueDataObject* rhs) const
{
	return ibCompareByAttribute(GetDataOrder(), lhs, GetDataOrder(), rhs);
}


//***********************************************************************
//*						ibValueMetaObjectRecordDataMutableRef					*
//***********************************************************************

ibValueMetaObjectRecordDataMutableRef::ibValueMetaObjectRecordDataMutableRef() : ibValueMetaObjectRecordDataRef()
{
}

ibValueMetaObjectRecordDataMutableRef::~ibValueMetaObjectRecordDataMutableRef()
{
	//wxDELETE((*m_propertyAttributeDataVersion);
	//wxDELETE((*m_propertyAttributeDeletionMark));
}

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

bool ibValueMetaObjectRecordDataMutableRef::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeDataVersion->GetName(), m_propertyAttributeDataVersion->GetNodeValue());
	node.SetProperty(m_propertyAttributeDeletionMark->GetName(), m_propertyAttributeDeletionMark->GetNodeValue());
	if (!ibValueMetaObjectRecordDataRef::WriteData(node))
		return false;
	node.SetProperty(m_propertyGeneration->GetName(), m_propertyGeneration->GetNodeValue());
	return true;
}

bool ibValueMetaObjectRecordDataMutableRef::ReadData(const ibDataNode& node)
{
	m_propertyAttributeDataVersion->SetNodeValue(node.GetProperty(m_propertyAttributeDataVersion->GetName()));
	m_propertyAttributeDeletionMark->SetNodeValue(node.GetProperty(m_propertyAttributeDeletionMark->GetName()));
	if (!ibValueMetaObjectRecordDataRef::ReadData(node))
		return false;
	m_propertyGeneration->SetNodeValue(node.GetProperty(m_propertyGeneration->GetName()));
	return true;
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordDataMutableRef::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributeDataVersion)->OnCreateMetaObject(metaData, flags)
		&& (*m_propertyAttributeDeletionMark)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectRecordDataMutableRef::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeDataVersion)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordDataMutableRef::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeDataVersion)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordDataMutableRef::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeDataVersion)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordDataMutableRef::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeDataVersion)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnBeforeRunMetaObject(flags))
		return false;

	registerObject();
	return ibValueMetaObjectRecordDataRef::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataMutableRef::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeDataVersion)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnAfterRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataMutableRef::OnBeforeCloseMetaObject()
{
	if (!(*m_propertyAttributeDataVersion)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnBeforeCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRecordDataMutableRef::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeDataVersion)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeDeletionMark)->OnAfterCloseMetaObject())
		return false;

	unregisterObject();
	return ibValueMetaObjectRecordDataRef::OnAfterCloseMetaObject();
}

//***************************************************************************
//*        ibValueMetaObjectRecordDataRecorderRef — records movements        *
//***************************************************************************

ibValueMetaObjectRecordDataRecorderRef::ibValueMetaObjectRecordDataRecorderRef()
	: ibValueMetaObjectRecordDataMutableRef() {}

ibValueMetaObjectRecordDataRecorderRef::~ibValueMetaObjectRecordDataRecorderRef() {}

bool ibValueMetaObjectRecordDataRecorderRef::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeNumber->GetName(), m_propertyAttributeNumber->GetNodeValue());
	node.SetProperty(m_propertyAttributeDate->GetName(), m_propertyAttributeDate->GetNodeValue());
	// …AND THE MOMENT, so its id survives the file. An id assigned at creation and never written
	// would be a different number in every session, and a number is what a query field is named by.
	node.SetProperty(m_propertyAttributePointInTime->GetName(), m_propertyAttributePointInTime->GetNodeValue());
	node.SetProperty(m_propertyRegisterRecord->GetName(), m_propertyRegisterRecord->GetNodeValue());
	// ⭐⭐ BOTH LISTS, OR THE SECOND ONE IS EDITED AND FORGOTTEN. The sequences a document registers in
	// are a list of its own beside the registers it posts movements to, and a list that is not written
	// here comes back EMPTY on the next load — with three consequences that each look like something
	// else: `Sequences.<Name>` is not found in the posting handler ("Aggregate object field not
	// found"), the differ compares an empty stored list with the edited one and reports the SAME
	// pending change after every apply, and the DDL that change implies — the recorder's reference
	// pair — is emitted again over a table that already has it, which Firebird refuses for good
	// ("violation of PRIMARY or UNIQUE KEY … FLD…_RTREF"). Measured 2026-09-18, in that order.
	node.SetProperty(m_propertySequenceRecord->GetName(), m_propertySequenceRecord->GetNodeValue());
	node.SetProperty(m_propertyRegisterRecordsDeletion->GetName(), m_propertyRegisterRecordsDeletion->GetNodeValue());
	return ibValueMetaObjectRecordDataMutableRef::WriteData(node);
}

bool ibValueMetaObjectRecordDataRecorderRef::ReadData(const ibDataNode& node)
{
	m_propertyAttributeNumber->SetNodeValue(node.GetProperty(m_propertyAttributeNumber->GetName()));
	m_propertyAttributeDate->SetNodeValue(node.GetProperty(m_propertyAttributeDate->GetName()));
	m_propertyAttributePointInTime->SetNodeValue(node.GetProperty(m_propertyAttributePointInTime->GetName()));
	m_propertyRegisterRecord->SetNodeValue(node.GetProperty(m_propertyRegisterRecord->GetName()));
	// …and the sequences, read back beside them. Absent from an application saved before sequences
	// existed, which reads as the empty list — a document that registers nowhere, which is right.
	m_propertySequenceRecord->SetNodeValue(node.GetProperty(m_propertySequenceRecord->GetName()));
	// Absent from an application saved before it existed: the default stays — the movements are cleared, as they were.
	m_propertyRegisterRecordsDeletion->SetNodeValue(node.GetProperty(m_propertyRegisterRecordsDeletion->GetName()));
	return ibValueMetaObjectRecordDataMutableRef::ReadData(node);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataMutableRef::OnCreateMetaObject(metaData, flags))
		return false;

	// ⭐ THE MOMENT REGISTERS TOO — it is virtual, not anonymous. It never joins the predefined LIST
	// (what it is built from is already stored), and that is about STORAGE; registration is about
	// IDENTITY. Skipped once, the attribute carried metaId 0 and answered `fld0` when anything asked
	// for its field name — a name no table has (2026-08-22).
	return (*m_propertyAttributeNumber)->OnCreateMetaObject(metaData, flags)
		&& (*m_propertyAttributeDate)->OnCreateMetaObject(metaData, flags)
		&& (*m_propertyAttributePointInTime)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeNumber)->OnLoadMetaObject(metaData))
		return false;
	if (!(*m_propertyAttributeDate)->OnLoadMetaObject(metaData))
		return false;
	// The moment's id has to come back with the rest, or it would be a different field name in every
	// session — and a name is what a query writes down.
	if (!(*m_propertyAttributePointInTime)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributeNumber)->OnSaveMetaObject(flags))
		return false;
	if (!(*m_propertyAttributeDate)->OnSaveMetaObject(flags))
		return false;
	if (!(*m_propertyAttributePointInTime)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeNumber)->OnDeleteMetaObject())
		return false;
	if (!(*m_propertyAttributeDate)->OnDeleteMetaObject())
		return false;
	if (!(*m_propertyAttributePointInTime)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordDataRecorderRef::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeNumber)->OnBeforeRunMetaObject(flags))
		return false;
	if (!(*m_propertyAttributeDate)->OnBeforeRunMetaObject(flags))
		return false;
	if (!(*m_propertyAttributePointInTime)->OnBeforeRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnAfterRunMetaObject(int flags)
{
	// THE KIND REGISTERS ITS OWN SOURCE — and here it matters most: this descriptor's queryable is the
	// one that vends the MOMENT, so registering any other would leave that column vended and invisible.
	m_metaData->RegisterSource(&m_queryable);

	if (!(*m_propertyAttributeNumber)->OnAfterRunMetaObject(flags))
		return false;
	if (!(*m_propertyAttributeDate)->OnAfterRunMetaObject(flags))
		return false;
	if (!(*m_propertyAttributePointInTime)->OnAfterRunMetaObject(flags))
		return false;

	// ⭐ AND EVERY REGISTER THIS ONE RECORDS INTO LEARNS THAT IT DOES. The register's Recorder
	// attribute accepts whatever writes movements into it, so each register named in the record
	// description takes this metatype's reference into that attribute's type — which is what makes
	// `Recorder = <this document>` expressible at all. Undone symmetrically on close, below.
	// …AND THE SEQUENCES IT REGISTERS IN LEARN THE SAME WAY. They are a list of their own, and their
	// Recorder is the same attribute answering the same question — so both lists are walked here, or
	// a sequence would be declared and still refuse to be saved: "no recorder", because nothing had
	// told it who registers in it (2026-09-18).
	const ibMetaDescription& movements = GetRecordDescription(ibRecorderWrites::Movements);
	for (unsigned int idx = 0; idx < movements.GetTypeCount(); idx++) {
		const ibValueMetaObjectRegisterData* registerData = m_metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(movements.GetByIdx(idx));
		if (registerData != nullptr) {
			ibValueMetaObjectAttributePredefined* infoRecorder = registerData->GetRegisterRecorder();
			ibASSERT(infoRecorder);
			infoRecorder->GetTypeDesc().AppendMetaType((*m_propertyAttributeReference)->GetTypeDesc());
		}
	}

	const ibMetaDescription& sequences = GetRecordDescription(ibRecorderWrites::Sequences);
	for (unsigned int idx = 0; idx < sequences.GetTypeCount(); idx++) {
		const ibValueMetaObjectRegisterData* registerData = m_metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(sequences.GetByIdx(idx));
		if (registerData != nullptr) {
			ibValueMetaObjectAttributePredefined* infoRecorder = registerData->GetRegisterRecorder();
			ibASSERT(infoRecorder);
			infoRecorder->GetTypeDesc().AppendMetaType((*m_propertyAttributeReference)->GetTypeDesc());
		}
	}

	return ibValueMetaObjectRecordDataMutableRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataRecorderRef::OnBeforeCloseMetaObject()
{
	m_metaData->UnregisterSource(&m_queryable);

	if (!(*m_propertyAttributeNumber)->OnBeforeCloseMetaObject())
		return false;
	if (!(*m_propertyAttributeDate)->OnBeforeCloseMetaObject())
		return false;
	if (!(*m_propertyAttributePointInTime)->OnBeforeCloseMetaObject())
		return false;

	// …and the registers — and the sequences — stop accepting it: the mirror of the append above,
	// over both lists.
	const ibMetaDescription& movements = GetRecordDescription(ibRecorderWrites::Movements);
	for (unsigned int idx = 0; idx < movements.GetTypeCount(); idx++) {
		const ibValueMetaObjectRegisterData* registerData = m_metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(movements.GetByIdx(idx));
		if (registerData != nullptr) {
			ibValueMetaObjectAttributePredefined* infoRecorder = registerData->GetRegisterRecorder();
			ibASSERT(infoRecorder);
			infoRecorder->GetTypeDesc().ClearMetaType((*m_propertyAttributeReference)->GetTypeDesc());
		}
	}

	const ibMetaDescription& sequences = GetRecordDescription(ibRecorderWrites::Sequences);
	for (unsigned int idx = 0; idx < sequences.GetTypeCount(); idx++) {
		const ibValueMetaObjectRegisterData* registerData = m_metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(sequences.GetByIdx(idx));
		if (registerData != nullptr) {
			ibValueMetaObjectAttributePredefined* infoRecorder = registerData->GetRegisterRecorder();
			ibASSERT(infoRecorder);
			infoRecorder->GetTypeDesc().ClearMetaType((*m_propertyAttributeReference)->GetTypeDesc());
		}
	}

	return ibValueMetaObjectRecordDataMutableRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRecordDataRecorderRef::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeNumber)->OnAfterCloseMetaObject())
		return false;
	if (!(*m_propertyAttributeDate)->OnAfterCloseMetaObject())
		return false;
	if (!(*m_propertyAttributePointInTime)->OnAfterCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnAfterCloseMetaObject();
}

// A RECORDED FACT READS AS ITS NUMBER AND ITS MOMENT — the pair this class owns.
//
// ⭐ A DOCUMENT DECLARES NO VALUES: its only declared reference is the EMPTY one, which is still a
// legitimate thing to write in a setting ("documents open too — a document just has only the
// reference"). Anything else names a row, and a row reads as number + date.
bool ibValueMetaObjectRecordDataRecorderRef::GenerateDataDesc(const ibValueDataObject* objValue,
	ibString& out) const
{
	if (objValue == nullptr)
		return false;

	if (appData->StudioMode()) {
		const ibString empty = ibDeclaredEmptyRef(this, objValue->GetGuid());
		if (!empty.IsEmpty()) {
			out = empty;
			return true;
		}
	}

	return ibValueMetaObjectRecordDataMutableRef::GenerateDataDesc(objValue, out);   // by its template
}

// …and two records in memory by their moment — the date, then the identity: the order a document's list takes
// (ibRecorderQueryable::GetSortParts). The date is a field of its template, so a told record holds it.
int ibValueMetaObjectRecordDataRecorderRef::CompareDataValues(const ibValueDataObject* lhs,
	const ibValueDataObject* rhs) const
{
	// The other may be a document of another kind, with a date of its own.
	const ibValueMetaObjectRecordDataRecorderRef* there = this;
	if (const ibValueMetaObjectGenericData* const kind = rhs != nullptr ? rhs->GetMetaObject() : nullptr; kind != nullptr && kind != this)
		if (!kind->ConvertToValue(there))
			there = nullptr;
	return ibCompareByAttribute(GetDocumentDate(), lhs, there != nullptr ? there->GetDocumentDate() : nullptr, rhs);
}


///////////////////////////////////////////////////////////////////////////////

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectRecordDataMutableRef::CreateObjectValue() const
{
	const ibValuePtr<ibValueRecordDataObjectRef> created(CreateObjectRefValue());
	if (created != nullptr && !created->InitializeObject())
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectRecordDataMutableRef::CreateObjectValue(const ibGuid& guid, bool newObject) const
{
	const ibValuePtr<ibValueRecordDataObjectRef> created(CreateObjectRefValue(guid));
	if (created != nullptr && newObject)
		created->m_newObject = true;   // initialised as new (PrepareEmptyObject, not ReadData) and inserted by its Write
	if (created != nullptr && !created->InitializeObject())
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectRecordDataMutableRef::CreateObjectValue(ibValueRecordDataObjectRef* objSrc, bool generate) const
{
	if (objSrc == nullptr)
		return nullptr;
	const ibValuePtr<ibValueRecordDataObjectRef> created(CreateObjectRefValue());
	if (created != nullptr && !created->InitializeObject(objSrc, generate))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectRecordDataMutableRef::CopyObjectValue(const ibGuid& srcGuid) const
{
	const ibValuePtr<ibValueRecordDataObjectRef> created(CreateObjectRefValue());
	if (created != nullptr && !created->InitializeObject(srcGuid))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObject> ibValueMetaObjectRecordDataMutableRef::CreateRecordDataObjectValue() const
{
	return CreateObjectValue();
}

//***********************************************************************
//*						ibValueMetaObjectRecordDataHierarchyMutableRef	*
//***********************************************************************

ibValueMetaObjectRecordDataHierarchyMutableRef::ibValueMetaObjectRecordDataHierarchyMutableRef()
	: ibValueMetaObjectRecordDataMutableRef()
{
}

ibValueMetaObjectRecordDataHierarchyMutableRef::~ibValueMetaObjectRecordDataHierarchyMutableRef()
{
	//wxDELETE(m_propertyAttributeCode);
	//wxDELETE(m_propertyAttributeDescription);
	//wxDELETE(m_propertyAttributeParent);
	//wxDELETE(m_propertyAttributeIsFolder);
}

// HOW A ROW OF THIS FAMILY READS — see the declaration for why it lives here and not three times over.
bool ibValueMetaObjectRecordDataHierarchyMutableRef::GenerateDataDesc(const ibValueDataObject* objValue,
	ibString& out) const
{
	if (objValue == nullptr)
		return false;

	// ⭐⭐ IN THE STUDIO A REFERENCE IS A DECLARATION — there is no row to describe, and what it says is
	// what the application declares: the empty reference, or one of the predefined values, written as
	// `CatalogRef.Goods.Chair`.
	if (appData->StudioMode()) {
		const ibString empty = ibDeclaredEmptyRef(this, objValue->GetGuid());
		if (!empty.IsEmpty()) {
			out = empty;
			return true;
		}
		for (const ibPredefinedItemDescription& item : GetPredefinedValueArray())
			if (item.m_guid == objValue->GetGuid()) {
				out = ibDeclaredTypeName(this) + ibT(".") + item.m_name;
				return true;
			}
	}

	// …and at run time the row's own Description, by its template. TRUE even when it comes back EMPTY: a
	// row whose description nobody filled in HAS a presentation and it is blank. `false` is kept for
	// "there is nothing here to read at all".
	return ibValueMetaObjectRecordDataMutableRef::GenerateDataDesc(objValue, out);
}

// …and two rows of a catalog, a chart of accounts or a chart of characteristic types in memory by what they are
// presented by, then the identity — what a reference reads as, and what a list of the items is ordered by. It is
// the field of the template above, so a told row holds it.
int ibValueMetaObjectRecordDataHierarchyMutableRef::CompareDataValues(const ibValueDataObject* lhs,
	const ibValueDataObject* rhs) const
{
	return ibCompareByAttribute(GetDataPresentationAttribute(), lhs, GetDataPresentationAttribute(), rhs);
}

////////////////////////////////////////////////////////////////////////////////////////////////

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectRecordDataHierarchyMutableRef::CreateObjectValue(ibObjectMode mode) const
{
	const ibValuePtr<ibValueRecordDataObjectHierarchyRef> created(CreateObjectRefValue(mode));
	if (created != nullptr && !created->InitializeObject())
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectRecordDataHierarchyMutableRef::CreateObjectValue(ibObjectMode mode, const ibGuid& guid, bool newObject) const
{
	const ibValuePtr<ibValueRecordDataObjectHierarchyRef> created(CreateObjectRefValue(mode, guid));
	if (created != nullptr && newObject)
		created->m_newObject = true;   // as the record base's
	if (created != nullptr && !created->InitializeObject())
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectRecordDataHierarchyMutableRef::CreateObjectValue(ibObjectMode mode, ibValueRecordDataObjectRef* objSrc, bool generate) const
{
	const ibValuePtr<ibValueRecordDataObjectHierarchyRef> created(CreateObjectRefValue(mode));
	if (created != nullptr && !created->InitializeObject(objSrc, generate))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordDataObjectHierarchyRef> ibValueMetaObjectRecordDataHierarchyMutableRef::CopyObjectValue(ibObjectMode mode, const ibGuid& srcGuid) const
{
	const ibValuePtr<ibValueRecordDataObjectHierarchyRef> created(CreateObjectRefValue(mode));
	if (created != nullptr && !created->InitializeObject(srcGuid))
		return nullptr;
	return created;
}

// The predefined items — declared, checked, written and read — are commonObjectPredefined.cpp's.

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectRecordDataMutableRef::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributePredefined)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeCode)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeDescription)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeParent)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeIsFolder)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributePredefined)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeCode)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeDescription)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeParent)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyAttributePredefined)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeCode)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDescription)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeParent)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributePredefined)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeCode)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeDescription)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeParent)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnDeleteMetaObject();
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributePredefined)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeCode)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDescription)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeParent)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnBeforeRunMetaObject(flags))
		return false;

	if (!ibValueMetaObjectRecordDataMutableRef::OnBeforeRunMetaObject(flags))
		return false;

	return true;
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterRunMetaObject(int flags)
{
	// THE KIND REGISTERS ITS OWN SOURCE — a hierarchy reads through the queryable typed to it, and a
	// catalogue / chart / job resolves through that one because it IS a hierarchy.
	m_metaData->RegisterSource(&m_queryable);

	if (!(*m_propertyAttributePredefined)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeCode)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeDescription)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeParent)->OnAfterRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnAfterRunMetaObject(flags))
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnBeforeCloseMetaObject()
{
	m_metaData->UnregisterSource(&m_queryable);

	if (!(*m_propertyAttributePredefined)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeCode)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeDescription)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeParent)->OnBeforeCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnBeforeCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRecordDataHierarchyMutableRef::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributePredefined)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeCode)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeDescription)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeParent)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeIsFolder)->OnAfterCloseMetaObject())
		return false;

	return ibValueMetaObjectRecordDataMutableRef::OnAfterCloseMetaObject();
}

//////////////////////////////////////////////////////////////////////

bool ibValueMetaObjectRecordDataHierarchyMutableRef::ProcessChoice(ibBackendControlFrame* ownerValue, const ibFormRequest& request) const
{
	const ibSelectMode selMode = request.m_create.m_selectMode;

	if (ownerValue == nullptr)
		return false;

	ibFormPtr<ibBackendValueForm> selectChoiceForm;

	// The `selectChoiceForm == nullptr` guards are gone: the variable is initialised to
	// nullptr on the line above and nothing touches it in between, so both were always true.
	// They also made the first condition read as "(null AND items) OR foldersAndItems"
	// (&& binds tighter), which is what GCC flagged. Behaviour is unchanged — the branch
	// was, and is, chosen purely by selMode.
	//
	// The same as its flat sibling: whichever of the two forms is made, it is MADE with the request,
	// and its list is born narrowed.
	if (selMode == ibSelectMode::ibSelectMode_Items || selMode == ibSelectMode::ibSelectMode_FoldersAndItems) {
		selectChoiceForm = GetSelectForm(request, ownerValue);
	}
	else if (selMode == ibSelectMode::ibSelectMode_Folders) {
		selectChoiceForm = GetFolderSelectForm(request, ownerValue);
	}

	if (!selectChoiceForm)
		return false;

	selectChoiceForm->ShowForm();
	return true;
}

//////////////////////////////////////////////////////////////////////

ibValuePtr<ibValueRecordDataObjectRef> ibValueMetaObjectRecordDataHierarchyMutableRef::CreateObjectRefValue(const ibGuid& objGuid) const
{
	return CreateObjectRefValue(ibObjectMode::OBJECT_ITEM, objGuid);
}

//***********************************************************************
//*                      ibValueMetaObjectRegisterData						*
//***********************************************************************

ibValueMetaObjectRegisterData::ibValueMetaObjectRegisterData() : ibValueMetaObjectGenericData()
{
	m_members.Bind(this, &ibValueMetaObjectRegisterData::FillFieldMembers);
}

ibValueMetaObjectRegisterData::~ibValueMetaObjectRegisterData()
{
	//wxDELETE((*m_propertyAttributeLineActive));
	//wxDELETE((*m_propertyAttributePeriod));
	//wxDELETE((*m_propertyAttributeRecorder));
	//wxDELETE((*m_propertyAttributeLineNumber));
}

void ibValueMetaObjectRegisterData::FillFieldMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Dimensions"), true, false, enDimensions);
	helper.AppendProp(ibT("Resources"), true, false, enResources);
	helper.AppendProp(ibT("Attributes"), true, false, enAttributes);
}

bool ibValueMetaObjectRegisterData::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (m_members.GetPropData(lPropNum, this, &ibValueMetaObjectRegisterData::FillFieldMembers)) {
	case enDimensions:
		pvarPropVal = new ibValueMetaObjectCollection(GetDimensionArrayObject(), GetMetaData());
		return true;
	case enResources:
		pvarPropVal = new ibValueMetaObjectCollection(GetResourceArrayObject(), GetMetaData());
		return true;
	case enAttributes:
		pvarPropVal = new ibValueMetaObjectCollection(GetAttributeArrayObject(), GetMetaData());
		return true;
	}
	return ibValueMetaObjectGenericData::GetPropVal(lPropNum, pvarPropVal);
}

//***************************************************************************
//*                       Save & load metaData                              *
//***************************************************************************

// Base ibValueMetaObjectGenericData has no data of its own — chain bottoms here.
bool ibValueMetaObjectRegisterData::ReadData(const ibDataNode& node)
{
	m_propertyAttributeLineActive->SetNodeValue(node.GetProperty(m_propertyAttributeLineActive->GetName()));
	m_propertyAttributePeriod->SetNodeValue(node.GetProperty(m_propertyAttributePeriod->GetName()));
	m_propertyAttributeRecorder->SetNodeValue(node.GetProperty(m_propertyAttributeRecorder->GetName()));
	m_propertyAttributeLineNumber->SetNodeValue(node.GetProperty(m_propertyAttributeLineNumber->GetName()));
	m_propertyAttributePointInTime->SetNodeValue(node.GetProperty(m_propertyAttributePointInTime->GetName()));
	return true;
}

bool ibValueMetaObjectRegisterData::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyAttributeLineActive->GetName(), m_propertyAttributeLineActive->GetNodeValue());
	node.SetProperty(m_propertyAttributePeriod->GetName(), m_propertyAttributePeriod->GetNodeValue());
	node.SetProperty(m_propertyAttributeRecorder->GetName(), m_propertyAttributeRecorder->GetNodeValue());
	node.SetProperty(m_propertyAttributeLineNumber->GetName(), m_propertyAttributeLineNumber->GetNodeValue());
	node.SetProperty(m_propertyAttributePointInTime->GetName(), m_propertyAttributePointInTime->GetNodeValue());
	return true;
}

//***********************************************************************
//*                           read & save events                        *
//***********************************************************************

bool ibValueMetaObjectRegisterData::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObject::OnCreateMetaObject(metaData, flags))
		return false;

	return (*m_propertyAttributeLineActive)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributePeriod)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeRecorder)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributeLineNumber)->OnCreateMetaObject(metaData, flags) &&
		(*m_propertyAttributePointInTime)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectRegisterData::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyAttributeLineActive)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributePeriod)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeRecorder)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributeLineNumber)->OnLoadMetaObject(metaData))
		return false;

	if (!(*m_propertyAttributePointInTime)->OnLoadMetaObject(metaData))
		return false;

	return ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectRegisterData::OnSaveMetaObject(int flags)
{
	// ⭐⭐ A TABLE NEEDS AT LEAST ONE COLUMN. An independent register with nothing declared has none,
	// so the differ correctly computed "every column of this table is gone" and emitted
	// `ALTER TABLE … DROP <all of them>` — which Firebird answers with "last column in a table
	// cannot be deleted". That refusal aborts the WHOLE apply, so one half-built register blocked
	// every other change in the application, and the message named neither the register nor the
	// reason. Refusing at the door turns a dead end into one sentence naming the object.
	//
	// The question is the table's: any column of the record, the predefined ones (period, recorder,
	// line number) included. A sequence always has its recorder, so no dimensions is just one border.
	//
	// Same door and same shape as the enumeration with no values
	// (`ibValueMetaObjectEnumeration::OnSaveMetaObject`): an empty metaobject is refused where it is
	// SAVED, by the restructure report, so the message lands in the pane under the editor and no
	// exception leaves the application write transaction open.
	if (GetAnyAttributeArrayObject().empty()) {
		RestructureError(_("! Doesn't have any dimension, resource or attribute ") + GetFullName());
		return false;
	}

	// ⭐⭐ SUBORDINATE TO A RECORDER MEANS THERE HAS TO BE ONE.
	//
	// A register that says it is written BY a recorder cannot exist without one: every row it holds
	// is owned by a document, its whole write path is "the document posts, the register records", and
	// the Recorder column's type IS the set of documents that declared they post here. Empty, that
	// set makes the column admit nothing — so the register can be created, applied and reported on,
	// and nothing will ever be able to write a single row into it.
	//
	// Reported, not thrown, and here rather than on the schema declaration: the same reasoning as the
	// chart of accounts' missing binding — the message belongs in the pane under the editor, the save
	// refuses, and no exception leaves the application write transaction open.
	if (HasRecorder() && (*m_propertyAttributeRecorder)->IsEmptyTypeDesc()) {
		// Into the LEDGER — see the note in metaTemplateObject.cpp: one road for a refusal, read by
		// whoever asked. Printed here it also stayed on the screen after a probe that only asked.
		RestructureError(ibString::Format(
			_("%s: no recorder - declare a document that posts into this register, or it can never be written to"), GetName()));
		return false;
	}

	if (!(*m_propertyAttributeLineActive)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributePeriod)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeRecorder)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeLineNumber)->OnSaveMetaObject(flags))
		return false;

	if (!(*m_propertyAttributePointInTime)->OnSaveMetaObject(flags))
		return false;

	return ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectRegisterData::OnDeleteMetaObject()
{
	if (!(*m_propertyAttributeLineActive)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributePeriod)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeRecorder)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributeLineNumber)->OnDeleteMetaObject())
		return false;

	if (!(*m_propertyAttributePointInTime)->OnDeleteMetaObject())
		return false;

	return ibValueMetaObject::OnDeleteMetaObject();
}

bool ibValueMetaObjectRegisterData::OnBeforeRunMetaObject(int flags)
{
	if (!(*m_propertyAttributeLineActive)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributePeriod)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeRecorder)->OnBeforeRunMetaObject(flags))
		return false;

	if (!(*m_propertyAttributeLineNumber)->OnBeforeRunMetaObject(flags))
		return false;

	// An application saved before a record had its moment: numbered as it is run, never as it is read (ibMetaData::GenerateNewId).
	if ((*m_propertyAttributePointInTime)->GetMetaId() == 0)
		(*m_propertyAttributePointInTime)->ResetId();
	if (!(*m_propertyAttributePointInTime)->OnBeforeRunMetaObject(flags))
		return false;

	registerManager();
	registerRecordKey();
	registerRecordSet();
	registerRecordSet_String();

	registerRecordManager();

	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectRegisterData::OnAfterRunMetaObject(int flags)
{
	if (!ibValueMetaObjectGenericData::OnAfterRunMetaObject(flags))
		return false;
	// The register OWNS its main (records) descriptor field. On load it ADDITIONALLY registers
	// its balance / turnover / slice descriptors (separate parameterized descriptors — TODO),
	// and drops them on unload. Register ALWAYS — the factory is PER-APPLICATION (in the metadata), so a
	// read-only DB load (onlyLoadFlag) must still register its OWN sources into its OWN factory.
	m_metaData->RegisterSource(&m_queryable);
	return true;
}

bool ibValueMetaObjectRegisterData::OnBeforeCloseMetaObject()   // un-resolve — mirror of OnRun's RegisterSource
{
	m_metaData->UnregisterSource(&m_queryable);
	return ibValueMetaObjectGenericData::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectRegisterData::OnAfterCloseMetaObject()
{
	if (!(*m_propertyAttributeLineActive)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributePeriod)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeRecorder)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributeLineNumber)->OnAfterCloseMetaObject())
		return false;

	if (!(*m_propertyAttributePointInTime)->OnAfterCloseMetaObject())
		return false;

	unregisterManager();
	unregisterRecordKey();
	unregisterRecordSet();
	unregisterRecordSet_String();

	unregisterRecordManager();

	return ibValueMetaObject::OnAfterCloseMetaObject();
}

//***********************************************************************
//*								ARRAY									*
//***********************************************************************

ibValuePtr<ibValueRecordKeyObject> ibValueMetaObjectRegisterData::CreateRecordKeyObjectValue() const
{
	return ibValuePtr<ibValueRecordKeyObject>(new ibValueRecordKeyObject(this));
}

ibValuePtr<ibValueRecordKeyObject> ibValueMetaObjectRegisterData::CreateRecordKeyObjectValue(const ibRowMetaValues& keyValues) const
{
	return ibValuePtr<ibValueRecordKeyObject>(new ibValueRecordKeyObject(this, keyValues));
}

// Each name to the dimension it names — the period and the recorder among them where the register keeps them
// (GetGenericDimensionArrayObject, the key's own list) — the value made its type; a dimension not named is its
// empty value (the constructor above).
ibValuePtr<ibValueRecordKeyObject> ibValueMetaObjectRegisterData::CreateRecordKeyObjectValue(const ibValue& key) const
{
	ibRowMetaValues keyValues;
	if (key.GetType() != ibValueTypes::TYPE_EMPTY) {
		ibValueStructure* structure = nullptr;
		if (!key.ConvertToValue(structure) || structure == nullptr)
			ibBackendRuntimeException::Error(_("a record key of '%s' is said by a Structure, dimension to value"), GetName());
		const std::vector<ibValueMetaObjectAttributeBase*> dimensions = GetGenericDimensionArrayObject();
		for (long at = 0; at < structure->GetNProps(); ++at) {
			const ibString name = structure->GetPropName(at);
			const auto named = std::find_if(dimensions.begin(), dimensions.end(), [&name](const ibValueMetaObjectAttributeBase* dimension) {
				return dimension != nullptr && !dimension->IsDeleted() && stringUtils::IsSameAs(name, dimension->GetName());
			});
			if (named == dimensions.end()) {
				// The key's own fields, not the register's dimensions: a register written by its recorder is keyed by it.
				ibString held;
				for (const ibValueMetaObjectAttributeBase* dimension : dimensions)
					if (dimension != nullptr && !dimension->IsDeleted())
						held += (held.IsEmpty() ? ibString() : ibString(ibT(", "))) + dimension->GetName();
				ibBackendRuntimeException::Error(_("the key of '%s' holds no '%s'; it is made of: %s"), GetName(), name, held);
			}
			ibValue value;
			structure->GetPropVal(at, value);
			keyValues.insert_or_assign((*named)->GetColumnId(), (*named)->AdjustValue(value));
		}
	}
	return CreateRecordKeyObjectValue(keyValues);
}

// Held before InitializeObject, as the record data objects are (the note above CreateObjectValue).
ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectRegisterData::CreateRecordSetObjectValue(bool needInitialize) const
{
	const ibValuePtr<ibValueRecordSetObject> created(CreateRecordSetObjectRegValue());
	if (created != nullptr && needInitialize && !created->InitializeObject(nullptr, true))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectRegisterData::CreateRecordSetObjectValue(const ibUniqueKeyPair& uniqueKey, bool needInitialize) const
{
	const ibValuePtr<ibValueRecordSetObject> created(CreateRecordSetObjectRegValue(uniqueKey));
	if (created != nullptr && needInitialize && !created->InitializeObject(nullptr, false))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectRegisterData::CreateRecordSetObjectValue(ibValueRecordSetObject* source, bool needInitialize) const
{
	const ibValuePtr<ibValueRecordSetObject> created(CreateRecordSetObjectRegValue());
	if (created != nullptr && needInitialize && !created->InitializeObject(source, true))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordSetObject> ibValueMetaObjectRegisterData::CopyRecordSetObjectValue(const ibUniqueKeyPair& uniqueKey)
{
	const ibValuePtr<ibValueRecordSetObject> created(CreateRecordSetObjectRegValue(uniqueKey));
	if (created != nullptr && !created->InitializeObject(nullptr, true))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordManagerObject> ibValueMetaObjectRegisterData::CreateRecordManagerObjectValue() const
{
	const ibValuePtr<ibValueRecordManagerObject> created(CreateRecordManagerObjectRegValue());
	if (created != nullptr && !created->InitializeObject(nullptr, true))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordManagerObject> ibValueMetaObjectRegisterData::CreateRecordManagerObjectValue(const ibUniqueKeyPair& uniqueKey) const
{
	const ibValuePtr<ibValueRecordManagerObject> created(CreateRecordManagerObjectRegValue(uniqueKey));
	if (created != nullptr && !created->InitializeObject(nullptr, false))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordManagerObject> ibValueMetaObjectRegisterData::CreateRecordManagerObjectValue(ibValueRecordManagerObject* source) const
{
	const ibValuePtr<ibValueRecordManagerObject> created(CreateRecordManagerObjectRegValue());
	if (created != nullptr && !created->InitializeObject(source, true))
		return nullptr;
	return created;
}

ibValuePtr<ibValueRecordManagerObject> ibValueMetaObjectRegisterData::CopyRecordManagerObjectValue(const ibUniqueKeyPair& uniqueKey) const
{
	const ibValuePtr<ibValueRecordManagerObject> created(CreateRecordManagerObjectRegValue());
	if (created != nullptr && !created->InitializeObject(uniqueKey))
		return nullptr;
	return created;
}

//***********************************************************************
//*                        ibValueDataExchange							*
//***********************************************************************

// DataExchange's members, by the number FillMembers gives them.
enum dataExchangeProp
{
	ePropDataExchangeLoad = 0,
};

ibValueDataExchange::ibValueDataExchange() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
{
	m_members.Bind(this, &ibValueDataExchange::FillMembers);
}

bool ibValueDataExchange::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (m_members.GetPropData(lPropNum) != ePropDataExchangeLoad)
		return false;
	m_load = varPropVal.GetBoolean();
	return true;
}

bool ibValueDataExchange::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum) != ePropDataExchangeLoad)
		return false;
	pvarPropVal = m_load;
	return true;
}

void ibValueDataExchange::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Load"), ePropDataExchangeLoad);
}

//***********************************************************************
//*                        ibValueRecordDataObject						*
//***********************************************************************


ibValueRecordDataObject::ibValueRecordDataObject(const ibGuid& objGuid, bool newObject) :
	ibValueModuleDataObject(nullptr, objGuid, newObject)
{
	// Common data surface for every record leaf; leaves add their own methods. Module
	// exports autobind in the ibRuntimeModuleDataObject ctor (as the helper's tail).
	m_members.Bind(this, &ibValueRecordDataObject::FillDataAttributes);
	m_members.Bind(this, &ibValueRecordDataObject::FillDataTables);
}

ibValueRecordDataObject::ibValueRecordDataObject(const ibValueRecordDataObject& source) :
	ibValueModuleDataObject(nullptr, ibGuid::newGuid(GUID_TIME_BASED), true)
{
	m_members.Bind(this, &ibValueRecordDataObject::FillDataAttributes);
	m_members.Bind(this, &ibValueRecordDataObject::FillDataTables);
}

ibValueRecordDataObject::~ibValueRecordDataObject()
{
}

// MY form — the one showing THIS object. Found by SOURCE, not by form key: the key is the
// form's own identity and a caller may set it to anything (an element placed on the start page
// gets a fresh one of its own, so several copies never collide). What never changes is that
// the form's source object is me. Searching by the key only worked while it happened to fall
// back to the source guid — a coincidence, and one that broke the moment a caller supplied a
// key.
ibBackendValueForm* ibValueRecordDataObject::GetForm() const
{
	if (!m_objGuid.isValid())
		return nullptr;

	// ⭐ GETTING A FORM RAISES WHERE THERE ARE NONE, AND THAT IS CORRECT — this asks plainly and does
	// not soften the answer. The refusal belongs to whoever asked for a form; it is not this
	// function's business to decide that the asker did not really mean it
	// (Max, 2026-09-06: *"getting a form should indeed return an exception - that is normal"*).
	return ibBackendValueForm::FindFormBySourceUniqueKey(m_objGuid);
}

//----------------------------------------------------------------------
// Universal form-open trampolines (ShowFormValue / GetFormValue).
// Promoted from the per-leaf duplicates in HierarchyRef, Document,
// DataTool and Report. Per-leaf variation collapses to two
// virtual hooks (GetCurrentObjectFormId + OnFormCreated). See header.
//----------------------------------------------------------------------

void ibValueRecordDataObject::ShowFormValue(const ibFormRequest& request, ibBackendControlFrame* ownerControl)
{
	ibBackendValueForm* const foundedForm = GetForm();
	if (foundedForm && foundedForm->IsShown()) {
		foundedForm->ActivateForm();
		return;
	}

	const ibFormPtr<ibBackendValueForm> valueForm = GetFormValue(request, ownerControl);
	if (valueForm) {
		valueForm->Modify(IsModified());
		valueForm->ShowForm();
	}
}

ibFormPtr<ibBackendValueForm> ibValueRecordDataObject::GetFormValue(const ibFormRequest& request, ibBackendControlFrame* ownerControl)
{
	ibBackendValueForm* const foundedForm = GetForm();
	if (foundedForm != nullptr)
		return ibFormPtr<ibBackendValueForm>(foundedForm);   // the open one — its window holds it

	// An object's window is keyed by the object: one window per object.
	ibFormRequest objectRequest = request;
	objectRequest.m_formGuid = m_objGuid;

	const ibFormPtr<ibBackendValueForm> createdForm = GetMetaObject()->CreateAndBuildForm(
		objectRequest,
		GetCurrentObjectFormId(),
		ownerControl,
		this
	);
	// Ref-flavour leaves used to set CloseOnOwnerClose(false) per-leaf;
	// Ext (DataTool / Report) didn't. The flag is harmless when
	// the form has no owner-close interplay — set unconditionally to
	// keep the universal path simple.
	if (createdForm)
		createdForm->CloseOnOwnerClose(false);
	return createdForm;
}

ibClassId ibValueRecordDataObject::GetClassType() const
{
	return GetMetaObject()->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}

ibString ibValueRecordDataObject::GetClassName() const
{
	return GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}

ibString ibValueRecordDataObject::GetString() const
{
	return GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Object);
}


const ibSourceExplorer* ibValueRecordDataObject::GetSourceExplorer() const
{
	const ibValueMetaObjectRecordData* metaObject = GetMetaObject();

	if (!m_sourceExplorer->Reset(metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), metaObject->GetAppMetaId(), GetClassType(),
		false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is

	for (const auto object : metaObject->GetGenericAttributeArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	for (const auto object : metaObject->GetGenericTableArrayObject())
		object->FillSourceExplorer(*m_sourceExplorer);

	return m_sourceExplorer;
}

#include "backend/metaCollection/partial/tabularSection/tabularSection.h"

bool ibValueRecordDataObject::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	ibValue before;
	const bool held = ibValueDataObject::GetValueByMetaId(id, before);
	ibASSERT(held);
	if (held) {

		const ibValueMetaObjectRecordData* metaObjectValue = GetMetaObject();
		ibASSERT(metaObjectValue);

		// Not found is an answer, not an assertion: the object carries a value for every attribute its
		// metatype declares, and one its owner has switched OFF is not found (FindObjectByFilter asks
		// IsAllowed) — nothing is written into a field that is not in use. A tabular section is no
		// attribute either: it is not assigned, its rows are what is written.
		const ibValueMetaObjectAttributeBase* attribute = metaObjectValue->FindAnyAttributeObjectByFilter(id);
		if (attribute == nullptr)
			return false;
		// ⭐ ADJUSTED THROUGH THE LINK, AND THE HOLDER IS THIS OBJECT. A field typed by a neighbour is
		// narrowed to what that neighbour holds RIGHT NOW — the same narrowing whether the value came
		// from a form, from a script or from a record written on the server (choiceLinkResolver.h).
		ibValue settled;
		if (!ibChoiceLinkResolver::Adjust(ibChoiceHolder(this), attribute->GetTypeLink(), varMetaVal, settled))
			settled = attribute->AdjustValue(varMetaVal);
		if (!ibValueDataObject::SetValueByMetaId(id, settled))
			return false;
		const bool changed = !(before == settled);

		// ⭐⭐ …AND WHAT WAS CHOSEN WITHIN THIS FIELD IS NOW STALE. A contract belongs to the
		// counterparty that was standing here; write another one — or empty this one — and the
		// contract is a contract with somebody the document no longer names. Emptying it is not
		// tidiness, it is the difference between a wrong value and no value.
		//
		// ⭐ HERE, BESIDE `Adjust`, BECAUSE A FIELD IS A FIELD wherever it is written. This lived on
		// two controls and so answered only for a person typing in a form: the same assignment from a
		// posting handler, from a script or from a record set left the stale value in place (measured
		// 2026-09-23 — a battery set the counterparty and the contract stayed).
		//
		// ⭐ SOMEBODY ELSE'S ALONE: a contract that is the new counterparty's own stays, so a document filled
		// contract first and counterparty after keeps both (ibChoiceLinkResolver::ClearLinked).
		//
		// 🛑⭐ ON A CHANGE, NOT ON A WRITE — and the difference is the whole of it. Writing the value
		// that is already there makes nothing stale, so clearing on every write punished the two most
		// ordinary things a person does: CHOOSING THE SAME ELEMENT AGAIN emptied the field beside it
		// (Max, 2026-09-23: "I re-pick the element, the same one, and it is removed altogether"), and
		// a save that re-assigns a row's own values wiped them on the way past.
		if (changed) {
			ibChoiceHolder holder(this);
			ibChoiceLinkResolver::ClearLinked(holder, id);
		}
		return true;
	}
	return false;
}

// THE ASSERT IS THE CONTRACT: every caller of this names a field of THIS object. It is not to be
// silenced or softened — when it fires, somebody asked the wrong object, and the fix belongs there.
// A caller that WALKS a path does not reach here for somebody else's field: the walk steps INTO the
// object that owns it (ibSourceDataObject::WalkColumns), so a table's column is asked of the table.
bool ibValueRecordDataObject::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	const bool held = ibValueDataObject::GetValueByMetaId(id, pvarMetaVal);
	ibASSERT(held);
	return held;
}

// ibSourceDataObject hop gate — reads the id, then filters the pin by the field's LIVE declared type
// (FindAnyAttributeObjectByFilter -> GetTypeDesc): a composite field's UNDEFINED resolves to the pinned twin,
// a field retyped away from the pin does not. Empty type (attribute not found) skips the check.
//
bool ibValueRecordDataObject::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	const ibAppMetaId id(hop.m_id);
	const bool got = GetValueByMetaId(id, out);
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return ibValueReferenceDataObject::CoerceHopType(hop, out, attribute != nullptr ? attribute->GetTypeDesc() : ibTypeDescription(), GetSourceMetaData()) || got;
}

// What a field says — asked of the attribute the write finds it by; one this object has not says nothing.
const ibChoiceTypeLinkDescription& ibValueRecordDataObject::GetTypeLink(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetTypeLink() : ibSourceDataObject::GetTypeLink(id);
}

const ibChoiceParameterLinksDescription& ibValueRecordDataObject::GetChoiceParameterLinks(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceParameterLinks() : ibSourceDataObject::GetChoiceParameterLinks(id);
}

const ibChoiceParametersDescription& ibValueRecordDataObject::GetChoiceParameters(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceParameters() : ibSourceDataObject::GetChoiceParameters(id);
}

const ibTranslateString& ibValueRecordDataObject::GetFormat(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetFormat() : ibSourceDataObject::GetFormat(id);
}

ibString ibValueRecordDataObject::GetMask(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetMask() : ibSourceDataObject::GetMask(id);
}

ibSelectMode ibValueRecordDataObject::GetSelectMode(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetSelectMode() : ibSourceDataObject::GetSelectMode(id);
}

ibAppMetaId ibValueRecordDataObject::GetChoiceForm(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceForm() : ibSourceDataObject::GetChoiceForm(id);
}

ibValue ibValueRecordDataObject::AdjustValue(const ibSourceId& id, const ibValue& value) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->AdjustValue(value) : ibSourceDataObject::AdjustValue(id, value);
}

// The attributes linked to `edited`, in one walk over the list the write finds them in — each judged by
// its own link and parameters. The source's road (ibSourceDataObject::GetLinked) asks by id, and here an
// id is found by a walk of its own: twice per field. Only what the finds find (IsAllowed).
std::vector<ibSourceId> ibValueRecordDataObject::GetLinked(const ibSourceId& edited) const
{
	std::vector<ibSourceId> linked;
	const ibSourceDescription changed(edited);
	for (const ibValueMetaObjectAttributeBase* attribute : GetMetaObject()->GetGenericAttributeArrayObject()) {
		const ibSourceId field = attribute->GetAppMetaId();   // a field's hop: its application's metaId
		if (attribute->IsAllowed() && field != edited
			&& ibChoiceLinkResolver::IsLinked(attribute->GetTypeLink(), attribute->GetChoiceParameterLinks(), changed))
			linked.push_back(field);
	}
	return linked;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

ibValueModel* ibValueRecordDataObject::GetTableByMetaId(const ibAppMetaId& id) const
{
	const ibValue& cTable = GetObjectValue(id); ibValueModel* retTable = nullptr;
	if (cTable.ConvertToValue(retTable))
		return retTable;
	return nullptr;
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

#define thisObject ibT("ThisObject")

void ibValueRecordDataObject::PrepareEmptyObject()
{
	const ibValueMetaObjectRecordData* metaObject = GetMetaObject();
	ibASSERT(metaObject);

	ClearAll();

	//attrbutes can refValue 
	for (const auto object : metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		SetObjectValue(object->GetAppMetaId(), object->CreateValue());
	}

	// table is collection values 
	for (const auto object : metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		SetObjectValue(object->GetAppMetaId(), new ibValueTabularSectionDataObject(this, object));
	}
}

/////////////////////////////////////////////////////////////////////////////////////////////////////

// Fixed methods for leaves with no API of their own (DataTool, Report); they
// bind this. Leaves with their own method set bind their own FillMethods instead.
void ibValueRecordDataObject::FillBaseMethods(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("GetFormObject"), 2, ibT("GetFormObject(name : string, owner : any)"));
	helper.AppendFunc(ibT("GetTemplate"), 1, ibT("GetTemplate(name : string)"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"));
}

// Shared data surface bound by the base ctor, after the module's names (ibValueModuleDataObject binds first): the
// metaobject's attributes, a row's data its metaId. Attribute writability follows IsDataReference (a self-reference
// attribute is read-only; default false for non-reference metaobjects). ThisObject is bound via BindContextVariable
// in InitializeObject — no manual AppendProp.
void ibValueRecordDataObject::FillDataAttributes(ibMemberTable& helper) const
{
	const ibValueMetaObjectRecordData* metaObject = GetMetaObject();
	ibASSERT(metaObject);
	if (metaObject == nullptr)
		return;

	ibString objectName;
	for (const auto object : metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!object->GetObjectNameAsString(objectName))
			continue;
		helper.AppendProp(
			objectName,
			true,
			!metaObject->IsReadOnlyAttribute(object->GetAppMetaId()),   // the reference is one of these
			object->GetAppMetaId()
		);
	}
}

// …and its tabular sections, read-only as rows: a tabular section is filled, never assigned over.
void ibValueRecordDataObject::FillDataTables(ibMemberTable& helper) const
{
	const ibValueMetaObjectRecordData* metaObject = GetMetaObject();
	ibASSERT(metaObject);
	if (metaObject == nullptr)
		return;

	ibString objectName;
	for (const auto object : metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!object->GetObjectNameAsString(objectName))
			continue;
		helper.AppendProp(objectName, true, false, object->GetAppMetaId());
	}
}

// An attribute's row is written, a tabular section's is not; every other row is its module's, and goes up to the base.
bool ibValueRecordDataObject::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (const ibAppMetaId id = m_members.GetPropData(lPropNum, this, &ibValueRecordDataObject::FillDataAttributes); id.IsOk())
		return SetValueByMetaId(id, varPropVal);
	if (m_members.GetPropData(lPropNum, this, &ibValueRecordDataObject::FillDataTables) != ibNOT_FOUND)
		return false;
	return ibValueModuleDataObject::SetPropVal(lPropNum, varPropVal);
}

bool ibValueRecordDataObject::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (const ibAppMetaId id = m_members.GetPropData(lPropNum, this, &ibValueRecordDataObject::FillDataAttributes); id.IsOk())
		return GetValueByMetaId(id, pvarPropVal);
	if (const ibAppMetaId id = m_members.GetPropData(lPropNum, this, &ibValueRecordDataObject::FillDataTables); id.IsOk())
		return GetValueByMetaId(id, pvarPropVal);
	return ibValueModuleDataObject::GetPropVal(lPropNum, pvarPropVal);
}

bool ibValueRecordDataObject::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordDataObject::FillBaseMethods))
	{
	case eGetFormObject:
		pvarRetValue = GetFormValue(
			lSizeArray > 0 ? ibFormRequest(paParams[0]->GetString()) : ibFormRequest(),
			CastValue<ibBackendControlFrame>(paParams, lSizeArray, 1)
		);
		return true;
	case enGetTemplate:
		pvarRetValue = GetMetaObject()->GetTemplate(paParams[0]->GetString());
		return true;
	case eGetMetadata:
		pvarRetValue = GetMetaObject();
		return true;
	}

	return ibValueModuleDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

//***********************************************************************
//*                        ibValueRecordDataObjectExt							*           
//***********************************************************************


ibValueRecordDataObjectExt::ibValueRecordDataObjectExt(const ibValueMetaObjectRecordDataExt* metaObject) :
	ibValueRecordDataObject(ibNewUniqueGuid, true), m_metaObject(metaObject)
{
	// External data objects (DataTool / Report) expose only the fixed methods;
	// the data members come from the base FillDataAttributes / FillDataTables.
	m_members.Bind(this, &ibValueRecordDataObject::FillBaseMethods);
}

ibValueRecordDataObjectExt::ibValueRecordDataObjectExt(const ibValueRecordDataObjectExt& source) :
	ibValueRecordDataObject(source), m_metaObject(source.m_metaObject)
{
	m_members.Bind(this, &ibValueRecordDataObject::FillBaseMethods);
}

ibValueRecordDataObjectExt::~ibValueRecordDataObjectExt()
{
}

bool ibValueRecordDataObjectExt::InitializeObject()
{
	if (!m_metaObject->IsExternalCreate()) {

		if (!m_metaObject->AccessRight_Use()) {
			ibBackendAccessException::Error(ibString::Format(_("using '%s'"), m_metaObject->GetSynonym()));
			return false;
		}

		ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
		ibASSERT(moduleManager);

		// Imperative: parent first, then compile + runtime slot
		// pick up parent automatically.
		ibRuntimeModuleDataObject::SetParent(moduleManager);
		BindContextVariable(thisObject, this);
		InitializeRuntime();

		try {
			Compile();
		}
		catch (const ibCoreException&) {
			if (!appData->StudioMode())
				throw;
			return false;
		};
	}

	PrepareEmptyObject();

	if (!m_metaObject->IsExternalCreate())
		Run();

	InvalidateNames();
	// ⭐ …AND ITS FIELDS DESCRIBED ANEW. The metaobject's reload is what re-initialises this object (OnReloadMetaObject),
	// and a field's TYPE changed is one of what it reloads for: the description is stamped by the metadata version,
	// which a type did not move, so the form's attribute picker kept the type it was first asked with — on both
	// studios, since the stamp (2026-10-19); an edit moves it now (ibMetaData::MetaObjectStage). Cleared, it is built again
	// when next read.
	m_sourceExplorer->Clear();

	//is Ok
	return true;
}

bool ibValueRecordDataObjectExt::InitializeObject(ibValueRecordDataObjectExt* source)
{
	if (!m_metaObject->IsExternalCreate()) {
		ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
		ibASSERT(moduleManager);

		ibRuntimeModuleDataObject::SetParent(moduleManager);
		BindContextVariable(thisObject, this);
		InitializeRuntime();

		try {
			Compile();
		}
		catch (const ibCoreException&) {
			if (!appData->StudioMode())
				throw;
			return false;
		};
	}

	PrepareEmptyObject();

	if (!m_metaObject->IsExternalCreate())
		Run();

	InvalidateNames();

	//is Ok
	return true;
}

ibValuePtr<ibValueRecordDataObject> ibValueRecordDataObjectExt::CopyObjectValue()
{
	return m_metaObject->CreateObjectValue(this);
}

//***********************************************************************
//*                        ibValueRecordDataObjectRef							*           
//***********************************************************************


ibValueRecordDataObjectRef::ibValueRecordDataObjectRef(const ibValueMetaObjectRecordDataMutableRef* metaObject, const ibGuid& objGuid) :
	// A new object mints a PLAIN unique guid (pure identity — the type is carried by _RTRef / the metaObject,
	// never baked into the key), above those made before it: of one second, what was entered first stands first.
	// An existing object keeps its stored guid.
	ibValueRecordDataObject(objGuid.isValid() ? objGuid : ibGuid(ibGuid::newGuid(GUID_TIME_BASED)),
		!objGuid.isValid()),
	m_objModified(false),
	m_metaObject(metaObject),
	m_reference_impl(nullptr),
	m_dataExchange(new ibValueDataExchange()),
	m_additionalProperties(new ibValueStructure())
{
	if (m_metaObject != nullptr)
		m_reference_impl = std::make_unique<ibReference>(m_objGuid);   // pure guid; type is the metaObject / _RTRef
}

ibValueRecordDataObjectRef::ibValueRecordDataObjectRef(const ibValueRecordDataObjectRef& src) :
	ibValueRecordDataObject(src),
	m_objModified(false),
	m_metaObject(src.m_metaObject),
	m_reference_impl(nullptr),
	m_dataExchange(new ibValueDataExchange()),
	m_additionalProperties(new ibValueStructure())
{
	if (m_metaObject != nullptr)
		m_reference_impl = std::make_unique<ibReference>(m_objGuid);   // pure guid; type is the metaObject / _RTRef
}

ibValueRecordDataObjectRef::~ibValueRecordDataObjectRef()
{
}

bool ibValueRecordDataObjectRef::InitializeObject(const ibGuid& copyGuid)
{
	if (!m_metaObject->AccessRight_Read()) {
		ibBackendAccessException::Error(ibString::Format(_("reading '%s'"), m_metaObject->GetSynonym()));
		return false;
	}

	// Parent the object's module to the module manager whose context it
	// should see — studio manager in the Studio, session root mm at runtime.
	ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
	ibASSERT(moduleManager);

	ibRuntimeModuleDataObject::SetParent(moduleManager);
	BindContextVariable(thisObject, this);
	BindExportVariable(ibT("DataExchange"), m_dataExchange);
	BindExportVariable(ibT("AdditionalProperties"), &m_additionalProperties);
	try {
		Compile();
	}
	catch (const ibCoreException&) {
		if (!appData->StudioMode())
			throw;
		return false;
	};

	bool succes = true;
	if (!appData->StudioMode()) {
		if (m_newObject && !copyGuid.isValid()) {
			PrepareEmptyObject();
		}
		else if (m_newObject && copyGuid.isValid()) {
			succes = ReadData(copyGuid);
			if (succes) {
				ibValueMetaObjectAttributeBase* codeAttribute = m_metaObject->GetAttributeForCode();
				ibASSERT(codeAttribute);
				SetObjectValue(codeAttribute->GetAppMetaId(), codeAttribute->CreateValue());
				SetObjectValue(m_metaObject->GetDataDeletionMark()->GetAppMetaId(), false);   // …what it is made of may be on its way out, and it is not
			}
			m_objModified = true;
		}
		else {
			if (!ReadData()) PrepareEmptyObject();
		}
		if (!succes) return succes;
	}
	else {
		PrepareEmptyObject();
	}
	if (!appData->StudioMode()) {
		ibASSERT(m_procUnit == nullptr);
		InitializeRuntime();
		m_procUnit->SetParent(moduleManager->GetProcUnit().get());
		// 🛑 NO FILLING HERE (#413, Max 2026-12-21): Filling fills FROM something — the object entered from another one
		// (InitializeObject with generate), or the value code hands to Fill. A new object, a person's or code's, or a
		// copy is made empty: with nothing to fill from the handler ran here and failed on what it had to read. A
		// person's defaults are the form's (BeforeOpen / OnOpen); the list's filter fills its own (ibFillFromTheList).
		Execute();
	}

	InvalidateNames();
	m_sourceExplorer->Clear();   // …and its fields described anew, as the external object's (InitializeObject above)

	//is Ok
	return succes;
}

bool ibValueRecordDataObjectRef::InitializeObject(ibValueRecordDataObjectRef* source, bool generate)
{
	ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
	ibASSERT(moduleManager);

	ibRuntimeModuleDataObject::SetParent(moduleManager);
	BindContextVariable(thisObject, this);
	BindExportVariable(ibT("DataExchange"), m_dataExchange);
	BindExportVariable(ibT("AdditionalProperties"), &m_additionalProperties);

	try {
		Compile();
	}
	catch (const ibCoreException&) {
		if (!appData->StudioMode())
			throw;
		return false;
	};

	if (!generate && source != nullptr)
		PrepareEmptyObject(source);
	else
		PrepareEmptyObject();

	bool succes = true;
	if (!appData->StudioMode()) {
		ibASSERT(m_procUnit == nullptr);
		InitializeRuntime();
		// Re-apply descriptor SetParent so cascade picks up the now-
		// existent procUnit and wires its parent too.
		ibRuntimeModuleDataObject::SetParent(moduleManager);
		Execute();
	}

	// …its module's methods among its names before a handler runs: Filling hands the object to another module, which calls one
	// of them — entered on a basis, a tax invoice had no `FillDefaults` of its own (2026-12-28).
	InvalidateNames();

	if (!appData->StudioMode()) {
		// OnCopy / Filling run user script with side effects. Skip them under a
		// debugger watch/eval, the same way BeginWriteScope/BeginDeleteScope skip
		// eval — evaluating a watch must not fire user handlers. (StudioMode is
		// already excluded by the enclosing guard.)
		// …and the sandbox is the evaluation that MAY fire them: a document filled by nothing is not
		// the document the person would have got, so a measurement taken on it measures the wrong
		// thing. Watches still skip, which is what this guard was written for.
		// Of the roads here Filling is the entry from another object's alone: a new one is not filled (#413, the note above).
		if (!ibBackendException::IsEvalMode() || ibBackendException::IsEvalSandbox()) {
			if (m_newObject && source != nullptr && !generate) {
				ExecAsEvent(ibT("OnCopy"), source->GetValue());
			}
			else if (generate) {
				ibValuePtr<ibValueReferenceDataObject> refPtr(
					source != nullptr ? source->GetSourceReference() : nullptr);
				succes = Filling(refPtr);
			}
		}
	}

	//is Ok
	return succes;
}

ibClassId ibValueRecordDataObjectRef::GetClassType() const
{
	return ibValueRecordDataObject::GetClassType();
}

ibString ibValueRecordDataObjectRef::GetClassName() const
{
	return ibValueRecordDataObject::GetClassName();
}

ibString ibValueRecordDataObjectRef::GetString() const
{
	// …and a metatype that has nothing to say leaves the string empty, which is its own answer.
	ibString desc;
	m_metaObject->GenerateDataDesc(this, desc);
	return desc;
}

const ibSourceExplorer* ibValueRecordDataObjectRef::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), m_metaObject->GetAppMetaId(), GetClassType(),
		false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is

	// ⭐ ITS OWN REFERENCE IS ONE OF ITS FIELDS, as a reference's explorer lists it: read, walked, and chosen BY - a field
	// of its form narrows a choice to what belongs to this very item (#877). The source says so, so nobody beside it goes
	// to the metadata for it. Not edited, and not laid out on a form made from the object (select).
	m_sourceExplorer->AppendColumn(m_metaObject->GetDataReference(), m_metaObject->GetDataReference()->GetColumnId(),
		/*enabled*/false, /*visible*/true, ibEmptyString, /*select*/false);

	ibValueMetaObjectAttributeBase* attribute = m_metaObject->GetAttributeForCode();

	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (!m_metaObject->IsDataReference(object->GetAppMetaId())) {
			m_sourceExplorer->AppendColumn(object, object->GetColumnId(), object != attribute);
		}
	}

	for (const auto object : m_metaObject->GetGenericTableArrayObject())
		object->FillSourceExplorer(*m_sourceExplorer);

	return m_sourceExplorer;
}

void ibValueRecordDataObjectRef::Modify(bool mod)
{
	// ⭐⭐ THE FAULT IS HERE, NOT IN THE FORM LOOKUP. Getting a form raises where there are none, and
	// that is right; what is wrong is that MARKING AN OBJECT MODIFIED went looking for one at all.
	// This runs on EVERY field assignment, so `usd.Code = "840"` came through here before any write
	// did — MEASURED 2026-09-06 on the first line of a hundred-payment fill, which refused at
	// JobCode line 2 and left a background job, an appserver and coderunner unable to assign a field.
	//
	// So the refusal is caught HERE, where the question was asked wrongly, rather than softened
	// THERE, where it is answered correctly (Max, 2026-09-06: *"the problem is not in getting the
	// form - it is exactly that modifiedness tries to get the form; wrap that in try/catch"*).
	//
	// The object is modified either way — that is DATA, and it does not depend on anybody being
	// there to watch it happen.
	//
	// ⭐ THE FORM IS TOLD ONCE IT IS SHOWN. What its opening fills in - a company, today's date - is not a change of the person's, and a new
	// document closed untouched asked whether to save it. A form opened on a changed object is told as it is shown (ShowFormValue).
	ibBackendValueForm* const foundedForm =
		ibFormToNotify([this] { return ibBackendValueForm::FindFormBySourceUniqueKey(m_objGuid); });
	if (foundedForm != nullptr && foundedForm->IsShown())
		foundedForm->Modify(mod);

	m_objModified = mod;
}

bool ibValueRecordDataObjectRef::Filling(ibValue cValue) const
{
	ibValue standartProcessing = true;
	ExecAsEvent(ibT("Filling"), cValue, standartProcessing);
	return standartProcessing.GetBoolean();
}

bool ibValueRecordDataObjectRef::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	// 🛑 WHETHER IT CHANGED IS READ OFF THE FIELD AFTER THE WRITE, not guessed from the raw value before
	// it: the base narrows the value by its link, so "the same raw value" and "the same stored value" are
	// different questions, and asking the first one skipped the narrowing of an empty field into the
	// empty value of its settled type. See the same repair on the tabular section's own write.
	const ibValue before = ibValueRecordDataObject::GetValueByMetaId(id);
	if (!ibValueRecordDataObject::SetValueByMetaId(id, varMetaVal))
		return false;
	// …compared with the value where it is stored, not with a second copy of it: this is every write.
	if (!(before == GetObjectValue(id)))
		ibValueRecordDataObjectRef::Modify(true);
	return true;
}

bool ibValueRecordDataObjectRef::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	if (m_metaObject->IsDataReference(id)) {
		pvarMetaVal = GetSourceReference();
		return true;
	}

	return ibValueRecordDataObject::GetValueByMetaId(id, pvarMetaVal);
}

ibValuePtr<ibValueRecordDataObject> ibValueRecordDataObjectRef::CopyObjectValue()
{
	return m_metaObject->CreateObjectValue(this);
}

void ibValueRecordDataObjectRef::PrepareEmptyObject()
{
	ClearAll();
	//attrbutes can refValue 
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!m_metaObject->IsDataReference(object->GetAppMetaId())) {
			SetObjectValue(object->GetAppMetaId(), object->CreateValue());
		}
	}
	// table is collection values 
	for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		SetObjectValue(object->GetAppMetaId(), new ibValueTabularSectionDataObjectRef(this, object));
	}
	m_objModified = false;   // nobody has put anything in it: a new one closed untouched has nothing to save
}

namespace {
// Where an object's guid, its attributes and its sections stand in its packed form.
const ibChar* const kPackedGuid       = ibT("Guid");
const ibChar* const kPackedAttributes = ibT("Attributes");
const ibChar* const kPackedSections   = ibT("TabularSections");
} // namespace

bool ibValueRecordDataObjectRef::DoSerialize(ibDataNode& node) const
{
	node.SetValue(kPackedGuid, m_objGuid.GetGuid());
	ibDataNode& attributes = node.Child(kPackedAttributes);
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		// Its reference is its guid, and its version this base's own.
		const ibAppMetaId id = object->GetAppMetaId();
		if (!object->IsDeleted() && !m_metaObject->IsDataReference(id) && !m_metaObject->IsDataVersion(id))
			ibSerializeValue(GetObjectValue(id), attributes.Child(object->GetName()));
	}
	ibDataNode& sections = node.Child(kPackedSections);
	const auto sectionOf = [this](const ibValueMetaObject& object, ibValueTabularSectionDataObjectBase*& section) {
		ibValueModel* const table = GetTableByMetaId(object.GetAppMetaId());
		return table != nullptr && table->ConvertToValue(section);
	};
	for (const auto object : m_metaObject->GetGenericTableArrayObject())
		if (ibValueTabularSectionDataObjectBase* section = nullptr; !object->IsDeleted() && sectionOf(*object, section))
			ibSerializeValue(section->SaveDataToTable(), sections.Child(object->GetName()));
	return true;
}

bool ibValueRecordDataObjectRef::DoDeserialize(const ibDataNode& node)
{
	const ibGuid guid = node.GetValue<ibGuid>(kPackedGuid);
	if (!guid.isValid())
		return false;
	m_objGuid = guid;
	m_reference_impl = std::make_unique<ibReference>(guid);
	m_newObject = !ReadData(guid);
	if (!m_newObject)
		CaptureLoadedDataVersion();   // …as any object read from the base: written over by somebody since, it is refused

	const ibMetaData* const metaData = m_metaObject->GetMetaData();
	const auto refuse = [this](const ibString& name) {
		ibBackendRuntimeException::Error(_("'%s' has no '%s', which the text says of it"), m_metaObject->GetFullName(), name);
	};
	if (const auto attributes = node.FindChild(kPackedAttributes))
		for (const auto& [name, packed] : attributes->Fields()) {
			const ibValueMetaObjectAttributeBase* const attribute = m_metaObject->FindAnyAttributeObjectByFilter(name);
			if (attribute == nullptr)
				refuse(name);
			SetObjectValue(attribute->GetAppMetaId(), attribute->AdjustValue(ibDeserializeValue(*packed.AsChild(), metaData)));
		}
	if (const auto sections = node.FindChild(kPackedSections))
		for (const auto& [name, packed] : sections->Fields()) {
			const ibValueMetaObjectTableData* const table = m_metaObject->FindTableObjectByFilter(name);
			ibValueModel* const held = table != nullptr ? GetTableByMetaId(table->GetAppMetaId()) : nullptr;
			ibValueTabularSectionDataObjectBase* section = nullptr;
			if (held == nullptr || !held->ConvertToValue(section))
				refuse(name);
			ibValue rows = ibDeserializeValue(*packed.AsChild(), metaData);
			ibValueModel* model = nullptr;
			section->Clear(false);
			if (!rows.ConvertToValue(model) || !section->LoadDataFromTable(model))
				return false;
		}
	m_objModified = true;
	return true;
}

void ibValueRecordDataObjectRef::PrepareEmptyObject(const ibValueRecordDataObjectRef* source)
{
	ClearAll();

	ibValueMetaObjectAttributeBase* codeAttribute = m_metaObject->GetAttributeForCode();
	ibASSERT(codeAttribute);

	//attributes can refValue 
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (object != codeAttribute && !m_metaObject->IsDataReference(object->GetAppMetaId())) {
			ibValue value;
			source->GetValueByMetaId(object->GetAppMetaId(), value);
			SetObjectValue(object->GetAppMetaId(), value);
		}
	}

	SetObjectValue(codeAttribute->GetAppMetaId(), codeAttribute->CreateValue());
	SetObjectValue(m_metaObject->GetDataDeletionMark()->GetAppMetaId(), false);   // …what it is made of may be on its way out, and it is not

	// table is collection values 
	for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		// Held before it is filled; one the source has none of is not used here either.
		ibValueTabularSectionDataObjectRef* const table = new ibValueTabularSectionDataObjectRef(this, object);
		SetObjectValue(object->GetAppMetaId(), table);
		if (!table->LoadDataFromTable(source->GetTableByMetaId(object->GetAppMetaId())))
			SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
	}
	m_objModified = true;
}

ibValueReferenceDataObject* ibValueRecordDataObjectRef::GetSourceReference() const
{
	if (m_newObject) {
		return ibValueReferenceDataObject::Create(m_metaObject);
	}

	return ibValueReferenceDataObject::Create(m_metaObject, m_objGuid);
}

//***********************************************************************
//*                        ibValueRecordDataObjectHierarchyRef					*
//***********************************************************************

// Hierarchy axis (Catalog / ChartOf* / Enumeration) — see commonObject.h for
// the rationale. Class identity comes from the metaobject (GetTypeId) via
// GetClassType(); no RTTI macro is involved (wxRTTI was dropped in Phase 3).

ibValueRecordDataObjectHierarchyRef::ibValueRecordDataObjectHierarchyRef(const ibValueMetaObjectRecordDataHierarchyMutableRef* metaObject, const ibGuid& objGuid, ibObjectMode objMode)
	: ibValueRecordDataObjectRef(metaObject, objGuid), m_objMode(objMode)
{
}

ibValueRecordDataObjectHierarchyRef::ibValueRecordDataObjectHierarchyRef(const ibValueRecordDataObjectHierarchyRef& source)
	: ibValueRecordDataObjectRef(source), m_objMode(source.m_objMode)
{
}

ibValueRecordDataObjectHierarchyRef::~ibValueRecordDataObjectHierarchyRef()
{
}

const ibSourceExplorer* ibValueRecordDataObjectHierarchyRef::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), m_metaObject->GetAppMetaId(), GetClassType(),
		false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is
	// Its own reference, read and chosen by, not laid out (ibValueRecordDataObjectRef::GetSourceExplorer).
	m_sourceExplorer->AppendColumn(m_metaObject->GetDataReference(), m_metaObject->GetDataReference()->GetColumnId(),
		/*enabled*/false, /*visible*/true, ibEmptyString, /*select*/false);
	ibValueMetaObjectAttributeBase* attribute = m_metaObject->GetAttributeForCode();
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject())
		if (ibItemModeFits(object->GetItemMode(), m_objMode) && !m_metaObject->IsDataReference(object->GetAppMetaId()))
			m_sourceExplorer->AppendColumn(object, object->GetColumnId(), object != attribute);

	for (const auto object : m_metaObject->GetGenericTableArrayObject())
		if (ibItemModeFits(object->GetTableUse(), m_objMode))
			object->FillSourceExplorer(*m_sourceExplorer);

	return m_sourceExplorer;
}

ibValuePtr<ibValueRecordDataObject> ibValueRecordDataObjectHierarchyRef::CopyObjectValue()
{
	return GetMetaObject()->CreateObjectValue(m_objMode, this);
}

bool ibValueRecordDataObjectHierarchyRef::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	const ibValue& cOldValue = ibValueRecordDataObjectRef::GetValueByMetaId(id);
	if (cOldValue.GetType() == TYPE_NULL)
		return false;

	const ibValueMetaObjectRecordDataHierarchyMutableRef* valueMetaObject = GetMetaObject();
	ibASSERT(valueMetaObject);

	if (valueMetaObject->IsDataParent(id) && varMetaVal == GetSourceReference() && !varMetaVal.IsEmpty()) {
		ibBackendException::Error(_("You can't change your parent to yourself!"));
		return false;
	}

	if (valueMetaObject->IsDataPredefinedName(id)) {
		ibBackendException::Error(_("You cannot change predefined value!"));
		return false;
	}

	return ibValueRecordDataObjectRef::SetValueByMetaId(id, varMetaVal);
}

bool ibValueRecordDataObjectHierarchyRef::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	return ibValueRecordDataObjectRef::GetValueByMetaId(id, pvarMetaVal);
}

void ibValueRecordDataObjectHierarchyRef::PrepareEmptyObject()
{
	ClearAll();
	//attrbutes can refValue
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		ibItemMode attrUse = object->GetItemMode();
		if (m_objMode == ibObjectMode::OBJECT_ITEM) {
			if (attrUse == ibItemMode::ibItemMode_Item ||
				attrUse == ibItemMode::ibItemMode_Folder_Item) {
				SetObjectValue(object->GetAppMetaId(), object->CreateValue());
			}
			else {
				SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
			}
		}
		else {
			if (attrUse == ibItemMode::ibItemMode_Folder ||
				attrUse == ibItemMode::ibItemMode_Folder_Item) {
				SetObjectValue(object->GetAppMetaId(), object->CreateValue());
			}
			else {
				SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
			}
		}
	}
	const ibValueMetaObjectRecordDataHierarchyMutableRef* metaFolder = GetMetaObject();
	ibASSERT(metaFolder);
	// IsFolder only where the arrangement lists it (FillArrayObjectByPredefinedAttribute)
	if (metaFolder->HasFolders()) {
		if (m_objMode == ibObjectMode::OBJECT_ITEM) {
			SetObjectValue(metaFolder->GetDataIsFolder()->GetAppMetaId(), false);
		}
		else if (m_objMode == ibObjectMode::OBJECT_FOLDER) {
			SetObjectValue(metaFolder->GetDataIsFolder()->GetAppMetaId(), true);
		}
	}
	// table is collection values 
	for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		ibItemMode tableUse = object->GetTableUse();
		if (m_objMode == ibObjectMode::OBJECT_ITEM) {
			if (tableUse == ibItemMode::ibItemMode_Item ||
				tableUse == ibItemMode::ibItemMode_Folder_Item) {
				SetObjectValue(object->GetAppMetaId(), new ibValueTabularSectionDataObjectRef(this, object));
			}
			else {
				SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
			}
		}
		else {
			if (tableUse == ibItemMode::ibItemMode_Folder ||
				tableUse == ibItemMode::ibItemMode_Folder_Item) {
				SetObjectValue(object->GetAppMetaId(), new ibValueTabularSectionDataObjectRef(this, object));
			}
			else {
				SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
			}
		}
	}
	m_objModified = false;   // as the base's: nobody has put anything in it
}

void ibValueRecordDataObjectHierarchyRef::PrepareEmptyObject(const ibValueRecordDataObjectRef* source)
{
	ClearAll();
	ibValueMetaObjectAttributeBase* codeAttribute = m_metaObject->GetAttributeForCode();
	ibASSERT(codeAttribute);
	SetObjectValue(codeAttribute->GetAppMetaId(), codeAttribute->CreateValue());
	//attributes can refValue 
	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (object != codeAttribute && !m_metaObject->IsDataReference(object->GetAppMetaId())) {
			ibValue value;
			source->GetValueByMetaId(object->GetAppMetaId(), value);
			SetObjectValue(object->GetAppMetaId(), value);
		}
	}
	SetObjectValue(m_metaObject->GetDataDeletionMark()->GetAppMetaId(), false);   // …what it is made of may be on its way out, and it is not
	const ibValueMetaObjectRecordDataHierarchyMutableRef* metaFolder = GetMetaObject();
	ibASSERT(metaFolder);
	// IsFolder only where the arrangement lists it (FillArrayObjectByPredefinedAttribute)
	if (metaFolder->HasFolders()) {
		if (m_objMode == ibObjectMode::OBJECT_ITEM) {
			SetObjectValue(metaFolder->GetDataIsFolder()->GetAppMetaId(), false);
		}
		else if (m_objMode == ibObjectMode::OBJECT_FOLDER) {
			SetObjectValue(metaFolder->GetDataIsFolder()->GetAppMetaId(), true);
		}
	}
	// table is collection values 
	for (const auto object : m_metaObject->GetGenericTableArrayObject()) {
		if (object->IsDeleted())
			continue;
		// Held before it is filled; one the source has none of is not used here either.
		ibValueTabularSectionDataObjectRef* const table = new ibValueTabularSectionDataObjectRef(this, object);
		SetObjectValue(object->GetAppMetaId(), table);
		if (!table->LoadDataFromTable(source->GetTableByMetaId(object->GetAppMetaId())))
			SetObjectValue(object->GetAppMetaId(), ibValueTypes::TYPE_NULL);
	}
	m_objModified = true;
}


//----------------------------------------------------------------------
// Phase B — template-method Write/Delete on
// ibValueRecordDataObjectHierarchyRef. The 3 hierarchy-mutable-ref
// leaves (Catalog / ChartOfAccounts / ChartOfCharacteristicTypes)
// share byte-identical pipelines mod class-name qualification on
// IsNewObject / GenerateUniqueIdentifier / ResetUniqueIdentifier;
// virtual dispatch lets the same body serve all three.
//----------------------------------------------------------------------

namespace {

// ⭐ THE LINES A PREDEFINED ITEM'S DECLARATION HOLDS ARE THE APPLICATION'S, NOT THE PERSON'S — an account's analytics.
// Lines 1..K of a section stand as declared (the cells it declares; a column it leaves out is the data's); a person adds
// after them. A write that removed, moved or changed one of them is refused here (WriteObject). A line is its position
// (the seed writes the declared ones at 1..K), so a removed or moved line shows as a changed one: what stands at N is
// compared with what the declaration holds at N.
void CheckPredefinedTables(const ibValueRecordDataObjectHierarchyRef& object)
{
	const ibValueMetaObjectRecordDataHierarchyMutableRef* const metaObject = object.GetMetaObject();
	const ibGuid guid = object.GetGuid();
	const ibPredefinedItemDescription* const predefined = metaObject->FindPredefinedValue(guid);
	if (predefined == nullptr)
		return;

	const ibMetaData* const metaData = metaObject->GetMetaData();
	const auto& tables = predefined->m_tables;
	for (const auto table : metaObject->GetGenericTableArrayObject()) {
		const auto declared = tables.find(table->GetAppMetaId());
		ibValue held;
		ibValueTabularSectionDataObjectBase* section = nullptr;
		if (declared == tables.end() || !object.GetValueByMetaId(table->GetAppMetaId(), held) || !held.ConvertToValue(section))
			continue;
		for (std::size_t idx = 0; idx < declared->second.size(); idx++) {
			bool kept = static_cast<long>(idx) < section->GetRowCount();
			for (auto cell = declared->second[idx].begin(); kept && cell != declared->second[idx].end(); ++cell) {
				ibValue value;   // a column the application no longer has is not asked
				if (section->GetValueByMetaId(section->GetItem(static_cast<long>(idx)), cell->first, value))
					kept = value.CompareValueEQ(ibMaterializePredefinedValue(ibDeserializeValue(cell->second.m_value, metaData), metaData));
			}
			if (!kept)
				ibBackendException::Error(_("%s: line %i of the %s list is declared by the application and cannot be removed, moved or changed"),
					object.GetSourceCaption(), static_cast<int>(idx) + 1, table->GetSynonym());
		}
	}
}

} // namespace

bool ibValueRecordDataObjectHierarchyRef::WriteObject()
{
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginWriteScope(scope)) return true;
	ibWriteScope objectScope(*this);   // a refusal below leaves the object as it was (commonObject.h)

	// Asked so an OPEN window hears the write — each event after the object's (#770) — and is told afterwards: see
	// ibFormToNotify (backend_form.h). A server has none, and that is not a reason for a write to fail.
	ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });
	const bool newObject = IsNewObject();
	// ⭐ A LOAD IS WRITTEN AS IT IS GIVEN (DataExchange.Load, #352): it takes no code — an empty one stays empty — and
	// its predefined lines are not checked.
	const bool load = IsDataExchange();

	// Stage-named failures — same rule as the recorder path: the message says which stage
	// stopped the write and on which object, and a script cancel reads as a cancel. A refusal is the
	// exception and nothing else: the connection scope rolls back, the object scope puts the object back.
	const auto refuse = [this](const ibString& stage) -> bool {
		ibBackendException::Error(stage, GetSourceCaption());
		return false;
	};

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeWrite"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("BeforeWrite"), cancel);
		if (cancel.GetBoolean())
			return refuse(_("%s: writing cancelled by the BeforeWrite handler"));
	}

	if (!load && !IsSetUniqueIdentifier()) {
		ibValue prefix = ibEmptyString, standartProcessing = true;
		ExecAsEvent(ibT("SetNewCode"), prefix, standartProcessing);
		if (standartProcessing.GetBoolean())
			GenerateUniqueIdentifier(prefix.GetString());
	}

	// After the handlers, which may have touched the lines too; the studio writes no data (DeleteObject).
	if (!load && !appData->StudioMode())
		CheckPredefinedTables(*this);

	if (!SaveData())
		return refuse(_("%s: failed to save the object data"));

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnWrite"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("OnWrite"), cancel);
		if (cancel.GetBoolean())
			return refuse(_("%s: writing cancelled by the OnWrite handler"));
	}

	CommitWriteScope(scope, objectScope, valueForm, newObject);
	return true;
}

bool ibValueRecordDataObjectHierarchyRef::DeleteObject()
{
	// Predefined-guard fires before the scope — pure policy check that
	// doesn't need a TX. StudioMode is checked first so the predefined
	// lookup itself doesn't run during metadata editing.
	if (!appData->StudioMode()) {
		const ibValueMetaObjectRecordDataHierarchyMutableRef* valueMetaObject = GetMetaObject();
		ibASSERT(valueMetaObject);
		const ibGuid& objGuid = GetGuid();
		if (valueMetaObject->FindPredefinedValue(objGuid) != nullptr) {
			ibBackendException::Error(_("%s cannot be deleted: it is a predefined element"),
				GetSourceCaption());
			return false;
		}
	}

	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginDeleteScope(scope)) return true;

	// Asked so an OPEN window hears the deletion — each event after the object's (#770) — and is told afterwards: see
	// ibFormToNotify (backend_form.h). A server has none, and that is not a reason for a deletion to fail.
	ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeDelete"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("BeforeDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("%s: deletion cancelled by the BeforeDelete handler"),
				GetSourceCaption());
			return false;
		}
	}

	if (!DeleteData()) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("%s: failed to delete the object data"), GetSourceCaption());
		return false;
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnDelete"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("OnDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("%s: deletion cancelled by the OnDelete handler"),
				GetSourceCaption());
			return false;
		}
	}

	CommitDeleteScope(scope, valueForm);
	return true;
}


//*********************************************************************************************
//*           ibValueRecordDataObjectRecorderRef::ibRecorderRegister	                      *
//*********************************************************************************************
// Per-recorder register holder. Iterates the leaf metaobject's
// RecordDescription, creates one ibValueRecordSetObject per declared
// register seeded with this recorder's reference, fans Write/Delete
// across all of them. Promoted from being nested in Document with the
// Phase B-Recorder split. Leaf-metaobject access stays generic via
// the GetRecordDescription virtual hook on RecorderRef.


void ibValueRecordDataObjectRecorderRef::ibRecorderRegister::CreateRecordSet(bool newRecorder)
{
	if (m_recorder == nullptr)
		return;   // the registry's empty form (type_members): no recorder, no registers - `Write` alone (2026-11-14)
	// The list this holder is made of — the recorder answers by it.
	const ibMetaDescription* metaDesc = m_recorder->GetRecordDescription(m_writes);
	if (metaDesc == nullptr) return;   // recorder without static description — no cascade
	const ibMetaData* metaData = m_recorder->GetMetaObject()->GetMetaData();
	ibASSERT(metaData);

	// ⭐ A SET STAYS WHILE ITS REGISTER IS LISTED (Max, 2026-12-16): the document's form shows it and its module holds
	// it, and what was put in it before the document's first write is written with that write. It takes the recorder's
	// reference again — a new document has its own from that write on, and a set writes its key into each of its rows —
	// and a register no longer listed takes its set away. (A list changed in the studio empties the holder first:
	// UpdateRecordSet.)
	std::map<ibAppMetaId, ibValuePtr<ibValueRecordSetObject>> listed;
	for (unsigned int idx = 0; idx < metaDesc->GetTypeCount(); idx++) {
		const ibValueMetaObjectRegisterData* metaObject = metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(metaDesc->GetByIdx(idx));
		if (metaObject == nullptr || !metaObject->IsAllowed())
			continue;
		ibValueMetaObjectAttributePredefined* registerRecord = metaObject->GetRegisterRecorder();
		ibASSERT(registerRecord);
		const auto held = m_records.find(metaObject->GetAppMetaId());
		ibValuePtr<ibValueRecordSetObject> recordSet(held != m_records.end() ? held->second : metaObject->CreateRecordSetObjectValue());
		recordSet->SetKeyValue(registerRecord->GetAppMetaId(), m_recorder->GetSourceReference());
		if (newRecorder)
			recordSet->m_selected = ibValueRecordSetObject::ibSelection::NothingStored;
		listed.insert_or_assign(metaObject->GetAppMetaId(), recordSet);
	}
	m_records.swap(listed);

	InvalidateNames();
}

bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::WriteRecordSet()
{
	for (auto& pair : m_records) {
		ibValueRecordSetObject* record = pair.second;
		ibASSERT(record);

		// 🛑 A SET THE HANDLER ALREADY WROTE MUST NOT BE WRITTEN AGAIN — because this write REPLACES:
		// it deletes everything under the recorder and inserts what the set holds. A handler that
		// wrote its own movements (a legitimate thing to do - a later step may need to read them
		// back) left the set EMPTY behind it, and this pass then deleted the very rows it had just
		// stored: the document posted, and its movements were gone (measured 2026-09-03 in the
		// journal - DELETE, INSERT, then DELETE with no INSERT). The set keeps its lines now
		// (ibValueRecordSetObject::WriteRecordSet), and a second write of them would only be work.
		//
		// ⭐ MODIFIED IS THE QUESTION, and the set answers it: CommitRecordSetScope clears the flag
		// on a successful write, so "not modified" means "already in the database as it stands". A
		// set the handler filled - or CLEARED, which is how movements are taken away - is modified
		// and is written here.
		if (!record->IsModified())
			continue;

		// The register's OWN exception is the informative one — it names the line, the required
		// attribute, the lock conflict, the access deny. It travels UP intact instead of being
		// flattened into a bare false that the recorder above can only report as "failed to post":
		// the whole point of this pass is that the user learns WHICH register refused and WHY.
		// The write scope's dtor rolls back the unmatched Begin, so leaving through a throw is safe.
		// ⭐ THE SET KEEPS ITS LINES (Max, 2026-12-16): what went to the base stays on the form - cleared,
		// the table went blank on every write. A posting starts its handler from an empty set (PrepareRecordSet).
		if (!record->WriteRecordSet(/*replace*/ true, /*clearTable*/ false))
			ibBackendException::Error(_("Failed to write the movements of register '%s'"),
				record->GetMetaObject()->GetSynonym());
	}
	return true;
}

bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::DeleteRecordSet()
{
	// A deleted document asks nothing (Max, 2026-09-15): no document, no movements of it.
	for (auto& pair : m_records) {
		ibValueRecordSetObject* record = pair.second;
		ibASSERT(record);
		// Same as WriteRecordSet — the register speaks for itself; this only names the one that
		// returned a plain false without saying anything.
		if (!record->DeleteRecordSet())
			ibBackendException::Error(_("Failed to clear the movements of register '%s'"),
				record->GetMetaObject()->GetSynonym());
	}
	return true;
}

void ibValueRecordDataObjectRecorderRef::ibRecorderRegister::ClearRecordSet()
{
	m_records.clear();
}

void ibValueRecordDataObjectRecorderRef::ibRecorderRegister::RefreshRecordSet()
{
	for (auto& pair : m_records) {
		ibValueRecordSetObject* record = pair.second;
		ibASSERT(record);
		const ibValueMetaObjectRegisterData* object = record->GetMetaObject();
		ibASSERT(object);
		// EVERY OPEN LIST OF THE REGISTER reads its movements again — by its kind (GetTypeGuid): a list is its own in
		// every window, so the first form found by its key is one of them at most. A tell, not a question: a process
		// with no windows has nobody to tell, and the write goes on (MEASURED 2026-09-06: a refusal here stopped a
		// document write on a server after its row was written).
		ibBackendValueForm::UpdateFormByTypeGuid(object->GetGuid());
	}
}

ibValueRecordDataObjectRecorderRef::ibRecorderRegister::ibRecorderRegister(ibValueRecordDataObjectRecorderRef* recorder, ibRecorderWrites of) :
	ibValueHoldingOwner(recorder, ibValueTypes::TYPE_VALUE), m_recorder(recorder), m_writes(of)
{
	m_members.Bind(this, &ibRecorderRegister::FillMembers);
	ibRecorderRegister::CreateRecordSet();
}

ibValueRecordDataObjectRecorderRef::ibRecorderRegister::~ibRecorderRegister()
{
	ibRecorderRegister::ClearRecordSet();
}

namespace { enum { enWriteRegister = 0 }; }

void ibValueRecordDataObjectRecorderRef::ibRecorderRegister::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Write"), ibT("Write()"));
	for (auto& pair : m_records) {
		ibValueRecordSetObject* record = pair.second;
		ibASSERT(record);
		const ibValueMetaObjectRegisterData* metaObject = record->GetMetaObject();
		ibASSERT(metaObject);
		helper.AppendProp(metaObject->GetName(), true, false, pair.first);
	}
}

bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::SetPropVal(const long /*lPropNum*/, const ibValue& /*varPropVal*/)
{
	return false;
}

bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	auto it = m_records.find(m_members.GetPropData(lPropNum));
	if (it != m_records.end()) {
		pvarPropVal = it->second;
		return true;
	}
	return false;
}

std::shared_ptr<ibValueIteratorState> ibValueRecordDataObjectRecorderRef::ibRecorderRegister::CreateIterator()
{
	const ibValuePtr<ibValueArray> sets(new ibValueArray());
	for (const auto& [id, set] : m_records)
		sets->Add(set);
	return sets->CreateIterator();   // which holds the array as long as it is walked
}

// A table per set, named and captioned as its register and keyed by its id — the hop GetValueBySourceHop answers. Its
// columns are what the register says it holds (FillSourceExplorer — an accounting register lays a posting out in the
// order it is read), the attributes themselves: a document's source is kept per metadata version, and a set's own
// column map is made again whenever its register changes (ibValueRecordSetObject::InitializeObject).
void ibValueRecordDataObjectRecorderRef::ibRecorderRegister::FillSourceExplorer(ibSourceExplorer& node) const
{
	for (const auto& [id, set] : m_records) {
		const ibValueRecordSetObject* const recordSet = set;
		const ibValueMetaObjectRegisterData* const metaObject = recordSet != nullptr ? recordSet->GetMetaObject() : nullptr;
		if (metaObject == nullptr || metaObject->IsDeleted())   // removed in the studio under a form still open
			continue;
		ibSourceExplorer& table = node.AppendTable(metaObject->GetName(), metaObject->GetSynonym(), id,
			ibTypeDescription(recordSet->GetClassType()));
		metaObject->FillSourceExplorer(table);
	}
}

const ibSourceDataObject::ibSourceExplorer* ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetSourceExplorer() const
{
	FillSourceExplorer(m_sourceExplorer->Reset(GetClassName(), GetClassName(), ibNOT_FOUND, ibTypeDescription(GetClassType())));
	return m_sourceExplorer;
}

// A register's id names its set — the one a script reaches by RegisterRecords.<Name>.
bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	const auto it = m_records.find(ibAppMetaId(hop.m_id));
	if (it == m_records.end())
		return false;
	// ⭐ A SET ON A FORM IS READ WHEN THE FORM OPENS, BY ITS FILTER - THE RECORDER (Max, 2026-12-16): a table
	// takes its model by this hop once, when it is built, so the first ask is the form's opening. A stored document's
	// set nobody has read, written or changed; a script reads its own (Read), this is the form's road only.
	ibValueRecordSetObject* record = it->second;
	if (m_recorder != nullptr && !m_recorder->IsNewObject() && !record->Selected() && !record->IsModified())
		record->Read();
	out = record;
	return true;
}

const ibUniqueKey& ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetSourceGuid() const
{
	static const ibUniqueKey s_none;
	return m_recorder != nullptr ? m_recorder->GetGuid() : s_none;
}

const ibMetaData* ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetSourceMetaData() const
{
	return m_recorder != nullptr ? m_recorder->GetSourceMetaData() : nullptr;
}

ibString ibValueRecordDataObjectRecorderRef::ibRecorderRegister::GetSourceCaption() const
{
	return m_recorder != nullptr ? m_recorder->GetSourceCaption() : ibString();
}

bool ibValueRecordDataObjectRecorderRef::ibRecorderRegister::CallAsFunc(const long lMethodNum, ibValue& /*pvarRetValue*/, ibValue** /*paParams*/, const long /*lSizeArray*/)
{
	switch (lMethodNum) {
	case enWriteRegister:
		WriteRecordSet();
		return true;
	}
	return false;
}

//*********************************************************************************************
//*               ibValueRecordDataObjectRecorderRef — ctors + scaffold                       *
//*********************************************************************************************

ibValueRecordDataObjectRecorderRef::ibValueRecordDataObjectRecorderRef(
	const ibValueMetaObjectRecordDataRecorderRef* metaObject, const ibGuid& objGuid) :
	ibValueRecordDataObjectRef(metaObject, objGuid)
{
	// m_registerRecords is intentionally NOT initialized here — the
	// leaf ctor calls InitRegisterRecords() once its own vtable is
	// active so ibRecorderRegister::CreateRecordSet's virtual call
	// to GetRecordDescription dispatches to the leaf override. See
	// the header for the full rationale.
}

ibValueRecordDataObjectRecorderRef::ibValueRecordDataObjectRecorderRef(
	const ibValueRecordDataObjectRecorderRef& src) :
	ibValueRecordDataObjectRef(src)
{
	// Same as the primary ctor — leaf does InitRegisterRecords.
}

ibValueRecordDataObjectRecorderRef::~ibValueRecordDataObjectRecorderRef() = default;

void ibValueRecordDataObjectRecorderRef::InitRegisterRecords()
{
	ibASSERT(!m_registerRecords);
	m_registerRecords = ibValueHoldPtr<ibRecorderRegister>(new ibRecorderRegister(this));
	// …and the other list, where a kind has one: the sets of registrations a document writes.
	m_sequenceRecords = ibValueHoldPtr<ibRecorderRegister>(new ibRecorderRegister(this, ibRecorderWrites::Sequences));
}

// RegisterRecords — EXPORTED context variable, bound BEFORE the base compiles so
// the module resolves it. The base re-SetParents (idempotent), binds ThisObject and
// compiles. The bind is the single source for both studio (a compile chain) and
// runtime (binder). Shared by all recorder/document-like objects.
bool ibValueRecordDataObjectRecorderRef::InitializeObject(const ibGuid& copyGuid)
{
	ibRuntimeModuleDataObject::SetParent(ibSession::EditModuleManagerFor(m_metaObject->GetMetaData()));
	ibRecorderRegister* recordSet = m_registerRecords;
	BindExportVariable(ibT("RegisterRecords"), recordSet);
	// …and the other list, bound beside it: the sets of registrations this document writes.
	ibRecorderRegister* sequenceSet = m_sequenceRecords;
	BindExportVariable(ibT("Sequences"), sequenceSet);
	if (!ibValueRecordDataObjectRef::InitializeObject(copyGuid))
		return false;
	// ⭐ A NEW DOCUMENT IS NOT POSTED, whatever it was made of: a copy took the mark with the rest, and written it stood posted over no
	// movements at all.
	if (m_newObject)
		SetPosted(false);
	// A new document is dated last, as its write would date it: its module, and its Filling below, had their say first and
	// may take the date of the basis for an empty one.
	const ibAppMetaId date = GetMetaObject()->GetDocumentDate()->GetAppMetaId();
	if (m_newObject && GetObjectValue(date).IsEmpty())
		SetObjectValue(date, ibValueSystemFunction::CurrentDate());
	return true;
}

bool ibValueRecordDataObjectRecorderRef::InitializeObject(ibValueRecordDataObjectRef* source, bool generate)
{
	ibRuntimeModuleDataObject::SetParent(ibSession::EditModuleManagerFor(m_metaObject->GetMetaData()));
	ibRecorderRegister* recordSet = m_registerRecords;
	BindExportVariable(ibT("RegisterRecords"), recordSet);
	ibRecorderRegister* sequenceSet = m_sequenceRecords;
	BindExportVariable(ibT("Sequences"), sequenceSet);
	if (!ibValueRecordDataObjectRef::InitializeObject(source, generate))
		return false;
	if (m_newObject)
		SetPosted(false);   // …a copy is not posted either (above)
	const ibAppMetaId date = GetMetaObject()->GetDocumentDate()->GetAppMetaId();
	if (m_newObject && GetObjectValue(date).IsEmpty())
		SetObjectValue(date, ibValueSystemFunction::CurrentDate());
	return true;
}

bool ibValueRecordDataObjectRecorderRef::WriteObject(ibDocumentWriteMode writeMode, ibDocumentPostingMode postingMode)
{
	// ⭐ A LOAD IS WRITTEN AS IT IS GIVEN (DataExchange.Load, #352): the document and its posted mark as they come —
	// no check, no number and no date of its own, nothing of its posting. Its movements are loaded on their own, each
	// set by itself, after it.
	const bool load = IsDataExchange();

	// Scaffold via Phase A Begin/CommitWriteScope. Per-recorder middle:
	// BeforeWrite(wm, pm) + the posted mark (SetPosted) + SetNew
	// Number codegen + the date of a new one + SaveData +
	// register cascade (CreateRecordSet for new, Posting/UndoPosting
	// scripts + WriteRecordSet/DeleteRecordSet) + OnWrite.
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginWriteScope(scope)) return true;
	ibWriteScope objectScope(*this);   // a refusal below leaves the recorder as it was, posted mark and sets included (commonObject.h)

	// Asked so an OPEN window hears the write — each event after the object's (#770) — and is told afterwards: see
	// ibFormToNotify (backend_form.h). A server has none, and that is not a reason for a write to fail.
	ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });
	const bool newObject = IsNewObject();

	// Every failure below says WHICH STAGE refused and on WHICH OBJECT. A posting run walks a long
	// chain — handler, row, movements per register, handler again — and "failed to write object in
	// db!" for all of them tells the user nothing about where to look. A cancel raised by script is
	// also reported as a cancel, not as a database failure: nothing went wrong in the DB there.
	//
	// A refusal is the exception and nothing else: the connection scope rolls the transaction back as it
	// unwinds, and the object scope puts the object back. (Each branch used to reset the number and roll back by hand
	// before raising - twelve copies, and every road that left by an exception of its own missed both.)
	const auto refuse = [this](const ibString& stage) -> bool {
		ibBackendException::Error(stage, GetSourceCaption());
		return false;
	};

	{
		// ⭐ THE MODES ARE THE HANDLER'S TO CHANGE, AS CANCEL IS (#895): what it leaves is how the write goes on — an
		// order not closed yet is only written when somebody posts it, a closed one is posted when somebody writes it.
		// A load is written as it is given.
		ibValue cancel = false;
		ibValue writeModeValue = ibValue::CreateEnumObject<ibValueEnumDocumentWriteMode>(writeMode);
		ibValue postingModeValue = ibValue::CreateEnumObject<ibValueEnumDocumentPostingMode>(postingMode);
		ExecAsEvent(ibT("BeforeWrite"), cancel, writeModeValue, postingModeValue);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("BeforeWrite"), cancel, writeModeValue, postingModeValue);
		if (cancel.GetBoolean())
			return refuse(_("%s: writing cancelled by the BeforeWrite handler"));
		if (!load) {
			writeMode = writeModeValue.ConvertToEnumValue<ibDocumentWriteMode>();
			postingMode = postingModeValue.ConvertToEnumValue<ibDocumentPostingMode>();
		}
		// A plain Write leaves the mark as it is; posting and undoing it set it.
		if (writeMode != ibDocumentWriteMode::ibDocumentWriteMode_Write)
			SetPosted(writeMode == ibDocumentWriteMode::ibDocumentWriteMode_Posting);
	}

	// What a posting meets is asked of the mode the write goes on in, once it is known.
	if (!load && writeMode == ibDocumentWriteMode::ibDocumentWriteMode_Posting) {
		// A recorder marked for deletion is not posted.
		if (GetValueByMetaId(GetMetaObject()->GetDataDeletionMark()->GetAppMetaId()).GetBoolean())
			return refuse(_("%s cannot be posted: it is marked for deletion"));
		// A posting in real time is a posting NOW: the document takes the moment it is posted as its date, so Posting
		// sees the date its movements are written with. A regular posting keeps the date the document has — that is
		// how one is posted back-dated — and so does a posting its BeforeWrite turned into a plain write.
		if (postingMode == ibDocumentPostingMode::ibDocumentPostingMode_RealTime)
			SetValueByMetaId(GetMetaObject()->GetDocumentDate()->GetAppMetaId(), ibValueSystemFunction::CurrentDate());
	}

	// One dating, before the number. The series and the stored date are the same period, for a
	// periodic document and for one that is not. The date is the recorder's own (its metaobject
	// declares it beside the number), so no leaf is asked.
	if (newObject && !load) {
		ibValueMetaObjectAttributePredefined* const date = GetMetaObject()->GetDocumentDate();
		if (GetValueByMetaId(date->GetAppMetaId()).IsEmpty())
			SetValueByMetaId(date->GetAppMetaId(), ibValueSystemFunction::CurrentDate());
	}

	if (!load && !IsSetUniqueIdentifier()) {
		ibValue prefix = ibEmptyString, standartProcessing = true;
		ExecAsEvent(ibT("SetNewNumber"), prefix, standartProcessing);
		if (standartProcessing.GetBoolean())
			GenerateUniqueIdentifier(prefix.GetString());
	}

	if (!SaveData())
		return refuse(_("%s: failed to save the object data"));

	if (newObject) {
		// No movement of it is stored yet: its sets write without locking and deleting what is not there (measured
		// 2026-11-16: a SELECT … WITH LOCK and a DELETE per register per new document, a quarter of its posting's queries).
		m_registerRecords->CreateRecordSet(/*newRecorder*/ true);
		m_sequenceRecords->CreateRecordSet();
	}

	// Posting / UndoPosting cascade — scripts then the matching
	// register set Write/Delete. The cascade rides under this recorder's
	// row-lock from BeginWriteScope, so concurrent re-posts on the same
	// recorder serialise here.
	if (!load && writeMode == ibDocumentWriteMode::ibDocumentWriteMode_Posting) {
		// ⭐⭐ A POSTING AGAIN STARTS FROM A BASE WITHOUT THIS DOCUMENT'S OWN MOVEMENTS. The handler reads the
		// base to compute what it writes — a correction reads the pieces of the record it corrects — and
		// what it read used to include what this very document wrote the last time: its own storno still
		// took the corrected record out of force, and the second posting of a payroll counted 0 days where
		// the first had counted the month (the 40 000-employee bench, 2026-09-11). So they go first, in this
		// transaction and through the door undoing a posting uses; the handler then writes the document's
		// movements from nothing. A register the handler leaves alone therefore keeps none — its movements
		// are what its handler writes. (A set somebody filled or read before the write is left as it is; and whether
		// they are cleared at all is the document's to say — PrepareRecordSet asks it.)
		// ⭐ ANY STORED DOCUMENT, NOT ONLY A POSTED ONE (2026-12-16): a plain write stores the sets changed by hand, so a
		// document written and never posted holds movements too, and its first posting starts from nothing as well.
		// Of a new one nothing is deleted - nothing is stored under it.
		objectScope.BeginPosting();
		if (!PrepareRecordSet(m_registerRecords, newObject))
			return refuse(_("%s: failed to clear the movements of the previous posting"));
		// …and the registrations of the previous posting, by the same rule and in the same transaction.
		if (!PrepareRecordSet(m_sequenceRecords, newObject))
			return refuse(_("%s: failed to clear the registrations of the previous posting"));

		ibValue cancel = false;
		ExecAsEvent(ibT("Posting"), cancel,
			ibValue::CreateEnumObject<ibValueEnumDocumentPostingMode>(postingMode));
		if (cancel.GetBoolean())
			return refuse(_("%s: posting cancelled by the Posting handler"));

		// The cascade names the failing register itself (and lets its own exception through);
		// this only covers a silent false from the fan-out.
		if (!WriteRecordSet(m_registerRecords))
			return refuse(_("%s: failed to write the register movements"));
		// …and the registrations the handler filled — written here, where each set moves its own
		// sequence's border (ibValueRecordSetObjectSequence::WriteRecordSet).
		if (!WriteRecordSet(m_sequenceRecords))
			return refuse(_("%s: failed to write the sequence registrations"));
	}
	else if (!load && writeMode == ibDocumentWriteMode::ibDocumentWriteMode_UndoPosting) {
		ibValue cancel = false;
		ExecAsEvent(ibT("UndoPosting"), cancel);
		if (cancel.GetBoolean())
			return refuse(_("%s: undo posting cancelled by the UndoPosting handler"));
		// Undone, a posting takes its movements with it, unless the document says Never.
		const bool kept = GetMetaObject()->GetRegisterRecordsDeletion() == ibDocumentRecordsDeletion::ibDocumentRecordsDeletion_Never;
		if (!kept && !m_registerRecords->DeleteRecordSet())
			return refuse(_("%s: failed to clear the register movements"));
		if (!kept && !m_sequenceRecords->DeleteRecordSet())
			return refuse(_("%s: failed to clear the sequence registrations"));
	}
	// ⭐ A PLAIN WRITE WRITES THE SETS CHANGED BY HAND (Max, 2026-12-16): posting is where code fills the sets, not the
	// only road they reach the base by - a correction of register records is never posted and writes its movements all
	// the same. Only the changed ones, each replacing what this document holds in its register (WriteRecordSet asks).
	else if (!load && writeMode == ibDocumentWriteMode::ibDocumentWriteMode_Write) {
		if (!WriteRecordSet(m_registerRecords))
			return refuse(_("%s: failed to write the register movements"));
		if (!WriteRecordSet(m_sequenceRecords))
			return refuse(_("%s: failed to write the sequence registrations"));
		// A set of the last posting corrected by hand is the person's since.
		std::erase_if(m_postedRecords, [this](const ibAppMetaId& id) { return m_writtenRecords.contains(id); });
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnWrite"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("OnWrite"), cancel);
		if (cancel.GetBoolean())
			return refuse(_("%s: writing cancelled by the OnWrite handler"));
	}

	// Posting / UndoPosting audit. Layered on top of the generic
	// record.saved that CommitWriteScope emits — admin sees BOTH the
	// row change and the posting state change as distinct events.
	// Plain ibDocumentWriteMode_Write skips this — the generic
	// record.* audit covers it.
	if (ibLog && ibLog->IsEnabled(ibLogLevel::Audit)
	    && writeMode != ibDocumentWriteMode::ibDocumentWriteMode_Write)
	{
		const ibString refGuid = m_reference_impl
			? ibGuid(m_reference_impl->m_guid).str() : ibString();
		const ibAppMetaId refMetaId = m_metaObject != nullptr
			? m_metaObject->GetAppMetaId() : ibAppMetaId();   // type from the metaObject, not the key bytes
		const ibString evt = (writeMode == ibDocumentWriteMode::ibDocumentWriteMode_Posting)
			? ibT("posted") : ibT("unposted");
		ibLog->Audit(ibT("document"), evt, GetSourceCaption(), refGuid, refMetaId);
	}

	CommitWriteScope(scope, objectScope, valueForm, newObject);
	m_registerRecords->RefreshRecordSet();
	m_sequenceRecords->RefreshRecordSet();
	return true;
}

ibValueRecordDataObjectRecorderRef::ibWriteScope::~ibWriteScope()
{
	if (IsCommitted())
		return;
	m_recorder.SetPosted(m_wasPosted);   // the posting never became durable, and its mark goes with it
	m_recorder.RestoreRecordSet(m_recorder.m_registerRecords, m_posting);
	m_recorder.RestoreRecordSet(m_recorder.m_sequenceRecords, m_posting);
}

bool ibValueRecordDataObjectRecorderRef::PrepareRecordSet(ibRecorderRegister* records, bool newObject)
{
	// Of a new document nothing is stored to delete.
	const bool deleteStored = !newObject
		&& GetMetaObject()->GetRegisterRecordsDeletion() == ibDocumentRecordsDeletion::ibDocumentRecordsDeletion_Automatically;
	for (const auto& [id, record] : records->m_records) {
		// The mirror of WriteRecordSet's rule: a set that says it is modified holds rows somebody put there,
		// and it replaces what is stored when it is written — the delete would only take its flag away.
		// ⭐ …AND A SET READ IS THE PERSON'S (Max, 2026-12-17): the one a form shows (GetValueBySourceHop) or a script read
		// is what goes with the document - emptied, the lines a person typed and wrote went at the next posting, as a
		// document with no handler adds none. A handler filling the same register works on it as it stands, and
		// empties it first (Clear) to replace it.
		// 🛑 …BUT NOT ONE THE LAST POSTING FILLED: a write leaves a set as read as a Read does, so the lines the handler had
		// put there passed for the person's, and the same document object posted twice wrote every movement twice
		// (measured 2026-12-23: 800 lines, then 1 600, in all five registers). It was given empty then, and is now, unless
		// somebody has changed it since.
		if (record->IsModified() || (record->Selected() && !m_postedRecords.contains(id))) {
			m_postedRecords.erase(id);
			continue;
		}
		m_postedRecords.insert(id);
		if (deleteStored && !record->DeleteRecordSet())
			ibBackendException::Error(_("Failed to clear the movements of register '%s'"),
				record->GetMetaObject()->GetSynonym());
		// ⭐ THE HANDLER FILLS AN EMPTY SET, IN EVERY MODE: one left here nobody read and nobody changed, so no line of it
		// is one a person sees. Emptied, not flagged changed: a register the handler leaves alone is not written, and what
		// it stores stays as the mode says.
		record->Clear();
	}
	return true;
}

bool ibValueRecordDataObjectRecorderRef::WriteRecordSet(ibRecorderRegister* records)
{
	for (const auto& [id, record] : records->m_records)
		if (record->IsModified())
			m_writtenRecords.insert(id);
	return records->WriteRecordSet();
}

// ⭐ A DOCUMENT REFUSED LEAVES ITS SETS AS IT TOOK THEM. The rows went back with the transaction and the sets did not: what
// a cancelled handler had put in one stood there as somebody's change, and posting again added to it; and a set of the
// person's written before another register refused said it was stored, and was written no more.
void ibValueRecordDataObjectRecorderRef::RestoreRecordSet(ibRecorderRegister* records, bool posting)
{
	for (const auto& [id, record] : records->m_records) {
		if (posting && m_postedRecords.contains(id)) {
			record->Clear();
			record->Modify(false);
			record->m_selected = ibValueRecordSetObject::ibSelection::NotSelected;   // what the base holds is the next write's to clear
		}
		else if (m_writtenRecords.contains(id))
			record->Modify(true);
	}
}

void ibValueRecordDataObjectRecorderRef::SetDeletionMark(bool deletionMark)
{
	// Recorder-flavour of the deletion-mark algorithm: same as the
	// catalog/charts path (set the flag + SaveModify) but with an
	// up-front un-post so the row's movements clear before the mark
	// lands. UndoPosting is a no-op for non-posted recorders via the
	// IsPosted / SetPosted hooks.
	if (m_newObject)
		return;
	WriteObject(ibDocumentWriteMode::ibDocumentWriteMode_UndoPosting,
	             ibDocumentPostingMode::ibDocumentPostingMode_Regular);
	ibValueRecordDataObjectRef::SetDeletionMark(deletionMark);
}

bool ibValueRecordDataObjectRecorderRef::DeleteObject()
{
	// Scaffold via Phase A Begin/CommitDeleteScope. Per-recorder middle:
	// BeforeDelete + register-set DeleteRecordSet (cascading off this
	// recorder) + OnDelete + DeleteData. The register clear runs
	// BEFORE OnDelete + DeleteData so the recorder row exists for any
	// script side-effects and so the cascade uses recorder-level
	// row-locks for serialization.
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginDeleteScope(scope)) return true;

	// Asked so an OPEN window hears the deletion — each event after the object's (#770) — and is told afterwards: see
	// ibFormToNotify (backend_form.h). A server has none, and that is not a reason for a deletion to fail.
	ibBackendValueForm* const valueForm = ibFormToNotify([this] { return GetForm(); });

	// Stage-named failures, as on the write path: a delete that stops has a reason and a place.
	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeDelete"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("BeforeDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("%s: deletion cancelled by the BeforeDelete handler"),
				GetSourceCaption());
			return false;
		}
	}

	if (!m_registerRecords->DeleteRecordSet()) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("%s: failed to clear the register movements"),
			GetSourceCaption());
		return false;
	}
	// A deleted document takes its registrations with it, as it takes its movements — and each set
	// sends its sequence's border back before its rows go.
	if (!m_sequenceRecords->DeleteRecordSet()) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("%s: failed to clear the sequence registrations"),
			GetSourceCaption());
		return false;
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnDelete"), cancel);
		if (valueForm != nullptr)
			valueForm->ExecAsEvent(ibT("OnDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("%s: deletion cancelled by the OnDelete handler"),
				GetSourceCaption());
			return false;
		}
	}

	if (!DeleteData()) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("%s: failed to delete the object data"), GetSourceCaption());
		return false;
	}

	CommitDeleteScope(scope, valueForm);
	m_registerRecords->RefreshRecordSet();
	m_sequenceRecords->RefreshRecordSet();
	return true;
}

//***********************************************************************
//*						     metaData									*
//***********************************************************************




//***********************************************************************
//*                      Record key & set								*
//***********************************************************************

//////////////////////////////////////////////////////////////////////
//						  ibValueRecordKeyObject							//
//////////////////////////////////////////////////////////////////////

ibValueRecordKeyObject::ibValueRecordKeyObject(const ibValueMetaObjectRegisterData* metaObject) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_metaObject(metaObject)
{
	m_members.Bind(this, &ibValueRecordKeyObject::FillMembers);
}

ibValueRecordKeyObject::ibValueRecordKeyObject(const ibValueMetaObjectRegisterData* metaObject, const ibRowMetaValues& keyValues) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_metaObject(metaObject)
{
	m_members.Bind(this, &ibValueRecordKeyObject::FillMembers);
	// VERIFY completeness against the register's OWN dimensions: take each from the supplied row values, and FILL
	// a missing one with its typed-empty default (mirrors CreateUniqueKeyPair). So the caller can hand a WHOLE row
	// map — the key keeps only its dimensions and is always COMPLETE, whatever the row carried.
	if (metaObject != nullptr) {
		for (const auto* attr : metaObject->GetGenericDimensionArrayObject()) {
			const auto it = keyValues.find(attr->GetColumnId());
			m_keyValues.insert_or_assign(attr->GetColumnId(), it != keyValues.end() ? it->second : attr->CreateValue());
		}
	}
}

ibValueRecordKeyObject::~ibValueRecordKeyObject()
{
}

bool ibValueRecordKeyObject::IsEmpty() const
{
	for (auto value : m_keyValues) {
		const ibValue& cValue = value.second;
		if (!cValue.IsEmpty())
			return false;
	}

	return true;
}

ibClassId ibValueRecordKeyObject::GetClassType() const
{
	return m_metaObject->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordKey);
}

ibString ibValueRecordKeyObject::GetClassName() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordKey);
}

ibString ibValueRecordKeyObject::GetString() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordKey);
}

//////////////////////////////////////////////////////////////////////
//						  ibValueRecordManagerObject						//
//////////////////////////////////////////////////////////////////////

void ibValueRecordManagerObject::CreateEmptyKey()
{
	m_recordSet->CreateEmptyKey();
}

bool ibValueRecordManagerObject::InitializeObject(const ibValueRecordManagerObject* source, bool newRecord)
{
	if (!m_recordSet->InitializeObject(source ? source->GetRecordSet() : nullptr, newRecord))
		return false;

	if (!appData->StudioMode()) {
		if (!newRecord && !ReadData(m_objGuid)) {
			PrepareEmptyObject(source);
		}
		else if (newRecord) {
			PrepareEmptyObject(source);
		}
	}
	else {
		PrepareEmptyObject(source);
	}

	InvalidateNames();
	m_sourceExplorer->Clear();   // …and its fields described anew, as the external object's (InitializeObject above)

	//is Ok
	return true;
}

bool ibValueRecordManagerObject::InitializeObject(const ibUniqueKeyPair& key)
{
	if (!m_recordSet->InitializeObject(nullptr, true))
		return false;

	if (!appData->StudioMode()) {
		if (ReadData(key)) {
			m_recordSet->m_selected = ibValueRecordSetObject::ibSelection::NotSelected; // is new
			m_recordSet->Modify(true); // and modify
		}
		else {
			PrepareEmptyObject(nullptr);
		}
	}
	else {
		PrepareEmptyObject(nullptr);
	}

	InvalidateNames();

	//is Ok
	return true;
}

ibValuePtr<ibValueRecordManagerObject> ibValueRecordManagerObject::CopyRegisterValue()
{
	return m_metaObject->CreateRecordManagerObjectValue(this);
}

ibValueRecordManagerObject::ibValueRecordManagerObject(const ibValueMetaObjectRegisterData* metaObject, const ibUniqueKeyPair& uniqueKey) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_objGuid(uniqueKey),
m_metaObject(metaObject),
m_recordSet(m_metaObject->CreateRecordSetObjectValue(uniqueKey, false)), m_recordLine(nullptr)
{
}

ibValueRecordManagerObject::ibValueRecordManagerObject(const ibValueRecordManagerObject& source) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_objGuid(source.m_metaObject->CreateUniqueKeyPair()),
m_metaObject(source.m_metaObject),
m_recordSet(m_metaObject->CreateRecordSetObjectValue(source.m_recordSet, false)), m_recordLine(nullptr)
{
}

ibValueRecordManagerObject::~ibValueRecordManagerObject()
{
}

ibBackendValueForm* ibValueRecordManagerObject::GetForm() const
{
	if (!m_objGuid.isValid())
		return nullptr;
	// Same as the object's own GetForm above — asked plainly, and a process with no forms says so.
	if (m_recordSet->Selected())
		return ibBackendValueForm::FindFormBySourceUniqueKey(m_objGuid);
	return nullptr;
}

bool ibValueRecordManagerObject::IsEmpty() const
{
	// A record manager is empty while nothing is stored under its key.
	return !m_recordSet->Selected();
}

const ibSourceExplorer* ibValueRecordManagerObject::GetSourceExplorer() const
{
	if (!m_sourceExplorer->Reset(m_metaObject->GetMetaData()->GetFactoryCountChanges(),
		ibT("Ref"), _("Ref"), m_metaObject->GetAppMetaId(), GetClassType(), false, false))
		return m_sourceExplorer;   // built at this version of the metadata already — read as it is

	for (const auto object : m_metaObject->GetGenericAttributeArrayObject()) {
		m_sourceExplorer->AppendColumn(object, object->GetColumnId());
	}

	return m_sourceExplorer;
}

void ibValueRecordManagerObject::Modify(bool mod)
{
	// Same as the object's Modify — the record set is modified either way, and "there was nobody to
	// tell" is not a failure of the modification.
	ibBackendValueForm* const foundedForm =
		ibFormToNotify([this] { return ibBackendValueForm::FindFormBySourceUniqueKey(m_objGuid); });
	if (foundedForm != nullptr && foundedForm->IsShown())
		foundedForm->Modify(mod);

	m_recordSet->Modify(mod);
}

bool ibValueRecordManagerObject::IsModified() const
{
	return m_recordSet->IsModified();
}

// ibSourceDataObject hop gate — reads the id, then filters the pin by the field's LIVE declared type
// (FindAnyAttributeObjectByFilter -> GetTypeDesc): a composite field's UNDEFINED resolves to the pinned twin,
// a field retyped away from the pin does not. Empty type (attribute not found) skips the check.
bool ibValueRecordManagerObject::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	const ibAppMetaId id(hop.m_id);
	const bool got = GetValueByMetaId(id, out);
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return ibValueReferenceDataObject::CoerceHopType(hop, out, attribute != nullptr ? attribute->GetTypeDesc() : ibTypeDescription(), GetSourceMetaData()) || got;
}

// What a field says — as the record object answers (ibValueRecordDataObject::GetTypeLink), of the register's attribute.
const ibChoiceTypeLinkDescription& ibValueRecordManagerObject::GetTypeLink(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetTypeLink() : ibSourceDataObject::GetTypeLink(id);
}

const ibChoiceParameterLinksDescription& ibValueRecordManagerObject::GetChoiceParameterLinks(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceParameterLinks() : ibSourceDataObject::GetChoiceParameterLinks(id);
}

const ibChoiceParametersDescription& ibValueRecordManagerObject::GetChoiceParameters(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceParameters() : ibSourceDataObject::GetChoiceParameters(id);
}

const ibTranslateString& ibValueRecordManagerObject::GetFormat(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetFormat() : ibSourceDataObject::GetFormat(id);
}

ibString ibValueRecordManagerObject::GetMask(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetMask() : ibSourceDataObject::GetMask(id);
}

ibSelectMode ibValueRecordManagerObject::GetSelectMode(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetSelectMode() : ibSourceDataObject::GetSelectMode(id);
}

ibAppMetaId ibValueRecordManagerObject::GetChoiceForm(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->GetChoiceForm() : ibSourceDataObject::GetChoiceForm(id);
}

ibValue ibValueRecordManagerObject::AdjustValue(const ibSourceId& id, const ibValue& value) const
{
	const ibValueMetaObjectAttributeBase* attribute = GetMetaObject()->FindAnyAttributeObjectByFilter(id);
	return attribute != nullptr ? attribute->AdjustValue(value) : ibSourceDataObject::AdjustValue(id, value);
}

bool ibValueRecordManagerObject::SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal)
{
	// Read off the record after the write, for the reason given at ibValueRecordDataObjectRef::SetValueByMetaId.
	const ibValue before = ibValueRecordManagerObject::GetValueByMetaId(id);
	const bool result = m_recordLine->SetValueByMetaId(id, varMetaVal);
	if (!(before == ibValueRecordManagerObject::GetValueByMetaId(id)))
		ibValueRecordManagerObject::Modify(true);
	return result;
}

bool ibValueRecordManagerObject::GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	return m_recordLine->GetValueByMetaId(id, pvarMetaVal);
}

ibClassId ibValueRecordManagerObject::GetClassType() const
{
	return m_metaObject->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordManager);
}

ibString ibValueRecordManagerObject::GetClassName() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordManager);
}

ibString ibValueRecordManagerObject::GetString() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordManager);
}

/////////////////////////////////////////////////////////////////////

void ibValueRecordManagerObject::PrepareEmptyObject(const ibValueRecordManagerObject* source)
{
	m_recordLine = nullptr;

	if (source == nullptr) {
		m_recordLine = new ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine(
			m_recordSet,
			m_recordSet->GetItem(
				m_recordSet->AppendRow()
			)
		);
	}
	else if (source != nullptr) {
		m_recordLine = m_recordSet->GetRowAt(
			m_recordSet->GetItem(0)
		);
	}

	m_recordSet->Modify(source != nullptr);   // as a new object's: nobody has put anything in an empty one, and a copy is something already
}

//////////////////////////////////////////////////////////////////////
//						  ibValueRecordSetObject							//
//////////////////////////////////////////////////////////////////////

void ibValueRecordSetObject::CreateEmptyKey()
{
	m_keyValues.clear();
	for (const auto object : m_metaObject->GetGenericDimensionArrayObject()) {
		if (object->IsDeleted())
			continue;
		m_keyValues.insert_or_assign(
			object->GetColumnId(), object->CreateValue()
		);
	}
}

bool ibValueRecordSetObject::InitializeObject(const ibValueRecordSetObject* source, bool newRecord)
{
	if (!m_metaObject->AccessRight_Read()) {
		ibBackendAccessException::Error(ibString::Format(_("reading register '%s'"), m_metaObject->GetSynonym()));
		return false;
	}

	ibValueModuleManager* moduleManager = ibSession::EditModuleManagerFor(m_metaObject->GetMetaData());
	ibASSERT(moduleManager);

	ibRuntimeModuleDataObject::SetParent(moduleManager);
	BindContextVariable(thisObject, this);                   // contextual
	BindExportVariable(ibT("Filter"), m_recordSetKeyValue);  // exported — register filter/key
	BindExportVariable(ibT("DataExchange"), m_dataExchange); // exported — the exchange flag, as an object's
	BindExportVariable(ibT("AdditionalProperties"), &m_additionalProperties); // exported — as an object's

	try {
		Compile();
	}
	catch (const ibCoreException&) {
		if (!appData->StudioMode())
			throw;
		return false;
	};

	// ⭐ A SET STARTS AS ITS REGISTER STANDS, as an object does (PrepareEmptyObject): its columns made anew from the
	// metaobject, and no lines but the source's. In the studio the set a question is asked of is the module's one shape
	// (CreateRecordSetObjectRegValue), initialised again when the register changes (OnReloadMetaObject); its column map,
	// built once in the ctor, did not have a field added since — a link could neither name it nor read it — and every
	// record manager made of it added one more line to it (2026-12-16).
	// The names of its lines and the empty line a new one copies are made of the columns, so both are made again, as
	// a value table's are when its columns change (ibValueTable::OnColumnsChanged).
	m_recordColumnCollection = new ibValueRecordSetObjectRegisterColumnCollection(this);
	Storage().SetColumns(m_recordColumnCollection);
	m_methodHelperReturnLine.Invalidate();
	InvalidateNewRow();
	ibValueModelStorage::Clear(false);

	if (source != nullptr) {
		for (long row = 0; row < source->GetRowCount(); row++) {
			ibComposerNode* node = source->GetViewData<ibComposerNode>(source->GetItem(row));
			ibASSERT(node);
			ibValueModelStorage::Append(new ibComposerNode(*node), false);
		}
	}

	if (!appData->StudioMode()) {
		if (!newRecord) ReadData();
	}

	if (!appData->StudioMode()) {
		ibASSERT(m_procUnit == nullptr);
		InitializeRuntime();
		// Descriptor parent cascades both compile and procUnit parents.
		ibRuntimeModuleDataObject::SetParent(moduleManager);
		Execute();
	}

	InvalidateNames();

	//is Ok
	return true;
}

///////////////////////////////////////////////////////////////////////////////////

ibValuePtr<ibValueRecordSetObject> ibValueRecordSetObject::CopyRegisterValue()
{
	return m_metaObject->CreateRecordSetObjectValue(this);
}

///////////////////////////////////////////////////////////////////////////////////

ibValueRecordSetObject::ibValueRecordSetObject(const ibValueMetaObjectRegisterData* metaObject, const ibUniqueKeyPair& uniqueKey) : ibValueModuleDataObject(metaObject != nullptr ? metaObject->GetObjectModule() : nullptr),
m_objModified(false), m_selected(ibSelection::NotSelected),
// ⭐⭐ A SET MADE WITHOUT A KEY HAS NO FILTER AT ALL — not a filter of empty values.
//
// The filter's `Use` IS the key's PRESENCE here: setting Use = True inserts the entry, False erases
// it, and reading Use asks whether it is in the map. Seeding every dimension with an empty value
// therefore turned every filter ON, with nothing in it — so a set built and written from a script
// stored blank keys over whatever its lines held (an information register took year 0001 and an
// all-zero reference, and the second line collided with the first on the unique index).
//
// Nothing is lost by starting empty: a caller who wants to address the set says so — Filter.X.Set(v)
// — and a set read by key gets its pair handed in.
m_keyValues(uniqueKey.IsOk() ? ibRowMetaValues(uniqueKey) : ibRowMetaValues()), m_metaObject(metaObject),
m_recordColumnCollection(new ibValueRecordSetObjectRegisterColumnCollection(this)), m_recordSetKeyValue(new ibValueRecordSetObjectRegisterKeyValue(this)),
m_dataExchange(new ibValueDataExchange()), m_additionalProperties(new ibValueStructure())
{
	// The composer knows what it reads from the start — the columns, and the register's application (see
	// ibValueTabularSectionDataObjectBase).
	Storage().SetColumns(m_recordColumnCollection);
	GetModelComposer().SetMetaData(m_metaObject != nullptr ? m_metaObject->GetMetaData() : nullptr);
	m_members.Bind(this, &ibValueRecordSetObject::FillRecordSetMembers);
}

ibValueRecordSetObject::ibValueRecordSetObject(const ibValueRecordSetObject& source) : ibValueModuleDataObject(source.GetMetaForCompile()),
m_objModified(true), m_selected(ibSelection::NotSelected), m_lockForUpdate(source.m_lockForUpdate),
m_keyValues(source.m_keyValues), m_metaObject(source.m_metaObject),
m_recordColumnCollection(new ibValueRecordSetObjectRegisterColumnCollection(this)), m_recordSetKeyValue(new ibValueRecordSetObjectRegisterKeyValue(this)),
m_dataExchange(new ibValueDataExchange()), m_additionalProperties(new ibValueStructure())
{
	Storage().SetColumns(m_recordColumnCollection);   // as above
	GetModelComposer().SetMetaData(m_metaObject != nullptr ? m_metaObject->GetMetaData() : nullptr);
	m_members.Bind(this, &ibValueRecordSetObject::FillRecordSetMembers);
	for (long row = 0; row < source.GetRowCount(); row++) {
		ibComposerNode* node = source.GetViewData<ibComposerNode>(source.GetItem(row));
		ibASSERT(node);
		ibValueModelStorage::Append(new ibComposerNode(*node), false);
	}
}

ibValueRecordSetObject::~ibValueRecordSetObject()
{
}

// A property's data is what it is appended with: given none, it gets no place on its binder's level, as a method does,
// and answers ibNOT_FOUND.
enum prop
{
	ePropLockForUpdate = 0,
};

// A method's data is its place on its binder's level, counted from 0 — this order IS FillRecordSetMembers' order.
enum recordSetFunc
{
	eFuncTotal = 0,
	eFuncUnloadColumn,
	eFuncFindRows,
	eFuncDelete,
};

void ibValueRecordSetObject::FillRecordSetMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("LockForUpdate"), ePropLockForUpdate);

	helper.AppendFunc(ibT("Total"), 1, ibT("Total(columnName : string) : number"));
	helper.AppendFunc(ibT("UnloadColumn"), 1, ibT("UnloadColumn(columnName : string) : array"));
	helper.AppendFunc(ibT("FindRows"), 1, ibT("FindRows(filter : structure) : array"));
	helper.AppendFunc(ibT("Delete"), 1, ibT("Delete(record : record or index)"));
}

bool ibValueRecordSetObject::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueRecordSetObject::FillRecordSetMembers))
	{
	case eFuncTotal:
		pvarRetValue = TotalOf(paParams[0]->GetString());
		return true;
	case eFuncUnloadColumn:
		pvarRetValue = UnloadColumn(paParams[0]->GetString());
		return true;
	case eFuncFindRows:
		pvarRetValue = FindRows(*paParams[0]);
		return true;
	case eFuncDelete:
		// A record of this set or its place, as a value table's Delete takes a row (StorageRowOf).
		DeleteValue(ibDataViewItem(StorageRowOf(*paParams[0])));
		return true;
	}
	return ibValueModuleDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

bool ibValueRecordSetObject::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueRecordSetObject::FillRecordSetMembers) == ePropLockForUpdate) {
		m_lockForUpdate = varPropVal.GetBoolean();
		return true;
	}
	return ibValueModuleDataObject::SetPropVal(lPropNum, varPropVal);
}

bool ibValueRecordSetObject::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueRecordSetObject::FillRecordSetMembers) == ePropLockForUpdate) {
		pvarPropVal = m_lockForUpdate;
		return true;
	}
	return ibValueModuleDataObject::GetPropVal(lPropNum, pvarPropVal);
}

void ibValueRecordSetObject::DeleteValue(const ibDataViewItem& row)
{
	ibComposerNode* node = row.IsOk() ? StorageRowOf(row) : nullptr;
	if (node == nullptr)
		return;
	ibValueModelStorage::Remove(node, !ibBackendException::IsEvalMode());
	Modify(true);
}

//----------------------------------------------------------------------
// Phase B template-method Write/Delete for register-set leaves.
// Accumulation / Accounting / Information are byte-identical mod
// SaveData / DeleteData (virtual). The base owns this scaffold;
// subclasses inherit it verbatim and override only SaveData /
// DeleteData with their per-type UPSERT / DELETE SQL.
//----------------------------------------------------------------------

bool ibValueRecordSetObject::WriteRecordSet(bool replace, bool clearTable)
{
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginRecordSetWriteScope(scope)) return true;

	// Replacing — whether the set replaces what its filter holds — is the second argument of both write events,
	// as every record set's module declares it (a sequence's declared it alone, and was handed Cancel only).
	ibValue replacing = replace;
	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeWrite"), cancel, replacing);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("Register '%s': writing cancelled by the BeforeWrite handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	// SaveData already reports a failed fill check per line ("The %s is required on line %i");
	// this names the register whose rows could not be stored.
	if (!SaveData(replace, clearTable)) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("Register '%s': failed to store the records"),
			m_metaObject->GetSynonym());
		return false;
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnWrite"), cancel, replacing);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("Register '%s': writing cancelled by the OnWrite handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	CommitRecordSetScope(scope);
	return true;
}

bool ibValueRecordSetObject::DeleteRecordSet()
{
	ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	if (!BeginRecordSetDeleteScope(scope)) return true;

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("BeforeDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("Register '%s': deletion cancelled by the BeforeDelete handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	if (!DeleteData()) {
		scope.SafeRollBackTransaction();
		ibBackendException::Error(_("Register '%s': failed to delete the records"),
			m_metaObject->GetSynonym());
		return false;
	}

	{
		ibValue cancel = false;
		ExecAsEvent(ibT("OnDelete"), cancel);
		if (cancel.GetBoolean()) {
			scope.SafeRollBackTransaction();
			ibBackendException::Error(_("Register '%s': deletion cancelled by the OnDelete handler"),
				m_metaObject->GetSynonym());
			return false;
		}
	}

	CommitRecordSetScope(scope);
	// ⭐ GONE FROM THE BASE, GONE FROM THE SET (Max, 2026-12-17): it holds what is stored - its lines left in it stood on
	// a form after its document's posting was undone, until the form was opened again. Once the delete is durable: a
	// handler that refused it leaves them, as the base keeps them. Emptied, not flagged changed: a write after it has
	// nothing of them to put back.
	Clear();
	return true;
}

bool ibValueRecordSetObject::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	long index = varKeyValue.GetUInteger();
	if (index >= GetRowCount() && !appData->StudioMode()) {
		ibBackendRuntimeException::Error(_("Array index out of bounds"));
		return false;
	}
	pvarValue = new ibValueRecordSetObjectRegisterReturnLine(this, GetItem(index));
	return true;
}

ibClassId ibValueRecordSetObject::GetClassType() const
{
	return m_metaObject->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet);
}

ibString ibValueRecordSetObject::GetClassName() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet);
}

ibString ibValueRecordSetObject::GetString() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet);
}

#include "backend/system/value/valueTable.h"

bool ibValueRecordSetObject::LoadDataFromTable(ibValueModel* srcTable)
{
	// No table (Load handed something else) loads nothing, as the section's Load answers it.
	ibValueModelColumnCollection* colData = srcTable != nullptr ? srcTable->GetColumnCollection() : nullptr;

	if (colData == nullptr)
		return false;
	std::vector<ibString> columnName;
	// EVERY column of the table's — the `- 1` here left its last one unread, and wrapped round on a table of none
	// (2026-12-02; the section's own Load had none).
	for (unsigned int idx = 0; idx < colData->GetColumnCount(); idx++) {
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colData->GetColumnInfo(idx);
		ibASSERT(colInfo);
		if (m_recordColumnCollection->GetColumnByName(colInfo->GetColumnName()) != nullptr) {
			columnName.push_back(colInfo->GetColumnName());
		}
	}
	unsigned int rowCount = srcTable->GetRowCount();
	for (unsigned int row = 0; row < rowCount; row++) {
		const ibDataViewItem& srcItem = srcTable->GetItem(row);
		const ibDataViewItem& dstItem = GetItem(AppendRow());
		for (auto colName : columnName) {
			ibValue cRetValue;
			if (srcTable->GetValueByMetaId(srcItem, srcTable->GetColumnIdByName(colName), cRetValue)) {
				const ibModelId id = GetColumnIdByName(colName);
				if (id != ibNOT_FOUND) SetValueByMetaId(dstItem, id, cRetValue);
			}
		}
	}

	return true;
}

ibValuePtr<ibValueModel> ibValueRecordSetObject::SaveDataToTable() const
{
	const ibValuePtr<ibValueModelTable> valueTable = ibValue::CreateObject<ibValueModelTable>();

	ibValueModelColumnCollection* colData = valueTable->GetColumnCollection();
	// EVERY column of the set's: the `- 1` dropped the one with the highest id, whichever that was (2026-12-02).
	for (unsigned int idx = 0; idx < m_recordColumnCollection->GetColumnCount(); idx++) {
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = m_recordColumnCollection->GetColumnInfo(idx);
		ibASSERT(colInfo);
		ibValueModelColumnCollection::ibValueModelColumnInfo* newColInfo = colData->AddColumn(
			colInfo->GetColumnName(), colInfo->GetColumnType(), colInfo->GetColumnCaption(), colInfo->GetColumnWidth()
		);
		newColInfo->SetColumnId(colInfo->GetColumnId());
	}
	valueTable->InvalidateNames();
	for (long row = 0; row < GetRowCount(); row++) {
		const ibDataViewItem& srcItem = GetItem(row);
		const ibDataViewItem& dstItem = valueTable->GetItem(valueTable->AppendRow());
		for (unsigned int col = 0; col < colData->GetColumnCount(); col++) {
			ibValue cRetValue;
			ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colData->GetColumnInfo(col);
			ibASSERT(colInfo);
			if (GetValueByMetaId(srcItem, colInfo->GetColumnId(), cRetValue)) {
				const ibModelId id = GetColumnIdByName(colInfo->GetColumnName());
				if (id != ibNOT_FOUND) valueTable->SetValueByMetaId(dstItem, id, cRetValue);
			}
		}
	}

	return valueTable;
}

// The columns come from the set's OWN column map — each column-info is its attribute's source-column descriptor; as a
// tabular section's (tabularSection.cpp).
const ibSourceDataObject::ibSourceExplorer* ibValueRecordSetObject::GetSourceExplorer() const
{
	ibSourceExplorer& table =
		m_sourceExplorer->Reset(GetClassName(), GetClassName(), ibNOT_FOUND, GetClassType(), /*tableSection*/true);
	for (const auto& [id, column] : m_recordColumnCollection->m_listColumnInfo) {
		if (column != nullptr)
			table.AppendColumn(column, id);
	}
	return m_sourceExplorer;
}

// What a column says — asked of the attribute the set's own column map holds, the one its write finds it by.
const ibChoiceTypeLinkDescription& ibValueRecordSetObject::GetTypeLink(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetTypeLink() : ibSourceDataObject::GetTypeLink(id);
}

const ibChoiceParameterLinksDescription& ibValueRecordSetObject::GetChoiceParameterLinks(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceParameterLinks() : ibSourceDataObject::GetChoiceParameterLinks(id);
}

const ibChoiceParametersDescription& ibValueRecordSetObject::GetChoiceParameters(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceParameters() : ibSourceDataObject::GetChoiceParameters(id);
}

const ibTranslateString& ibValueRecordSetObject::GetFormat(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetFormat() : ibSourceDataObject::GetFormat(id);
}

ibString ibValueRecordSetObject::GetMask(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetMask() : ibSourceDataObject::GetMask(id);
}

ibSelectMode ibValueRecordSetObject::GetSelectMode(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetSelectMode() : ibSourceDataObject::GetSelectMode(id);
}

ibAppMetaId ibValueRecordSetObject::GetChoiceForm(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceForm() : ibSourceDataObject::GetChoiceForm(id);
}

ibValue ibValueRecordSetObject::AdjustValue(const ibSourceId& id, const ibValue& value) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->AdjustValue(value) : ibSourceDataObject::AdjustValue(id, value);
}

// The columns linked to `edited`, in one walk over the set's own column map — each judged by its attribute's link
// and parameters, as the record object judges its fields (ibValueRecordDataObject::GetLinked). The table's road
// (ibValueModel::GetLinked) takes the columns by index, and an index into this map is a walk from its start: every
// cell a posting pass wrote into a register line paid a square of map steps (2026-11-16, the sampler on a million
// rows: 9 % of posting).
std::vector<ibSourceId> ibValueRecordSetObject::GetLinked(const ibSourceId& edited) const
{
	std::vector<ibSourceId> linked;
	const ibSourceDescription changed(edited);
	for (const auto& [id, column] : m_recordColumnCollection->m_listColumnInfo) {
		const ibValueMetaObjectAttributeBase* attribute = column->GetAttribute();
		if (id != edited && ibChoiceLinkResolver::IsLinked(attribute->GetTypeLink(), attribute->GetChoiceParameterLinks(), changed))
			linked.push_back(id);
	}
	return linked;
}

bool ibValueRecordSetObject::SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal)
{
	// ⭐ A LINE THAT EXISTS IS WRITTEN, IN THE STUDIO TOO — as a tabular section's row is
	// (ibValueTabularSectionDataObjectBase::SetValueByMetaId): the studio's shape of a line has no node.
	ibComposerNode* node = GetViewData<ibComposerNode>(item);
	if (node == nullptr)
		return false;

	// The set's own column map, not a walk of the metaobject's children: a value set in a line is the
	// commonest thing a posting does — 72 234 movements a payroll, several fields each.
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	if (attribute == nullptr)
		return false;

	// 🛑 A LINE THAT WAS CHANGED MAKES ITS SET CHANGED. The posting pass writes only the sets
	// that say they are modified (ibRecorderRegister::WriteRecordSet — a set already written as
	// it stands must not be written again, because that write replaces). Adding and clearing
	// said so; changing a value in a line did not. MEASURED 2026-09-10 on a payroll document:
	// the handler wrote its lines, asked the base, read them back and put the results in — and
	// the pass skipped the set as unmodified, so every result stayed 0 with the document posted
	// and no word. Reading fills the lines past this door (AppendTableValue), so a set fresh from
	// the database still answers "not modified".
	// …and narrowed by the field's link, with THIS LINE as the holder: a resource typed by a
	// kind column takes the type of the kind standing in the same record, not in some other
	// one (choiceLinkResolver.h). A set written by a posting pass is exactly the road that
	// has no control on it.
	ibValue settled;
	if (!ibChoiceLinkResolver::Adjust(ibChoiceHolder(this, item), attribute->GetTypeLink(), varMetaVal, settled))
		settled = attribute->AdjustValue(varMetaVal);

	ibValue previous;
	const bool changed = !node->GetValue(id, previous) || !(previous == settled);

	const bool set = node->SetValue(id, settled, true);
	if (set) {
		// …and this record's other cells that were chosen within this one go with it — THIS
		// record, not the set: a kind column changed in one line says nothing about another.
		//
		// ⚠ ON A CHANGE, NOT ON A WRITE (see the object's own write, above in this file).
		if (changed) {
			ibChoiceHolder holder(this, item);
			ibChoiceLinkResolver::ClearLinked(holder, id);
		}
		Modify(true);
	}
	return set;
}

bool ibValueRecordSetObject::GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	// A line that exists answers with its cell, in the studio too (SetValueByMetaId above says why)…
	ibComposerNode* node = GetViewData<ibComposerNode>(item);
	if (node != nullptr)
		return node->GetValue(id, pvarMetaVal);

	// …and the studio's shape of a line, which has none, with the field's empty value: what it holds.
	if (appData->StudioMode()) {
		const ibValueMetaObjectAttributeBase* attribute = m_metaObject->FindAnyAttributeObjectByFilter(id);
		if (attribute != nullptr) {
			pvarMetaVal = attribute->CreateValue();
			return true;
		}
	}
	return false;
}

//////////////////////////////////////////////////////////////////////
//					ibValueRecordSetObjectRegisterColumnCollection				//
//////////////////////////////////////////////////////////////////////


ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetObjectRegisterColumnCollection() :
	ibValueModelColumnCollection(),
	m_ownerTable(nullptr)
{
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetObjectRegisterColumnCollection(ibValueRecordSetObject* ownerTable) :
	ibValueModelColumnCollection(),
	m_ownerTable(ownerTable)
{
	const ibValueMetaObjectGenericData* metaObject = m_ownerTable->GetMetaObject();
	ibASSERT(metaObject);

	for (const auto object : metaObject->GetGenericAttributeArrayObject()) {
		m_listColumnInfo.insert_or_assign(object->GetColumnId(),
			new ibValueRecordSetRegisterColumnInfo(object));
	}
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::~ibValueRecordSetObjectRegisterColumnCollection()
{
}

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::SetAt(const ibValue& varKeyValue, const ibValue& varValue)// array index starts at 0
{
	return false;
}

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::GetAt(const ibValue& varKeyValue, ibValue& pvarValue) // array index starts at 0
{
	unsigned int index = varKeyValue.GetUInteger();
	// `index` is unsigned, so `index < 0` was dead code, and && binds tighter than ||
	// — the condition already meant "out of range AND not in the studio". Spelled out;
	// the studio-mode exemption is preserved, not introduced (see docs/portability.md).
	if (index >= m_listColumnInfo.size() && !appData->StudioMode()) {
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
		return false;
	}

	auto it = m_listColumnInfo.begin();
	std::advance(it, index);
	pvarValue = it->second;
	return true;
}

//////////////////////////////////////////////////////////////////////
//					ibValueRecordSetRegisterColumnInfo               //
//////////////////////////////////////////////////////////////////////


ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetRegisterColumnInfo::ibValueRecordSetRegisterColumnInfo() :
	ibValueModelColumnInfo(), m_metaAttribute(nullptr)
{
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetRegisterColumnInfo::ibValueRecordSetRegisterColumnInfo(ibValueMetaObjectAttributeBase* attribute) :
	ibValueModelColumnInfo(), m_metaAttribute(attribute)
{
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetRegisterColumnInfo::~ibValueRecordSetRegisterColumnInfo()
{
}

//////////////////////////////////////////////////////////////////////
//					 ibValueRecordSetObjectRegisterReturnLine					//
//////////////////////////////////////////////////////////////////////


ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::ibValueRecordSetObjectRegisterReturnLine(ibValueRecordSetObject* ownerTable, const ibDataViewItem& line)
	: ibValueModelReturnLine(line), m_ownerTable(ownerTable)
{
	HoldOwnerModel(ownerTable);   // the row speaks through the set; see the base
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::~ibValueRecordSetObjectRegisterReturnLine()
{
}

void ibValueRecordSetObject::DescribeReturnLine(ibMemberTable& helper) const
{
	const ibValueMetaObjectGenericData* metaObject = GetMetaObject();
	if (metaObject != nullptr) {
		ibString objectName;
		for (const auto object : metaObject->GetGenericAttributeArrayObject()) {
			if (object->IsDeleted())
				continue;
			// ⭐ A COLUMN THE SETTINGS TURNED OFF IS NOT A FIELD OF THIS LINE.
			//
			// The attribute list is the SCHEMA's: a predefined column stays declared whatever the
			// settings say, because a column that comes and goes takes its data with it (see the note
			// on FillArrayObjectByPredefinedAttribute). What the settings decide is which of them a
			// line actually HAS — metaDisableFlag is exactly that mark, already set by an accumulation
			// register with no RecordType, an independent information register with no Recorder /
			// LineNumber / LineActive, and a correspondence register's unused account side.
			//
			// Listing them anyway offered a line fields nothing reads and nothing writes: assignment
			// went into a column that never reaches storage, and autocomplete showed both `Account`
			// and `AccountCr` on a register that has one account. Ask the mark the metatype already
			// maintains rather than teach this walk each metatype's settings.
			if (!object->IsEnabled())
				continue;
			if (!object->GetObjectNameAsString(objectName))
				continue;
			helper.AppendProp(
				objectName,
				object->GetAppMetaId()
			);
		}
	}
}

//////////////////////////////////////////////////////////////////////
//				       ibValueRecordSetObjectRegisterKeyValue					//
//////////////////////////////////////////////////////////////////////

ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyValue(ibValueRecordSetObject* recordSet) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true),
m_recordSet(recordSet)
{
	m_members.Bind(this, &ibValueRecordSetObjectRegisterKeyValue::FillMembers);
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::~ibValueRecordSetObjectRegisterKeyValue()
{
}

//////////////////////////////////////////////////////////////////////
//						ibValueRecordSetObjectRegisterKeyDescriptionValue		//
//////////////////////////////////////////////////////////////////////

ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::ibValueRecordSetObjectRegisterKeyDescriptionValue(ibValueRecordSetObject* recordSet, const ibAppMetaId& id) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_metaId(id), m_recordSet(recordSet)
{
	m_members.Bind(this, &ibValueRecordSetObjectRegisterKeyDescriptionValue::FillMembers);
}

ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::~ibValueRecordSetObjectRegisterKeyDescriptionValue()
{
}

//////////////////////////////////////////////////////////////////////////////////////

// The set's own columns — its attributes, laid out once when the set was made. A line added is not a walk of the
// metaobject: a payroll adds 80 008 of them.
long ibValueRecordSetObject::AppendRow(unsigned int before)
{
	// A copy of the set's own empty line (ibValueModelStorage::NewRow) — made once, from the set's columns.
	ibComposerNode* rowData = NewRow();

	if (before > 0)
		return ibValueModelStorage::Insert(rowData, before, !ibBackendException::IsEvalMode());

	return ibValueModelStorage::Append(rowData, !ibBackendException::IsEvalMode());
}

enum Func
{
	enAdd = 0,
	enCount,
	enClear,
	enLoad,
	enUnload,
	enWrite,
	enModified,
	enRead,
	enSelected,
	enGetMetadata,
};

enum
{
	enEmpty,
	enMetadata,
};

enum
{
	enSet,
};

//****************************************************************************
//*                              Override attribute                          *
//****************************************************************************

bool ibValueRecordKeyObject::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return false;
}

// A key is READ by its dimensions' names — the list FillMembers puts there, each with its id; it answered nothing, so
// a key could be made and handed on but never looked into. A dimension the key was not given is its empty value.
bool ibValueRecordKeyObject::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibAppMetaId id = m_members.GetPropData(lPropNum);
	if (!id.IsOk())
		return false;
	for (const ibValueMetaObjectAttributeBase* dimension : m_metaObject->GetGenericDimensionArrayObject())
		if (dimension != nullptr && dimension->GetAppMetaId() == id) {
			const auto it = m_keyValues.find(dimension->GetColumnId());
			pvarPropVal = it != m_keyValues.end() ? it->second : dimension->CreateValue();
			return true;
		}
	return false;
}

////////////////////////////////////////////////////////////////////////////

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	const ibAppMetaId id = m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum);
	if (id.IsOk())
		return SetValueByMetaId(id, varPropVal);
	return false;
}

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibAppMetaId id = m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum);
	if (id.IsOk()) {
		return GetValueByMetaId(id, pvarPropVal);
	}
	return false;
}

////////////////////////////////////////////////////////////////////////////

ibClassId ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::GetClassType() const
{
	return m_ownerTable->GetMetaObject()->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet_String);
}

ibString ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::GetClassName() const
{
	return m_ownerTable->GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet_String);
}

ibString ibValueRecordSetObject::ibValueRecordSetObjectRegisterReturnLine::GetString() const
{
	return m_ownerTable->GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet_String);
}

////////////////////////////////////////////////////////////////////////////

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return false;
}

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibAppMetaId id = m_members.GetPropData(lPropNum);
	if (id.IsOk()) {
		pvarPropVal = new ibValueRecordSetObjectRegisterKeyDescriptionValue(m_recordSet, id);
		return true;
	}
	return false;
}

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

void ibValueRecordKeyObject::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("IsEmpty"), ibT("IsEmpty()"));
	helper.AppendFunc(ibT("Metadata"), ibT("Metadata()"));

	ibString objectName;

	//fill custom attributes
	for (const auto object : m_metaObject->GetGenericDimensionArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!object->GetObjectNameAsString(objectName))
			continue;
		helper.AppendProp(
			objectName,
			object->GetAppMetaId()
		);
	}
}

//////////////////////////////////////////////////////////////

void ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::FillMembers(ibMemberTable& helper) const
{
	// A key built with no record set — the registry's empty form, which type_members reads its members off — has
	// no register to offer dimensions of (2026-11-14: read through the null, it took the studio down).
	const ibValueMetaObjectRegisterData* metaObject = m_recordSet != nullptr ? m_recordSet->GetMetaObject() : nullptr;
	if (metaObject != nullptr) {
		ibString objectName;
		for (const auto object : metaObject->GetGenericDimensionArrayObject()) {
			if (object->IsDeleted())
				continue;
			if (!object->GetObjectNameAsString(objectName))
				continue;
			helper.AppendProp(
				objectName,
				object->GetAppMetaId()
			);
		}
	}
}

//////////////////////////////////////////////////////////////

void ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Set"), 1, ibT("Set(value: any)"));

	helper.AppendProp(ibT("Value"), m_metaId);
	helper.AppendProp(ibT("Use"));
}

enum Prop
{
	eValue,
	eUse
};

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (m_recordSet == nullptr)
		return false;   // the registry's empty form: no record set to filter
	const ibValueMetaObjectRegisterData* metaObject = m_recordSet->GetMetaObject();
	ibASSERT(metaObject);

	// A key the register has switched OFF (an independent register's Recorder) is not found, and a filter
	// cannot be set on it.
	const ibValueMetaObjectAttributeBase* attribute = metaObject->FindAnyAttributeObjectByFilter(m_metaId);
	if (attribute == nullptr)
		return false;

	switch (lPropNum) {
	case eValue:
		m_recordSet->SetKeyValue(m_metaId, varPropVal);
		return true;
	case eUse:
		if (varPropVal.GetBoolean())
			m_recordSet->SetKeyValue(m_metaId, attribute->CreateValue());
		else
			m_recordSet->EraseKeyValue(m_metaId);
		return true;
	}

	return false;
}

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_recordSet == nullptr)
		return false;   // the registry's empty form — see SetPropVal
	const ibValueMetaObjectRegisterData* metaObject = m_recordSet->GetMetaObject();
	ibASSERT(metaObject);

	const ibValueMetaObjectAttributeBase* attribute = metaObject->FindAnyAttributeObjectByFilter(m_metaId);
	if (attribute == nullptr)
		return false;   // switched off — see SetPropVal

	switch (lPropNum) {
	case eValue:
		if (m_recordSet->FindKeyValue(m_metaId))
			pvarPropVal = m_recordSet->GetKeyValue(m_metaId);
		else
			pvarPropVal = attribute->CreateValue();
		return true;
	case eUse:
		pvarPropVal = m_recordSet->FindKeyValue(m_metaId);
		return true;
	}

	return false;
}

//////////////////////////////////////////////////////////////

bool ibValueRecordKeyObject::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enEmpty:
		pvarRetValue = IsEmpty();
		return true;
	case enMetadata:
		pvarRetValue = m_metaObject;
		return true;
	}
	return false;
}

//////////////////////////////////////////////////////////////

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	return false;
}

//////////////////////////////////////////////////////////////

bool ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enSet:
		// ⚠ THE VALUE, NOT THE POINTER TO IT. `paParams` is an array of ibValue*, and SetKeyValue is a
		// template — handed the pointer it deduced `ibValue*` and stored a value wrapping the pointer
		// instead of the reference the caller passed. `Filter.X.Set(ref)` then hung the runtime the
		// first time anything read that entry back (2026-09-05, the first call ever made from outside
		// the set's own module — the property was unreachable until then, which is why nothing had
		// tripped over it).
		if (m_recordSet != nullptr && lSizeArray > 0 && paParams[0] != nullptr)
			m_recordSet->SetKeyValue(m_metaId, *paParams[0]);
		return true;
	}
	return false;
}


//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueDataExchange, "DataExchange", system_to_clsid("VL_DTEX"));

SYSTEM_TYPE_REGISTER(ibValueRecordDataObjectRecorderRef::ibRecorderRegister, "RecordRegister", system_to_clsid("VL_RECR"));

SYSTEM_TYPE_REGISTER(ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection, "RecordSetRegisterColumn", system_to_clsid("VL_RSCL"));
SYSTEM_TYPE_REGISTER(ibValueRecordSetObject::ibValueRecordSetObjectRegisterColumnCollection::ibValueRecordSetRegisterColumnInfo, "RecordSetRegisterColumnInfo", system_to_clsid("VL_RSCI"));

SYSTEM_TYPE_REGISTER(ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue, "RecordSetRegisterKey", system_to_clsid("VL_RSCK"));
SYSTEM_TYPE_REGISTER(ibValueRecordSetObject::ibValueRecordSetObjectRegisterKeyValue::ibValueRecordSetObjectRegisterKeyDescriptionValue, "RecordSetRegisterKeyDescription", system_to_clsid("VL_RDVL"));
