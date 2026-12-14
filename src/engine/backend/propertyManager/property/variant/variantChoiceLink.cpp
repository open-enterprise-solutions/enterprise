#include "variantChoiceLink.h"   // …and, beside these two classes, the name lookups they draw with
#include "backend/propertyManager/property/propertyChoiceLink.h"   // ibFieldReferenceTypes, ibChoiceOwnerRow — declared there
#include "backend/choiceLinkResolver.h"                    // CanGovern — the reading this offer must agree with
#include "backend/metaData.h"                              // …and the counter an application moves when something is removed
#include "backend/objCtor.h"                               // ibCtorMetaValueType — what a reference type names, by its id
#include "backend/metaCollection/partial/commonObject.h"   // the objects and their fields
#include "backend/metaCollection/partial/catalog.h"        // ListOwner and the Owner attribute it declares
#include "backend/backend_type.h"                          // ibBackendTypeSourceFactory — a control
#include "backend/srcDataObject.h"                         // the form — a source over its own attributes
#include "backend/metadataSerialization.h"                 // ibDeserializeValue — a row's fixed value
#include "backend/backend_exception.h"                     // ibCoreException — a fixed value of a type the application lacks

#include <algorithm>   // a deleted field taken out of the neighbourhood, a row naming one out of the table

// 🛑⭐⭐ NO NEW METAOBJECT ENTERS THIS FILE (Max, 2026-12-14). A form's field takes its neighbours from the form's source
// and what each holds (GetSourceExplorer, AppendFields below) - a form need not stand on the metadata, and its choice
// parameters work all the same. A field missing there is the source's to list: an object's own Ref was taken from the
// metadata here twice in one day (#877) and is now its explorer's. If you are about to add GetGenericAttributeArrayObject,
// GetDataReference or a ConvertToValue to a metaobject class to this file, you are doing it wrong. The metadata it still
// asks (an attribute's holder, the referenced object's fields) is debt to take out, not a precedent.

