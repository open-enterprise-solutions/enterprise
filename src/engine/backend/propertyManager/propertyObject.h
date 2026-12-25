#ifndef __PROPERTY_OBJECT_H__
#define __PROPERTY_OBJECT_H__

#include "backend/backend_core.h"
#include "backend/rowValues.h"   // ibRowValues — an object's properties by name, one sorted array
#include "core/variant.h"   // ibVariant — a property's live value

///////////////////////////////////////////////////////////////////////////////

class BACKEND_API ibPropertyObject;
class BACKEND_API ibEventDispatcher;   // backend/eventDispatcher.h — the facet a concrete event exposes

///////////////////////////////////////////////////////////////////////////////

class BACKEND_API ibProperty;
class BACKEND_API ibEvent;
class ibDataNode;   // serialize/dataBuilder.h — universal structure node
class ibDataValue;  // serialize/dataBuilder.h — a node value (scalar / Child)

///////////////////////////////////////////////////////////////////////////////

class BACKEND_API ibMetaData;

// owning smart pointer over ibValue-derived types (defined in value_ptr.h,
// pulled in transitively via value.h at the bottom of this header). Forward
// declared here so m_children can be a vector of owning handles.
template <class T> class ibValuePtr;

///////////////////////////////////////////////////////////////////////////////

#include "core/memory/memoryStream.h"
#include "core/description/pictureDescription.h"   // ibPictureDescription — a choice's picture, by its id
#include "core/propertyChoiceMode.h"               // ibPropertyChoiceMode — how many of the choices are held
#include "backend/backend_exception.h"   // ibBackendException — a cell that is not what it is asked for raises

#include <cassert>
#include <concepts>   // std::derived_from — what CreateProperty and CreateEvent make
#include <initializer_list>   // CreateProperty — a list in braces, taken as it is

///////////////////////////////////////////////////////////////////////////////

#define propertyDefName		ibT("propertyEvent")
#define propertyDefLabel	_("property and event")

///////////////////////////////////////////////////////////////////////////////

class BACKEND_API ibPropertyCategory final {
public:

	~ibPropertyCategory() {
		for (auto& category : m_categories) delete category;
	}

	void AddProperty(ibProperty* property);
	void AddEvent(ibEvent* event);
	void AddCategory(ibPropertyCategory* cat);

	const ibString& GetName() const { return m_catName; }
	ibString GetLabel() const { return (m_catLabel.IsEmpty()) ? m_catName : m_catLabel; }
	const ibString& GetHelp() const { return m_catHelp; }

	ibString GetPropertyName(unsigned int index) const {
		if (index < m_properties.size()) return m_properties[index];
		return ibEmptyString;
	}

	ibString GetEventName(unsigned int index) const {
		if (index < m_events.size()) return m_events[index];
		return ibEmptyString;
	}

	ibPropertyCategory* GetCategory(unsigned int index) const;

	ibPropertyObject* GetPropertyObject() const { return m_owner; }

	unsigned int GetPropertyCount() const { return m_properties.size(); }
	unsigned int GetEventCount() const { return m_events.size(); }
	unsigned int GetCategoryCount() const;

	friend class ibPropertyObject;

private:

	ibPropertyCategory(ibPropertyObject* object) :
		m_catName(propertyDefName),
		m_catLabel(propertyDefLabel),
		m_catHelp(ibEmptyString),
		m_owner(object)
	{
	}
	ibPropertyCategory(const ibString& name, ibPropertyObject* object, ibPropertyCategory* ownerCat = nullptr) :
		m_catName(ibSharedText(name)),
		m_catLabel(ibEmptyString),
		m_catHelp(ibEmptyString),
		m_owner(object)
	{
		if (ownerCat != nullptr) ownerCat->AddCategory(this);
	}
	ibPropertyCategory(const ibString& name, const ibString& label, ibPropertyObject* object, ibPropertyCategory* ownerCat = nullptr) :
		m_catName(ibSharedText(name)),
		m_catLabel(label),
		m_catHelp(ibEmptyString),
		m_owner(object)
	{
		if (ownerCat != nullptr) ownerCat->AddCategory(this);
	}
	ibPropertyCategory(const ibString& name, const ibString& label, const ibString& helpString, ibPropertyObject* object, ibPropertyCategory* ownerCat = nullptr) :
		m_catName(ibSharedText(name)),
		m_catLabel(label),
		m_catHelp(helpString),
		m_owner(object)
	{
		if (ownerCat != nullptr) ownerCat->AddCategory(this);
	}

	ibString m_catName;
	ibString m_catLabel;
	ibString m_catHelp;
	std::vector<ibString> m_properties;
	std::vector<ibString> m_events;
	std::vector< ibPropertyCategory* > m_categories;
	ibPropertyObject* m_owner;
};

///////////////////////////////////////////////////////////////////////////////

// The choices a property offers — label + id + optional picture (by its id), in backend terms.
//
// This is what a list / enum / event-action property HANDS OVER; turning it into the
// editor's own choice type is the front's job. It exists because the three of them used
// to build a wxPGChoices right here and pass it through the ms_property* slot, which the
// seam does not allow (wxObject* is the most derived type backend may name — §4 of
// docs/private/property-system.md) and which dragged propgrid into every backend TU. The data
// was already ours; only the conversion sat on the wrong side.
class BACKEND_API ibPropertyChoiceList {

