////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : base control
////////////////////////////////////////////////////////////////////////////

#include "control.h"
#include "form.h"
#include "frmserver/visualView/visualHost.h"   // ibFormVisualDocument — the test form's document runs no command
#include "backend/compiler/procUnit.h"
#include "frmserver/frmserver_exception.h"   // ibFrmServerException — what the property's owner refused
#include "core/serialize/dataBuilder.h"   // ibDataNode / ibDataBuilder / ibBinaryProvider
#include "backend/metaCollection/metaFormObject.h"   // ibValueMetaObjectFormBase — IsCopyMode / IsPasteMode mark


#include "core/description/choiceLinkDescription.h"
#include "backend/choiceHolder.h"   // ibChoiceHolder — where a control's links are read: none by default

const ibChoiceTypeLinkDescription& ibControlFrame::GetTypeLink() const
{
	static const ibChoiceTypeLinkDescription s_none;
	return s_none;
}

const ibChoiceParameterLinksDescription& ibControlFrame::GetChoiceParameterLinks() const
{
	static const ibChoiceParameterLinksDescription s_none;
	return s_none;
}

const ibChoiceParametersDescription& ibControlFrame::GetChoiceParameters() const
{
	static const ibChoiceParametersDescription s_none;
	return s_none;
}

ibChoiceHolder ibControlFrame::GetChoiceHolder() const
{
	return ibChoiceHolder();
}

//*************************************************************************
//*                          ValueControl		                          *
//*************************************************************************

ibValueFrame::ibValueFrame() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE),
m_controlId(), m_controlGuid(ibGuid::newGuid()),
m_valEventContainer(new ibValueEventContainer(this))
{
	m_members.Bind(this, &ibValueFrame::FillFrameProperties);
	m_members.Bind(this, &ibValueFrame::FillFrameEvents);
	m_members.Bind(this, &ibValueFrame::FillFrameLayers);
}

ibValueFrame::~ibValueFrame()
{
}

ibString ibValueFrame::GetClassName() const
{
	const ibClassId& clsid = GetClassType();
	if (clsid == 0)
		return _("Class not registered");

	const ibCtorAbstractType* typeCtor = ibValue::GetAvailableCtor(clsid);
	if (typeCtor != nullptr)
		return typeCtor->GetClassName();
	return _("Class not registered");
}

ibString ibValueFrame::GetObjectTypeName() const
{
	const ibCtorControlTypeBase* typeCtor =
		static_cast<const ibCtorControlTypeBase*>(ibValue::GetAvailableCtor(typeid(*this)));

	if (typeCtor != nullptr)
		return typeCtor->GetTypeControlName();
	return _("Class not registered");
}

bool ibValueFrame::IsPlaceableControl(const ibClassId& clsid)
{
	const ibCtorControlTypeBase* const ctor = dynamic_cast<const ibCtorControlTypeBase*>(ibValue::GetAvailableCtor(clsid));
	return ctor != nullptr && !ctor->IsControlSystem();
}

bool ibValueFrame::IsEditable() const
{
	const ibValueForm* handler = GetOwnerForm();
	if (handler != nullptr)
		return handler->IsEditable();
	return false;
}

bool ibValueFrame::IsReadOnly() const
{
	// A control is read-only when its form is in view-only mode. The form is the root frame, so every control
	// reaches it through GetOwnerForm(); the form's own case resolves to IsViewOnly() through this same path
	// (GetOwnerForm returns the form itself). Each control reads this at build time to render read-only.
	const ibValueForm* handler = GetOwnerForm();
	return handler != nullptr && handler->IsViewOnly();
}

// The source view — the form, itself one; a view that is a source of its own (a table) answers itself.
ibSourceDataObject* ibValueFrame::GetSourceView() const
{
	return GetOwnerForm();
}

