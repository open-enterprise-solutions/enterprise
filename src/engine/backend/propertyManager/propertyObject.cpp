////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko, wxFormBuider-team
//	Description : base object for property objects
////////////////////////////////////////////////////////////////////////////

#include "propertyObject.h"
#include "core/serialize/dataBuilder.h"   // ibDataValue — property node serialization
#include "backend/metaData.h"                                        // GetAnyArrayObject — the candidates
#include "backend/propertyManager/property/variant/variantOwner.h"   // the variant a relationship holds

#define propBlock 0x00023456
#define eventBlock 0x00023457

namespace ibPropertyGate {

// Said once, so neither verb below repeats the null check at every place it has something to say.
static void Refuse(ibString* refusal, const ibString& text)
{
	if (refusal != nullptr)
		*refusal = text;
}

// A VETO IS AN ANSWER, not a failure — an object refusing a value knows something the caller
// does not, and it is the same refusal a person meets in the inspector.
static bool AskChange(ibPropertyObject* asked, ibProperty* property, const ibVariant& newValue, ibString* refusal)
{
	if (asked->OnPropertyChanging(property, newValue))
		return true;
	const ibString reason = asked->GetPropertyRefusal(property, newValue);
	Refuse(refusal, !reason.IsEmpty() ? reason : ibString::Format(
		_("'%s' would not accept that value - the object refused the change."),
		property->GetName()));
	return false;
}

// …and a handler's.
static bool AskChange(ibPropertyObject* asked, ibEvent* event, const ibVariant& newValue, ibString* refusal)
{
	if (asked->OnEventChanging(event, newValue))
		return true;
	Refuse(refusal, ibString::Format(
		_("'%s' would not accept that handler - the object refused the change."),
		event->GetName()));
	return false;
}

bool SetValue(ibPropertyObject* asked, ibProperty* property, const ibVariant& newValue, ibString* refusal)
{
	if (property == nullptr)
		return false;

	// The property's own owner when no selection was named — a caller outside an editor has one
	// object in hand and no notion of "what is selected".
	if (asked == nullptr)
		asked = property->GetPropertyObject();

	if (asked == nullptr) {
		Refuse(refusal, ibString::Format(
			_("'%s' belongs to nothing that could accept a change."), property->GetName()));
		return false;
	}

	const ibVariant oldValue = property->GetValue();

	if (!AskChange(asked, property, newValue, refusal))
		return false;

	property->SetValue(newValue);
	asked->OnPropertyChanged(property, oldValue, newValue);

	// FROM THE PROPERTY'S REAL OWNER, which may be a nested child the asked object only accumulates.
	if (ibPropertyObject* owner = property->GetPropertyObject())
		owner->OnChildChanged();

	return true;
}

// A VALUE THE PROPERTY READS ITSELF — a node arriving from a wire, a script's value — for a property and an event alike:
// only it knows its shape (`read`), and what it read is put back as it was, to be placed through the four steps of
// `door`: the owner asked first, as with a value from the grid.
template <typename typeProperty, typename typeRead, typename typeDoor, typename typeTelling>
static bool SetReadValue(ibPropertyObject* asked, typeProperty* property, typeRead read, ibString* refusal,
	typeDoor door, typeTelling telling)
{
	if (property == nullptr)
		return false;

	const ibVariant oldValue = property->GetValue();
	const ibDataValue oldNode = property->GetNodeValue();
	if (!read(property)) {
		Refuse(refusal, ibString::Format(_("'%s' would not take that value."), property->GetName()));
		return false;
	}
	const ibVariant readValue = property->GetValue();
	if (readValue.GetRef() != oldValue.GetRef()) {
		property->SetValue(oldValue);
		return door(asked, property, readValue, refusal);
	}

	// …A CELL READ IN PLACE: the value before it is the value after it. What it held is put back as it was, so the owner
	// is asked with the property as it stands, as for any value, and reads what it held while it is asked; what was read
	// is put in again once it says yes.
	if (asked == nullptr)
		asked = property->GetPropertyObject();
	if (asked != nullptr) {
		const ibDataValue readNode = property->GetNodeValue();
		property->SetNodeValue(oldNode);
		if (!AskChange(asked, property, readValue, refusal))
			return false;
		property->SetNodeValue(readNode);
		telling(asked, property, oldValue, readValue);
	}
	if (ibPropertyObject* owner = property->GetPropertyObject())
		owner->OnChildChanged();
	return true;
}

// The four steps and the telling of a property, for whatever it read.
static bool SetReadValue(ibPropertyObject* asked, ibProperty* property, const auto& read, ibString* refusal)
{
	return SetReadValue(asked, property, read, refusal,
		[](ibPropertyObject* asked, ibProperty* property, const ibVariant& value, ibString* refusal) {
			return SetValue(asked, property, value, refusal); },
		[](ibPropertyObject* asked, ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) {
			asked->OnPropertyChanged(property, oldValue, newValue); });
}

bool SetValue(ibPropertyObject* asked, ibProperty* property, const ibDataValue& newValue, ibString* refusal)
{
	return SetReadValue(asked, property,
		[&newValue](ibProperty* property) { return property->SetNodeValue(newValue); }, refusal);
}

bool SetDataValue(ibPropertyObject* asked, ibProperty* property, const ibValue& newValue, ibString* refusal)
{
	return SetReadValue(asked, property,
		[&newValue](ibProperty* property) { return property->SetDataValue(newValue); }, refusal);
}

bool SetEvent(ibPropertyObject* asked, ibEvent* event, const ibVariant& newValue, ibString* refusal)
{
	if (event == nullptr)
		return false;

	if (asked == nullptr)
		asked = event->GetPropertyObject();

	if (asked == nullptr) {
		Refuse(refusal, ibString::Format(
			_("'%s' belongs to nothing that could accept a handler."), event->GetName()));
		return false;
	}

	const ibVariant oldValue = event->GetValue();

	if (!AskChange(asked, event, newValue, refusal))
		return false;

	event->SetValue(newValue);
	asked->OnEventChanged(event, oldValue, newValue);

	if (ibPropertyObject* owner = event->GetPropertyObject())
		owner->OnChildChanged();

	return true;
}

bool SetEvent(ibPropertyObject* asked, ibEvent* event, const ibDataValue& newValue, ibString* refusal)
{
	return SetReadValue(asked, event, [&newValue](ibEvent* event) { return event->SetNodeValue(newValue); }, refusal,
		[](ibPropertyObject* asked, ibEvent* event, const ibVariant& value, ibString* refusal) {
			return SetEvent(asked, event, value, refusal); },
		[](ibPropertyObject* asked, ibEvent* event, const ibVariant& oldValue, const ibVariant& newValue) {
			asked->OnEventChanged(event, oldValue, newValue); });
}

} // namespace ibPropertyGate