	// ⭐ FIVE THINGS, AND EACH ANSWERS A DIFFERENT QUESTION.
	//
	//   id       — WHICH ONE THIS IS. A 64-bit number, always: an enumeration member's number, a metaobject's
	//              application metaId (ibAppMetaId's value, core/appMetaId.h). It is what a dialog reads back, and the
	//              steady way for a caller to point at a choice — words are two vocabularies and a
	//              translation apart, a number is not.
	//   name     — what it is called in code. This is what a script writes and what a caller names.
	//   synonym  — what it is called to a person. Empty when there is nothing better than the name.
	//   value    — WHAT THE PROPERTY BECOMES if this one is chosen.
	//   data     — a std::uint64_t beside the id, for what the id does not hold: a metaobject's class, the kind a window groups
	//              it under. 0: none.
	//
	// ⭐⭐ THE ID IS A NUMBER AND THE VALUE IS A VARIANT, and they are not the same fact. The number
	// says WHICH; the variant is the thing itself, and for most of these families what physically
	// hides inside it is a DESCRIPTION — a metadescription for a relationship, a schema or a
	// composer for what comes next. No integer stands for those, and no consumer should have to
	// rebuild one from a number it was handed: it takes the value and places it.
	//
	// ⚠ NAME AND SYNONYM ARE NOT ONE FIELD either. One travels into code and must not be translated;
	// the other is for reading and may be. Folding them left a caller unable to write what it had
	// just been shown, or showing a person an identifier.
	struct ibPropertyChoiceItem {
		ibPropertyChoiceItem(std::int64_t id, const ibString& name, const ibString& synonym,
			const ibVariant& value, const ibPictureDescription& picture, std::uint64_t data)
			: m_id(id), m_name(name), m_synonym(synonym), m_value(value), m_picture(picture), m_data(data) {}
		std::int64_t          m_id;
		ibString              m_name;
		ibString              m_synonym;
		ibVariant             m_value;
		ibPictureDescription  m_picture;
		std::uint64_t                   m_data;
	};

	std::vector<ibPropertyChoiceItem> m_items;

public:

	// The plain form — a number IS the value, which is what an enumeration and a list offer.
	void Add(const ibString& name, long id, const ibPictureDescription& picture = ibPictureDescription()) {
		m_items.emplace_back(id, name, ibEmptyString, ibVariant(static_cast<int>(id)), picture, 0);
	}

	// The full form — the number says which, the variant is what to place.
	void Add(std::int64_t id, const ibString& name, const ibString& synonym,
		const ibVariant& value, const ibPictureDescription& picture = ibPictureDescription(), std::uint64_t data = 0) {
		m_items.emplace_back(id, name, synonym, value, picture, data);
	}
	// …the number a metaobject's: its application's metaId.
	void Add(const ibAppMetaId& id, const ibString& name, const ibString& synonym,
		const ibVariant& value, const ibPictureDescription& picture = ibPictureDescription(), std::uint64_t data = 0) {
		Add(id.GetValue(), name, synonym, value, picture, data);
	}

	unsigned int GetCount() const { return (unsigned int)m_items.size(); }
	std::int64_t GetId(unsigned int idx) const { return m_items[idx].m_id; }
	ibString GetName(unsigned int idx) const { return m_items[idx].m_name; }
	ibString GetSynonym(unsigned int idx) const { return m_items[idx].m_synonym; }
	const ibVariant& GetValue(unsigned int idx) const { return m_items[idx].m_value; }
	// Its picture, by its id — a window makes the image of it (ibBackendPicture::CreatePicture), a server sends the id.
	const ibPictureDescription& GetPicture(unsigned int idx) const { return m_items[idx].m_picture; }
	std::uint64_t GetData(unsigned int idx) const { return m_items[idx].m_data; }


	// The label a person reads: the synonym when there is one, the name otherwise. One place, so
	// every reader falls back the same way.
	ibString GetLabel(unsigned int idx) const {
		return m_items[idx].m_synonym.IsEmpty() ? m_items[idx].m_name : m_items[idx].m_synonym;
	}
};

class BACKEND_API ibBackendProperty {
protected:

	ibBackendProperty(ibPropertyCategory* cat, const ibString& name,
		const ibVariant& value) :
		m_propName(ibSharedText(name)),
		m_propLabel(name),
		m_propHelp(ibEmptyString),
		m_owner(cat->GetPropertyObject())
	{
	}
	ibBackendProperty(ibPropertyCategory* cat, const ibString& name,
		const ibString& label, const ibVariant& value) :
		m_propName(ibSharedText(name)),
		m_propLabel(label.IsEmpty() ? name : label),
		m_propHelp(ibEmptyString),
		m_owner(cat->GetPropertyObject())
	{
	}
	ibBackendProperty(ibPropertyCategory* cat, const ibString& name,
		const ibString& label, const ibString& helpString, const ibVariant& value) :
		m_propName(ibSharedText(name)),
		m_propLabel(label.IsEmpty() ? name : label),
		m_propHelp(helpString),
		m_owner(cat->GetPropertyObject())
	{
	}

public:
	virtual ~ibBackendProperty() {}
public:

	bool IsEditable() const;

	////////////////////

	ibPropertyObject* GetPropertyObject() const { return m_owner; }

	////////////////////

	const ibString& GetName() const { return m_propName; }
	void GetName(ibString& result) const { result = m_propName; }
	const ibString& GetLabel() const { return m_propLabel; }
	void GetLabel(ibString& result) const { result = m_propLabel; }
	const ibString& GetHelp() const { return m_propHelp; }
	void GetHelp(ibString& result) const { result = m_propHelp; }

	////////////////////

	const ibVariant& GetValue() const { return m_propValue; }

	////////////////////
	void SetValue(const ibVariant& val) { DoSetValue(val); }
	////////////////////

	ibBackendProperty& operator =(const ibVariant& val) {
		SetValue(val);
		return *this;
	}

	////////////////////

	// ⭐ AND THE PROBE FORM — "are you this?", answering null when the answer is no.
	//
	// The pair is `Get` and `Find`, the way this tree names them everywhere else: Get is for a shape
	// that is KNOWN, and a value that is not it is a defect worth raising over; Find is for a SEARCH,
	// where "no" is an ordinary answer. A caller walking every property of an object asking which one
	// holds a type description, or which ones are relationships, gets a no from most of them — and
	// with only the raising form it had to reach past the accessor and cast the variant by hand,
	// which is the recognising-from-outside this whole property contract exists to remove.
	template <typename cast_type = ibVariant>
	inline cast_type* find_cell_variant(const ibVariant& val) const {
		return dynamic_cast<cast_type*>(val.GetRef());
	}

	template <typename cast_type = ibVariant>
	inline cast_type* find_cell_variant() const {
		return find_cell_variant<cast_type>(m_propValue);
	}

