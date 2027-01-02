#include "typeControl.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/objCtor.h"
#include "backend/metaData.h"
#include "backend/metadataSerialization.h"

#include <algorithm>   // std::find — a type offered once, whichever "any" named it

#include "frmserver/visualView/ctrl/frame.h"
#include "frmserver/visualView/ctrl/form.h"                           // the form — the source a control's own links are read in
#include "backend/choiceRequest.h"                                   // ibRequestChoice, ibRequestQuickChoice — "pick one of these"
#include "backend/backend_mainFrame.h"                                    // the frame a request to the person goes through
#include "core/serialize/dataBuilder.h"                                // the request and its answer
#include "protocol/protocol.h"                                            // ibProtocol::ibRequest::ibKind::SimpleChoice
#include "backend/session/session.h"
#include "backend/system/value/valueArray.h"         // ibValueArray — what a table of several rows answers a choice with
#include "backend/system/value/valueList.h"          // ibValueValueList — the choices a handler answers with
#include "frmserver/frmserver_exception.h"           // ibFrmServerException — an answer that is none
#include "backend/system/value/valueType.h"          // ibValueTypeDescription / g_valueTypeDescriptionCLSID
#include "backend/choiceLinkResolver.h"               // what narrows this choice — type and conditions
#include "backend/tabularDataObject.h"                // a table's rows — a column emptied in each under a changed header
#include "backend/metaCollection/metaObject.h"                      // the metaobject a choice opens
#include "frmserver/win/dlgs/selectPredefined.h"   // ibShowPredefinedSelector — the studio's declared values
#include "frmserver/win/dlgs/typeSelector.h"       // ibShowTypeSelector — a type description edited
#include "frmserver/win/dlgs/settings/settingsRequest.h"   // ibShowFieldSelector — a field chosen
#include "backend/system/value/composition/valueComposerField.h"   // g_compositionFieldCLSID
#include "backend/metaCollection/partial/chartOfCharacteristicTypes.h"   // the chart a characteristic's types are its
#include "backend/appData.h"                        // StudioMode — the two roads part here

