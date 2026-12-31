////////////////////////////////////////////////////////////////////////////
//	Description : how a person arranged a form — into the settings storage and back
////////////////////////////////////////////////////////////////////////////

#include "frmserver/settings/formSettings.h"
#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"   // the main attribute — what a generated form reads

#include "backend/srcDataObject.h"                    // …and the source behind it, which names its metaobject
#include "backend/metaCollection/genericData.h"       // …the object it names: its guid is the address

#include "backend/appData.h"
#include "backend/metaCollection/metaFormObject.h"   // the form's metaobject — its guid IS the address
#include "core/serialize/dataBuilder.h"
#include "backend/settings/settingsComposer.h"   // ibUserSettingsKey — whose settings, said once
#include "backend/settings/settingsStorage.h"
#include "backend/metadataSerialization.h"   // ibSerializeValue / ibDeserializeValue — a remembered value as it travels
#include "backend/system/value/valueMap.h"   // ibValueStructure — what OnSaveData and OnRestoreData are handed
#include "backend/compiler/procUnit.h"       // …and whether the module has an OnSaveData at all

#include <array>
#include <functional>
#include <optional>     // what is saved of a control, if anything is

namespace {

// The node: one child per control, its id as the child's identity, the properties in the child's
// property bag and the position as a field. Nothing else — the storage stores nodes, and this is
// the smallest node that says what a form looks like.
const ibChar* const s_fieldControl  = ibT("Control");
const ibChar* const s_fieldPosition = ibT("Position");


// ⭐⭐ A GENERATED FORM IS ADDRESSED BY WHAT IT SHOWS. Not every form is declared in the Studio —
// a catalog with no list form of its own still opens as a list, built on the spot by `BuildForm`,
// and those are exactly the ones people most want to arrange (Max, 2026-08-30: *"for a default form
// you have to take the id of the main object it refers to — the object, the report and so on"*).
// Such a form has no metaobject of its own, so the FIRST attempt refused to save at all.
//
// So there are two addresses and one rule behind them — a form belongs to whatever declares it:
//
//   declared form   → the FORM metaobject's guid.
//   generated form  → the guid of the metaobject its main attribute reads (`GetSourceMetaObject`).
//
// ⚠ AND THE GENERATED ONE NEEDS THE FORM TYPE BESIDE IT. One catalog generates several forms — a
// list, an object, a choice — and all of them name the same metaobject, so keyed by that alone they
// would share one row. Control ids are per-form and start again in each, so a list's stored id 5
// would land on whatever the object form's id 5 happens to be: not a refusal, a silently wrong
// form. The type goes in `m_settingKey`, which is exactly what that part of the address is for —
// WHICH of this object's settings.
//
// ⭐ A GUID IS BUILT FROM BYTES, deterministically, rather than minted: this is an address that has
// to come out the same on every open, and the first fourteen bytes stay zero so it can never
// collide with a real minted guid.
ibGuid FormTypeKey(const ibFormType& formType)
{
	std::array<unsigned char, 16> bytes{};
	bytes[14] = static_cast<unsigned char>((formType >> 8) & 0xFF);
	bytes[15] = static_cast<unsigned char>(formType & 0xFF);
	return ibGuid(bytes);
}

bool SettingsKey(const ibValueForm* form, ibSettingsKey& key, ibSettingsCategory category = ibSettingsCategory::Form)
{
	// 🛑 THE STUDIO HAS THE AUTHOR'S FORM — nobody's arrangement is laid on it, nor kept from it. Whoever opened a form there
	// had their own column widths over the author's, and a form saved after that - by an assistant's edit - took them in
	// for everybody (2026-12-28).
	if (form == nullptr || appData->StudioMode())
		return false;

	// A DECLARED form: it survives a rename, which a name does not, and it is the same address
	// whichever record it happens to be showing — a person arranges the FORM, not one document.
	if (const ibValueMetaObjectFormBase* creator = form->GetFormMetaObject()) {
		key = ibUserSettingsKey(category, creator->GetGuid(),
			ibNullGuid, &appData->GetUserInfo());
		return key.IsOk();
	}

	// A GENERATED one: the object it reads, plus which of that object's forms this is.
	const ibFormAttributeValue* mainAttr = form->GetMainAttribute();
	const ibSourceDataObject* source = mainAttr != nullptr ? mainAttr->GetSourceValue() : nullptr;
	const ibValueMetaObjectGenericData* owner = source != nullptr ? source->GetSourceGenericObject() : nullptr;
	if (owner == nullptr)
		return false;   // a form over nothing — there is genuinely no address for it

	key = ibUserSettingsKey(category, owner->GetGuid(),
		FormTypeKey(form->GetTypeForm()), &appData->GetUserInfo());

	return key.IsOk();
}

// The child kept for this control; none when nothing of it was saved.
std::optional<ibDataNode> FindSaved(const ibDataNode& root, const ibFormId& id)
{
	for (const ibDataNode& child : root.Children()) {
		if (child.GetValue<ibFormId>(s_fieldControl) == id)
			return child;
	}
	return std::nullopt;
}

// Everything under this control, itself included.
void EachControl(ibValueFrame* control, const std::function<void(ibValueFrame*)>& visit)
{
	if (control == nullptr)
		return;
	visit(control);
	for (unsigned int idx = 0; idx < control->GetChildCount(); idx++)
		EachControl(control->GetChild(idx), visit);
}

// A remembered value's row: one child per key of the Structure, the key as a field and the value as every value
// travels (ibSerializeValue) in a sub-node of its own.
const ibChar* const s_fieldName  = ibT("Name");
const ibChar* const s_fieldValue = ibT("Value");

} // namespace