// The control is serialized as a node tree (header + per-type WriteData), rendered to
// the form buffer by the binary provider — the same path metaobjects use.
bool ibValueFrame::LoadControl(const ibValueMetaObjectFormBase* metaForm, ibReaderMemory& dataReader)
{
	ibDataBuilder builder;
	if (!builder.Load(ibBinaryProvider(), dataReader))
		return false;
	// Route by the blob's OWN format tag (SELF-DESCRIBING), not a transient paste mark: a copy blob — a pasted form,
	// possibly saved to disk and reloaded long after the paste mark cleared — re-homes its source hops (guid→id) onto
	// the pasted objects; a raw blob (incl. every OLD application, no tag) loads plainly. No copy→raw normalization anywhere.
	if (builder.Root().GetValue<bool>(ibT("PasteFormat")))
		return PasteNode(builder.Root());
	return LoadNode(builder.Root());
}

bool ibValueFrame::SaveControl(const ibValueMetaObjectFormBase* metaForm, ibWriterMemory& dataWritter) const
{
	ibDataBuilder builder;
	// While the form's metaobject is marked for copy (ibControlCopyGuard) the clipboard blob rides guids — route to
	// the copy cascade; otherwise the plain raw save.
	const bool copy = (metaForm != nullptr && metaForm->IsCopyMode());
	const bool ok = copy ? CopyNode(builder.Root()) : SaveNode(builder.Root());
	if (!ok)
		return false;
	// SELF-DESCRIBING tag: a copy blob stamps its root so LoadControl re-homes it (PasteNode) by CONTENT, independent of
	// any live paste mark. Absent on a raw save (and on every old application) → back-compat load as raw. A pasted form keeps
	// its copy blob on disk and re-homes on each load; editing+saving it writes raw (no tag) — self-healing.
	if (copy)
		builder.Root().SetValue(ibT("PasteFormat"), true);
	return builder.Save(ibBinaryProvider(), dataWritter);
}

// control header (id / name / expanded as fields) + per-type Read/WriteData, then the
// sub-controls recurse as node CHILDREN — so a control's node IS its whole subtree and
// the form is one transparent node tree (the provider frames each child in kChildBlock).
bool ibValueFrame::LoadNode(const ibDataNode& node)
{
	m_controlId = node.GetValue<ibFormId>(ibProtocol::ibForm::ControlId);
	SetControlName(node.GetValue<ibString>(ibProtocol::ibForm::Name));
	m_expanded = node.GetValue<bool>(ibProtocol::ibForm::Expanded);
	if (!ReadData(node))
		return false;

	// Re-create each sub-control through the owning form's factory (NewObject attaches it
	// to this parent and stamps the owner form), then recurse into its own subtree.
	ibValueForm* ownerForm = GetOwnerForm();
	if (ownerForm != nullptr) {
		for (const ibDataNode& childNode : node.Children()) {
			ibValueFrame* child = ownerForm->NewObject(childNode.GetClsid(), this, false);
			// 🛑 A CONTROL THAT WAS SAVED AND DOES NOT COME BACK IS SAID OUT LOUD. The form still
			// opens — the rest of it is intact, and losing the whole form over one control is the
			// worse trade — but "the table is simply not there" must never again be the only
			// symptom (Max, 2026-08-20). NewObject has already reported WHY when it had a reason;
			// this names WHAT and WHERE, which the reason alone does not carry.
			if (child == nullptr) {
				ibJournalError(ibT("ui.form"), _("Control '%s' of '%s' could not be restored (class id %lld)"),
					childNode.GetValue<ibString>(ibProtocol::ibForm::Name), GetControlName(), (long long)childNode.GetClsid());
				continue;
			}
			if (!child->LoadNode(childNode))
				return false;
		}
	}
	return true;
}

bool ibValueFrame::SaveNode(ibDataNode& node) const
{
	node.SetValue(ibProtocol::ibForm::ControlId, m_controlId);
	node.SetValue(ibProtocol::ibForm::Name,      GetControlName());
	node.SetValue(ibProtocol::ibForm::Expanded,  m_expanded);
	if (!WriteData(node))
		return false;

	// clsid = control type, metaId = control id — the load side recreates by clsid.
	for (unsigned int idx = 0; idx < GetChildCount(); idx++) {
		ibValueFrame* child = GetChild(idx);
		if (child == nullptr)
			continue;
		ibDataNode& childNode = node.AddChild(child->GetClassType(), child->GetControlId());
		if (!child->SaveNode(childNode))
			return false;
	}
	return true;
}