bool ibTypeControlFactory::ChooseValue(ibControlFrame* ownerValue, const ibValueMetaObject* choiceForm)
{
	ibTypeControlFactory* factory = dynamic_cast<ibTypeControlFactory*>(ownerValue);
	if (ownerValue == nullptr || factory == nullptr)
		return false;

	ibValue current;
	ownerValue->GetControlValue(current);
	const ibMetaData* metaData = factory->GetMetaData();

	// UNDEFINED = the type is not settled yet. The control's own Type answers it (ShowSelectType over what a value of it
	// may be), asking the person only when the cell admits more than one type. Settled, the cell stands on it, and the
	// value of that type is chosen right after, in the same press.
	if (current.GetType() == ibValueTypes::TYPE_EMPTY) {
		// THE STUDIO'S OWN WINDOW asks both — the type and a declared value of it — so an empty cell reaches a value
		// in one click, as the desktop's. Whether anything referenceable is admitted is the window's question: it
		// answers `false` for a declaration with none, and the road below carries on unchanged.
		if (appData->StudioMode() && ibShowPredefinedSelector(ownerValue, factory->GetTypeDesc(), metaData))
			return true;

		if (metaData == nullptr)
			return false;

		// ⭐ WHAT IT MAY BE, AS WHAT GOVERNS IT LEAVES IT — each type asked by its empty value, which comes back as it went in where
		// it is admitted (AdjustValue): money is kept by bank accounts and by cash desks, and its account asks between the
		// two, not among all a characteristic may be (Max, 2027-01-02).
		std::vector<ibClassId> admitted;
		for (const ibClassId& clsid : ibOpenBarriers(factory->GetTypeValueDesc(), metaData).GetClsidList()) {
			if (metaData->IsRegisterCtor(clsid) && factory->AdjustValue(metaData->CreateObject(clsid)).GetClassType() == clsid)
				admitted.push_back(clsid);
		}
		ibTypeDescription offered;
		offered.SetDefaultMetaType(admitted);
		const ibClassId settled = ShowSelectType(metaData, offered);
		if (settled == 0 || !metaData->IsRegisterCtor(settled))
			return false;   // the person closed the type choice
		current = metaData->CreateObject(settled);
		ownerValue->SetControlValue(current);   // the cell now stands on its settled type
	}

	// THE VALUE OF THAT TYPE: the built-in quick choice first (it knows a boolean,
	// an enumeration, a reference), then the metaobject's own selection form.
	const ibClassId clsid = current.GetClassType();

	// A FIELD is chosen in the field picker — the settings window's tree — among the fields of the model the cell's table
	// shows the setting of.
	if (clsid == g_compositionFieldCLSID)
		return ibShowFieldSelector(ownerValue, factory->GetChoiceHolder().m_table, metaData);

	// A TYPE DESCRIPTION is edited by the type picker — the client's window, the one the studio opens over an attribute's
	// Type. What may be picked is the chart's whose object holds the field: a characteristic is only ever one of the types
	// its chart declares (TypesOfCharacteristics). A field no chart holds — a filter cell, a form's own attribute — is
	// offered the whole reference shape, as the desktop's.
	if (clsid == g_valueTypeDescriptionCLSID) {
		const ibSourceDataObject* const source = factory->GetSourceObject();
		const auto* const chart = source != nullptr
			? dynamic_cast<const ibValueMetaObjectChartOfCharacteristicTypes*>(source->GetSourceMetaObject()) : nullptr;
		ibTypeDescription offered;
		if (chart != nullptr) {
			offered = chart->GetTypesOfCharacteristics();
		}
		else if (metaData != nullptr) {
			std::vector<ibClassId> shape;
			ibBackendTypeApplicationFactory::GetTypesByFilter(ibSelectorDataType::ibSelectorDataType_reference, metaData, shape);
			offered.SetDefaultMetaType(shape);
		}
		return ibShowTypeSelector(ownerValue, offered, metaData);
	}

	// IN THE STUDIO EVERY REFERENCE ASKS ITS DECLARED VALUES — a catalog, a document and an enumeration, one window,
	// one habit (Max, 2026-08-28). A cell that declares nothing is standing on the type it already holds.
	if (appData->StudioMode()) {
		const ibTypeDescription& declared = factory->GetTypeDesc();
		if (ibShowPredefinedSelector(ownerValue,
				declared.GetClsidList().empty() ? ibTypeDescription(clsid) : declared, metaData))
			return true;
	}

	// ⭐ WHAT NARROWS THIS CHOICE — the control's own answer (GetChoiceCondition): the quick choice finds under it, and
	// the choice form opens with it.
	const ibChoiceCondition condition = factory->GetChoiceCondition();

	if (QuickChoice(ownerValue, current, condition, metaData))
		return true;

	const ibCtorMetaValueType* so = metaData != nullptr ? metaData->GetTypeCtor(clsid) : nullptr;
	if (so != nullptr && so->GetMetaTypeCtor() == ibCtorObjectMetaType_Reference) {
		if (const ibValueMetaObject* metaObject = so->GetMetaObject()) {
			// ⭐ WHAT THE FORM IS MADE WITH: which form opens, and — as one named part of it — the choice. The
			// form: the control's own Choice form, else the one the bound field declares (an attribute's, asked of
			// the holder by the binding's leaf, as the select mode is), else the metaobject's own; each is a form of
			// what the field refers to now, or none (ibPropertyChoiceForm). The condition goes in WHOLE, empty or
			// not: "nothing narrows this" is a condition with nothing in it, and the list asks the same question of
			// both.
			const ibValueMetaObject* form = choiceForm;
			if (form == nullptr) {
				const ibAppMetaId declared = factory->GetChoiceHolder().GetChoiceForm(factory->GetSourceDesc().GetLeaf());
				form = declared.IsOk() ? metaData->FindAnyObjectByFilter(declared, true) : nullptr;   // a form is its owner's child
			}
			const ibFormRequest request(
				form != nullptr ? form->GetName() : ibString(),
				ibCreateRequest(factory->GetChoiceSelectMode(), condition));
			return metaObject->ProcessChoice(ownerValue, request);
		}
	}
	return false;
}

namespace {

// The columns standing in this row's table whose own links read the edited field, emptied in the row: each narrowed by its
// own link, else its row's empty value of its type, written through the row's hop gate — and the cells chosen within an
// emptied one go after it. One already empty is not written again, which is where a chain that names itself stops.
void ClearInRow(ibValueForm* form, ibChoiceHolder& line, const ibSourceDescription& edited)
{
	for (ibValueControl* control : form->GetControlList()) {
		const ibChoiceHolder standing = control->GetChoiceHolder();
		if (standing.m_table != line.m_table || !standing.m_path.IsOk())
			continue;   // not a column of this table
		const ibChoiceTypeLinkDescription& link = control->GetTypeLink();
		const ibChoiceParameterLinksDescription& links = control->GetChoiceParameterLinks();
		if (!ibChoiceLinkResolver::IsLinked(link, links, edited))
			continue;

		const ibSourceId field = standing.m_path.GetLeaf();   // the column's cell in the row: its binding's leaf
		const ibSourceDescription at(field);
		ibValue cleared;
		if (!ibChoiceLinkResolver::Adjust(line, link, ibValue(), cleared))
			cleared = line.m_table->AdjustValue(field, ibValue());
		ibValue current;
		if (line.GetValue(at, current) && current.GetClassType() == cleared.GetClassType() && current == cleared)
			continue;
		if (ibChoiceLinkResolver::IsChosenWithin(line, link, links, edited, current))
			continue;

		line.SetValue(field, cleared);
		ClearInRow(form, line, at);
	}
}

} // namespace

