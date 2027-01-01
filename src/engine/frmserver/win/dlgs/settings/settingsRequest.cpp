#include "settingsRequest.h"

#include "backend/backend_exception.h"     // a setting the schema refuses — said to the window, which stays open
#include "backend/backend_mainFrame.h"
#include "backend/backend_picture.h"       // ibBackendPicture::SendPicture — a field's picture, by its id
#include "backend/backend_composition.h"   // ibValidateSettings — a setting the schema refuses
#include "backend/metaData.h"              // the cell's value made, its type's quick choice
#include "backend/metadataSerialization.h" // …and read
#include "core/serialize/dataBuilder.h"
#include "core/diagnostics/journal.h"     // ibJournalWarning — a field chosen that would not read
#include "backend/session/session.h"
#include "backend/srcDataObject.h"                                    // ibSourceDataObject::ibSourceExplorer — a target's fields
#include "backend/metaCollection/partial/reference/reference.h"     // ibValueReferenceDataObject — reference-as-source
#include "backend/query/queryConstructorModel.h"                      // ibQueryParameterTypesOfText — a parameter's type by its place
#include "backend/system/value/valueList.h"                           // ibValueListOf — several rows chosen
#include "backend/query/columnLayout.h"                              // ibIsComparableType — a whole-value blob has nothing to compare
#include "backend/tabularModel.h"                                    // ibValueModel — its columns, the flat field source
#include "backend/system/value/valueDynamicList.h"                   // ibValueDynamicList — its fields are its source explorer
#include "backend/system/value/composition/valueComposerSettings.h"  // ibValueModelSettings — the model a field cell names fields of

#include "frmserver/client/clientFrame.h"          // ibClientFrame::ReplacePendingRequest — a value chosen, told to the window
#include "frmserver/visualView/ctrl/frame.h"       // ibControlFrame — the cell a value is chosen for
#include "frmserver/visualView/ctrl/typeControl.h" // ibTypeControlFactory::ChooseValue — the one road a Select button walks

#include "protocol/protocol.h"   // ibProtocol::ibRequest::ibListSettings::ibAct
#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibProperties

#include <map>
#include <memory>
#include <set>

ibDataNode& ibWriteSettingsField(ibDataNode& fields, const ibString& name, const ibString& presentation, std::int64_t id,
	const ibTypeDescription& type, bool available, const ibPictureDescription& picture, const ibMetaData* metaData)
{
	ibDataNode& field = fields.AddChild(0, 0);
	field.SetValue(ibProtocol::ibRequest::ibListSettings::Name, name);
	if (!presentation.IsEmpty())
		field.SetValue(ibProtocol::ibRequest::ibListSettings::Presentation, presentation);
	field.SetValue(ibProtocol::ibRequest::ibListSettings::Id, id);
	field.SetValue(ibProtocol::ibRequest::ibListSettings::Available, available);
	// A field's picture is its source's, of the application the fields were read from.
	if (!picture.IsEmptyPicture())
		field.SetValue(ibProtocol::ibRequest::ibListSettings::Picture, ibBackendPicture::SendPicture(picture, metaData));
	ibDataValue written;
	ibTypeDescriptionMemory::WriteNode(written, type);
	field.SetProperty(ibProtocol::ibRequest::ibListSettings::Type, written);
	return field;
}

void ibWriteSettingsReferences(ibDataNode& references, const std::vector<ibTypeDescription>& types,
	const ibMetaData* metaData)
{
	std::set<ibClassId> seen;
	for (const ibTypeDescription& type : types) {
		for (const ibClassId& clsid : type.GetClsidList()) {
			if (!seen.insert(clsid).second)
				continue;
			const std::vector<ibAppMetaId> targets = ibValueReferenceDataObject::ConvertToMetaIds({ clsid }, metaData);
			if (targets.empty())
				continue;
			ibDataNode& reference = references.AddChild(0, 0);
			reference.SetValue(ibProtocol::ibRequest::ibListSettings::Type, ibString::Format(ibT("%llu"), (unsigned long long)clsid));
			std::vector<ibDataValue> ids;
			for (const ibAppMetaId& target : targets)
				ids.push_back(ibDataValue::Int(target));
			reference.AddField(ibProtocol::ibRequest::ibListSettings::Targets, ibDataValue::Array(ids));
			// …and its empty value, written as a value chosen is (WriteChosen): read as it reads here — in the studio
			// `CatalogRef.Goods.EmptyRef`, at run time nothing. The client has no name of its own for a reference. A family
			// (AnyRef) has no value of its own to write.
			if (metaData != nullptr && metaData->IsRegisterCtor(clsid)) {
				const ibValue empty = metaData->CreateObject(clsid);
				ibDataNode& value = reference.Child(ibProtocol::ibRequest::ibListSettings::Value);
				empty.Serialize(value);
				value.SetValue(ibProtocol::ibRequest::ibListSettings::Presentation, ibString(empty.GetString()));
			}
		}
	}
}

