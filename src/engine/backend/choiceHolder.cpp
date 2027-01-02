#include "choiceHolder.h"

#include "backend/metaData.h"                                 // the type a reference names, by its id
#include "backend/objCtor.h"                                  // ibCtorMetaValueType — what a reference type names, by its id
#include "backend/backend_exception.h"                          // a deep name that names nothing raises, as the walk does

#include <algorithm>   // a deleted field taken out of the neighbourhood, a row naming one out of the table

// 🛑⭐⭐ NO NEW METAOBJECT ENTERS THIS FILE (Max, 2026-12-14). A form's field takes its neighbours from the form's source
// and what each holds (GetSourceExplorer, AppendFields below) - a form need not stand on the metadata, and its choice
// parameters work all the same. A field missing there is the source's to list: an object's own Ref was taken from the
// metadata here twice in one day (#877) and is now its explorer's. If you are about to add GetGenericAttributeArrayObject,
// GetDataReference or a ConvertToValue to a metaobject class to this file, you are doing it wrong. The fields of what is
// chosen are its source's too (TargetFields — a parameter, its type, a fixed value's, #773). The metadata it still asks
// (an attribute's holder, the types a field refers to, a catalog's owner) is debt to take out, not a precedent.

//*************************************************************************************************
//*                          At run time — the values the fields hold                             *
//*************************************************************************************************

// THE ONE WAY A LINK READS A VALUE — the holder's own path door, the same one a bound control reads
// through, so a link sees exactly what the form shows rather than a second opinion of it. Each shape
// answers with the walker it already declares: the scalar one from itself, the table from its row.
bool ibChoiceHolder::GetValue(const ibSourceDescription& path, ibValue& value) const
{
	if (!path.IsOk())
		return false;

	// ⭐⭐ THE ROW FIRST, THE OBJECT AFTER IT — and a column holds BOTH. A link by type is simply the
	// choice of a field, of the tabular section or of the header (Max, 2026-09-23), and those are two
	// different holders: the neighbouring cell lives in the row, the organisation lives in the object
	// above it. A column fills both slots, so a path that names neither its own row nor nothing falls
	// through to the object rather than being answered with an empty value.
	//
	// ⚠ IN THIS ORDER, and it matters: a section's column and a header attribute may share an id only
	// by accident, and the row is what the person is standing in.
	if (m_table != nullptr && m_table->GetItemValueByPath(m_row, path.m_listSource, 0, value))
		return true;

	return m_source != nullptr && m_source->GetValueByPath(path.m_listSource, value);
}

// A field of THIS holder, by id — one hop, through the hop gate both shapes declare.
// ⚠ AND WRITING GOES TO THE ROW ONLY, where a row is what the holder is. Clearing follows an edit made
// IN a row, and a column emptying a field of the object above it would reach across every other row —
// what that field was chosen within is a question for the control standing on it.
bool ibChoiceHolder::SetValue(const ibSourceId& id, const ibValue& value)
{
	const ibSourceHop hop{ id };
	if (m_table != nullptr)
		return m_table->SetItemValueBySourceHop(m_row, hop, value);
	return m_source != nullptr && m_source->SetValueBySourceHop(hop, value);
}

// ⭐ THE ROW FIRST, THE OBJECT AFTER IT, AS GetValue READS. A column's holder carries both the row it edits
// and the form's object over it, and the fields standing HERE are first the row's — the columns. This
// answered with the object whenever there was one, so a column looking for its own field searched the
// DOCUMENT's attributes, found nothing, and fell back to its bare declaration: a characteristic column
// offered no type to choose and drew `False` as blank (2026-09-23: the table's value column was looked for
// among the document's fields and not found, with the row standing right there as its holder). A row that
// says nothing does not have the field, and the object above it is asked — a column bound to the header.
//
// ⭐ SAID ONCE for every question (AskRowFirst): each brings only what it asks and what "says something" is
// for its answer. Written out three times, the order was three copies to keep in step with GetValue's.
namespace {

template <typename Answer, typename Ask, typename Said>
Answer AskRowFirst(const ibChoiceHolder& holder, const Ask& ask, const Said& said, Answer none)
{
	if (holder.m_table != nullptr) {
		Answer answer = ask(*holder.m_table);
		if (said(answer) || holder.m_source == nullptr)
			return answer;
	}
	return holder.m_source != nullptr ? ask(*holder.m_source) : none;
}

}