void ibTypeControlFactory::WriteEntered(const ibValue& value, ibDataNode& args) const
{
	if (GetTypeValueDesc().ContainType(value.GetClassType()))
		ibSerializeValue(value, args.Child(ibProtocol::ibEvent::Value));
	args.SetValue(ibProtocol::ibEvent::Text, value.GetString());
	args.SetValue(ibProtocol::ibEvent::Checked, value.GetBoolean());
}

void ibTypeControlFactory::ClearLinked(ibControlFrame* changed, const ibValue& before) const
{
	ibValueForm* const form = changed->GetOwnerForm();
	if (form == nullptr)
		return;

	// On a CHANGE only — what the control shows now, after its own adjustment; writing what is already there makes
	// nothing stale, and is where a chain that names itself in a circle stops.
	ibValue after;
	changed->GetControlValue(after);
	if (after.GetClassType() == before.GetClassType() && after == before)
		return;

	// A field's links name the form's paths — the edited one by its whole path; a column's name its row's, the edited
	// field by its leaf, read only by a column standing in the same place: in the same row, or in a row under the header
	// the edited field stands in.
	const ibSourceDescription& edited = GetSourceDesc();
	const ibSourceDescription leaf(edited.GetLeaf());
	const ibChoiceHolder holder = GetChoiceHolder();
	std::vector<ibTabularDataObject*> under;
	for (ibValueControl* control : form->GetControlList()) {
		if (control == changed)
			continue;
		const ibChoiceTypeLinkDescription& link = control->GetTypeLink();
		const ibChoiceParameterLinksDescription& links = control->GetChoiceParameterLinks();
		// …emptied unless it is chosen within what stands there now
		const auto clear = [&](const ibChoiceHolder& reading, const ibSourceDescription& path) {
			ibValue current;
			control->GetControlValue(current);
			if (!ibChoiceLinkResolver::IsChosenWithin(reading, link, links, path, current))
				control->SetControlValue();
		};
		if (ibChoiceLinkResolver::IsLinked(link, links, edited))
			clear(ibChoiceHolder(form), edited);
		else if (ibChoiceLinkResolver::IsLinked(link, links, leaf)) {
			const ibChoiceHolder standing = control->GetChoiceHolder();
			if (standing.m_table != nullptr && standing.m_table == holder.m_table)
				clear(standing, leaf);
			else if (standing.m_table != nullptr && holder.m_table == nullptr && standing.m_source == holder.m_source &&
				std::find(under.begin(), under.end(), standing.m_table) == under.end())
				under.push_back(standing.m_table);
		}
	}

	// ⭐ A COLUMN CHOSEN WITHIN A FIELD OF THE HEADER, EMPTIED IN EVERY ROW — the header changed, and every line chose
	// under the old one; the current row alone would leave the rest naming what the header no longer does. The record's
	// own links do the same (ibChoiceLinkResolver::ClearLinked, #650); these are the columns' own.
	for (ibTabularDataObject* table : under) {
		for (long row = 0; row < table->GetRowCount(); ++row) {
			ibChoiceHolder line(table, table->GetItem(row));
			line.m_source = holder.m_source;   // a cell's link may read the header, as GetValue reads it
			ClearInRow(form, line, leaf);
		}
	}
}

bool ibTypeControlFactory::SimpleChoice(ibControlFrame* ownerValue, const ibValue& current, const ibMetaData* metaData)
{
	const ibValueTypes valType = ibValue::GetVTById(current.GetClassType());
	if (ownerValue == nullptr || (valType != ibValueTypes::TYPE_NUMBER && valType != ibValueTypes::TYPE_DATE))
		return false;

	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		return false;

	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::SimpleChoice));
	current.Serialize(request.Child(ibProtocol::ibRequest::ibSimpleChoice::Value));

	ibDataNode response;
	if (frame->Request(request, response)) {
		if (const auto chosen = response.FindChild(ibProtocol::ibRequest::ibSimpleChoice::Value)) {
			ibValue value = ibDeserializeValue(*chosen, metaData);
			ownerValue->ChoiceProcessing(value);
		}
	}
	return true;   // the type has its own window — shown, whatever the person did with it
}