namespace {

// ⭐ THE FIELD THIS PROPERTY SITS ON — asked ONCE, here, because every question below asks it first.
// The property family hands its owner over as an ibPropertyObject, so somebody has to say what that
// owner is; saying it in five places is five chances for the five to stop agreeing (Max, 2026-09-23,
// reading this file: "you have thrown casts about here").
const ibValueMetaObjectAttributeBase* AttributeOf(const ibPropertyObject* owner)
{
	return dynamic_cast<const ibValueMetaObjectAttributeBase*>(owner);
}

// ⭐ …OR A CONTROL (#616) — a text field, a field or a table's column, the only other place a link lives. Bound through
// the dot, it may stand on a field that exists nowhere else to declare a link — a field of what a form's attribute holds —
// so it says its own: its links name what the FORM reaches, the form being their source, and its paths are the form's,
// as its binding is.
//
// ⭐ AND A PROPERTY A FIELD'S VIEW HOLDS SITS ON THE VIEW, attached to the field (frmserver's ibFieldViewProvider): the
// control is the owner, or the first object up its attach chain that is one. Shown on the field, the property answers
// for the field.
const ibBackendTypeSourceFactory* ControlOf(const ibPropertyObject* owner)
{
	return owner != nullptr ? owner->GetAttachOwner<ibBackendTypeSourceFactory>() : nullptr;
}

// The form a control stands in — the top of its tree, the first SOURCE above it (a table and a group are none). Null
// for an attribute of the application. Its tree is the control's, which a view's property reaches through ControlOf.
const ibSourceDataObject* FormOf(const ibPropertyObject* owner)
{
	const ibPropertyObject* control = dynamic_cast<const ibPropertyObject*>(ControlOf(owner));
	if (control == nullptr)
		return nullptr;
	for (const ibPropertyObject* above = control->GetOwner(); above != nullptr; above = above->GetOwner()) {
		if (const ibSourceDataObject* form = dynamic_cast<const ibSourceDataObject*>(above))
			return form;
	}
	return nullptr;
}

// ⭐⭐ THE FIELD AS A COLUMN — what its type, and its neighbours' names, synonyms, types and pictures are read off. An
// attribute of the application IS one; a control stands on the column its binding reaches (the dot). One answer, so
// this file does not ask two classes the same four questions (Max, 2026-11-09: "ibBackendSourceHolder and
// ibValueMetaObjectAttributeBase already sit on ibBackendSourceColumn").
const ibBackendSourceColumn* ColumnOf(const ibPropertyObject* owner)
{
	if (const ibBackendSourceColumn* column = dynamic_cast<const ibBackendSourceColumn*>(owner))
		return column;
	const ibBackendTypeSourceFactory* control = ControlOf(owner);
	return control != nullptr ? control->WalkSource(control->GetSourceDesc()) : nullptr;
}

// …AND WHERE IT STANDS — the path a row or a link naming it would store: an attribute by its id, a control by its binding.
ibSourceDescription PathOf(const ibPropertyObject* owner)
{
	if (const ibValueMetaObjectAttributeBase* self = AttributeOf(owner))
		return ibSourceDescription(self->GetAppMetaId());
	const ibBackendTypeSourceFactory* control = ControlOf(owner);
	return control != nullptr ? control->GetSourceDesc() : ibSourceDescription();
}

// ⭐⭐ THE FIELDS STANDING BESIDE THIS ONE — the neighbours of ITS OWN HOLDER, and that is the whole
// rule. An attribute of an object stands among the object's attributes; a COLUMN of a tabular section
// stands among the other columns of that section, because at run time the holder of a column IS THE ROW
// (choiceLinkResolver.h) and its neighbours are the cells beside it.
//
// 🛑 IT USED TO CLIMB OUT OF THE SECTION to the object, and that is precisely wrong for the commonest
// case there is: a value column is typed by the KIND COLUMN NEXT TO IT, and the list climbing to the
// header did not offer that column at all (Max, 2026-09-23: "your job is simply to get the value FROM
// THE COLUMN - you pick a characteristic, and there is a link to the kind of characteristic beside it").
//
// Both lists here are made of this: a link names one of these fields, a choice parameter takes its
// value from one. One rule, written once, so the two cannot offer different neighbourhoods.
std::vector<ibValueMetaObjectAttributeBase*> HolderAttributes(const ibPropertyObject* owner)
{
	const ibValueMetaObjectAttributeBase* self = AttributeOf(owner);
	const ibValueMetaObject* holder = self != nullptr ? self->GetParent() : nullptr;
	const ibValueMetaObjectCompositeData* fields = dynamic_cast<const ibValueMetaObjectCompositeData*>(holder);
	if (fields == nullptr)
		return std::vector<ibValueMetaObjectAttributeBase*>();

	std::vector<ibValueMetaObjectAttributeBase*> array = fields->GetGenericAttributeArrayObject();

	// ⭐⭐ AND FOR A COLUMN, THE HEADER'S ATTRIBUTES TOO — "a link by type is simply the choice of a
	// field, of the tabular section or of the header" (Max, 2026-09-23). A column stands in two places
	// at once: among the cells of its row, and under the object those rows belong to.
	//
	// ⚠ NO PATH CONVENTION CHANGES FOR THIS. A field is named by its id, one hop, whichever of the two
	// it is; at run time the holder tries the ROW first and the object after it, which is the same two
	// places in the same order (choiceLinkResolver.cpp, ibChoiceHolder::GetValue).
	// ⚠ AND NO TEST FOR "IS THIS A SECTION" — the climb tests itself. Above an object stands the
	// application, which is no composite and answers nothing; only a section has an object up there.
	// A cast written to ask a question another cast already answers is one cast too many.
	if (const ibValueMetaObjectCompositeData* above =
		dynamic_cast<const ibValueMetaObjectCompositeData*>(holder->GetParent()))
		above->GetGenericAttributeArrayObject(array);

	// ⚠ A DELETED FIELD STANDS NOWHERE. Deleting only MARKS a field until the application is saved, and the
	// arrays still carry it. The lists below asked it one by one and the names did not, so a row whose source
	// had just been deleted read on the inspector's line as a live `Export` (2026-09-24). Said here, once, for
	// every question this file asks about the neighbourhood.
	std::erase_if(array,
		[](const ibValueMetaObjectAttributeBase* field) { return field->IsDeleted(); });

	return array;
}

// ⭐⭐ HOW A NEIGHBOUR IS SPELLED — by its name when it stands in this field's own holder, and as
// `<Object>.<Field>` when it is the header's field seen from a column. A section and its object keep
// their names apart, so each may hold a field under the same name (a Warehouse in the header and a
// Warehouse in every row is the ordinary case), and spelled bare the two were two identical lines:
// the studio drew them alike and a caller naming one got whichever came last.
//
// The path is what is stored; this is only how it is said — and every list and every summary here says
// it through ibChoiceHolderFields, so the studio, the inspector's row and MCP cannot spell it apart.
ibString NeighbourName(const ibPropertyObject* owner, const ibValueMetaObjectAttributeBase* field)
{
	const ibValueMetaObjectAttributeBase* self = AttributeOf(owner);
	const ibValueMetaObject* holder = field->GetParent();
	if (self == nullptr || holder == nullptr || holder == self->GetParent())
		return field->GetName();
	return holder->GetName() + ibT(".") + field->GetName();
}

// What a form's attribute holds, as a source — its fields are a control's neighbours one step through it. None: it
// holds a plain value, which has no fields.
ibSourceDataObject* HeldSource(const ibSourceDataObject& form, const ibSourceId& attribute)
{
	ibValue held;
	ibSourceDataObject* source = nullptr;
	if (!form.GetValueBySourceHop(ibSourceHop{ attribute }, held) || !held.ConvertToValue(source))
		return nullptr;
	return source;
}

// The fields of `fields` that are values — a table among them is no field: its rows are its own to answer — each one
// step under `head`, spelled under `spelled`.
void AppendFields(const ibSourceDataObject::ibSourceExplorer* fields, const ibSourceDescription& head,
	const ibString& spelled, std::vector<ibChoiceHolderField>& out)
{
	for (unsigned int idx = 0; fields != nullptr && idx < fields->GetHelperCount(); ++idx) {
		const ibSourceDataObject::ibSourceExplorer* node = fields->GetHelper(idx);
		if (node == nullptr || node->IsTableSection() || node->GetColumn() == nullptr)
			continue;
		ibSourceDescription path(head);
		path.AppendSource(node->GetSourceId());
		out.push_back(ibChoiceHolderField{ path, node->GetColumn(),
			spelled.IsEmpty() ? node->GetSourceName() : spelled + ibT(".") + node->GetSourceName() });
	}
}

// ⭐⭐ WHAT A REFERENCE TYPE NAMES — the metaobject of the kind asked, or none. One look-up, so "what counts
// as a reference" and "what counts as gone" are said once for every question below. The type's own ctor holds
// its metaobject: one probe by the id, where the tree was walked for the metaId the id carries.
template <typename T>
const T* ReferencedObject(const ibMetaData* metaData, const ibClassId& clsid)
{
	if (metaData == nullptr || !IsReference(clsid))
		return nullptr;
	const ibCtorMetaValueType* type = metaData->GetTypeCtor(clsid);
	const ibValueMetaObject* metaObject = type != nullptr ? type->GetMetaObject() : nullptr;
	const T* target = nullptr;
	if (metaObject == nullptr || !metaObject->ConvertToValue(target))
		return nullptr;
	return !target->IsDeleted() ? target : nullptr;
}

// …and everything THIS field refers to — read off what it holds, its column's type. A composite field refers to more
// than one thing.
template <typename T>
std::vector<const T*> ReferencedObjects(const ibPropertyObject* owner)
{
	std::vector<const T*> out;
	const ibBackendSourceColumn* self = ColumnOf(owner);
	if (self == nullptr)
		return out;
	for (const ibClassId& clsid : self->GetTypeDesc().GetClsidList()) {
		if (const T* target = ReferencedObject<T>(owner->GetMetaData(), clsid))
			out.push_back(target);
	}
	return out;
}

// CAN `field` HOLD A VALUE OF WHAT `other` HOLDS? A condition holds a field against a value, so a field that cannot
// hold what the other one holds would pair them into a condition that never matches.
bool AcceptsAnyOf(const ibValueMetaObjectAttributeBase* field, const ibTypeDescription& other)
{
	for (const ibClassId& held : other.GetClsidList()) {
		if (field->GetTypeDesc().ContainType(held))
			return true;
	}
	return false;
}

}