const ibChoiceTypeLinkDescription& ibChoiceHolder::GetTypeLink(const ibSourceId& id) const
{
	static const ibChoiceTypeLinkDescription s_none;
	return AskRowFirst<const ibChoiceTypeLinkDescription&>(*this,
		[&id](const auto& level) -> const ibChoiceTypeLinkDescription& { return level.GetTypeLink(id); },
		[](const ibChoiceTypeLinkDescription& link) { return link.IsOk(); }, s_none);
}

const ibChoiceParameterLinksDescription& ibChoiceHolder::GetChoiceParameterLinks(const ibSourceId& id) const
{
	static const ibChoiceParameterLinksDescription s_none;
	return AskRowFirst<const ibChoiceParameterLinksDescription&>(*this,
		[&id](const auto& level) -> const ibChoiceParameterLinksDescription& { return level.GetChoiceParameterLinks(id); },
		[](const ibChoiceParameterLinksDescription& params) { return params.IsOk(); }, s_none);
}

const ibChoiceParametersDescription& ibChoiceHolder::GetChoiceParameters(const ibSourceId& id) const
{
	static const ibChoiceParametersDescription s_none;
	return AskRowFirst<const ibChoiceParametersDescription&>(*this,
		[&id](const auto& level) -> const ibChoiceParametersDescription& { return level.GetChoiceParameters(id); },
		[](const ibChoiceParametersDescription& params) { return params.IsOk(); }, s_none);
}

const ibTranslateString& ibChoiceHolder::GetFormat(const ibSourceId& id) const
{
	static const ibTranslateString s_none;
	return AskRowFirst<const ibTranslateString&>(*this,
		[&id](const auto& level) -> const ibTranslateString& { return level.GetFormat(id); },
		[](const ibTranslateString& format) { return !format.IsEmpty(); }, s_none);
}

ibString ibChoiceHolder::GetMask(const ibSourceId& id) const
{
	return AskRowFirst<ibString>(*this,
		[&id](const auto& level) { return level.GetMask(id); },
		[](const ibString& mask) { return !mask.IsEmpty(); }, ibString());
}

ibSelectMode ibChoiceHolder::GetSelectMode(const ibSourceId& id) const
{
	return AskRowFirst<ibSelectMode>(*this,
		[&id](const auto& level) { return level.GetSelectMode(id); },
		[](ibSelectMode mode) { return mode != ibSelectMode::ibSelectMode_Items; }, ibSelectMode::ibSelectMode_Items);
}

ibAppMetaId ibChoiceHolder::GetChoiceForm(const ibSourceId& id) const
{
	return AskRowFirst<ibAppMetaId>(*this,
		[&id](const auto& level) { return level.GetChoiceForm(id); },
		[](const ibAppMetaId& form) { return form.IsOk(); }, ibAppMetaId());
}

const ibMetaData* ibChoiceHolder::GetMetaData() const
{
	if (m_table != nullptr)
		return m_table->GetSourceMetaData();
	return m_source != nullptr ? m_source->GetSourceMetaData() : nullptr;
}

//*************************************************************************************************
//*                  In the studio — what stands beside a field, what it refers to                *
//*************************************************************************************************