void ibTypeControlFactory::DoQuickChoice(ibControlFrame* ownerValue, const std::vector<ibValue>& values, const std::vector<ibChoiceItem>& items)
{
	std::int32_t chosen = 0;
	if (!ibRequestQuickChoice(items, chosen))
		return;
	ibValue picked = values[static_cast<size_t>(chosen)];
	ownerValue->ChoiceProcessing(picked);
}

namespace {

// What a handler put into ChoiceData, or a table of several rows was chosen from: the values of the list, each with the text it is
// shown by, or of the array, each by its own. None — nothing put, or an empty one; anything else is refused.
void ReadChoiceData(const ibValue& choiceData, std::vector<ibValue>& values, std::vector<ibChoiceItem>& items)
{
	if (choiceData.GetType() == ibValueTypes::TYPE_EMPTY)
		return;
	if (ibValueArray* array = nullptr; choiceData.ConvertToValue(array)) {
		for (unsigned int at = 0; at < array->Count(); ++at) {
			ibValue value;
			array->GetAt(ibValue(at), value);
			items.push_back(ibChoiceItem{ static_cast<std::int32_t>(at), value.GetString(), ibPictureDescription() });
			values.push_back(value);
		}
		return;
	}
	ibValueValueList* list = nullptr;
	if (!choiceData.ConvertToValue(list))
		ibFrmServerException::Error(_("ChoiceData takes a value list or an array: the values to pick from"));
	for (long line = 0; line < list->GetRowCount(); ++line) {
		const ibValue value = list->Storage().GetCell(line, ibValueValueList::eValue);
		const ibString text = list->Storage().GetCell(line, ibValueValueList::ePresentation).GetString();
		items.push_back(ibChoiceItem{ static_cast<std::int32_t>(values.size()), text.IsEmpty() ? value.GetString() : text, ibPictureDescription(),
			list->Storage().GetCell(line, ibValueValueList::eCheck).GetBoolean() });
		values.push_back(value);
	}
}

} // namespace

bool ibTypeControlFactory::ListChoice(ibControlFrame* ownerValue, const ibValue& choiceData)
{
	std::vector<ibValue> values;
	std::vector<ibChoiceItem> items;
	ReadChoiceData(choiceData, values, items);
	if (ownerValue == nullptr || values.empty())
		return false;

	if (values.size() == 1)
		ownerValue->ChoiceProcessing(values.front());   // the answer itself: nothing to pick among
	else
		DoQuickChoice(ownerValue, values, items);
	return true;
}

ibTextCompletion ibTypeControlFactory::GetTextCompletion(const ibString& typed, const ibValue& choiceData, const ibValue& wait,
	const ibValue& standardProcessing, const ibValue& current, const ibChoiceCondition& condition)
{
	ibTextCompletion completion;
	completion.m_text = typed;
	completion.m_wait = std::max(0.0, wait.GetNumber().ToDouble());

	std::vector<ibChoiceItem> items;
	ReadChoiceData(choiceData, completion.m_values, items);
	for (const ibChoiceItem& item : items)
		completion.m_captions.push_back(item.caption);

	// The platform's own: a reference found as a committed text finds it. A number, a date, a string is what is typed.
	constexpr size_t kOffered = 10;
	if (completion.m_values.empty() && standardProcessing.GetBoolean() && !typed.IsEmpty() && ::IsReference(current.GetClassType())
		&& current.FindValue(typed, condition, completion.m_values)) {
		if (completion.m_values.size() > kOffered)
			completion.m_values.resize(kOffered);
		for (const ibValue& value : completion.m_values)
			completion.m_captions.push_back(value.GetString());
	}
	return completion;
}

void ibTextCompletion::WriteState(ibDataNode& state) const
{
	ibDataNode& complete = state.Child(ibProtocol::ibForm::ibState::AutoComplete);
	complete.SetValue(ibProtocol::ibForm::ibState::Text, m_text);
	if (m_wait > 0)
		complete.SetValue(ibProtocol::ibForm::ibState::Wait, static_cast<std::int32_t>(m_wait * 1000));
	for (const ibString& caption : m_captions)
		complete.AddChild(0, 0).SetValue(ibProtocol::ibForm::ibState::Caption, caption);
}

const ibValue* ibTextCompletion::FindPicked(const ibDataNode& args) const
{
	if (!args.Has(ibProtocol::ibEvent::Member) || args.GetValue<ibString>(ibProtocol::ibEvent::Text) != m_text)
		return nullptr;
	const std::int32_t place = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Member);
	return place >= 0 && static_cast<size_t>(place) < m_values.size() ? &m_values[static_cast<size_t>(place)] : nullptr;
}