void ibWriteSettingsClasses(ibDataNode& classes, const std::vector<ibTypeDescription>& types, const ibMetaData* metaData)
{
	if (metaData == nullptr)
		return;
	std::set<ibClassId> seen;
	for (const ibTypeDescription& type : types) {
		for (const ibClassId& clsid : type.GetClsidList()) {
			if (!seen.insert(clsid).second)
				continue;
			const ibCtorAbstractType* const ctor = metaData->GetAvailableCtor(clsid);
			if (ctor == nullptr)
				continue;
			const ibMetaId place = static_cast<ibMetaId>(classes.Children().size() + 1);
			ibDataNode& entry = classes.AddChild(0, place);
			entry.SetValue(ibProtocol::ibSchema::ibProperties::Type, ibString::Format(ibT("%llu"), (unsigned long long)clsid));
			entry.SetValue(ibProtocol::ibSchema::ibProperties::Name, ctor->GetClassName());
			entry.SetValue(ibProtocol::ibSchema::ibProperties::Picture, ibBackendPicture::SendPicture(clsid));
		}
	}
}

void ibWriteSettingsParameterTypes(ibDataNode& into, const ibString& text, std::vector<ibTypeDescription>& types, const ibMetaData* metaData)
{
	for (const auto& [name, type] : ibQueryParameterTypesOfText(text, metaData)) {
		ibDataNode& row = into.AddChild(0, 0);
		row.SetValue(ibProtocol::ibView::ibComposer::Name, name);
		ibDataValue written;
		ibTypeDescriptionMemory::WriteNode(written, type);
		row.SetProperty(ibProtocol::ibView::ibComposer::Type, written);
		types.push_back(type);
	}
}