namespace {

// ⭐ A CONTROL (#616) — a text field, a field or a table's column, the only other place a link lives. Bound through
// the dot, it may stand on a field that exists nowhere else to declare a link — a field of what a form's attribute holds —
// so it says its own. A FIELD's are the form's paths, through any of the form's attributes (Max, 2026-12-15: "a hundred
// objects on a form, and you step through them to reach the path you need"), read in the form at run time; a COLUMN's
// are the place it stands in, its row and the header above it (GetChoiceHolder), as an attribute's are its record's.
//
// ⭐ AND A PROPERTY A FIELD'S VIEW HOLDS SITS ON THE VIEW, attached to the field (frmserver's ibFieldViewProvider): the
// control is the owner, or the first object up its attach chain that is one. Shown on the field, the property answers
// for the field.
const ibBackendTypeSourceFactory* ControlOf(const ibPropertyObject* owner)
{
	return owner != nullptr ? owner->GetAttachOwner<ibBackendTypeSourceFactory>() : nullptr;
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

// …AND WHAT IT HOLDS — its column's type; a control bound to nothing holds its value itself, in a type of its own. The
// one answer to "what does this field refer to" for the links, the parameters and the choice form alike: a field whose
// properties are shown is never one they find nothing behind.
const ibTypeDescription* TypeOf(const ibPropertyObject* owner)
{
	if (const ibBackendSourceColumn* column = ColumnOf(owner))
		return &column->GetTypeDesc();
	const ibBackendTypeSourceFactory* control = ControlOf(owner);
	return control != nullptr ? &control->GetTypeDesc() : nullptr;
}

// ⭐⭐ WHO HOLDS THE FIELD — asked of the field itself, an attribute or a control alike, through the one base both are
// (ibBackendTypeApplicationFactory::GetChoiceHolder). An attribute answers with a record of what declares it, and for a
// column of a tabular section with the section and the record above it: the place a link reads its neighbours in at run
// time, so the studio lists them from the same place rather than from the metaobjects around the attribute.
ibChoiceHolder HolderOf(const ibPropertyObject* owner)
{
	const ibBackendTypeApplicationFactory* field =
		owner != nullptr ? owner->GetAttachOwner<ibBackendTypeApplicationFactory>() : nullptr;
	return field != nullptr ? field->GetChoiceHolder() : ibChoiceHolder();
}

// What a holder is spelled as — the type of the place: the row's table, else the source.
ibString HolderName(const ibChoiceHolder& holder)
{
	const ibSourceDataObject* standing = holder.m_table != nullptr ? holder.m_table : holder.m_source;
	const ibMetaData* metaData = holder.GetMetaData();
	return standing != nullptr && metaData != nullptr ? metaData->GetNameObjectFromId(standing->GetSourceClassType()) : ibString();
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
	const ibTypeDescription* self = TypeOf(owner);
	if (self == nullptr)
		return out;
	for (const ibClassId& clsid : self->GetClsidList()) {
		if (const T* target = ReferencedObject<T>(owner->GetMetaData(), clsid))
			out.push_back(target);
	}
	return out;
}

// ⭐⭐ THE FIELDS OF WHAT A REFERENCE TYPE NAMES, AS ITS SOURCE LISTS THEM (#773) — the explorer of the type's empty
// reference, the level the dot steps into (ibSourceDataObject::StepInto). No metaobject is asked for its fields: a
// deleted one the explorer does not list. None for a type that is no reference, or one the application no longer has.
//
// 🛑 THE REFERENCE IS HELD BY WHOEVER READS (Max, 2026-12-15: "somebody must hold your reference, or it dies before the
// source explorer"). The explorer is the reference's own member and dies with it, and the session's register of
// references holds none of them: made here and held by nobody, it was gone before anything read through it. So `held`
// is the caller's, as StepInto parks what it steps into, and lives as long as the caller reads the explorer or a column
// out of it.
const ibSourceDataObject::ibSourceExplorer* FieldsOf(const ibMetaData* metaData, const ibClassId& clsid, ibValue& held)
{
	if (metaData == nullptr || !IsReference(clsid) || !metaData->IsRegisterCtor(clsid))
		return nullptr;
	held = metaData->CreateObject(clsid);
	ibSourceDataObject* source = nullptr;
	return held.ConvertToValue(source) ? source->GetSourceExplorer() : nullptr;
}

// ⭐⭐ THE FIELDS OF WHAT THIS ONE REFERS TO — ONE ROAD for every question about them: each type it holds (all of them,
// or the one `target` names by the application's metaId ibFieldReferenceTypes lists it under — a reference's id carries
// it), its fields as its source lists them (FieldsOf), each the column it is — a table among them is no field: its rows
// are its own to answer — and the id its hop carries. `visit` says true to stop: the field it stopped at is returned,
// read through `held`, which the caller keeps. The list a window offers, the field a row names and the fields a
// neighbour could fill were three loops of their own, each free to tell a different story — a row naming a field the
// list never offered.
template <typename Visit>
const ibBackendSourceColumn* TargetFields(const ibPropertyObject* owner, const ibAppMetaId& target, ibValue& held,
	Visit&& visit)
{
	const ibTypeDescription* self = owner != nullptr ? TypeOf(owner) : nullptr;
	if (self == nullptr)
		return nullptr;
	for (const ibClassId& clsid : self->GetClsidList()) {
		if (target.IsOk() && clsid_appMetaId(clsid) != target)
			continue;
		const ibSourceDataObject::ibSourceExplorer* fields = FieldsOf(owner->GetMetaData(), clsid, held);
		for (unsigned int idx = 0; fields != nullptr && idx < fields->GetHelperCount(); ++idx) {
			const ibSourceDataObject::ibSourceExplorer* node = fields->GetHelper(idx);
			const ibBackendSourceColumn* field = node != nullptr && !node->IsTableSection() ? node->GetColumn() : nullptr;
			if (field == nullptr)
				continue;
			const ibAppMetaId id = node->GetSourceId();   // the application's metaId, as the hop carries it
			if (visit(id, field))
				return field;
		}
	}
	return nullptr;
}

// CAN `field` HOLD A VALUE OF WHAT `other` HOLDS? A condition holds a field against a value, so a field that cannot
// hold what the other one holds would pair them into a condition that never matches.
bool AcceptsAnyOf(const ibBackendSourceColumn* field, const ibTypeDescription& other)
{
	for (const ibClassId& held : other.GetClsidList()) {
		if (field->GetTypeDesc().ContainType(held))
			return true;
	}
	return false;
}

// ⭐⭐ A FIELD ANY NUMBER OF HOPS DEEP (Max, 2026-12-16: "through the references we can name a very deep link") — the
// neighbour the path starts at, the longest one listed, and the hops after it walked from what that neighbour refers to:
// the empty reference of its type, stepped into as the dot steps (WalkColumns). Its name is the neighbour's and the
// walked fields', dotted. What the walk made is kept in `held`, the caller's, while it reads the column. No column: the
// path names nothing now — a hop deleted or retyped on the way, which is how a row on it is told gone.
ibChoiceHolderField DeepField(const std::vector<ibChoiceHolderField>& listed, const ibMetaData* metaData,
	const ibSourceDescription& path, std::vector<ibValue>& held)
{
	const ibChoiceHolderField* base = nullptr;
	for (const ibChoiceHolderField& field : listed) {
		if (field.m_path == path)
			return field;
		const size_t hops = field.m_path.GetHopCount();
		if (hops == 0 || hops >= path.GetHopCount() || (base != nullptr && hops <= base->m_path.GetHopCount()))
			continue;
		if (std::equal(field.m_path.GetPath().begin(), field.m_path.GetPath().end(), path.GetPath().begin(),
				[](const ibSourceHop& a, const ibSourceHop& b) { return a.m_id == b.m_id; }))
			base = &field;
	}
	if (base == nullptr || base->m_column == nullptr)
		return ibChoiceHolderField();

	const size_t from = base->m_path.GetHopCount();
	const std::vector<ibSourceHop> above(path.GetPath().begin(), path.GetPath().end() - 1);
	for (const ibClassId& clsid : base->m_column->GetTypeDesc().GetClsidList()) {
		ibValue ref;
		ibSourceDataObject* source = nullptr;
		if (FieldsOf(metaData, clsid, ref) == nullptr || !ref.ConvertToValue(source))
			continue;
		std::vector<ibValue> walked{ ref };
		const ibSourceDataObject::ibSourceExplorer* level = source->WalkColumns(above, from, walked);
		const ibSourceDataObject::ibSourceExplorer* leaf = level != nullptr ? level->FindById(path.GetLeaf()) : nullptr;
		const ibBackendSourceColumn* column = leaf != nullptr && !leaf->IsTableSection() ? leaf->GetColumn() : nullptr;
		ibString text;
		const ibBackendSourceColumn* named = nullptr;
		if (column == nullptr || !source->WalkColumns(path.GetPath(), from, named, &text))
			continue;
		held.insert(held.end(), walked.begin(), walked.end());
		return ibChoiceHolderField{ path, column, base->m_spelled + text };
	}
	return ibChoiceHolderField();
}

}

// ⭐⭐ THE FIELDS STANDING BESIDE THIS ONE — the neighbours of ITS OWN HOLDER. A field on a form's are the form's
// attributes and the fields of what each holds (#616), in the form's paths; an attribute's are the fields of the record
// it stands in (HolderOf), as the record lists them; a COLUMN of a table on a form or of a tabular
// section stands among the other cells of its row first — at run time the holder of a column IS THE ROW — and under
// the record those rows belong to after: "a link by type is simply the choice of a field, of the tabular section or of
// the header" (Max, 2026-09-23). A field is named by its id, one hop, whichever of the two it is; the holder reads the
// row first and the record after it (ibChoiceHolder::GetValue above), the same two places in the same order.
//
// A header's field seen from a column is spelled `Ref.<Field>`, through the record's own reference: a section and
// its record may each hold a field under one name (a Warehouse in the header and in every row is the ordinary case).
// A deleted field stands nowhere — the record's list skips it (IsAllowed). Both lists are made of this: a link names
// one of these fields, a choice parameter takes its value from one, so the two cannot offer different neighbourhoods.
std::vector<ibChoiceHolderField> ibChoiceHolderFields(const ibPropertyObject* owner)
{
	std::vector<ibChoiceHolderField> out;
	const ibBackendTypeSourceFactory* control = ControlOf(owner);
	const bool onForm = control != nullptr && control->GetFilterSourceDataType() != ibSourceDataType::ibSourceDataType_tableColumn;
	ibSourceDescription self;   // the field itself, in the paths the list is made in
	if (onForm) {
		self = control->GetSourceDesc();
		// The form's attributes, as the control's binding picker reaches them, and one step into what each holds.
		std::vector<ibBackendSourceHolder*> sources;
		control->GetSourceList(sources);
		for (const ibBackendSourceHolder* source : sources) {
			if (source == nullptr || source->GetSourceDataType() != ibSourceDataType::ibSourceDataType_attribute)
				continue;
			const ibSourceDescription path(static_cast<ibSourceId>(source->GetId()));   // a form's hop: its form-local id
			out.push_back(ibChoiceHolderField{ path, source, source->GetName() });
			const ibSourceDataObject* held = source->GetSourceValue();
			AppendFields(held != nullptr ? held->GetSourceExplorer() : nullptr, path, source->GetName(), out);
		}
	}
	else {
		const ibChoiceHolder holder = HolderOf(owner);
		const ibSourceDataObject::ibSourceExplorer* row = holder.m_table != nullptr ? holder.m_table->GetSourceExplorer() : nullptr;
		const ibSourceDataObject::ibSourceExplorer* header = holder.m_source != nullptr ? holder.m_source->GetSourceExplorer() : nullptr;
		AppendFields(row, ibSourceDescription(), ibString(), out);
		AppendFields(header, ibSourceDescription(), row != nullptr && header != nullptr ? header->GetSourceName() : ibString(), out);
		const ibSourceDescription& standing = holder.m_path.IsOk() ? holder.m_path
			: control != nullptr ? control->GetSourceDesc() : holder.m_path;
		if (standing.IsOk())
			self = ibSourceDescription(standing.GetLeaf());   // a field here is one hop: its own id
	}

	// ⭐ NOT ITSELF: a field cannot govern itself, and does not narrow itself — said here, so no list has to. Told by its
	// PATH, the id its hop carries: a field on a form by its binding, a column or an attribute by the leaf of where it
	// stands (ibChoiceHolder::m_path). ⚠ Not by its column — a section lists its attribute as the column-info it keeps for
	// it, not as the attribute — and not by its name: a row and the header above it may each hold a field under one name
	// (2026-12-16, `Warehouse` was offered beside itself).
	if (self.IsOk())
		std::erase_if(out, [&self](const ibChoiceHolderField& field) { return field.m_path == self; });
	return out;
}

std::vector<ibChoiceHolderField> ibChoiceHolderFields(const ibPropertyObject* owner, const ibChoiceHolderField& field,
	std::vector<ibValue>& held)
{
	std::vector<ibChoiceHolderField> out;
	for (const ibClassId& clsid : field.m_column->GetTypeDesc().GetClsidList()) {
		ibValue ref;
		AppendFields(FieldsOf(owner->GetMetaData(), clsid, ref), field.m_path, field.m_spelled, out);
		held.push_back(ref);
	}
	return out;
}

ibString ibChoiceHolderName(const ibPropertyObject* owner)
{
	// The place the field stands in, named by its type — a control's as an attribute's.
	return HolderName(HolderOf(owner));
}

// The name lookups the header declares — each asked of the place such a field actually lives: a neighbour as the list
// names it, a field reached through one by the dot as the walk from it does (DeepField).
ibString ibChoiceHolderFieldName(const ibPropertyObject* owner, const ibSourceDescription& path)
{
	std::vector<ibValue> held;
	return ibChoiceHolderFieldNamed(owner, path, held).m_spelled;
}

ibChoiceHolderField ibChoiceHolderFieldNamed(const ibPropertyObject* owner, const ibSourceDescription& path,
	std::vector<ibValue>& held)
{
	return DeepField(ibChoiceHolderFields(owner), owner != nullptr ? owner->GetMetaData() : nullptr, path, held);
}

ibChoiceHolderField ibChoiceHolderFieldNamed(const ibPropertyObject* owner, const ibString& name, std::vector<ibValue>& held)
{
	const std::vector<ibChoiceHolderField> listed = ibChoiceHolderFields(owner);
	const ibMetaData* const metaData = owner != nullptr ? owner->GetMetaData() : nullptr;

	// The neighbour the name starts with — the longest spelled one, a whole word of it: `Object.Kind` before `Object`.
	const ibChoiceHolderField* base = nullptr;
	for (const ibChoiceHolderField& field : listed) {
		if (field.m_spelled.IsSameAs(name, false))
			return field;
		const size_t length = field.m_spelled.length();
		if (length < name.length() && name[length] == ibT('.') && name.Left(length).IsSameAs(field.m_spelled, false)
			&& (base == nullptr || length > base->m_spelled.length()))
			base = &field;
	}
	if (base == nullptr || base->m_column == nullptr)
		return ibChoiceHolderField();

	// …and the words after it, walked from what it refers to: a name its level has nothing called RAISES with what that
	// level offers (WalkColumns) — the asker's next move is to pick one of them.
	const ibString rest = name.Mid(base->m_spelled.length() + 1);
	for (const ibClassId& clsid : base->m_column->GetTypeDesc().GetClsidList()) {
		ibValue ref;
		ibSourceDataObject* source = nullptr;
		if (FieldsOf(metaData, clsid, ref) == nullptr || !ref.ConvertToValue(source))
			continue;
		ibSourceDescription path = base->m_path;
		held.push_back(ref);
		source->WalkColumns(rest, base->m_spelled, path, held);
		return DeepField(listed, metaData, path, held);
	}
	ibBackendRuntimeException::Error(_("'%s' holds a value - nothing unfolds from it, so '%s' cannot follow"),
		base->m_spelled, rest);
}

ibString ibChoiceTargetFieldName(const ibPropertyObject* owner, const ibAppMetaId& id)
{
	ibValue held;
	const ibBackendSourceColumn* field = ibChoiceTargetField(owner, id, held);
	return field != nullptr ? field->GetName() : ibEmptyString;
}

ibString ibChoiceTargetFieldName(const ibMetaData* metaData, const ibTypeDescription& chosen, const ibAppMetaId& id)
{
	for (const ibClassId& clsid : chosen.GetClsidList()) {
		ibValue held;
		const ibSourceDataObject::ibSourceExplorer* fields = FieldsOf(metaData, clsid, held);
		const ibSourceDataObject::ibSourceExplorer* field = fields != nullptr ? fields->FindById(id) : nullptr;
		if (field != nullptr)
			return field->GetSourceName();
	}
	return ibEmptyString;
}

// The types this field refers to, as a list to pick from — ReferencedObjects, said as rows, each by the application's
// metaId: what a field refers to may be a package's.
void ibFieldReferenceTypes(const ibPropertyObject* owner, ibPropertyChoiceList& list)
{
	for (const ibValueMetaObject* named : ReferencedObjects<ibValueMetaObject>(owner))
		list.Add(named->GetAppMetaId(), named->GetName(), named->GetSynonym(),
			ibVariant(named->GetAppMetaId()), named->GetClassType());
}

void ibChoiceParameterList(const ibPropertyObject* owner, const ibAppMetaId& target, ibPropertyChoiceList& list)
{
	if (!target.IsOk())
		return;
	ibValue held;
	TargetFields(owner, target, held, [&list](const ibAppMetaId& id, const ibBackendSourceColumn* field) {
		list.Add(id, field->GetName(), field->GetSynonym(), ibVariant(id), field->GetColumnPicture());
		return false;
	});
}

// ⭐ THE PARAMETER IS A COLUMN OF WHAT IS CHOSEN, found by the id its hop carries among the fields the list offers
// (TargetFields) — a composite field refers to more than one thing; the parameter belongs to one of them, and which
// one is answered by finding it rather than by asking the author to say again. `held` keeps that source while the column
// is read.
const ibBackendSourceColumn* ibChoiceTargetField(const ibPropertyObject* owner, const ibAppMetaId& id, ibValue& held)
{
	return TargetFields(owner, ibAppMetaId(), held,
		[&id](const ibAppMetaId& field, const ibBackendSourceColumn*) { return field == id; });
}

// ⭐ ASKED OF THE CLASS'S OWN KIND (core/clsid.h), not of a list of classes: a primitive, the engine's enumeration, or —
// the one finite reference — the application's enumeration's member (its metaclass, read off the id).
bool ibIsChoiceType(const ibClassId& clsid)
{
	return IsPrimitive(clsid) || IsEnum(clsid)
		|| (IsReference(clsid) && clsid_metaclass(clsid) == clsid_metaclass(g_metaEnumerationCLSID));
}

// …and a fixed value: a primitive, the engine's enumeration, any reference (a value the application declares).
bool ibIsChoiceParameterType(const ibTypeDescription& typeDesc)
{
	const std::vector<ibClassId>& clsids = typeDesc.GetClsidList();
	return !clsids.empty() && std::all_of(clsids.begin(), clsids.end(),
		[](const ibClassId& clsid) { return IsPrimitive(clsid) || IsEnum(clsid) || IsReference(clsid); });
}

void ibChoiceParametersForSource(const ibPropertyObject* owner, const ibChoiceHolderField& source,
	std::vector<ibAppMetaId>& out, ibAppMetaId* obvious)
{
	if (obvious != nullptr)
		*obvious = ibAppMetaId();

	// The field the value will come from — its name and what it holds are the two things asked about; the fields of what
	// this one refers to, what it could fill.
	if (source.m_column == nullptr)
		return;

	ibAppMetaId byName;
	ibValue held;
	TargetFields(owner, ibAppMetaId(), held, [&](const ibAppMetaId& id, const ibBackendSourceColumn* field) {
		if (!AcceptsAnyOf(field, source.m_column->GetTypeDesc()))
			return false;
		if (!byName.IsOk() && field->GetName().IsSameAs(source.m_column->GetName(), false))
			byName = id;
		else
			out.push_back(id);
		return false;
	});

	// …and the one named the same goes first: it is the answer an author already gave by naming them
	// alike, and it stays the answer when several others would also fit.
	if (byName.IsOk())
		out.insert(out.begin(), byName);

	// THE OBVIOUS ONE, said rather than left to be inferred: the field named the same, else the only
	// candidate there is. Nothing when the answer is a real choice.
	if (obvious != nullptr)
		*obvious = byName.IsOk() ? byName : (out.size() == 1 ? out.front() : ibAppMetaId());
}