ibPropertyChoiceMode ibBackendProperty::CreateValueList(ibPropertyChoiceList& list,
	ibPropertyChoiceMode mode, const std::initializer_list<ibClassId> classes,
	bool (*accept)(const ibPropertyObject*))
{
	// ⚠ THE CONST OWNER, deliberately. GetMetaData has an overload pair and the non-const one is a
	// wxFAIL unless a subclass overrode it — reading through the const handle is both the working
	// road and the honest one: listing what a property MAY hold changes nothing.
	//
	// No dynamic_cast: the owner answers GetMetaData virtually. It used to be cast to
	// ibValueMetaObjectGenericData first, which is the narrower type nobody here needed.
	const ibPropertyObject* owner = m_owner;
	const ibMetaData* metaData = owner != nullptr ? owner->GetMetaData() : nullptr;
	if (metaData == nullptr)
		return ibPropertyChoiceMode::None;

	for (const ibValueMetaObject* object : metaData->GetAnyArrayObject(classes)) {

		if (accept != nullptr && !accept(object))
			continue;

		// ⭐ THE VARIANT IS BUILT WHILE LISTING, so a caller that picked an item has nothing left to
		// work out: it places this. One metaId per choice, because one choice is one relationship —
		// a Mult property composes the set out of the ones that were picked.
		// ⭐ THE NUMBER SAYS WHICH, THE VARIANT IS WHAT TO PLACE. The metaId identifies the candidate
		// — a wxPGChoices entry carries it and a caller points at it by that. The value is the
		// METADESCRIPTION, built here while listing, so whoever picked this item places it as it
		// stands and nothing downstream has to turn a number back into a relationship. Drawn as its
		// class, and its class its data: the kind a window groups it under.
		list.Add(object->GetAppMetaId(), object->GetName(), object->GetSynonym(),
			ibVariant(new ibVariantOwner(owner, ibMetaDescription(object->GetAppMetaId()))),
			object->GetClassType(), object->GetClassType());
	}

	// THE MODE EVEN WHEN THE LIST CAME OUT EMPTY. "There is nothing of that kind in this
	// application yet" is a real answer — it is what a caller sees before the first chart of
	// accounts exists — and it is NOT "this property is not chosen from a list". Collapsing the two
	// would make an empty application look like an unsupported property.
	return mode;
}