	// ⭐⭐ A CELL THAT IS NOT WHAT IT IS ASKED FOR RAISES. Every caller dereferences the result on the
	// spot (`get_cell_variant<X>()->GetSomething()`), so a null is a null dereference one line later —
	// and the assert that used to stand here is gone in Release, which is where it would happen.
	//
	// It IS reachable: SetValue takes any value and is called with whatever the grid announces
	// (ibObjectInspector::ModifyProperty), and the same expression runs on the load and save paths.
	// This tree's rule is that a failure raises rather than quietly answering something wrong.
	template <typename cast_type = ibVariant>
	inline cast_type* get_cell_variant(const ibVariant& val) const {
		cast_type* ret_type = find_cell_variant<cast_type>(val);
		if (ret_type == nullptr)
			ibBackendException::Error(_("Property '%s': its value is not of the expected kind"), GetName());
		return ret_type;
	}

	template <typename cast_type = ibVariant>
	inline cast_type* get_cell_variant() const {
		return get_cell_variant<cast_type>(m_propValue);
	}

	////////////////////

	virtual bool IsOk() const { return m_propValue.GetType() != ibValueTypes::TYPE_EMPTY; }
	virtual bool IsEmptyProperty() const { return false; }

	// ⭐⭐ WHAT MAY I BE SET TO — the one question that is universal, and the only one worth putting
	// here. Every property already carries its value (ibVariant, or a runtime ibValue for a primitive); what nothing could ask was the
	// set of values that variant is ALLOWED to take. An enumeration's set is fixed by its type; a
	// list's is filled by the metaobject that owns the property; a relationship's is every metaobject
	// of the classes that may fill it. Three different sources, one question.
	//
	// Empty is the honest answer for a string, a number, a date — most properties — and costs them
	// nothing.
	//
	// 🛑 THE PARTICULAR CASE MUST NOT COME UP HERE. An earlier attempt put `GetMetaDescription` on
	// this class: an ibMetaDescription is what ONE family happens to keep INSIDE its variant, and
	// hoisting it made every property in the system answer a question about a shape five of them
	// have. The variant is already the common currency — it is comparable, it is assignable, and it
	// is what the object inspector has always moved around. Nothing above needs to see through it.
	// ⭐⭐ WHAT MAY I BE SET TO. Named after ibPropertyList::GetValueList, which is where this shape
	// already existed and worked — the same question, so this is that mechanism moved down rather
	// than a second one beside it.
	//
	// ⭐ ONE CALL ANSWERS BOTH HALVES. It fills the list and RETURNS THE MODE, so "what may I be set
	// to" and "how many of them at once" cannot be asked separately and cannot disagree. `None` is
	// itself the answer "not chosen from a list at all" — there is no second boolean saying whether
	// the list is meaningful.
	//
	// None by default, which is most properties — a string, a number, a date — and costs them
	// nothing.
	virtual ibPropertyChoiceMode GetValueList(ibPropertyChoiceList& list) { return ibPropertyChoiceMode::None; }

	// (⛔ A `GetValueKind()` VIRTUAL STOOD HERE for an hour on 2026-09-03 and was taken out again,
	//  which is worth a line so it is not proposed a second time. It answered "what am I, where my
	//  value's shape does not say it" — and exactly two of the thirty-five property classes had
	//  anything to say: a caption, and a type. A classification only two members answer is two
	//  exceptions wearing a classification, and it made the universal base carry a question that is
	//  none of its business. Asking "are you one of these" already has a door — the value's own
	//  ConvertToValue / a cast at the point of use — and the caller that needs the answer needs the
	//  typed interface in the same breath anyway.)

protected:

	// ⭐ THE ANSWER FOR A RELATIONSHIP, BUILT ONCE, HERE. Every property whose choices are OTHER
	// METAOBJECTS answers the same way: take the classes that may fill it, walk them, and carry each
	// one's variant out with it. Five properties do that, and the walk used to be written five times
	// in the FRONT — in the constructors of five wxPGProperty editors, where nothing headless could
	// reach it and where the clsid list, a fact about the property, was kept.
	//
	// `mode` is what the caller returns: this function does not decide whether one or several are
	// allowed, the property does.
	//
	// `accept` narrows the classes when belonging to one is not enough — a document posts only to
	// registers that HAVE A RECORDER, a rule that lived inside one of those front-side fill loops and
	// would have been lost bringing the classes down, leaving a list wider than the studio's own.
	//
	// ⚠ A PLAIN FUNCTION POINTER, so a captureless lambda goes straight in with no std::function
	// between them — and nothing is added to the base for the properties that have no such rule.
	//
	// ⚠ IT TAKES A PROPERTY OBJECT, NOT A METAOBJECT. A candidate IS one, and saying so keeps this
	// header inside its own world: the property system has no business naming a metaCollection type
	// to express "one of the things I might be set to". The property that has a rule knows what it
	// is looking at and narrows it there.
	ibPropertyChoiceMode CreateValueList(ibPropertyChoiceList& list, ibPropertyChoiceMode mode,
		const std::initializer_list<ibClassId> classes,
		bool (*accept)(const ibPropertyObject*) = nullptr);

public:



	// Property <-> node value — the ONLY per-property serialization (no byte SaveData/LoadData
	// anymore). TWO DOORS, and they are the whole public surface: everything outside reads with
	// SetNodeValue and writes with GetNodeValue. The virtual pair a type implements is protected,
	// so no caller can reach past them.
	//
	// ⭐⭐ READING IS A DOOR OVER A GATE: "ABSENT" NEVER REACHES A PROPERTY TYPE.
	//
	// Every caller reads the same way — `prop->SetNodeValue(node.GetProperty(prop->GetName()))`
	// — and GetProperty answers an EMPTY value when the file has no such property (dataBuilder.h).
	// Handing that straight to the type meant each type decided for itself what "nothing" means,
	// and each answered with its own zero: false for a boolean, 0 for a number, the first member
	// for an enum. So a property DECLARED with a non-zero default arrived unset the first time an
	// older application was opened, silently, because an assigned zero is indistinguishable from
	// a read one.
	//
	// What it cost, once: the accounting register's `Correspondence` and `SplitTotals` are both
	// default-true, both went false on load, the credit-side analytics slots were deactivated in
	// consequence, the schema snapshot then disagreed with the DDL — and it surfaced three layers
	// away as `RDB$INDEX_15 violation` on a column that same apply had just created.
	//
	// The gate lives HERE and not in forty overrides: absent means the constructor's value stands,
	// and the answer is `false` — the same "nothing was read" every other reader gives.
	//
	// (Defined in the .cpp — ibDataValue is only forward-declared here, and asking it whether it
	// is empty needs the whole type. Not worth pulling the serializer into every property header.)
	bool SetNodeValue(const ibDataValue& value);