//////////////////////////////////////////////////////////////////////////////

void ibRestoreFormSettings(ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	ibSettingsKey key;
	if (storage == nullptr || !SettingsKey(form, key))
		return;

	ibDataNode root;
	if (!storage->Restore(key, root)) {
		ibJournalInfo(ibT("ui.form"), ibT("restore form setting: nothing stored for object %s, type %s"),
			key.m_objectKey.str(), key.m_settingKey.str());
		return;   // nobody saved anything here — the ordinary case, and not an error
	}

	ibJournalInfo(ibT("ui.form"), ibT("restore form setting: object %s, type %s"),
		key.m_objectKey.str(), key.m_settingKey.str());
	ibApplyFormSettings(form, root);
}

void ibApplyFormSettings(ibValueForm* form, const ibDataNode& root)
{
	int stored_count = 0, found = 0, missing = 0, applied = 0;

	for (const ibDataNode& stored : root.Children()) {

		stored_count++;

		const ibFormId controlId = stored.GetValue<ibFormId>(s_fieldControl);
		if (!controlId.IsOk())
			continue;

		ibValueFrame* control = form->FindControlById(controlId);
		if (control == nullptr) {
			missing++;
			continue;   // the author removed it — the rest of the setting still stands
		}
		found++;

		// ⭐ THE WHITELIST GATES THE WAY IN AS WELL AS THE WAY OUT. Read any other way, a value
		// saved while a property was allowed would become a way past the list the day it is taken
		// off — so the loop walks the LIST, not whatever the row happens to hold.
		for (const ibString& name : ibValueFrame::GetAllowedUserProperty()) {

			ibProperty* property = control->GetProperty(name);
			if (property == nullptr)
				continue;   // the author renamed or dropped it

			// Under the property's name, in the storage as on the wire (the editor's Apply).
			const auto value = stored.FindProperty(name);
			if (!value)
				continue;

			// 🛑 ONE PROPERTY AT A TIME, GUARDED — a value written by an older shape of this form
			// may no longer be of the kind the property expects, and this runs inside the form's
			// initialisation.
			try {
				property->PasteNodeValue(*value);
				applied++;
			}
			catch (const ibCoreException& err) {
				ibJournalWarning(ibT("ui.form"), ibT("saved form setting: '%s' not restored (%s)"),
					name, err.GetErrorDescription());
			}
			catch (...) {
				ibJournalWarning(ibT("ui.form"), ibT("saved form setting: '%s' not restored"), name);
			}
		}

		// …and where it sits among its siblings. Clamped rather than refused: the author may have
		// removed the very controls this one was pushed past.
		if (!stored.FindField(s_fieldPosition))
			continue;   // nobody moved it (ibSaveFormSettings, one property)
		const int position = stored.GetValue<std::int32_t>(s_fieldPosition);
		ibValueFrame* parent = control->GetParent();
		if (position != ibNOT_FOUND && parent != nullptr && parent->GetChildCount() > 0) {
			const int last = (int)parent->GetChildCount() - 1;
			parent->ChangeChildPosition(control, (unsigned int)std::max(0, std::min(position, last)));
		}
	}

	// PROBE — how much of the setting reached a live control. `found` far below `stored` means the ids do not match
	// this build of the form; `applied` at zero with `found` high means the values are being refused rather than the
	// controls being missing.
	ibJournalInfo(ibT("ui.form"), ibT("lay form setting: stored %d, found %d, missing %d, applied %d"),
		stored_count, found, missing, applied);
}