// ⭐ A FIELD STANDING BESIDE THIS ONE — whoever holds it: an object's attribute (its holder's, and for a column the
// header's too: HolderAttributes), or what a control reaches through the form, its source (#616): an attribute of the
// form, and a field of what it holds.
std::vector<ibChoiceHolderField> ibChoiceHolderFields(const ibPropertyObject* owner)
{
	std::vector<ibChoiceHolderField> out;
	for (const ibValueMetaObjectAttributeBase* field : HolderAttributes(owner))
		out.push_back(ibChoiceHolderField{ ibSourceDescription(field->GetAppMetaId()), field, NeighbourName(owner, field) });

	// The form's attributes, as the form lists them, and one step further, into what each holds.
	const ibSourceDataObject* form = FormOf(owner);
	const ibSourceDataObject::ibSourceExplorer* attributes = form != nullptr ? form->GetSourceExplorer() : nullptr;
	for (unsigned int idx = 0; attributes != nullptr && idx < attributes->GetHelperCount(); ++idx) {
		const ibSourceDataObject::ibSourceExplorer* node = attributes->GetHelper(idx);
		if (node == nullptr || node->IsTableSection() || node->GetColumn() == nullptr)
			continue;
		const ibSourceDescription path(node->GetSourceId());
		out.push_back(ibChoiceHolderField{ path, node->GetColumn(), node->GetSourceName() });
		const ibSourceDataObject* held = HeldSource(*form, node->GetSourceId());
		AppendFields(held != nullptr ? held->GetSourceExplorer() : nullptr, path, node->GetSourceName(), out);
	}

	// ⭐ NOT ITSELF: a field cannot govern itself, and does not narrow itself — said here, so no list has to.
	const ibSourceDescription self = PathOf(owner);
	std::erase_if(out, [&self](const ibChoiceHolderField& field) { return field.m_path == self; });
	return out;
}