////////////////////////////////////////////////////////////////////////


////////////////////////////////////////////////////////////////////////

bool ibBackendProperty::IsEditable() const
{
	return m_owner ? m_owner->IsEditable() : false;
}

///////////////////////////////////////////////////////////////////////////////

void ibProperty::InitProperty(ibPropertyCategory* cat, const ibVariant& value)
{
	m_owner->AddProperty(this);
	if (cat != nullptr) cat->AddProperty(this);
	DoSetValue(value);
}

void ibEvent::InitEvent(ibPropertyCategory* cat, const ibVariant& value)
{
	m_owner->AddEvent(this);
	if (cat != nullptr) cat->AddEvent(this);
	DoSetValue(value);
}

///////////////////////////////////////////////////////////////////////////////

///////////////////////////////////////////////////////////////////////////////
// copy & paste hooks over the node value. Default = the property's node value; the
// owner's CopyProperty / PasteProperty does the byte transport once via the provider.
bool ibBackendProperty::CopyNodeValue(ibDataValue& value) const
{
	return WriteNodeValue(value);
}

bool ibBackendProperty::PasteNodeValue(const ibDataValue& value)
{
	return SetNodeValue(value);   // through the door, so a pasted "nothing" cannot unset a default
}

// The read door — the gate every property type is spared. See the header for what conflating
// "absent" with "the type's zero" cost, and why the answer for absent is `false` rather than a
// value: nothing was read, and the constructor's default stands.
bool ibBackendProperty::SetNodeValue(const ibDataValue& value)
{
	if (value.IsEmpty())
		return false;

	// ⭐⭐ …AND THE SHAPE IS GATED HERE TOO, for the same reason absence is: so a property type is
	// spared the question and cannot answer it by RAISING.
	//
	// A property that holds a NODE reads it with `AsChild()`, which throws on any other kind — the
	// type description says so in a comment beside the call, and four more readers do the same
	// (the two event properties, the form's pair). Handed a string, the throw goes straight past
	// every caller that was collecting refusals: `metadata_create` answered
	// `ibDataValue: wrong value kind (expected 6, got 4)` — numbers, about a serialised shape — and
	// the object it had ALREADY created was never mentioned, so a dimension nobody knew about
	// stayed behind in the register (measured over MCP, 2026-09-03; a half-built object blocks the
	// application from being saved at all).
	//
	// The comparison is with what the property HOLDS, which is the same fact the refusal upstairs
	// already prints ("It holds a %s - send one of that shape"). A property whose value is not
	// readable yet answers nothing and is let through, as before: this decides a mismatch, not a
	// shape.
	const ibDataValue held = GetNodeValue();
	if (held.Kind() == ibDataKind::Child && value.Kind() != ibDataKind::Child)
		return false;

	return ReadNodeValue(value);
}