ibFormSettingsResult ibSaveFormSettings(const ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	if (storage == nullptr)
		return ibFormSettingsResult::NoStorage;

	ibSettingsKey key;
	if (!SettingsKey(form, key))
		return ibFormSettingsResult::NoAddress;

	ibDataNode root;

	int seen = 0, written = 0, unaddressed = 0;

	EachControl(const_cast<ibValueForm*>(form), [&](ibValueFrame* control) {

		seen++;

		const ibFormId controlId = control->GetControlId();
		if (!controlId.IsOk()) {
			unaddressed++;
			return;   // nothing addressable to write it under
		}
		written++;

		ibDataNode& child = root.AddChild(0, controlId);
		child.SetValue(s_fieldControl, controlId);

		for (const ibString& name : ibValueFrame::GetAllowedUserProperty()) {
			ibProperty* property = control->GetProperty(name);
			if (property == nullptr)
				continue;
			// Through the property's OWN node pair — that is what survives the round trip for a
			// font or a colour, which a string would not.
			ibDataValue value;
			if (property->CopyNodeValue(value))
				child.SetProperty(name, value);
		}

		ibValueFrame* parent = control->GetParent();
		child.SetValue(s_fieldPosition,
			parent != nullptr ? (std::int32_t)parent->GetChildPosition(control) : (std::int32_t)ibNOT_FOUND);
	});

	const bool saved = storage->Save(key, root);

	// PROBE — how much of the form actually reached the row. A control with no id is invisible to
	// the setting, and that is the difference between "nothing was saved" and "nothing was there".
	ibJournalInfo(ibT("ui.form"),
		ibT("save form setting: object %s, type %s, controls seen %d, written %d, no id %d, saved %d"),
		key.m_objectKey.str(), key.m_settingKey.str(), seen, written, unaddressed, (int)saved);

	return saved ? ibFormSettingsResult::Ok : ibFormSettingsResult::Refused;
}

ibFormSettingsResult ibSaveFormSettings(const ibValueForm* form, const ibValueFrame* control, const ibProperty* property)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	if (storage == nullptr)
		return ibFormSettingsResult::NoStorage;

	ibSettingsKey key;
	if (control == nullptr || property == nullptr || !control->GetControlId().IsOk() || !SettingsKey(form, key))
		return ibFormSettingsResult::NoAddress;

	ibDataNode root;
	storage->Restore(key, root);   // none yet: the first of their arrangement

	const ibFormId controlId = control->GetControlId();
	const std::optional<ibDataNode> stored = FindSaved(root, controlId);
	ibDataNode& child = stored ? root.Handle(*stored) : root.AddChild(0, controlId);
	if (!stored)
		child.SetValue(s_fieldControl, controlId);
	child.SetField(property->GetName(), property->GetNodeValue());

	return storage->Save(key, root) ? ibFormSettingsResult::Ok : ibFormSettingsResult::Refused;
}

ibFormSettingsResult ibResetFormSettings(const ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	if (storage == nullptr)
		return ibFormSettingsResult::NoStorage;

	ibSettingsKey key;
	if (!SettingsKey(form, key))
		return ibFormSettingsResult::NoAddress;

	return storage->Remove(key) ? ibFormSettingsResult::Ok : ibFormSettingsResult::Refused;
}

bool ibHasFormSettings(const ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	ibSettingsKey key;
	if (storage == nullptr || !SettingsKey(form, key))
		return false;

	ibDataNode node;
	return storage->Restore(key, node);
}

//////////////////////////////////////////////////////////////////////////////
//	what a form remembers of its values
//////////////////////////////////////////////////////////////////////////////