	// The writing door: yields the property's value — a typed scalar, or a Child sub-node (a SET
	// of values) for a composite, shared via shared_ptr so the owner can place the SAME value
	// under one or several named areas cheaply. Null when the writer declines.
	//     node.SetProperty(name, prop->GetNodeValue());
	ibDataValue GetNodeValue() const;

	// copy & paste over the NODE value (clipboard hook, no bytes). Default = the node
	// value (GetNodeValue / ReadNodeValue); a type whose clipboard shape differs (the
	// form pulls its LIVE data) overrides. The byte transport lives once at the
	// owner's CopyProperty / PasteProperty boundary, through the binary provider.
	virtual bool CopyNodeValue(ibDataValue& value) const;
	virtual bool PasteNodeValue(const ibDataValue& value);

	//Set/Get property data
	virtual bool SetDataValue(const ibValue& varPropVal) = 0;
	virtual bool GetDataValue(ibValue& pvarPropVal) const = 0;

	// ⭐ PROPERTY -> PROTOCOL VALUE — the property as a client's inspector receives it, its row: its name, title, help and
	// class (what the client shows it by, ibPropertyRegistry), its value as GetNodeValue writes it and how it reads, and
	// whether it may be edited. A property whose editor asks more of the application than its value — the lists its
	// window offers — adds that here, so the inspector asks every property the one question and knows none of them; what
	// it may be set to is GetValueList's, which the inspector asks every property itself. False: it has no row (a
	// composition, which the desktop's grid draws none for either).
	//
	// WHO READS IT: the cell — the row, what the cell shows; its editor — only what it reads beside the row, asked as the
	// window opens (ibFormDesigner::ibRequest::Editor): what the window offers when it is the same for many rows, too much
	// to ride each (a Source's tree). False for the editor: its editor reads nothing more.
	enum class ibReader { Cell, Editor };
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader);

protected:

	// THE BODIES BEHIND THE TWO DOORS — a type implements these, nobody calls them.
	//
	// Protected rather than public so the gate in SetNodeValue cannot be walked around: a caller
	// reaching for ReadNodeValue directly would hand a property type the empty value the door
	// exists to intercept, and the compiler now says so instead of the application losing a
	// default three layers away. GetNodeValue / SetNodeValue are the surface; these are the
	// implementation, and the pair reads Read/Write while the doors read Get/Set.
	virtual bool ReadNodeValue(const ibDataValue& value) = 0;
	virtual bool WriteNodeValue(ibDataValue& value) const = 0;

protected:
	virtual void DoSetValue(const ibVariant& val) { m_propValue = val; }
protected:

	ibString        m_propName;
	ibString		m_propLabel;
	ibString		m_propHelp;
	ibPropertyObject* m_owner; // pointer to the owner object
	ibVariant       m_propValue;
};

class BACKEND_API ibProperty : public ibBackendProperty {
	void InitProperty(ibPropertyCategory* cat, const ibVariant& value = ibVariant());
protected:
	ibProperty(ibPropertyCategory* cat, const ibString& name, const ibVariant& value) : ibBackendProperty(cat, name, value) { InitProperty(cat, value); }
	ibProperty(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibVariant& value) : ibBackendProperty(cat, name, label, value) { InitProperty(cat, value); }
	ibProperty(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString, const ibVariant& value) : ibBackendProperty(cat, name, label, helpString, value) { InitProperty(cat, value); }
};

class BACKEND_API ibEvent : public ibBackendProperty {
	void InitEvent(ibPropertyCategory* cat, const ibVariant& value = ibVariant());
protected:
	ibEvent(ibPropertyCategory* cat, const ibString& name, const ibVariant& value) : ibBackendProperty(cat, name, value) { InitEvent(cat, value); }
	ibEvent(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibVariant& value) : ibBackendProperty(cat, name, label, value) { InitEvent(cat, value); }
	ibEvent(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString, const ibVariant& value) : ibBackendProperty(cat, name, label, helpString, value) { InitEvent(cat, value); }
	ibEvent(ibPropertyCategory* cat, const ibString& name, const std::vector<ibString>& args, const ibVariant& value) : ibBackendProperty(cat, name, value), m_args(args) { InitEvent(cat, value); }
	ibEvent(ibPropertyCategory* cat, const ibString& name, const ibString& label, const std::vector<ibString>& args, const ibVariant& value) : ibBackendProperty(cat, name, label, value), m_args(args) { InitEvent(cat, value); }
	ibEvent(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString, const std::vector<ibString>& args, const ibVariant& value) :ibBackendProperty(cat, name, label, helpString, value), m_args(args) { InitEvent(cat, value); }
public:
	const std::vector<ibString>& GetArgs() const { return m_args; }

	// …and the parameters of its procedure (Args), as the desktop's editor wrote the procedure's template.
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader) override;

	// THE dispatcher this event fires through — PURE: every concrete event decides HOW it dispatches (ibEventControl
	// vends a named-event / lambda value; a plain no-dispatch event returns nullptr). CallAsEvent asks for this and
	// calls Dispatch, staying agnostic. Typed on the base -> no cast at the fire site.
	virtual ibEventDispatcher* GetDispatcher() const = 0;

protected:
	std::vector<ibString> m_args;
};


///////////////////////////////////////////////////////////////////////////////

// ---------------------------------------------------------
// ibPropertyObjectNotifier
// ---------------------------------------------------------