// by-value convenience — delegates to the virtual out-param getter (so it dispatches
// to the property type's override) and yields the value for inline placement.
// Yields null when the getter declines (returns false).
ibDataValue ibBackendProperty::GetNodeValue() const
{
	ibDataValue value;
	if (!WriteNodeValue(value))
		return ibDataValue();
	return value;
}

///////////////////////////////////////////////////////////////////////////////
// property -> protocol value

#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibProperties — the row's keys
#include "core/typeName.h"       // ibTypeInfoName — a property's class, named as the client registers it

bool ibBackendProperty::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (reader != ibReader::Cell)
		return false;
	row.SetValue(ibProtocol::ibSchema::ibProperties::Name, GetName());
	row.SetValue(ibProtocol::ibSchema::ibProperties::Title, GetLabel());
	if (!GetHelp().IsEmpty())
		row.SetValue(ibProtocol::ibSchema::ibProperties::Help, GetHelp());
	// The class a client shows it by — a SUBCLASS goes by its own name, and a client shows only the classes it registers
	// (ibPropertyRegistry, the browser's defineProperty): one it does not know is its bare value (2026-11-23: a field's
	// View, an enumeration narrowed by a subclass, read "0").
	row.SetValue(ibProtocol::ibSchema::ibProperties::Class, ibTypeInfoName(typeid(*this)));

	// …as it is stored: a scalar a field, a composite (a type description) a node of its own.
	const ibDataValue value = GetNodeValue();
	if (value.Kind() == ibDataKind::Child)
		row.SetProperty(ibProtocol::ibSchema::ibProperties::Value, value);
	else
		row.AddField(ibProtocol::ibSchema::ibProperties::Value, value);
	// …and what it reads as — what the client shows where it has no editor of its own for the class.
	row.SetValue(ibProtocol::ibSchema::ibProperties::Presentation, ibString(GetValue().GetString()));

	if (!IsEditable())
		row.SetValue(ibProtocol::ibSchema::ibProperties::ReadOnly, true);
	return true;
}

bool ibEvent::GetProtocolValue(ibDataNode& row, ibReader reader)
{
	if (!ibBackendProperty::GetProtocolValue(row, reader))
		return false;
	std::vector<ibDataValue> args;
	for (const ibString& arg : GetArgs())
		args.push_back(ibDataValue::String(arg));
	if (!args.empty())
		row.AddField(ibProtocol::ibSchema::ibProperties::Args, ibDataValue::Array(std::move(args)));
	return true;
}

///////////////////////////////////////////////////////////////////////////////

#include "backend/backend_mainFrame.h"
#include "backend/appData.h"
#include "backend/session/session.h"

ibPropertyObject::ibPropertyObject()
{
	m_category = new ibPropertyCategory(this);
}