bool ibValueFrame::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	if ((event != ibProtocol::ibEvent::ibKind::Command && event != ibProtocol::ibEvent::ibKind::Search) || !HasCommandBar())
		return false;
	// The studio's test form previews the form, it does not run it — a command pressed there is not executed (the
	// desktop's ibValueToolbar::OnTool, and its command bar's tool in the studio).
	const ibFormVisualDocument* const visualDoc = GetVisualDocument();
	if (visualDoc != nullptr && visualDoc->IsVisualDemonstrationDoc())
		return true;
	if (event == ibProtocol::ibEvent::ibKind::Search) {
		GetCommandBar()->Search(args.GetValue<ibString>(ibProtocol::ibEvent::Text));
		return true;
	}
	// The entry's own id, wherever it stands — on the bar or in a submenu at any depth.
	GetCommandBar()->ExecuteCommand(args.GetValue<std::int32_t>(ibProtocol::ibEvent::Id), GetOwnerForm());
	return true;
}

bool ibValueFrame::Press(const ibString& command)
{
	ibValueForm* const form = GetOwnerForm();
	if (form == nullptr)
		return false;
	ibDataNode args;
	if (command.IsEmpty())
		return form->DispatchEvent(EnsureControlId(), ibProtocol::ibEvent::ibKind::Press, args);
	if (!HasCommandBar())
		return false;
	// The entry as the bar stands now, in a menu of it at any depth: by its name. What is written on it is another word in every
	// language.
	const ibStandardCommandSet actions = GetStandardCommands(GetTypeForm());
	ibString offered;
	const std::function<const ibCommandEntry*(const std::vector<ibCommandEntry>&)> find =
		[&](const std::vector<ibCommandEntry>& entries) -> const ibCommandEntry* {
			for (const ibCommandEntry& entry : entries) {
				if (entry.id == ibNOT_FOUND)
					continue;
				const ibString name = entry.item != nullptr ? entry.item->GetName() : actions.GetNameById(entry.id);
				if (command.IsSameAs(name, false))
					return &entry;
				if (!name.IsEmpty())
					offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << name;
				if (const ibCommandEntry* const within = find(entry.members))
					return within;
			}
			return nullptr;
		};
	const ibCommandEntry* const entry = find(GetCommandBar()->BuildCommands());
	if (entry == nullptr)
		ibFrmServerException::Error(_("The command bar has no command '%s' - it has %s"), command, offered);
	if (!entry->enabled)
		return false;
	args.SetValue(ibProtocol::ibEvent::Id, entry->id);
	return form->DispatchEvent(EnsureControlId(), ibProtocol::ibEvent::ibKind::Command, args);
}

// COPY / PASTE node — the control's OWN copy-paste serialization (routed to from SaveControl / LoadControl while the
// form's metaobject is marked). It mirrors SaveNode / LoadNode but drives every property AND event through the
// Copy / PasteNodeValue pair: default == Write / ReadNodeValue, so a plain control round-trips unchanged, while a
// source property rides its hops on guids and re-homes them onto the pasted object. Children recurse the same pair.
bool ibValueFrame::CopyNode(ibDataNode& node) const
{
	node.SetValue(ibProtocol::ibForm::ControlId, m_controlId);
	node.SetValue(ibProtocol::ibForm::Name,      GetControlName());
	node.SetValue(ibProtocol::ibForm::Expanded,  m_expanded);

	if (!CopyProperty(node))
		return false;

	if (!CopyData(node))
		return false;

	for (unsigned int idx = 0; idx < GetChildCount(); idx++) {
		ibValueFrame* child = GetChild(idx);
		if (child == nullptr)
			continue;
		ibDataNode& childNode = node.AddChild(child->GetClassType(), child->GetControlId());
		if (!child->CopyNode(childNode))
			return false;
	}
	return true;
}