// The object's presentation channel to whatever is showing it. PURE PUSH, like
// ibDataViewModelNotifier: the object says WHAT CHANGED about one of ITS OWN
// properties, in ibProperty terms; the front owns the widget and decides how to
// apply it. Nothing here pulls, so the editor's toolkit stays out of the object's
// vtable — and, because an object only ever pushes for a property it declared, a
// composite's editor keeps full control of its own sub-properties.
class BACKEND_API ibPropertyObjectNotifier {
public:

	ibPropertyObjectNotifier() { m_owner = nullptr; }
	virtual ~ibPropertyObjectNotifier() { m_owner = nullptr; }

	virtual bool PropertyHidden(const ibProperty* property, bool hide) = 0;

	// Null once the object we were registered on is gone (its dtor clears it) — so the
	// front can tell "still showing a live object" from "holding a corpse" without the
	// object having to announce anything.
	void SetOwner(ibPropertyObject* owner) { m_owner = owner; }
	ibPropertyObject* GetOwner() const { return m_owner; }

private:

	ibPropertyObject* m_owner;
};

class BACKEND_API ibPropertyObject {
protected:

	template <std::derived_from<ibProperty> typeProp, typename... Args>
	inline typeProp* CreateProperty(ibPropertyCategory* cat, Args&&... args) {
		return new typeProp(cat, std::forward<Args>(args)...);
	}
	// …and with a list in braces last - `{ g_valueNumberCLSID }`, the types a holder offers: a braced list deduces no
	// pack, so it is taken here, as the list it is.
	template <std::derived_from<ibProperty> typeProp, typename Arg, typename Item>
	inline typeProp* CreateProperty(ibPropertyCategory* cat, Arg&& arg, std::initializer_list<Item> list) {
		return new typeProp(cat, std::forward<Arg>(arg), list);
	}
	template <std::derived_from<ibEvent> typeEvent, typename... Args>
	inline typeEvent* CreateEvent(ibPropertyCategory* cat, Args&&... args) {
		return new typeEvent(cat, std::forward<Args>(args)...);
	}
	inline ibPropertyCategory* CreatePropertyCategory(const ibString& catName) {
		return new ibPropertyCategory(catName, this, m_category);
	}
	inline ibPropertyCategory* CreatePropertyCategory(const ibString& catName, const ibString& catLabel) {
		return new ibPropertyCategory(catName, catLabel, this, m_category);
	}
	inline ibPropertyCategory* CreatePropertyCategory(const ibString& catName, const ibString& catLabel, const ibString& catHelp) {
		return new ibPropertyCategory(catName, catLabel, catHelp, this, m_category);
	}
	inline ibPropertyCategory* CreatePropertyCategory(ibPropertyCategory* ownerCat, const ibString& catName) {
		return new ibPropertyCategory(catName, this, ownerCat);
	}
	inline ibPropertyCategory* CreatePropertyCategory(ibPropertyCategory* ownerCat, const ibString& catName, const ibString& catLabel) {
		return new ibPropertyCategory(catName, catLabel, this, ownerCat);
	}
	inline ibPropertyCategory* CreatePropertyCategory(ibPropertyCategory* ownerCat, const ibString& catName, const ibString& catLabel, const ibString& catHelp) {
		return new ibPropertyCategory(catName, catLabel, catHelp, this, ownerCat);
	}

protected:

	ibString GetIndentString(int indent) const; // gets the string with the indentation

	// Defined out of line (propertyObject.cpp) so the live-object tally stays a
	// SINGLE process-wide count: an inline ctor would hand frmserver.dll its own
	// copy of the static and split the number across the two DLLs.
	ibPropertyObject();

	friend class ibProperty;
	friend class ibEvent;

	/**
	* Adds a property to the object.
	*
	* This method is used by the descriptor registry to create the
	* instance of the object.
	* Objects are always created through the descriptor registry.
	*/
	void AddProperty(ibProperty* property);
	void AddEvent(ibEvent* event);

public:

	virtual ~ibPropertyObject();

	/**
	* Gets the name of the object.
	*
	* @note Not to be confused with the name property that some objects have.
	*       Every object has a name, which is the same as the one used
	*       as the key in the descriptor registry.
	*/
	virtual ibString GetClassName() const = 0;

	/// Gets the owner object
	virtual ibPropertyObject* GetOwner() const { return nullptr; }

	/// A child bound to its parent for life: a parent reset (RemoveAllChildren
	/// with keepPinned) preserves it; only the parent's destruction drops it.
	/// Default false; ibValueMetaObject pins predefined children.
	virtual bool IsPinnedToParent() const { return false; }

	/// Check is enabled property?
	virtual bool IsEditable() const = 0;

	/// Gets the metadata object. The CONST overload is the one types actually implement
	/// (a control resolves it through its owning form; ibValueMetaObject returns m_metaData).
	virtual const ibMetaData* GetMetaData() const { return nullptr; }
	/// The non-const overload is for MUTABLE metadata owners only (ibValueMetaObject). A type
	/// that overrides just the const one (e.g. a form control) inherits THIS default — and a
	/// call through a non-const ibPropertyObject* then silently yields null. That is the exact
	/// "binding loses its source" trap: a property serialising against a null metaData writes
	/// null GUIDs. Reach the const overload through a const pointer unless you truly own a
	/// mutable metaData. Guard so the trap surfaces in debug instead of corrupting data.
	virtual ibMetaData* GetMetaData() {
		ibFAIL_MSG(ibT("ibPropertyObject::GetMetaData(): non-const overload not overridden - ")
			ibT("call the const one (through a const pointer); this returns null."));
		return nullptr;
	}

	/**
	* Gets the property identified by name.
	*
	* @note Note that there is no SetProperty method, since modification
	*       is done through the reference.
	*/
	ibProperty* GetProperty(const ibString& nameParam) const;
	// …and an event — its own, then an attached object's: what is attached shows its events as ours, as it shows its
	// properties (a field's view, frmserver's ibFieldViewProvider), by name and by place alike.
	ibEvent* GetEvent(const ibString& nameParam) const;

	// Its own properties, then every attached object's, in the order they were attached — the walk GetProperty(idx)
	// takes; its events the same way, GetEvent(idx).
	unsigned int GetPropertyCount() const;
	unsigned int GetEventCount() const;