// The name lookups the header declares — each asked of the place such a field actually lives.
ibString ibChoiceHolderFieldName(const ibPropertyObject* owner, const ibSourceDescription& path)
{
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(owner)) {
		if (field.m_path == path)
			return field.m_spelled;
	}
	return ibEmptyString;
}

void ibChoiceParametersForSource(const ibPropertyObject* owner, const ibChoiceHolderField& source,
	std::vector<ibAppMetaId>& out, ibAppMetaId* obvious)
{
	if (obvious != nullptr)
		*obvious = ibAppMetaId();

	// The field the value will come from — its name and what it holds are the two things asked about.
	if (source.m_column == nullptr)
		return;

	ibAppMetaId byName;

	for (const ibValueMetaObjectRecordData* target : ReferencedObjects<ibValueMetaObjectRecordData>(owner)) {
		for (const ibValueMetaObjectAttributeBase* field : target->GetGenericAttributeArrayObject()) {
			if (field->IsDeleted() || !AcceptsAnyOf(field, source.m_column->GetTypeDesc()))
				continue;

			if (!byName.IsOk() && field->GetName().IsSameAs(source.m_column->GetName(), false))
				byName = field->GetAppMetaId();
			else
				out.push_back(field->GetAppMetaId());
		}
	}

	// …and the one named the same goes first: it is the answer an author already gave by naming them
	// alike, and it stays the answer when several others would also fit.
	if (byName.IsOk())
		out.insert(out.begin(), byName);

	// THE OBVIOUS ONE, said rather than left to be inferred: the field named the same, else the only
	// candidate there is. Nothing when the answer is a real choice.
	if (obvious != nullptr)
		*obvious = byName.IsOk() ? byName : (out.size() == 1 ? out.front() : ibAppMetaId());
}

ibString ibChoiceHolderName(const ibPropertyObject* owner)
{
	const ibValueMetaObjectAttributeBase* self = AttributeOf(owner);
	const ibValueMetaObject* holder = self != nullptr ? self->GetParent() : nullptr;
	if (holder != nullptr)
		return holder->GetName();

	// A control stands in its form — named as the form lists itself.
	const ibSourceDataObject* form = FormOf(owner);
	const ibSourceDataObject::ibSourceExplorer* fields = form != nullptr ? form->GetSourceExplorer() : nullptr;
	return fields != nullptr ? fields->GetSourceName() : ibString();
}

const ibValueMetaObjectAttributeBase* ibChoiceTargetField(const ibPropertyObject* owner, const ibAppMetaId& id)
{
	// A composite field refers to more than one thing; the parameter belongs to one of them, and which
	// one is answered by finding it rather than by asking the author to say again.
	for (const ibValueMetaObjectRecordData* target : ReferencedObjects<ibValueMetaObjectRecordData>(owner)) {
		for (const ibValueMetaObjectAttributeBase* field : target->GetGenericAttributeArrayObject()) {
			if (field->GetAppMetaId() == id && !field->IsDeleted())
				return field;
		}
	}

	return nullptr;
}

ibString ibChoiceTargetFieldName(const ibPropertyObject* owner, const ibAppMetaId& id)
{
	const ibValueMetaObjectAttributeBase* field = ibChoiceTargetField(owner, id);
	return field != nullptr ? field->GetName() : ibEmptyString;
}