ibPropertyObject::~ibPropertyObject()
{
	// Clear dangling reference on the main frame's property slot if this
	// is the current selection. Explicit chain through appData → main
	// session → frame; null-guarded for headless (no UI). TODO: replace
	// this with an observer pattern so ibPropertyObject doesn't reach
	// the frame at destruction time.
	//
	// ⚠ FIRST, WHILE THE INSPECTOR STILL KNOWS US: it tells the object it
	// shows by the notifier's owner (ShownObject), and the loop below clears
	// that owner — asked after it, GetProperty already answered nothing and
	// the panel kept the rows of an object that was gone (a closed sheet's
	// R1C1 under the next tab).
	//
	// Deliberately NOT ibSession::CurrentFrame(): that door is shut on a
	// force-exiting session, and rightly so — but this is not someone
	// reaching for a window to work with, it is the window's own slot
	// being cleaned of a pointer that is about to dangle. Exactly then it
	// matters most, because a forced close is when this object dies with
	// the frame still standing.
	ibSession* const owner = ibSession::Current();
	if (auto* frame = owner != nullptr ? owner->GetFrame() : nullptr) {
		if (this == frame->GetProperty()) {
			frame->SetProperty(nullptr);
		}
	}

	// Sever the attach graph both ways so no back-link outlives us: our attached children drop their
	// upward owner-link, and if we were attached to an owner, we leave its downward list.
	DetachAllPropertyObjects();
	if (m_attachOwner != nullptr)
		m_attachOwner->RemoveAttachedObject(this);

	// Same rule for the notifiers: a front outlives the object it shows (a reload, a deleted node, a
	// re-materialised value all kill us under a live inspector). Clearing the owner is what tells it
	// the pointer it kept is now a corpse — it can no longer ask us anything after this line.
	for (ibPropertyObjectNotifier* notifier : m_notifiers)
		if (notifier->GetOwner() == this)
			notifier->SetOwner(nullptr);
	m_notifiers.clear();

	delete m_category;

	for (auto& property : m_properties)
		delete property.second;

	for (auto& event : m_events)
		delete event.second;
}

ibString ibPropertyObject::GetIndentString(int indent) const
{
	ibString s;
	for (int i = 0; i < indent; i++) s += ibT(" ");
	return s;
}

ibProperty* ibPropertyObject::GetProperty(const ibString& nameParam) const
{
	std::map<ibString, ibProperty*>::const_iterator it = std::find_if(m_properties.begin(), m_properties.end(),
		[nameParam](const std::pair<ibString, ibProperty*>& pair) {
			return stringUtils::IsSameAs(nameParam, pair.first);
		}
	);

	if (it != m_properties.end())
		return it->second;

	// Route to an attached object — its properties appear as part of ours in the
	// inspector, but the property (its owner, its OnPropertyChanged) lives on IT.
	for (ibPropertyObject* other : m_attachedObjects)
		if (ibProperty* p = other->GetProperty(nameParam))
			return p;

	return nullptr;
}

unsigned int ibPropertyObject::GetPropertyCount() const
{
	unsigned int count = (unsigned int)m_properties.size();
	for (ibPropertyObject* other : m_attachedObjects)
		count += other->GetPropertyCount();
	return count;
}

ibProperty* ibPropertyObject::GetProperty(unsigned int idx) const
{
	// Its own by their place, then each attached object's — the walk GetPropertyCount counts. Past the last: none.
	if (idx < m_properties.size()) {
		std::map<ibString, ibProperty*>::const_iterator it = m_properties.begin();
		std::advance(it, idx);
		return it->second;
	}

	idx -= (unsigned int)m_properties.size();
	for (ibPropertyObject* other : m_attachedObjects) {
		const unsigned int count = other->GetPropertyCount();
		if (idx < count)
			return other->GetProperty(idx);
		idx -= count;
	}

	return nullptr;
}

ibEvent* ibPropertyObject::GetEvent(const ibString& nameParam) const
{
	std::map<ibString, ibEvent*>::const_iterator it = std::find_if(m_events.begin(), m_events.end(),
		[nameParam](const std::pair<ibString, ibEvent*>& pair) {
			return stringUtils::IsSameAs(nameParam, pair.first);
		}
	);

	if (it != m_events.end())
		return it->second;

	// Route to an attached object — its events appear as ours, as its properties do (GetProperty), but the event (its
	// owner, its OnEventChanged) lives on IT.
	for (ibPropertyObject* other : m_attachedObjects)
		if (ibEvent* event = other->GetEvent(nameParam))
			return event;

	//LogDebug("[ibPropertyObject::GetEvent] ibEvent " + name + " not found!");
	return nullptr;
}