	// By place, in that walk; past the last — none.
	ibProperty* GetProperty(unsigned int idx) const;
	ibEvent* GetEvent(unsigned int idx) const;

	/**
	* Gets the number of children of the object.
	*/
	unsigned int GetPropertyIndex(const ibString& nameParam) const;

	/**
	* Returns the type of the object.
	*
	* Must be overridden in each derived class.
	*/
	virtual ibString GetObjectTypeName() const = 0;

	/**
	* Returns the depth of the object in the tree.
	*/
	virtual int GetComponentType() const { return COMPONENT_TYPE_ABSTRACT; }

	// Central VIRTUAL entry for object-level node save/load. A type OVERRIDES it to do its
	// OWN data: meta / controls call their LoadNode/SaveNode inside (their per-type
	// ReadData/WriteData stays THEIR method, NOT on this base); the dynamic list writes
	// its Source + settings. Base default routes through attached objects (their data is
	// part of us) — an override calls the base to include attached.
	virtual bool ReadProperty(const ibDataNode& node);
	virtual bool WriteProperty(ibDataNode& node) const;

	// The front's ONE refresh entry — sent per render and after an edit, NOT per property.
	// Default fans out to both halves; override a half to push what that kind's state
	// decides, or this to do both at once.
	// ⭐ AND EVERY ATTACHED OBJECT IS ASKED TOO (2026-08-19). An attached object's properties surface
	// through OURS — that is the whole point of attaching — so its own answer about which of them are
	// visible has to be asked as well. Without this a held value that hides part of itself (a data
	// composition shows only "Settings…", a dynamic list hides its query text) was never asked at all,
	// because the inspector selects the HOLDER and refreshes only that.
	virtual void OnRefresh() {
		OnPropertyRefresh();
		OnEventRefresh();
		for (ibPropertyObject* other : m_attachedObjects)
			if (other != nullptr && other != this)
				other->OnRefresh();
	}

	/**
	* ibProperty events
	*/
	virtual void OnPropertyCreated() {}
	virtual void OnPropertyCreated(ibProperty* property) {}
	// An override calls HideProperty() for the properties whose visibility its current state
	// decides (a Type change flips SelectMode) and stays silent about the rest, so nothing it
	// does not own is ever touched.
	virtual void OnPropertyRefresh() {}
	virtual void OnPropertySelected(ibProperty* property) {}
	// ⭐ A CHILD THAT CHANGED TELLS ITS OWNER — the whole pair, asked and told. An object whose
	// property changed is usually not the one anybody HOLDS: a composition, a dynamic list, a
	// value-table column all live inside something else, and the holder is what records it. So both
	// halves travel up the attach chain by default, and whoever cares overrides them
	// (Max, 2026-08-24). A veto travels the same way — an owner that refuses refuses for its child.
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue) {
		return m_attachOwner != nullptr ? m_attachOwner->OnPropertyChanging(property, newValue) : true;
	}
	// …AND WHY, when the object can say it: what a refusal of OnPropertyChanging is told back as (ibPropertyGate) — to a
	// person in the inspector, to an assistant's tool — in place of the bare "the object refused". Empty: no reason
	// beyond the refusal itself. Asked only after a refusal, and up the attach chain as the veto is.
	virtual ibString GetPropertyRefusal(ibProperty* property, const ibVariant& newValue) const {
		return m_attachOwner != nullptr ? m_attachOwner->GetPropertyRefusal(property, newValue) : ibString();
	}
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) {
		if (m_attachOwner != nullptr) m_attachOwner->OnPropertyChanged(property, oldValue, newValue);
	}

	/**
	* ibEvent events
	*/
	virtual void OnEventCreated() {}
	virtual void OnEventCreated(ibEvent* event) {}
	virtual void OnEventRefresh() {}
	virtual void OnEventSelected(ibEvent* event) {}
	// …AND AN EVENT'S PAIR TRAVELS THE SAME WAY. Said for the twin family too, so the two cannot
	// drift: a handler written on a child is as much the holder's business as a property is.
	virtual bool OnEventChanging(ibEvent* event, const ibVariant& newValue) {
		return m_attachOwner != nullptr ? m_attachOwner->OnEventChanging(event, newValue) : true;
	}
	virtual void OnEventChanged(ibEvent* property, const ibVariant& oldValue, const ibVariant& newValue) {
		if (m_attachOwner != nullptr) m_attachOwner->OnEventChanged(property, oldValue, newValue);
	}

	// A CHILD changed (an attached object, or one that named us its attach-owner). Mirrors wxPGProperty's
	// ChildChanged: the parent hears it and passes it up — default bubbles along the attach-owner chain;
	// a frontend holder overrides to refresh its editor. Deliberately carries NO payload — a refresh
	// signal, not the property event: reusing OnPropertyChanged here would make a holder re-forward to
	// the property's owner and fire the child's handler a second time.
	virtual void OnChildChanged() { if (m_attachOwner != nullptr) m_attachOwner->OnChildChanged(); }

#pragma region __notifier_h__

	// The front registers itself once the object's properties are built, and drops out
	// when it stops showing it. Non-owning — the notifier outlives nothing here.
	void AddNotifier(ibPropertyObjectNotifier* notifier);
	void RemoveNotifier(ibPropertyObjectNotifier* notifier);

	int GetViewCount() const { return (int)m_notifiers.size(); }

protected:

	// The push. An OnPropertyRefresh override calls this for a property IT declared;
	// silence means "not mine, leave it alone".
	bool HideProperty(const ibProperty* property, bool hide = true);

public:

#pragma endregion

	/**
	* Checks whether the type is derived from the one passed as a parameter.
	*/

	ibPropertyCategory* GetCategory() const { return m_category; }
	const std::vector<ibPropertyObject*>& GetAttachedObjects() const { return m_attachedObjects; }

	// Attach ANOTHER property-object so ITS properties appear as part of THIS one in
	// the inspector (a single whole), while GetProperty routes them back to it — edits
	// and OnPropertyChanged fire on the REAL owner (the attached object), not us.
	// Non-owning: the other object lives elsewhere (e.g. an attribute's value).
	void AttachPropertyObject(ibPropertyObject* other);
	void DetachAllPropertyObjects();

	// The attach graph's UPWARD edge — distinct from the tree m_parent on ibPropertyObjectHelper
	// (that is the children hierarchy). This is "who attached me", set on AttachPropertyObject or by
	// a structural owner (a value-table sets it on its column-infos). Null when standalone. A change
	// here bubbles up via OnChildChanged until a holder that can react is reached.
	ibPropertyObject* GetAttachOwner() const { return m_attachOwner; }

	// …THE FIRST OF A KIND ON THAT EDGE — this object, or the first up the attach chain that is a T: a property a field's
	// view holds answers for the field the view is attached to (its link's control, a switch's type). Null when none is.
	// One walk, where three files each wrote their own (Max, 2026-11-24).
	template <typename T>
	const T* GetAttachOwner() const {
		for (const ibPropertyObject* holder = this; holder != nullptr; holder = holder->GetAttachOwner()) {
			if (const T* found = dynamic_cast<const T*>(holder))
				return found;
		}
		return nullptr;
	}

	void SetAttachOwner(ibPropertyObject* owner) { m_attachOwner = owner; }
	void RemoveAttachedObject(ibPropertyObject* other);


protected:

	//copy & paste property — every property and event through its Copy / PasteNodeValue pair; the bytes are the caller's
	bool CopyProperty(ibDataNode& node) const;
	bool PasteProperty(const ibDataNode& node);

	ibPropertyCategory* m_category;

private:

	ibRowValues<ibString, ibProperty*> m_properties;
	ibRowValues<ibString, ibEvent*> m_events;
	std::vector<ibPropertyObject*> m_attachedObjects;   // non-owning — GetProperty routes to them
	ibPropertyObject* m_attachOwner = nullptr;          // upward back-link to whoever attached us (see GetAttachOwner)

	//property notifier
	std::vector<ibPropertyObjectNotifier*> m_notifiers; // non-owning — the front adds and removes itself
};

template <typename T>
class ibPropertyObjectHelper : public ibPropertyObject {
	void RemovePropertyObject(const ibPropertyObject* obj) {
		typename vectorType::iterator it = m_children.begin();
		// cast through the owning handle to the raw child, then to the
		// ibPropertyObject base — m_children stores ibValue* internally, which is
		// a sibling base of ibPropertyObject, so direct comparison is ill-formed.
		while (it != m_children.end() &&
			static_cast<const ibPropertyObject*>(static_cast<propertyType*>(*it)) != obj) it++;
		if (it != m_children.end()) {
			// Hold a ref across erase(): if this is the child's last owner, releasing
			// it inside erase() runs the child's destructor, which calls back
			// RemovePropertyObject(this) → a re-entrant erase on the vector we're
			// already erasing from (UB). The local drops the ref only after erase()
			// returns, by which point the re-entrant lookup finds nothing.
			ibValuePtr<propertyType> dying(*it);
			m_children.erase(it);
		}
	}
protected:
	ibPropertyObjectHelper() : m_parent(nullptr) {}
public:

	using propertyType = T;
	// Owning children: each handle holds a ref (IncrRef on AddChild, DecrRef on
	// erase / clear / destruction). The container is the structural owner; the
	// parent link (m_parent) stays a raw, non-owning back-pointer.
	using vectorType = std::vector<ibValuePtr<propertyType>>;

	virtual ~ibPropertyObjectHelper() {
		// remove the reference in the parent
		if (m_parent != nullptr) m_parent->RemovePropertyObject(this);
		// Teardown reuses the canonical reset: orphan + release every child, the
		// owning handles cascade destruction down the subtree.
		RemoveAllChildren();
	}

	/// Gets the owner object
	virtual ibPropertyObjectHelper* GetOwner() const { return GetParent(); }

	// Gets the parent object
	propertyType* GetParent() const { return m_parent; }

	/// Links the object to a parent
	void SetParent(propertyType* parent) { m_parent = parent; }

	/**
	* Returns the position of the child, or GetParentPosition() if not found
	*/
	unsigned int GetParentPosition() const {
		if (m_parent == nullptr)
			return 0;
		unsigned int pos = 0;
		while (pos < m_parent->GetChildCount() &&
			static_cast<propertyType*>(m_parent->m_children[pos]) != this)
			pos++;
		return pos;
	}

	/**
	* Returns the first ancestor whose type matches the one passed
	* as a parameter.
	*
	* Useful for finding the parent widget.
	*/
	propertyType* FindNearAncestor(const ibString& type) const {
		propertyType* result = nullptr;
		propertyType* parent = GetParent();
		if (parent != nullptr) {
			if (stringUtils::IsSameAs(parent->GetObjectTypeName(), type))
				result = parent;
			else
				result = parent->FindNearAncestor(type);
		}

		return result;
	}

	/**
	* Adds a child to the object.
	* This function is virtual, since the behaviour may vary
	* depending on the type of object.
	*
	* @return true if the child was added successfully and false otherwise.
	*/
	bool AddChild(propertyType* obj) {
		m_children.emplace_back(obj);
		return true;
	}

	bool AddChild(unsigned int idx, propertyType* obj) {
		m_children.emplace(m_children.begin() + idx, obj);
		return true;
	}

	/**
	* Returns the position of the child, or GetChildCount() if not found
	*/
	unsigned int GetChildPosition(propertyType* obj) const {
		unsigned int pos = 0;
		while (pos < GetChildCount() && m_children[pos] != obj)
			pos++;
		return pos;
	}

protected:

	// THE MECHANISM, NOT THE DOOR. Moving a child is a change its owner has to answer for — a
	// metaobject marks its application modified and announces the move (ibValueMetaObject), a
	// frame re-lays its controls (ibValueFrame) — so each owner opens its own ChangeChildPosition
	// over this one, and a caller holding the helper's name could otherwise step round all of it.
	bool ChangeChildPosition(propertyType* obj, unsigned int pos) {

		unsigned int obj_pos = GetChildPosition(obj);

		if (obj_pos == GetChildCount() || pos >= GetChildCount())
			return false;

		if (pos == obj_pos)
			return true;

		// Process the position change. Anchor a ref across remove→re-add:
		// RemoveChild drops the owning handle, which would destroy a sole-owned
		// child before AddChild can re-insert it.
		ibValuePtr<propertyType> keep(obj);
		RemoveChild(obj);
		AddChild(pos, obj);
		return true;
	}

public:

	/**
	* Removes a child from the object.
	*/
	void RemoveChild(propertyType* obj) { RemovePropertyObject(obj); }
	void RemoveChild(unsigned int idx) {
		assert(idx < m_children.size());
		// Hold a ref across erase() — see RemovePropertyObject (re-entrant erase guard).
		ibValuePtr<propertyType> dying(m_children[idx]);
		m_children.erase(m_children.begin() + idx);
	}

	// Canonical "reset children". Orphan first so a child's destructor doesn't
	// re-enter RemovePropertyObject on this vector mid-clear() (re-entrant erase =
	// UB), then clear: the owning handles release and a last-ref child is destroyed,
	// cascading destruction down its subtree. Used for reload-reset and teardown.
	//
	// keepPinned: preserve children bound to this parent for life
	// (IsPinnedToParent — predefined attributes / inner modules on a reused root).
	// A reload reset passes true so the predefined infrastructure created in the
	// owner's ctor survives; teardown (destructor) passes false to drop everything.
	void RemoveAllChildren(bool keepPinned = false) {
		if (!keepPinned) {
			for (auto& child : m_children) child->SetParent(nullptr);
			m_children.clear();
			return;
		}
		// Keep pinned children in place; orphan the rest first (so their dtors
		// don't re-enter RemovePropertyObject), then release them via swap: the
		// old vector holds every handle, dropping it destroys the last-ref
		// non-pinned children while the pinned ones survive in m_children.
		vectorType kept;
		for (auto& child : m_children) {
			if (child->IsPinnedToParent())
				kept.emplace_back(child);
			else
				child->SetParent(nullptr);
		}
		m_children.swap(kept);
	}

	/**
	* Gets a child of the object.
	*/
	propertyType* GetChild(unsigned int idx) const {
		assert(idx < m_children.size());
		return m_children[idx];
	}

	/**
	* Gets the number of children of the object.
	*/
	unsigned int GetChildCount() const { return (unsigned int)m_children.size(); }

	void DeleteRecursive() {
		// Owning children: clearing releases each handle, and the destructor of a
		// last-ref child recurses this teardown down the subtree. No wxDELETE /
		// explicit recursion — the cascade does it.
		for (auto& objChild : m_children) objChild->SetParent(nullptr);
		m_children.clear();
	}

protected:

	propertyType* m_parent = nullptr;
	vectorType m_children;
};

///////////////////////////////////////////////////////////////////////////////

// ⭐⭐ THE ONE DOOR A VALUE GOES THROUGH — the same one a mouse click uses.
//
// Setting a property is four steps, not one: ask the owner (it may veto), set, tell the owner what
// changed with the value it had, and tell the property's REAL owner that a child changed. Miss any
// of them and the object is never told its own property moved — a binding updates one of its two
// sides, an owner that would have refused is never asked, a nested child never initialises. The
// application comes out looking edited and behaving as though it were not.
//
// 🛑 IT EXISTED TWICE. `ibObjectInspector::ModifyProperty` in the FRONT was the authority, and the
// MCP server carried a second copy of the same sequence because it has no inspector to call. Two
// copies of a four-step sequence are four chances to drop a step, and only one of them would have
// been noticed — the one a person can see.
//
// ⚠ `asked` IS NOT ALWAYS THE PROPERTY'S OWNER, which is why it is a parameter rather than derived
// here. The inspector asks the SELECTED object: the property being edited may belong to a nested
// child the selection merely accumulates (a dynamic list under a form-attribute holder — the
// selection is the holder, the edited Source belongs to the list). A caller with no selection
// passes the property's own owner and gets the ordinary behaviour.
//
// ⚠ STEP 4 LOOKS REDUNDANT AND IS NOT: step 3 travels up the attach chain, step 4 starts at the
// property's ACTUAL owner so the child initialises before the bubble reaches the holder.
namespace ibPropertyGate {

	// `refusal` is OPTIONAL: a caller that only wants to know whether it went through passes
	// nothing. The inspector is one — a person watching the grid sees the value not change, and a
	// sentence has nowhere to go. A caller answering someone else (the MCP server) wants the words.
	BACKEND_API bool SetValue(ibPropertyObject* asked, ibProperty* property,
		const ibVariant& newValue, ibString* refusal = nullptr);

	// …A VALUE AS THE PROPERTY'S NODE HOLDS IT (GetNodeValue) — what arrives from a wire: the property reads it, and what
	// it read is placed as above. A cell the property reads in place is put back as it was while the owner is asked.
	BACKEND_API bool SetValue(ibPropertyObject* asked, ibProperty* property,
		const ibDataValue& newValue, ibString* refusal = nullptr);

	// …A SCRIPT'S VALUE, as a member is written (`ThisForm.Title = …`): the property reads it as it reads one
	// (SetDataValue), and what it read is placed as the node's is.
	BACKEND_API bool SetDataValue(ibPropertyObject* asked, ibProperty* property,
		const ibValue& newValue, ibString* refusal = nullptr);

	// THE TWIN, AND IT IS A TWIN ON PURPOSE. An event is an ibBackendProperty like a property is,
	// and ibPropertyObject declares OnEventChanging / OnEventChanged beside the property pair for
	// exactly this reason. The only difference is WHICH pair is asked.
	BACKEND_API bool SetEvent(ibPropertyObject* asked, ibEvent* event,
		const ibVariant& newValue, ibString* refusal = nullptr);

	// …and its value as the event's node holds it, read as SetValue reads a property's.
	BACKEND_API bool SetEvent(ibPropertyObject* asked, ibEvent* event,
		const ibDataValue& newValue, ibString* refusal = nullptr);
}

#include "backend/compiler/value.h"

#endif