namespace {

// A field this tree can offer at all — the desktop's ibFieldIsOfferable: a tabular section binds no condition, a value
// kept WHOLE is one BLOB field SQL compares in no way, and a field the options of this base take away is not offered.
bool ibFieldIsOfferable(const ibSourceDataObject::ibSourceExplorer* col)
{
	return col != nullptr && !col->IsTableSection() && ibIsComparableType(col->GetTypeValueDesc())
		&& (col->GetColumn() == nullptr || col->GetColumn()->IsAvailable());
}

// THE FIELDS OF A REFERENCE'S TARGETS — the desktop's ExpandSourceFieldNode, answered here where the application is.
// ⭐⭐ ONE NAME, ONE FIELD — AND ALL THE NAMES THERE ARE: a field several targets share is one field, COMPOSITE, its type
// the union of what each declares; what is shown is the union of the names, in the order the targets declare them.
void WriteTargetFields(ibDataNode& expanded, ibDataNode& references, const std::vector<ibAppMetaId>& targetIds,
	const ibMetaData* metaData)
{
	// The reference is only what VENDS the fields, and nothing is read to make one (ibReferenceLoad::OnDemand). It is held
	// for as long as its explorer is walked below.
	struct ibTargetSource {
		ibValue                                     m_ref;
		const ibSourceDataObject::ibSourceExplorer* m_explorer = nullptr;
	};
	std::vector<ibTargetSource> targets;
	for (const ibAppMetaId& target : targetIds) {
		ibTargetSource one;
		one.m_ref = ibValueReferenceDataObject::Create(metaData, target);
		ibSourceDataObject* refObj = nullptr;
		if (!one.m_ref.ConvertToValue(refObj) || refObj == nullptr)
			continue;
		one.m_explorer = refObj->GetSourceExplorer();
		if (one.m_explorer != nullptr)
			targets.push_back(one);
	}

	// WHAT EACH NAME MAY BE, ACROSS THE TARGETS — gathered first, so a name is put up once and already knows its whole type.
	std::map<ibString, ibTypeDescription> united;
	for (const ibTargetSource& one : targets)
		for (unsigned int i = 0; i < one.m_explorer->GetHelperCount(); ++i) {
			const auto* col = one.m_explorer->GetHelper(i);
			if (!ibFieldIsOfferable(col))
				continue;
			ibTypeDescription& type = united[col->GetSourceName()];
			for (const ibClassId& clsid : col->GetTypeValueDesc().GetClsidList())
				if (!type.ContainType(clsid))
					type.AppendMetaType(clsid);
		}

	// …then put up in the order the targets declare them; a name already up is not put up again.
	std::set<ibString> shown;
	std::vector<ibTypeDescription> types;
	for (const ibTargetSource& one : targets)
		for (unsigned int i = 0; i < one.m_explorer->GetHelperCount(); ++i) {
			const auto* col = one.m_explorer->GetHelper(i);
			if (!ibFieldIsOfferable(col) || !shown.insert(col->GetSourceName()).second)
				continue;
			const ibTypeDescription& type = united[col->GetSourceName()];
			ibWriteSettingsField(expanded, col->GetSourceName(),
				col->GetSourceSynonym().IsEmpty() ? col->GetSourceName() : col->GetSourceSynonym(),
				col->GetSourceId(), type, true, col->GetSourcePicture(), metaData);
			types.push_back(type);
		}
	ibWriteSettingsReferences(references, types, metaData);
}

// AN ACT EXPAND ANSWERED — the fields of the targets it names, put into the question asked again.
void WriteExpanded(const ibDataNode& act, ibDataNode& request, const ibMetaData* metaData)
{
	std::vector<ibAppMetaId> targets;
	if (const auto listed = act.FindField(ibProtocol::ibRequest::ibListSettings::Targets)) {
		if (listed->Kind() == ibDataKind::Array)
			for (const ibDataValue& id : listed->AsArray())
				targets.push_back(id.AsInt());
	}
	WriteTargetFields(request.Child(ibProtocol::ibRequest::ibListSettings::Expanded),
		request.Child(ibProtocol::ibRequest::ibListSettings::References), targets, metaData);
}

// THE WINDOW'S QUESTION — what the door tells it, the setting it edits, and `error` — why the one it gave back was refused.
ibDataNode SettingsRequest(const ibDataNode& question, const ibSettingsDescription& shown, const ibString& error)
{
	ibDataNode request = question;
	ibSettingsDescriptionMemory::WriteNode(request.Child(ibProtocol::ibRequest::ibListSettings::Settings), shown);
	if (!error.IsEmpty())
		request.SetValue(ibProtocol::ibRequest::ibListSettings::Error, error);
	return request;
}

} // namespace

void ibWriteSettingsFields(ibDataNode& fields, ibDataNode& references, const ibValueModel* model, const ibMetaData* metaData)
{
	std::vector<ibTypeDescription> types;
	if (const ibValueDynamicList* list = dynamic_cast<const ibValueDynamicList*>(model)) {
		if (const ibSourceDataObject::ibSourceExplorer* explorer = list->GetSourceExplorer()) {
			for (unsigned int i = 0; i < explorer->GetHelperCount(); ++i) {
				const ibSourceDataObject::ibSourceExplorer* node = explorer->GetHelper(i);
				if (node == nullptr || node->IsTableSection())
					continue;
				ibWriteSettingsField(fields, node->GetSourceName(), node->GetSourceSynonym(),
					node->GetSourceId(), node->GetTypeValueDesc(),
					node->GetColumn() == nullptr || node->GetColumn()->IsAvailable(), node->GetSourcePicture(), metaData);
				types.push_back(node->GetTypeValueDesc());
			}
		}
	}
	else if (ibValueModel::ibValueModelColumnCollection* columns = model != nullptr ? model->GetColumnCollection() : nullptr) {
		for (unsigned int i = 0; i < columns->GetColumnCount(); ++i) {
			const auto* col = columns->GetColumnInfo(i);
			if (col == nullptr)
				continue;
			// …named by how it reads (its caption), as the reader's window speaks; the path stays its name.
			ibWriteSettingsField(fields, col->GetColumnName(), col->GetColumnCaption(), col->GetColumnId(),
				col->GetColumnTypeValue(), col->IsColumnAvailable(), ibPictureDescription(), metaData);
			types.push_back(col->GetColumnTypeValue());
		}
	}
	ibWriteSettingsReferences(references, types, metaData);
}