unsigned int ibPropertyObject::GetEventCount() const
{
	unsigned int count = (unsigned int)m_events.size();
	for (ibPropertyObject* other : m_attachedObjects)
		count += other->GetEventCount();
	return count;
}

ibEvent* ibPropertyObject::GetEvent(unsigned int idx) const
{
	// Its own by their place, then each attached object's — the walk GetEventCount counts. Past the last: none.
	if (idx < m_events.size()) {
		std::map<ibString, ibEvent*>::const_iterator it = m_events.begin();
		std::advance(it, idx);
		return it->second;
	}

	idx -= (unsigned int)m_events.size();
	for (ibPropertyObject* other : m_attachedObjects) {
		const unsigned int count = other->GetEventCount();
		if (idx < count)
			return other->GetEvent(idx);
		idx -= count;
	}

	return nullptr;
}

void ibPropertyObject::AddProperty(ibProperty* prop)
{
	m_properties.emplace(std::map<ibString, ibProperty*>::value_type(prop->GetName(), prop));
}

void ibPropertyObject::AddEvent(ibEvent* event)
{
	m_events.emplace(std::map<ibString, ibEvent*>::value_type(event->GetName(), event));
}

void ibPropertyObject::AddNotifier(ibPropertyObjectNotifier* notifier)
{
	if (notifier == nullptr)
		return;
	m_notifiers.push_back(notifier);
	notifier->SetOwner(this);
}

void ibPropertyObject::RemoveNotifier(ibPropertyObjectNotifier* notifier)
{
	if (notifier == nullptr)
		return;
	std::erase(m_notifiers, notifier);
	if (notifier->GetOwner() == this)
		notifier->SetOwner(nullptr);
}

bool ibPropertyObject::HideProperty(const ibProperty* property, bool hide)
{
	if (property == nullptr)
		return false;
	bool result = false;
	for (ibPropertyObjectNotifier* notifier : m_notifiers)
		if (notifier->PropertyHidden(property, hide))
			result = true;
	// ⭐ …AND UP THE ATTACH CHAIN. An attached object's properties are DRAWN by its owner's
	// inspector, and the notifier lives on the owner — so an attached object hiding one of its own
	// properties reached nobody at all. (That is why a composition kept showing Source and Query
	// text after being told to hide them: it was talking to an empty notifier list.)
	if (m_attachOwner != nullptr && m_attachOwner != this && m_attachOwner->HideProperty(property, hide))
		result = true;
	return result;
}

void ibPropertyObject::AttachPropertyObject(ibPropertyObject* other)
{
	if (other == nullptr || other == this)
		return;
	m_attachedObjects.push_back(other);
	other->m_attachOwner = this;   // upward back-link: a change in the attached object bubbles up to us
}

void ibPropertyObject::DetachAllPropertyObjects()
{
	for (ibPropertyObject* other : m_attachedObjects)
		if (other != nullptr && other->m_attachOwner == this)
			other->m_attachOwner = nullptr;   // drop the back-link so it never dangles past us
	m_attachedObjects.clear();
}

void ibPropertyObject::RemoveAttachedObject(ibPropertyObject* other)
{
	if (other == nullptr)
		return;
	std::erase(m_attachedObjects, other);
	if (other->m_attachOwner == this)
		other->m_attachOwner = nullptr;
}

bool ibPropertyObject::ReadProperty(const ibDataNode& node)
{
	// Base default: route through attached objects — their data is part of us. A type
	// with own data overrides, does its own, then calls this base to include attached.
	for (ibPropertyObject* other : m_attachedObjects)
		other->ReadProperty(node);
	return true;
}

bool ibPropertyObject::WriteProperty(ibDataNode& node) const
{
	for (ibPropertyObject* other : m_attachedObjects)
		other->WriteProperty(node);
	return true;
}