bool ibTypeControlFactory::QuickChoice(ibControlFrame* ownerValue, const ibValue& current, const ibChoiceCondition& condition,
	const ibMetaData* metaData)
{
	if (ownerValue == nullptr || !ownerValue->HasQuickChoice())
		return false;

	// A number and a date first, on their own windows — the desktop's order.
	if (SimpleChoice(ownerValue, current, metaData))
		return true;

	// The short list, among what the choice is made under — the form's list would show no more.
	std::vector<ibValue> values;
	if (!current.FindValue(ibEmptyString, condition, values))
		return false;

	std::vector<ibChoiceItem> items;
	for (size_t idx = 0; idx < values.size(); idx++)
		items.push_back(ibChoiceItem{ static_cast<std::int32_t>(idx), values[idx].GetString(), ibPictureDescription(), values[idx] == current });

	DoQuickChoice(ownerValue, values, items);
	return true;   // the type has a quick choice — offered, whatever the person did with it
}

/////////////////////////////////////////////////////////////////////

ibSelectMode ibTypeControlFactory::GetChoiceSelectMode() const
{
	// A single reference to a HIERARCHICAL catalog carries Items / Folders / FoldersAndItems — asked of the
	// source holding the bound field, by the binding's leaf; a field it does not answer for (a dynamic list's
	// queryable column) chooses items.
	return GetChoiceHolder().GetSelectMode(GetSourceDesc().GetLeaf());
}

// ⭐ TWO THINGS THE CONTROL SUPPLIES AND NOTHING IT WORKS OUT: the FIELD being filled, and WHERE the values its link names
// are read — the form's source for a control on a form, the row being edited for a table column — so the list is
// narrowed by exactly what the person can see beside the field they are filling.
ibChoiceCondition ibTypeControlFactory::GetChoiceCondition() const
{
	return ibChoiceLinkResolver::Resolve(GetChoiceHolder(), GetSourceDesc().GetLeaf(), GetTypeDesc());
}

ibValue ibTypeControlFactory::AdjustValue(const ibValue& varValue) const
{
	const ibChoiceHolder holder = GetChoiceHolder();
	ibValue adjusted;
	return ibChoiceLinkResolver::Adjust(holder, holder.GetTypeLink(GetSourceDesc().GetLeaf()), varValue, adjusted)
		? adjusted : ibBackendTypeSourceFactory::AdjustValue(varValue);
}

ibClassId ibTypeControlFactory::ShowSelectType(const ibMetaData* metaData, const ibTypeDescription& typeDescription)
{
	// WHAT CAN BE CHOSEN: an "any" among the types — `CatalogRef`, `AnyRef` — offers its facade, every reference
	// its bits admit (ibOpenBarriers): nothing is ever "a CatalogRef", and a barrier left with none offers nothing.
	std::vector<ibClassId> offered;
	for (const ibClassId& clsid : ibOpenBarriers(typeDescription, metaData).GetClsidList())
		if (!clsid_is_any(clsid))
			offered.push_back(clsid);
	if (offered.size() < 2) return offered.empty() ? 0 : offered.front();

	// Several: the person picks one by the words a person reads, never the developer's `CatalogRef.Goods` — a reference
	// by its object's title, as the window of what is generated names it, any other type by its class's name in the
	// person's language; what kind it is, its class's picture says.
	std::vector<ibChoiceItem> items;
	for (size_t idx = 0; idx < offered.size(); idx++) {
		const ibCtorAbstractType* ctor = metaData != nullptr ? metaData->GetAvailableCtor(offered[idx]) : nullptr;
		const ibCtorMetaValueType* typeCtor = metaData != nullptr ? metaData->GetTypeCtor(offered[idx]) : nullptr;
		const ibValueMetaObject* metaObject = typeCtor != nullptr && typeCtor->GetMetaTypeCtor() == ibCtorObjectMetaType_Reference
			? typeCtor->GetMetaObject() : nullptr;
		items.push_back(ibChoiceItem{ static_cast<std::int32_t>(idx),
			metaObject != nullptr ? metaObject->GetSynonym() : ctor != nullptr ? ibGetTranslation(ctor->GetClassName()) : ibString(),
			ctor != nullptr ? ibPictureDescription(offered[idx]) : ibPictureDescription() });
	}

	std::int32_t chosen = 0;
	return ibRequestChoice(_("Select data type"), items, chosen) ? offered[static_cast<size_t>(chosen)] : 0;
}