void ibWriteSettingsTargetFields(ibDataNode& expanded, ibDataNode& references, const std::vector<ibAppMetaId>& targets,
	const ibMetaData* metaData)
{
	WriteTargetFields(expanded, references, targets, metaData);
}

bool ibListSettingsChoice::HasQuickChoice() const
{
	return m_metaData != nullptr && ::HasQuickChoice(m_metaData->GetAvailableCtor(m_value.GetClassType()));
}

void ibListSettingsChoice::ChoiceProcessing(ibValue& selected)
{
	m_value = ibValueListOf(selected);   // several rows of a table — the list of them
	m_chosen = true;
	// …said to the window waiting: its question, the newest, said anew with the value in it.
	ibClientFrame* const frame = ibClientFrame::GetFrame();
	if (!m_detached && frame != nullptr && frame->HasPendingRequest()) {
		ibDataNode request = frame->PeekPendingRequest().request;
		WriteChosen(request);
		frame->ReplacePendingRequest(request);
	}
}

void ibListSettingsChoice::WriteChosen(ibDataNode& request) const
{
	if (!m_chosen)
		return;
	ibDataNode& chosen = request.Child(ibProtocol::ibRequest::ibListSettings::Chosen);
	chosen.SetValue(ibProtocol::ibRequest::ibListSettings::Choice, m_choice);
	ibDataNode& value = chosen.Child(ibProtocol::ibRequest::ibListSettings::Value);
	m_value.Serialize(value);
	value.SetValue(ibProtocol::ibRequest::ibListSettings::Presentation, ibString(m_value.GetString()));
}

void ibChooseSettingsValue(const ibDataNode& act, const ibMetaData* metaData, ibListSettingsChoice*& choosing)
{
	if (choosing != nullptr) {
		choosing->Detach();
		choosing->ControlDecrRef();
		choosing = nullptr;
	}
	if (metaData == nullptr)
		return;

	// The type the cell stands on, written as a field's. A cell of several types (or of a family) that holds none of them
	// has the type put to the user here, by the choice itself (ibTypeControlFactory::ChooseValue).
	ibTypeDescription type;
	if (const auto written = act.FindChild(ibProtocol::ibRequest::ibListSettings::Type))
		ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(std::make_shared<ibDataNode>(*written)), type);

	// The value in the cell — the server's own node, given back; one held says its type: another of it is chosen. None,
	// or one the application cannot read: the empty one of the type the cell stands on; a cell of several stays empty.
	ibValue value;
	if (const auto written = act.FindChild(ibProtocol::ibRequest::ibListSettings::Value)) {
		try {
			value = ibDeserializeValue(*written, metaData);
		}
		catch (const ibCoreException&) {
		}
	}
	if (value.GetType() != ibValueTypes::TYPE_EMPTY)
		type = ibTypeDescription(value.GetClassType());
	if (type.GetClsidCount() == 0)
		return;

	const ibClassId clsid = type.GetFirstClsid();
	if (type.GetClsidCount() == 1 && value.GetClassType() != clsid && metaData->IsRegisterCtor(clsid))
		value = metaData->CreateObject(clsid);

	choosing = new ibListSettingsChoice(metaData, type, value, act.GetValue<std::int32_t>(ibProtocol::ibRequest::ibListSettings::Choice));
	choosing->ControlIncrRef();
	ibTypeControlFactory::ChooseValue(choosing);
}