unsigned int ibPropertyObject::GetPropertyIndex(const ibString& nameParam) const {
	return std::distance(m_properties.begin(),
		std::find_if(m_properties.begin(), m_properties.end(),
			[nameParam](const  std::pair<ibString, ibProperty*>& pair) {
				return stringUtils::IsSameAs(nameParam, pair.first);
			}
		)
	);
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Copy/paste fill ONE node — props + events as named values on it, as a control writes them; each property yields
// its node value. The one walk a metaobject's payload and a form's control both take.
bool ibPropertyObject::CopyProperty(ibDataNode& node) const
{
	for (unsigned int idx = 0; idx < GetPropertyCount(); idx++) {
		ibProperty* prop = GetProperty(idx);
		ibASSERT(prop);
		ibDataValue value;
		if (!prop->CopyNodeValue(value))
			return false;
		node.SetProperty(prop->GetName(), value);
	}
	for (unsigned int idx = 0; idx < GetEventCount(); idx++) {
		ibEvent* event = GetEvent(idx);
		ibASSERT(event);
		ibDataValue value;
		if (!event->CopyNodeValue(value))
			return false;
		node.SetProperty(event->GetName(), value);
	}
	return true;
}

bool ibPropertyObject::PasteProperty(const ibDataNode& node)
{
	// PASTE IS A MERGE BY NAME, and the loop is over the TARGET's properties for that reason: what
	// both sides have is carried over, what only the source has is dropped, and what only the
	// TARGET has KEEPS ITS DEFAULT. That last case is why the absent value is skipped instead of
	// being handed over as an empty ibDataValue — a property type that (rightly) refuses an empty
	// value made the whole paste fail, so pasting a Document onto a Constant died instead of
	// copying the properties the two do share. "Nothing arrived" is not "an empty value arrived".
	for (unsigned int idx = 0; idx < GetPropertyCount(); idx++) {
		ibProperty* prop = GetProperty(idx);
		ibASSERT(prop);
		auto incoming = node.FindProperty(prop->GetName());
		if (!incoming)
			continue;
		if (!prop->PasteNodeValue(*incoming))
			return false;
	}
	for (unsigned int idx = 0; idx < GetEventCount(); idx++) {
		ibEvent* event = GetEvent(idx);
		ibASSERT(event);
		auto incoming = node.FindProperty(event->GetName());
		if (!incoming)
			continue;
		if (!event->PasteNodeValue(*incoming))
			return false;
	}
	return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////

void ibPropertyCategory::AddProperty(ibProperty* property)
{
	m_properties.emplace_back(property->GetName());
}

ibPropertyCategory* ibPropertyCategory::GetCategory(unsigned int index) const
{
	if (index < m_categories.size()) return m_categories[index];
	index -= m_categories.size();
	// Attached: flatten the attached objects' OWN sub-categories straight in (skip their
	// hidden "property and event" root), so they show under us without that wrapper.
	if (this == m_owner->GetCategory()) {
		for (ibPropertyObject* other : m_owner->GetAttachedObjects()) {
			ibPropertyCategory* root = other->GetCategory();
			const unsigned int cnt = root->GetCategoryCount();
			if (index < cnt) return root->GetCategory(index);
			index -= cnt;
		}
	}
	// Out of range. Returning a fresh category here leaked it (nothing owns it — the
	// dtor only sweeps m_categories) AND hid the bad index behind an empty stand-in.
	// Null says what happened; GetCategoryCount is the bound callers walk.
	return nullptr;
}

unsigned int ibPropertyCategory::GetCategoryCount() const
{
	unsigned int n = (unsigned int)m_categories.size();
	if (this == m_owner->GetCategory())
		for (ibPropertyObject* other : m_owner->GetAttachedObjects())
			n += other->GetCategory()->GetCategoryCount();
	return n;
}

void ibPropertyCategory::AddEvent(ibEvent* event)
{
	m_events.emplace_back(event->GetName());
}

void ibPropertyCategory::AddCategory(ibPropertyCategory* cat)
{
	m_categories.emplace_back(cat);
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