void ibRestoreFormData(ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	ibSettingsKey key;
	if (storage == nullptr || appData->StudioMode() || !SettingsKey(form, key, ibSettingsCategory::FormData))
		return;

	ibDataNode root;
	if (!storage->Restore(key, root))
		return;   // nothing remembered yet — the ordinary first open

	ibValuePtr<ibValueStructure> data(new ibValueStructure());
	int stored = 0, read = 0;

	for (const ibDataNode& child : root.Children()) {
		stored++;
		const ibString name = child.GetValue<ibString>(s_fieldName);
		const auto valueNode = child.FindChild(s_fieldValue);
		if (name.IsEmpty() || !valueNode)
			continue;
		// 🛑 ONE VALUE AT A TIME, GUARDED: a value of a type the application no longer has raises, and this runs as
		// the form opens.
		try {
			data->Insert(ibValue(name), ibDeserializeValue(*valueNode, form->GetMetaData()));
			read++;
		}
		catch (const ibCoreException& err) {
			ibJournalWarning(ibT("ui.form"), ibT("remembered form value '%s' not restored (%s)"),
				name, err.GetErrorDescription());
		}
		catch (...) {
			ibJournalWarning(ibT("ui.form"), ibT("remembered form value '%s' not restored"), name);
		}
	}

	// Each remembered attribute takes its value; a key no remembered attribute has stays in Data for the module.
	for (unsigned int idx = 0; idx < form->GetAttributeCount(); idx++) {
		ibFormAttributeValue* attribute = form->GetAttribute(idx);
		if (attribute == nullptr || !attribute->IsRememberValue())
			continue;
		ibValue value;
		if (data->Property(ibValue(attribute->GetName()), value))
			attribute->SetHeldValue(value);
	}

	ibJournalInfo(ibT("ui.form"), ibT("restore form data: object %s, type %s, stored %d, read %d"),
		key.m_objectKey.str(), key.m_settingKey.str(), stored, read);

	ibValue dataValue(static_cast<ibValue*>(static_cast<ibValueStructure*>(data)));
	form->CallAsEvent(ibT("onRestoreData"), dataValue);
}

ibFormSettingsResult ibSaveFormData(ibValueForm* form)
{
	ibSettingsStorage* storage = ibApplicationInstance::GetSettingsStorage();
	if (storage == nullptr || appData->StudioMode())
		return ibFormSettingsResult::NoStorage;

	ibSettingsKey key;
	if (!SettingsKey(form, key, ibSettingsCategory::FormData))
		return ibFormSettingsResult::NoAddress;

	ibValuePtr<ibValueStructure> data(new ibValueStructure());
	for (unsigned int idx = 0; idx < form->GetAttributeCount(); idx++) {
		const ibFormAttributeValue* attribute = form->GetAttribute(idx);
		if (attribute == nullptr || !attribute->IsRememberValue())
			continue;
		ibValue value;
		attribute->GetValue(value);
		data->Insert(ibValue(attribute->GetName()), value);
	}

	// A form that remembers nothing and has no OnSaveData has nothing to write and nothing to clear: no trip to the base
	// on every close of every form.
	const std::shared_ptr<ibProcUnit> procUnit = form->GetProcUnit();
	const ibByteCodeConstPtr byteCode = procUnit != nullptr ? procUnit->GetByteCode() : nullptr;
	const bool hasHandler = byteCode != nullptr && byteCode->FindMethod(ibT("OnSaveData")) >= 0;
	if (data->GetNProps() == 0 && !hasHandler)
		return ibFormSettingsResult::Ok;

	ibValue dataValue(static_cast<ibValue*>(static_cast<ibValueStructure*>(data)));
	form->CallAsEvent(ibT("onSaveData"), dataValue);

	// The module may have handed back a Structure of its own instead of filling the one it was given.
	ibValueStructure* given = nullptr;
	if (!dataValue.ConvertToValue(given) || given == nullptr) {
		ibJournalWarning(ibT("ui.form"), ibT("form data not saved: OnSaveData left Data without a Structure"));
		return ibFormSettingsResult::Refused;
	}

	ibDataNode root;
	int written = 0, skipped = 0;
	for (long idx = 0; idx < given->GetNProps(); idx++) {
		const ibString name = given->GetPropName(idx);
		ibValue value;
		if (!given->GetPropVal(idx, value))
			continue;
		// Tried apart first, so a value that cannot travel leaves no half-written child behind.
		try {
			ibDataNode probe;
			ibSerializeValue(value, probe);
		}
		catch (const ibCoreException& err) {
			skipped++;
			ibJournalWarning(ibT("ui.form"), ibT("form value '%s' not remembered (%s)"), name, err.GetErrorDescription());
			continue;
		}
		catch (...) {
			skipped++;
			ibJournalWarning(ibT("ui.form"), ibT("form value '%s' not remembered"), name);
			continue;
		}
		ibDataNode& child = root.AddChild(0, written);
		child.SetValue(s_fieldName, name);
		ibSerializeValue(value, child.Child(s_fieldValue));
		written++;
	}

	ibJournalInfo(ibT("ui.form"), ibT("save form data: object %s, type %s, written %d, skipped %d"),
		key.m_objectKey.str(), key.m_settingKey.str(), written, skipped);

	// Nothing to remember is not a row of nothing: an old row is taken away, so it cannot come back later.
	if (written == 0) {
		storage->Remove(key);
		return ibFormSettingsResult::Ok;
	}
	return storage->Save(key, root) ? ibFormSettingsResult::Ok : ibFormSettingsResult::Refused;
}