// The types this field refers to, as a list to pick from — ReferencedObjects, said as rows, each by the application's
// metaId: what a field refers to may be a package's.
void ibFieldReferenceTypes(const ibPropertyObject* owner, ibPropertyChoiceList& list)
{
	for (const ibValueMetaObject* named : ReferencedObjects<ibValueMetaObject>(owner))
		list.Add(named->GetAppMetaId(), named->GetName(), named->GetSynonym(),
			ibVariant(named->GetAppMetaId()), named->GetClassType());
}

// ⭐ THE OWNER'S ROW — the whole of "link by owner", and the reason there is no property for it. Three
// things have to be true at once, and each is a question already answered somewhere in the tree: this
// field refers to a catalog, that catalog declares an owner, and a neighbouring field holds one.
//
// 🛑 WRITTEN ONCE, WHEN THE TYPE IS SETTLED — not offered whenever a window opens. The first cut put
// the row in from the dialog "when the table is empty", and promised in its own comment that an author
// who removed it meant it. It could not keep that: an emptied table and a table nobody has opened are
// the same state, so the row came back for ever. After this it is ordinary data the author owns, and
// deleting it sticks (Max, 2026-09-23).
bool ibChoiceOwnerRow(const ibPropertyObject* owner, ibChoiceParameterRowDescription& row)
{
	for (const ibValueMetaObjectCatalog* target : ReferencedObjects<ibValueMetaObjectCatalog>(owner)) {
		// A catalog that owns nothing has an Owner attribute with no types declared — asking it for its
		// clsid list is how the tree itself tells the two apart (catalog.h, GetCatalogOwner).
		const ibValueMetaObjectAttributePredefined* ownerField = target->GetCatalogOwner();
		if (ownerField == nullptr || ownerField->GetClsidCount() == 0)
			continue;

		// …and a neighbour that can supply one: a field whose type meets what the owner may be.
		for (const ibChoiceHolderField& neighbour : ibChoiceHolderFields(owner)) {
			if (!AcceptsAnyOf(ownerField, neighbour.m_column->GetTypeDesc()))
				continue;

			row.m_parameter = ownerField->GetAppMetaId();
			row.m_source = neighbour.m_path;
			row.m_onChange = ibChoiceParameterOnChange::Clear;
			return true;
		}
	}

	return false;
}

//*************************************************************************************************
//*                                   The link by type                                            *
//*************************************************************************************************

// Asked on the counter a type description is asked on (ibVariantAttribute::DoRefreshTypeDesc): it moves when
// a type comes or goes and when anything is removed, so an application that stands still is judged once. What is
// gone is asked with the questions already here — a source by its neighbour's name, empty only when the field is
// genuinely gone; a parameter by the resolver's own deep find. A field standing in no holder has no neighbours to
// ask about, and is left as it is.
void ibVariantChoiceLink::RefreshLinkDesc() const
{
	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	if (!m_linkDesc.IsOk() || metaData == nullptr || ibChoiceHolderName(m_ownerProperty).IsEmpty())
		return;

	const unsigned int object_version = metaData->GetFactoryCountChanges();
	if (object_version == m_object_version.load(std::memory_order_acquire))
		return;

	const std::lock_guard<std::mutex> lock(m_refreshMutex);
	if (object_version == m_object_version.load(std::memory_order_relaxed))
		return;
	if (ibChoiceHolderFieldName(m_ownerProperty, m_linkDesc.m_source).IsEmpty())
		m_linkDesc = ibChoiceTypeLinkDescription();
	m_object_version.store(object_version, std::memory_order_release);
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
	for (const ibChoiceHolderField& field : ibChoiceHolderFields(owner)) {
		// ⭐ THE SAME ANSWER THE RESOLVER READS BY. Which fields can give a type is said ONCE, beside the
		// reading itself (ibChoiceLinkResolver::CanGovern) — a second rule here is a studio that offers
		// a field the runtime cannot read, and the drift would be silent.
		if (!ibChoiceLinkResolver::CanGovern(field.m_column->GetTypeDesc()))
			continue;

		ibChoiceTypeLinkDescription linkDesc;
		linkDesc.m_source = field.m_path;

		list.Add(++row, field.m_spelled, field.m_column->GetSynonym(),
			ibVariant(new ibVariantChoiceLink(owner, linkDesc)),
			field.m_column->GetColumnPicture());
	}

	return ibPropertyChoiceMode::Single;
}

