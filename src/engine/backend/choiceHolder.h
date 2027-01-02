#ifndef __CHOICE_HOLDER_H__
#define __CHOICE_HOLDER_H__

#include "core/description/choiceLinkDescription.h"
#include "backend/createRequest.h"   // ibSelectMode — what a field standing in the holder says
#include "backend/tabularDataObject.h"              // the source, its TABLE shape with the row hop, and ibDataViewItem
                                                    // complete — the holder below keeps one BY VALUE

// ⭐⭐ THE HOLDER OF A CHOICE'S FIELDS — the whole family in one place (Max, 2026-12-15: "it is mixed up in there, a
// nightmare"). A choice is narrowed by the fields standing beside the one being chosen into, and asked about the fields
// of what is chosen; both sides were scattered over the resolver, the variant and the property's header, each with a
// road of its own:
//  - AT RUN TIME the holder is the source the field stands in, and reads the values its fields hold (ibChoiceHolder);
//  - IN THE STUDIO it is the property's owner, and says which fields stand beside it (ibChoiceHolderFields) and which
//    are the fields of what it refers to (ibChoiceParameterList, ibChoiceTargetField) — one road each, the variants, the
//    properties, their windows and MCP all asking it.
//
// 🛑 NARROW ON PURPOSE: the property family's header is reached through propertyManager.h by the whole metadata tree,
// and two declarations put there once rebuilt everything for the sake of one .cpp (nine and a half minutes, measured
// 2026-09-23). Where a thing is declared is a build-time decision as much as a design one.
//
// 🛑⭐⭐ WHAT A CHOICE NAMES IS A COLUMN OF A SOURCE, NEVER A METAOBJECT (Max, 2026-12-15). A field beside this one is
// one the form's source lists, a parameter one the source of what is chosen lists: its name, its type, the value a row
// holds for it are asked of that column. A metaobject returned or taken by this header means a source does not say
// something yet: look at how the sources answer (srcDataObject.h, GetSourceExplorer) and teach the source, as #877 did
// for an object's Ref.

// ⭐⭐ WHO HOLDS THE FIELDS — IN THE TWO SHAPES THE TREE ALREADY KEEPS, AND NO THIRD. A source comes
// either scalar (ibSourceDataObject — an object, a form's source) or tabular (ibTabularDataObject plus
// the row), and that split is the tree's own: a table is a source with rows (tabularDataObject.h), read
// in its row (GetItemValueByPath) where a scalar is read as it stands (GetValueByPath).
//
// 🛑 SO THIS IS NOT A THIRD SOURCE TYPE. It holds one of the two and asks it; it stores no path
// convention, adds nothing to a control and nothing to the schema. The caller builds it from what it
// already has — a form hands its source, a table column hands its model and the row being edited — and
// everything below is written once (Max, 2026-09-23: "converge the roads, I don't want to maintain two").
struct BACKEND_API ibChoiceHolder {

	ibSourceDataObject* m_source = nullptr;    // the object — for a table column, the one above the row
	ibTabularDataObject* m_table = nullptr;    // the table and the row, where the holder is a row
	ibDataViewItem m_row;
	ibValue m_held;                            // the value a walk to the source reached (a field's path), alive with it
	ibSourceDescription m_path;                // the path the field standing here was asked by (GetChoiceHolderByPath): itself is its leaf

	ibChoiceHolder() = default;
	explicit ibChoiceHolder(ibSourceDataObject* source) : m_source(source) {}
	ibChoiceHolder(ibTabularDataObject* table, const ibDataViewItem& row) : m_table(table), m_row(row) {}

	bool IsOk() const { return m_source != nullptr || m_table != nullptr; }

	// The value a link's path names, and the empty value written back into a field it governs.
	bool GetValue(const ibSourceDescription& path, ibValue& value) const;
	bool SetValue(const ibSourceId& id, const ibValue& value);

	// ⭐⭐ WHAT A FIELD STANDING HERE SAYS — by id, the ROW FIRST and the object after it, as GetValue reads:
	// a column is the row's, and a column may also be bound to a field of the object above it. The source
	// answers for its own fields (ibSourceDataObject::GetChoiceParameterLinks) and says nothing of one it has
	// not; ids are the application's own, so a row saying nothing is a row not having the field.
	const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const;
	const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const;
	const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const;
	const ibTranslateString& GetFormat(const ibSourceId& id) const;
	ibString GetMask(const ibSourceId& id) const;
	ibSelectMode GetSelectMode(const ibSourceId& id) const;
	ibAppMetaId GetChoiceForm(const ibSourceId& id) const;