bool ibValueFrame::PasteNode(const ibDataNode& node)
{
	m_controlId = node.GetValue<ibFormId>(ibProtocol::ibForm::ControlId);
	SetControlName(node.GetValue<ibString>(ibProtocol::ibForm::Name));
	m_expanded = node.GetValue<bool>(ibProtocol::ibForm::Expanded);

	if (!PasteProperty(node))
		return false;

	if (!PasteData(node))
		return false;

	ibValueForm* ownerForm = GetOwnerForm();
	if (ownerForm != nullptr) {
		for (const ibDataNode& childNode : node.Children()) {
			ibValueFrame* child = ownerForm->NewObject(childNode.GetClsid(), this, false);
			// Same rule on the paste road — a control silently missing from what was pasted reads
			// as "the clipboard lost it", which is the one thing the user cannot investigate.
			if (child == nullptr) {
				ibJournalError(ibT("ui.form"), _("Control '%s' of '%s' could not be pasted (class id %lld)"),
					childNode.GetValue<ibString>(ibProtocol::ibForm::Name), GetControlName(), (long long)childNode.GetClsid());
				continue;
			}
			if (!child->PasteNode(childNode))
				return false;
		}
	}
	return true;
}

//*******************************************************************

bool ibValueFrame::Init()
{
	// always false
	return false;
}

bool ibValueFrame::Init(ibValue** paParams, const long lSizeArray)
{
	// THREE params are read below (form, parent, generateId) — the gate said 2, so a
	// two-argument caller walked off the end of paParams on the generateId read. The
	// only live caller (ibValueForm::NewObject) always passes 3, which is why this
	// never fired; it is still an out-of-bounds read waiting for a second caller.
	if (lSizeArray < 3)
		return false;
	ibValueForm* ownerForm = nullptr;
	ibValueFrame* controlParent = nullptr;
	if (paParams[0]->ConvertToValue(ownerForm) &&
		paParams[1]->ConvertToValue(controlParent)) {
		if (controlParent != nullptr) {
			controlParent->AddChild(this);
			SetParent(controlParent);
		}
		SetOwnerForm(ownerForm);
		ownerForm->ResolveNameConflict(this);
		if (paParams[2]->GetBoolean()) {
			GenerateNewId();
		}
		return true;
	}
	return false;
}

//*******************************************************************

bool ibValueFrame::ChangeChildPosition(ibValueFrame* obj, unsigned int pos)
{
	OnChangeChildPosition(obj, pos);
	return ibPropertyObjectHelper::ChangeChildPosition(obj, pos);
}

std::shared_ptr<ibProcUnit> ibValueFrame::GetFormProcUnit() const
{
	const ibValueForm* valueForm =
		GetOwnerForm();

	if (valueForm == nullptr) 
		return nullptr;

	return valueForm->GetProcUnit();
}

//*******************************************************************

#include "backend/metaData.h"
#include "backend/objCtor.h"

// A primitive but a string edits itself, an enumeration offers its finite registered members, a metadata type answers
// through its metaobject; anything else has no short list to offer. Declared in frame.h.
bool HasQuickChoice(const ibCtorAbstractType* typeCtor)
{
	if (typeCtor == nullptr)
		return false;

	switch (typeCtor->GetObjectTypeCtor()) {
	case ibCtorObjectType::ibCtorObjectType_object_primitive:
		// …EXCEPT A STRING: what it holds is what was typed, so there is nothing short to offer. Asked, it offered the one
		// value it found — its own empty text — and Select on a string column dropped a list of one blank line (2026-12-07,
		// a value tree's String column on a document form).
		return ibValue::GetVTById(typeCtor->GetClassType()) != ibValueTypes::TYPE_STRING;
	case ibCtorObjectType::ibCtorObjectType_object_enum:
		return true;
	case ibCtorObjectType::ibCtorObjectType_object_meta_value: {
		const ibCtorMetaValueType* metaCtor = dynamic_cast<const ibCtorMetaValueType*>(typeCtor);
		const ibValueMetaObjectRecordDataRef* metaObject = metaCtor != nullptr
			? dynamic_cast<const ibValueMetaObjectRecordDataRef*>(metaCtor->GetMetaObject()) : nullptr;
		return metaObject != nullptr && metaObject->HasQuickChoice();
	}
	default:
		return false;
	}
}