ibSettingsAnswer ibRequestSettings(const ibDataNode& question, ibSettingsDescription& edited, const ibMetaData* metaData)
{
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		return ibSettingsAnswer::Cancelled;

	// A setting refused is asked again AS IT WAS GIVEN, with why — the person's edits stay in the window.
	ibSettingsDescription shown = edited;
	ibString error;
	ibDataNode request = SettingsRequest(question, shown, error);

	// The cell a value is being chosen for — held while the window is up, let go with it.
	ibListSettingsChoosing choosing;

	for (;;) {
		ibDataNode response;
		if (!frame->Request(request, response))
			return ibSettingsAnswer::Cancelled;
		ibSettingsAnswer answer = ibSettingsAnswer::Accepted;

		// ON THE WAY — a reference field opened: the fields of its targets, and the window asked again with them; a cell's
		// value to choose: chosen, and the window asked again — with it, when the choice was made at once.
		if (response.Has(ibProtocol::ibRequest::ibListSettings::Act)) {
			const ibProtocol::ibRequest::ibListSettings::ibAct act = static_cast<ibProtocol::ibRequest::ibListSettings::ibAct>(response.GetValue<std::int32_t>(ibProtocol::ibRequest::ibListSettings::Act));
			if (act == ibProtocol::ibRequest::ibListSettings::ibAct::Load)
				return ibSettingsAnswer::Load;
			request = SettingsRequest(question, shown, error);
			if (act == ibProtocol::ibRequest::ibListSettings::ibAct::Save)
				answer = ibSettingsAnswer::Save;
			else if (act == ibProtocol::ibRequest::ibListSettings::ibAct::Expand)
				WriteExpanded(response, request, metaData);
			else if (act == ibProtocol::ibRequest::ibListSettings::ibAct::Choose) {
				ibChooseSettingsValue(response, metaData, choosing.m_choice);
				if (choosing.m_choice != nullptr)
					choosing.m_choice->WriteChosen(request);
			}
			if (answer != ibSettingsAnswer::Save)
				continue;
		}

		const auto settings = response.FindChild(ibProtocol::ibRequest::ibListSettings::Settings);
		if (!settings)
			return ibSettingsAnswer::Cancelled;   // …and Cancel leaves the composer exactly as it was: the copy is dropped

		// What the window gave back — its values stay packed, restored by whoever runs them (backend_composition.h) — and
		// refused as the desktop's window refuses it: said, and the window stays open.
		ibSettingsDescription given;
		try {
			ibSettingsDescriptionMemory::ReadNode(*settings, given);
			ibValidateSettings(given);
		}
		catch (const ibCoreException& err) {
			shown = given;
			error = err.GetErrorDescription();
			request = SettingsRequest(question, shown, error);
			continue;
		}
		edited = given;
		return answer;
	}
}

bool ibShowFieldSelector(ibControlFrame* ownerValue, const ibTabularDataObject* table, const ibMetaData* metaData)
{
	ibValue current;
	if (ownerValue == nullptr || !ownerValue->GetControlValue(current))
		return false;
	ibValueCompositionField* held = nullptr;
	const ibValueModelSettings* const settings = dynamic_cast<const ibValueModelSettings*>(table);
	if (!current.ConvertToValue(held) || held == nullptr || settings == nullptr)
		return false;

	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		return false;

	ibDataNode question;
	question.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::FieldChoice));
	question.SetValue(ibProtocol::ibRequest::ibFieldChoice::Path, held->GetPath());
	ibWriteSettingsFields(question.Child(ibProtocol::ibRequest::ibFieldChoice::Fields),
		question.Child(ibProtocol::ibRequest::ibFieldChoice::References), settings->GetOwnerModel(), metaData);

	ibDataNode request = question;
	for (;;) {
		ibDataNode response;
		if (!frame->Request(request, response))
			return true;
		// ON THE WAY — a reference opened: the fields of its targets, and the picker asked again with them.
		if (response.Has(ibProtocol::ibRequest::ibListSettings::Act)) {
			request = question;
			WriteExpanded(response, request, metaData);
			continue;
		}
		const auto chosen = response.FindChild(ibProtocol::ibRequest::ibFieldChoice::Value);
		if (!chosen)
			return true;   // closed
		ibValue value;
		try {
			value = ibDeserializeValue(*chosen, metaData);
		}
		catch (const ibCoreException& err) {
			// A field the application cannot read is no choice: the cell keeps what it held.
			ibJournalWarning(ibT("settings"), ibT("the field chosen was not read: %s"), err.GetErrorDescription());
			return true;
		}
		ownerValue->ChoiceProcessing(value);
		return true;
	}
}