	const class ibMetaData* GetMetaData() const;
};

// ⭐⭐ A FIELD STANDING BESIDE THIS ONE — the PATH a row or a link stores, the COLUMN it is (its name, synonym, type and
// picture are the column's: an attribute of the application, a form's own attribute and a field reached through one
// all are one), and how it is SPELLED from here. One shape for every owner, so the lists, the summaries and MCP read
// the same fields the same way (#616).
struct ibChoiceHolderField {
	ibSourceDescription          m_path;
	const ibBackendSourceColumn* m_column = nullptr;
	ibString                     m_spelled;
};

// …and all of them: an attribute's — its holder's other attributes, and for a column the header's; a form's own
// attribute's — the form's other ones; a CONTROL's — what it reaches through the form: the form's attributes, the fields
// of what each holds one step through, and for a column the other cells of its row. Never the field itself.
//
// ⚠ NOT NARROWED, and that is the difference from the link by type (ibVariantChoiceLink::GetValueList): a link needs a
// field that CARRIES a type, a parameter needs a VALUE, and any field has one. Narrowing this would refuse the ordinary
// case of a date or a number standing in a condition.
BACKEND_API std::vector<ibChoiceHolderField> ibChoiceHolderFields(const class ibPropertyObject* owner);
// …and those one step THROUGH `field`: the fields of what it refers to, by the dot (`Account.Code`). What the step made is
// kept in `held` while the caller reads the columns.
BACKEND_API std::vector<ibChoiceHolderField> ibChoiceHolderFields(const class ibPropertyObject* owner, const ibChoiceHolderField& field,
	std::vector<ibValue>& held);

// ⭐ WHAT THIS FIELD STANDS IN — the object or the tabular section whose other fields are its
// neighbours. The editor names its two lists by what they hold, and this is the name of the second:
// the left pane says "Fields of Goods" (what is filtered), the value column says which object it is
// filtered BY. Without it a person reads a catalogue's fields on one side and has no idea where the
// values come from (Max, 2026-09-23: "I do not understand where it is pulled from at all").
BACKEND_API ibString ibChoiceHolderName(const ibPropertyObject* owner);

// ⭐⭐ THE NAME OF A FIELD A LINK OR A PARAMETER NAMES — looked for WHERE SUCH A FIELD LIVES, which is
// not the same place for the two: a link names a NEIGHBOUR of this field, a parameter names a field of
// what this one REFERS TO. Two questions, so two names for them.
//
// 🛑 BOTH WERE ASKED OF THE APPLICATION AT LARGE (`FindAnyObjectByFilter`), and that finds no
// PREDEFINED field — Ref, Data version, Code, Parent are not ordinary metaobjects. So a row on one of
// them resolved to nothing and was silently DROPPED: the inspector showed an empty property over a
// table that had rows in it (Max, 2026-09-23). Empty is the one answer a summary must never give by
// accident — it cannot be told from "nothing is set".
//
// Empty only when the field is genuinely gone; the caller then says so in its own words.
BACKEND_API ibString ibChoiceHolderFieldName(const ibPropertyObject* owner, const ibSourceDescription& path);
// …and the field a NAME says, a neighbour or one reached through it by the dot (`Kind.Group`) — what a row written as
// words stores (MCP). What the walk made is kept in `held` while the caller reads the column. No column: no neighbour
// the name starts with; a word past it its level has nothing called RAISES, saying what that level offers.
BACKEND_API ibChoiceHolderField ibChoiceHolderFieldNamed(const ibPropertyObject* owner, const ibString& name,
	std::vector<ibValue>& held);
// …and the field a PATH a row stores names, as deep as it goes; no column — the path names nothing now.
BACKEND_API ibChoiceHolderField ibChoiceHolderFieldNamed(const ibPropertyObject* owner, const ibSourceDescription& path,
	std::vector<ibValue>& held);
BACKEND_API ibString ibChoiceTargetFieldName(const ibPropertyObject* owner, const ibAppMetaId& id);   // a row's parameter
// ...and the same name at run time, asked of what is CHOSEN (`chosen` — the field's type): the links a control holds are
// read in its form while the field stands elsewhere, so the type and not the holder says what the parameter belongs to.
BACKEND_API ibString ibChoiceTargetFieldName(const class ibMetaData* metaData, const struct ibTypeDescription& chosen,
	const ibAppMetaId& id);