bool ibValueFrame::HasQuickChoice() const {
	const ibMetaData* metaData = GetMetaData();
	if (metaData == nullptr)
		return false;
	ibValue selValue; GetControlValue(selValue);
	// ASK THE TYPE — one question, one answer, and it lives on the ctor (ibCtorAbstractType::
	// HasQuickChoice). This used to be a hand-written walk over the ctor KINDS, and the same walk was
	// written a second time in the filter dialog; the two disagreed about enumerations, so one and the
	// same account type dropped its member list in a filter and refused to on a form.
	const ibCtorAbstractType* so = metaData->GetAvailableCtor(selValue.GetClassType());
	return ::HasQuickChoice(so);
}

//*******************************************************************

ibBackendValueForm* ibValueFrame::GetBackendForm() const
{
	return GetOwnerForm();
}

//*******************************************************************

ibFormVisualDocument* ibValueFrame::GetVisualDocument() const
{
	ibValueForm* const valueForm = GetOwnerForm();
	if (valueForm == nullptr)
		return nullptr;
	return valueForm->GetVisualDocument();
}

#include "backend/metaCollection/partial/commonObject.h"

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

#include "backend/propertyManager/propertyMembers.h"

void ibValueFrame::FillFrameProperties(ibMemberTable& helper) const
{
	ibAppendPropertyMembers(helper, *this, true);
}

void ibValueFrame::FillFrameEvents(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Events"), true, false, 0);
}

// ⭐ ITS COMMAND BAR, A VALUE OF ITS OWN (#804) — the form's and a table's: its entries are its members by their names, one
// namespace on the bar as they are named there (ibValueCommandBar), so `CommandBar.Print.Visible = false` and a table's
// `Controls.Rows.CommandBar.Print.Enabled = false` name the entries the studio's tree shows. Its entries are not
// controls: a name on a bar is free beside the form's controls and beside another bar's entries.
void ibValueFrame::FillFrameLayers(ibMemberTable& helper) const
{
	if (m_commandBar != nullptr)
		helper.AppendProp(ibT("CommandBar"), true, false, 0);
}

bool ibValueFrame::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	// The member's property — the control's own or an attached child's (its sizer item, a field's view), in the walk
	// GetProperty(idx) takes. The member number is NOT the property index: the index it stored lives in the member's
	// DATA. Reading it back is what GetPropVal does; writing must do the same or it lands on a different property.
	const long idx = m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameProperties);
	ibProperty* const property = idx != ibNOT_FOUND ? GetProperty(idx) : nullptr;

	// ⭐ THROUGH THE ONE DOOR (ibPropertyGate), as the inspector and MCP write it: the script's value read as the property
	// reads one (SetDataValue), and what it read placed — its owner asked first (the control, or the object attached to it,
	// and the control after it), set, told. What the owner refuses is refused to the script, said (2026-11-23: a script's
	// write asked no veto, and a field took a view its type does not allow).
	if (property != nullptr) {
		ibString refusal;
		if (!ibPropertyGate::SetDataValue(nullptr, property, varPropVal, &refusal))
			ibFrmServerException::Error(ibT("%s"), refusal);
	}

	// Nothing is poked: the next frame the form writes reads the property as it now is, and the client
	// receives the difference.
	return GetOwnerForm() != nullptr;
}

bool ibValueFrame::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameEvents) != ibNOT_FOUND) {
		pvarPropVal = m_valEventContainer;
		return true;
	}
	if (m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameLayers) != ibNOT_FOUND) {
		pvarPropVal = m_commandBar;
		return true;
	}
	const long idx = m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameProperties);
	ibProperty* const property = idx != ibNOT_FOUND ? GetProperty(idx) : nullptr;
	return property != nullptr && property->GetDataValue(pvarPropVal);
}