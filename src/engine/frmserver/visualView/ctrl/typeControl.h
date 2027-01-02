#ifndef _ATTRIBUTE_CONTROL_H__
#define _ATTRIBUTE_CONTROL_H__

#include "frmserver/frmserver.h"

#include <vector>

///////////////////////////////////////////////////////////////////////////
#include "backend/backend_type.h"
#include "core/description/sourceDescription.h"   // ibSourceDescription — the binding path (GetSourceDesc)
#include "backend/compiler/value.h"
#include "backend/createRequest.h"   // ibSelectMode (GetSelectMode's return type)
#include "backend/choiceLinkResolver.h"             // ibChoiceHolder — who holds this control's field
///////////////////////////////////////////////////////////////////////////

class BACKEND_API ibMetaData;

class BACKEND_API ibValueMetaObject;
class BACKEND_API ibValueMetaObjectAttributeBase;
class BACKEND_API ibValueMetaObjectGenericData;
class BACKEND_API ibValueMetaObjectTableData;

class BACKEND_API ibSourceDataObject;

///////////////////////////////////////////////////////////////////////////
class FRMSERVER_API ibControlFrame;
///////////////////////////////////////////////////////////////////////////

// ⭐ WHAT A TEXT BEING TYPED MAY BE (#758) — the values offered for it, each shown by its caption and handed back by its
// place. Made anew for each text told (ibTypeControlFactory::GetTextCompletion), kept by the view until one is committed.
struct ibTextCompletion {
	ibString              m_text;       // the text it is of: one picked for another is not taken
	double                m_wait = 0;   // the pause the script asks for before the next is told, in seconds; 0 — the client's own
	std::vector<ibValue>  m_values;
	std::vector<ibString> m_captions;

	void WriteState(ibDataNode& state) const;
	// The one the person picked, as their Change names it: its place (Member) and the text it was offered for. Null — none was,
	// or for another text: what is committed is the text.
	const ibValue* FindPicked(const ibDataNode& args) const;
};

class FRMSERVER_API ibTypeControlFactory : public ibBackendTypeSourceFactory {
public:

	// What may be picked from a hierarchical catalog — asked of the source holding the bound field; a text field and a
	// table column answer with their own word over it (ChoiceFoldersAndItems).
	virtual ibSelectMode GetChoiceSelectMode() const;

	// ⭐ WHAT A CHOICE HERE IS MADE UNDER — the one thing a value is chosen and found by: the choice form opens with it,
	// the quick choice and the text typed in find under it (ibValue::FindValue), so neither finds more than the form shows
	// (#616). By default the bound field's parameters (ibChoiceLinkResolver::Resolve over the holder); a text field and a
	// table column add their own rows over them, read in the form.
	virtual ibChoiceCondition GetChoiceCondition() const;

	// ⭐ A VALUE BROUGHT TO THIS FIELD'S TYPE — the one settled by what governs it, then the one declared: by the bound field's
	// link by type, as its record's write reads it; a field and a table column put their own link over it.
	virtual ibValue AdjustValue(const ibValue& varValue) const override;

	// GetSourceList is NOT implemented here — each concrete control overrides
	// ibBackendTypeSourceFactory::GetSourceList(out) using its own GetOwnerForm()
	// + GetFilterSourceDataType() (no cross-cast). See widgets / tableBox.

	// (A VALUE IS *NOT* ADJUSTED HERE. It was, for one draft — and a form is one way a value arrives,
	//  not the way it arrives most: a script, a record set written on the server and a data exchange
	//  reach the same fields with no control anywhere. The narrowing belongs where the data is, so it
	//  happens in the holder's own write, through ibChoiceLinkResolver::Adjust — Max, 2026-09-23.)

	// THE ONE ROUTE every value editor walks when its Select button is pressed:
	//
	//   Undefined      -> ShowSelectType decides the type (asking only when the cell
	//                     admits more than one) and the value is created;
	//   typed value    -> the quick choice for that type, and if the type has none,
	//                     the metaobject's own selection form.
	//
	// Written ONCE here rather than in each control: a text control on a form, a
	// table column and a filter cell are the same conversation with the user, and
	// the second copy of it is where they start to differ by accident.
	// `choiceForm` — the selection form the caller wants opened (a text control and a
	// table column each carry one as a property); null = the metaobject's own.
	// A number and a date are picked by the client itself (a calculator, a calendar):
	// what comes back is typed into the field like anything else.
	static bool ChooseValue(ibControlFrame* ownerValue, const class ibValueMetaObject* choiceForm = nullptr);
	// …and SEVERAL VALUES FOR A CONTROL OF ONE: the value list or the array a handler answered a text with (ChoiceData), the
	// array a table that takes several rows answers a choice with (its SelectionMode). Its one value, else the one the person
	// picks. False — none, or nothing in it; true — answered, whatever the person did. Anything else is refused.
	static bool ListChoice(ibControlFrame* ownerValue, const ibValue& choiceData);
	// …and what a text being typed may be: the value list a handler answered it with, else — standard processing on — the
	// values of `current`'s type a committed text would be looked for among, a reference's: the first of them.
	static ibTextCompletion GetTextCompletion(const ibString& typed, const ibValue& choiceData, const ibValue& wait,
		const ibValue& standardProcessing, const ibValue& current, const ibChoiceCondition& condition);

	// The type a value is created of, out of those a description admits — an "any" offers every reference it admits; asked
	// of the person when there are several, 0 when the person closes the choice.
	static ibClassId ShowSelectType(const ibMetaData* metadata, const ibTypeDescription& typeDescription);

protected:

	// A value given by code, as the client's event brings one a person gave (ibProtocol::ibEvent): with its type where this holds such
	// a one, as the text typed, as a check box's state - its view takes what is its own.
	void WriteEntered(const ibValue& value, ibDataNode& args) const;

	// ⭐ …AND WHAT A WRITE THROUGH THIS CONTROL LEAVES STALE (#616): `changed` — the control itself, its own `this` (an
	// implicit upcast, as ibValueControl::AutoBindNewSource takes its factory) — showed `before`, and if it shows anything
	// else now, every control of its form whose OWN links name this field — a link by type, or a row that does not say
	// Keep — is emptied through its own door. Asked by the control's write, the one door a value typed or chosen into it
	// passes; the emptied control's write asks it in turn, so the chain follows by itself and stops where a value is
	// already empty. The data's own links are its record's to empty (ibChoiceLinkResolver::ClearLinked).
	void ClearLinked(ibControlFrame* changed, const ibValue& before) const;

private:

	// Values put to the person as a list under the field, the one picked handed to it — the body under every choice from a list.
	static void DoQuickChoice(ibControlFrame* ownerValue, const std::vector<ibValue>& values, const std::vector<struct ibChoiceItem>& items);
	// The short list `current` is picked from (an enumeration's members, a boolean, a small reference list), among what
	// `condition` leaves, put to the person as a choice. False when its type has none.
	static bool QuickChoice(ibControlFrame* ownerValue, const ibValue& current, const ibChoiceCondition& condition,
		const ibMetaData* metaData);
	// A NUMBER ON ITS CALCULATOR, A DATE ON ITS CALENDAR — the desktop's SimpleChoice, drawn by the client under the
	// field pressed (ibProtocol::ibRequest::ibKind::SimpleChoice); the value chosen is handed to the field. False when the type
	// is neither. Asked first by the quick choice.
	static bool SimpleChoice(ibControlFrame* ownerValue, const ibValue& current, const ibMetaData* metaData);
};

#endif