// ⭐⭐ THE REFERENCE TYPES OF A FIELD, NAMED — ONE ANSWER, EVERY ASKER. The link's editor asks it to
// say which of the field's types a link decides; the parameters dialog asks it because a row belongs
// to one target type; the choice form because a form is one target's. Two names for it
// (`GetGovernedTypeList`, `GetTargetTypeList`) were the same loop written twice, and the property's
// header spelled that loop FOUR times in all — each copy free to disagree with the others about what
// counts as a reference (Max, 2026-09-23, reading the header). Each by the application's metaId of
// what it names: a target may be a package's.
//
// ⚠ IT ANSWERS EVERY TYPE, and the "do not ask a question with one answer" rule is the CALLER'S: it
// is a decision about a window, not about the field, and the field's own types do not change because
// there is nobody to show them to.
BACKEND_API void ibFieldReferenceTypes(const ibPropertyObject* owner, class ibPropertyChoiceList& list);

// ⭐⭐ THE FIELDS OF ONE OF THEM — what a row of the links or of the parameters may fill, by the target's application
// metaId as ibFieldReferenceTypes lists it. Asked PER TYPE, because a composite field refers to more than one thing
// and they do not have the same fields: a row belongs to one type, and offering the union would let an author fill a
// parameter half the list has never heard of. The same fields for both tables — the same fields are narrowed — each by
// the application's metaId its hop carries, as a row holds its parameter.
BACKEND_API void ibChoiceParameterList(const ibPropertyObject* owner, const ibAppMetaId& target, ibPropertyChoiceList& list);

// …and one field itself, by that id: the column the source of what is chosen lists — what a row's fixed value is read
// in and held to (#773): its type. Null where the name is empty. The column is read through that source, which `held`
// keeps: the caller holds it for as long as it reads the column.
BACKEND_API const ibBackendSourceColumn* ibChoiceTargetField(const ibPropertyObject* owner, const ibAppMetaId& id,
	ibValue& held);

// A TYPE A SWITCH'S ITEMS CAN BE OF — a primitive, an enumeration's member (the engine's or the application's), told by
// the class's own kind: what a switch is offered for, its type being one of these alone.
BACKEND_API bool ibIsChoiceType(const ibClassId& clsid);

// …and whether a row holds a fixed value for it: every class of its type, by its kind, a primitive, the engine's
// enumeration or a reference, its value one the application declares — its
// empty reference, a predefined item, a member — picked in the studio's own window (ibShowPredefinedSelector) and held as
// that declaration (ibValuePredefined), made live where the list is narrowed (ibMaterializePredefinedValue).
BACKEND_API bool ibIsChoiceParameterType(const struct ibTypeDescription& typeDesc);

// ⭐⭐ WHICH PARAMETERS AN ATTRIBUTE COULD FILL — every one of them, in the order they are worth
// offering. A parameter is the condition `field of the target = value of this attribute`, so a field
// whose type cannot hold that value never matches ANYTHING: the list comes up empty and the person goes
// looking for the fault everywhere except in that row. An impossible pair is not merely awkward, it is
// a guaranteed wrong answer, and it is not offered at all (Max, 2026-09-23: "show on the left what
// suits us by default — then there is nothing to guess").
//
// `out` empty means this attribute fills nothing here, so it is not offered at all.
//
// ⭐⭐ AND `obvious` IS THE ANSWER WHEN THERE IS ONE — said HERE rather than inferred from the list's
// length, which is how the first cut got it wrong: it filled the name in only when a single candidate
// existed, so a `Code` carried over against a target that also has `Description` and `Article` matched
// its own name and was dropped anyway (Max, 2026-09-23: "why did it not fill itself in?").
//
// It is the field NAMED THE SAME, else the only candidate there is, else none — an author who named two
// fields alike has already answered, and that stays true however many others would also fit by type.
// Each by the application's metaId, as a row holds its parameter.
BACKEND_API void ibChoiceParametersForSource(const ibPropertyObject* owner, const ibChoiceHolderField& source,
	std::vector<ibAppMetaId>& out, ibAppMetaId* obvious = nullptr);

#endif