//*************************************************************************************************
//*                             The choice parameters — the table                                 *
//*************************************************************************************************

void ibVariantChoiceParameters::RefreshParametersDesc() const
{
	const ibMetaData* metaData = m_ownerProperty != nullptr ? m_ownerProperty->GetMetaData() : nullptr;
	if (!m_paramsDesc.IsOk() || metaData == nullptr || ibChoiceHolderName(m_ownerProperty).IsEmpty())
		return;

	const unsigned int object_version = metaData->GetFactoryCountChanges();
	if (object_version == m_object_version.load(std::memory_order_acquire))
		return;

	const std::lock_guard<std::mutex> lock(m_refreshMutex);
	if (object_version == m_object_version.load(std::memory_order_relaxed))
		return;
	std::vector<ibChoiceParameterRowDescription>& rows = m_paramsDesc.m_rows;
	std::erase_if(rows, [this, metaData](const ibChoiceParameterRowDescription& row) {
		if (metaData->FindAnyObjectByFilter(row.m_parameter, true) == nullptr)
			return true;
		if (!row.HasValue())
			return ibChoiceHolderFieldName(m_ownerProperty, row.m_source).IsEmpty();
		// ⭐ A FIXED VALUE (#773) IS GONE WITH ITS TYPE: one the application no longer reads, or one the parameter no
		// longer holds — retyped from an enumeration to a string, say — as a switch's item of a type its field no longer
		// has (propertyChoices.cpp). Kept, it would narrow the list by a value no record can hold.
		const ibValueMetaObjectAttributeBase* parameter = ibChoiceTargetField(m_ownerProperty, row.m_parameter);
		if (parameter == nullptr)
			return false;   // a field of what is chosen the owner does not reach now (a predefined one) — as the name says <gone>
		try {
			return !parameter->GetTypeDesc().ContainType(ibDeserializeValue(row.m_value, metaData).GetClassType());
		}
		catch (const ibCoreException&) {
			return true;
		}
	});
	m_object_version.store(object_version, std::memory_order_release);
}

// THE PARAMETERS, NAMED RATHER THAN COUNTED. "3 parameters" tells a reader nothing they can act on,
// while the names are what they came to see — and the row is one line, so a long list is shortened
// rather than hidden. The parameter is what the row is ABOUT; where its value comes from is the
// dialog's business, not the summary's.
//
// 🛑 A ROW WHOSE PARAMETER COULD NOT BE NAMED USED TO BE SKIPPED, and with the name looked up in the
// application at large that was EVERY predefined field — so a property with rows in it read as an
// empty property. A row that cannot be named is now shown as unnamed: "something is set here" is the
// fact the row exists to carry (Max, 2026-09-23).
ibString ibVariantChoiceParameters::GetString() const
{
	const ibChoiceParametersDescription& paramsDesc = GetParametersDesc();
	if (!paramsDesc.IsOk())
		return ibEmptyString;

	ibString shown;
	unsigned int named = 0;
	for (const ibChoiceParameterRowDescription& row : paramsDesc.m_rows) {
		if (named == 3) {
			shown += ibT(", ...");
			break;
		}
		if (named > 0)
			shown += ibT(", ");

		const ibString name = ibChoiceTargetFieldName(m_ownerProperty, row.m_parameter);
		shown += !name.IsEmpty() ? name : ibString(_("<gone>"));
		named++;
	}

	return shown;
}

// ⭐ THE FIELDS OF WHAT THIS ONE REFERS TO — asked PER TYPE, because a composite field refers to more
// than one thing and they do not have the same fields. A row belongs to one type; offering the union
// would let an author fill a parameter that half the list has never heard of.
void ibVariantChoiceParameters::GetParameterList(const ibClassId& ofType, ibPropertyChoiceList& list) const
{
	const ibValueMetaObjectRecordData* target = m_ownerProperty != nullptr
		? ReferencedObject<ibValueMetaObjectRecordData>(m_ownerProperty->GetMetaData(), ofType) : nullptr;
	if (target == nullptr)
		return;

	// Each by the application's metaId — the row's parameter (choiceLinkDescription.h): the target may be a package's.
	for (const ibValueMetaObjectAttributeBase* field : target->GetGenericAttributeArrayObject()) {
		if (!field->IsDeleted())
			list.Add(field->GetAppMetaId(), field->GetName(), field->GetSynonym(),
				ibVariant(field->GetAppMetaId()), field->GetClassType());
	}
}
