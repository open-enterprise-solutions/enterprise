////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : frame control
////////////////////////////////////////////////////////////////////////////

#include "form.h"
#include "formAttribute.h"
#include "frmserver/visualView/visualHost.h"   // ibFormVisualEditView — the host an event's form is held by
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)
#include "backend/metaCollection/partial/commonObject.h"

#include <cmath>       // std::ceil — an idle interval's fraction of a second
#include <algorithm>   // std::max — a saved numbering goes on above what the ctor gave out

//****************************************************************************
//*                              Frame                                       *
//****************************************************************************

ibValueForm::ibValueForm(const ibFormRequest& request, const ibValueMetaObjectFormBase* creator, ibControlFrame* ownerControl,
	ibSourceDataObject* srcObject) : ibValueModuleDataObject(nullptr),
	m_formType(defaultFormType), m_formModified(false),
	m_closeOnChoice(true), m_closeOnOwnerClose(true),
	m_metaFormObject(nullptr), m_controlOwner(nullptr), m_request(request),
	m_formCollectionControl(new ibValueFormCollectionControl(this)),
	m_formCollectionAttribute(new ibValueFormCollectionAttribute(this)),
	m_formCollectionCommand(new ibValueFormCollectionCommand(this))
{
	// Frame surface (properties + Events) comes from ibValueFrame::FillFrameProperties / FillFrameEvents,
	// bound by the base ctor, then the module's names (ibValueModuleDataObject). The form ADDS
	// its own members after them (FillFormMembers) and its attributes. Its controls are not among them: a control is
	// reached through Controls alone (Max, 2026-12-01).
	m_members.Bind(this, &ibValueForm::FillFormMembers);
	m_members.Bind(this, &ibValueForm::FillFormAttributes);

	// This control carries a command bar — the frame owns its STORE and points it
	// back at itself; the visual host reads it to render the toolbar separately.
	m_commandBar = new ibValueCommandBar();
	m_commandBar->SetOwner(this);

	//init default params
	ibValueForm::InitializeForm(creator, ownerControl, srcObject, request.m_formGuid);

	//set default params
	m_controlId = ibFormId(0, defaultFormId);
}

ibValueForm::~ibValueForm()
{
	// Child controls are released by the ibPropertyObjectHelper base cascade (and the
	// m_formCollectionControl member). Control teardown no longer touches form state —
	// SetOwnerForm just clears m_formOwner now (no m_listControl set to erase from), so
	// the post-member-destruction order is safe; no explicit teardown needed here.

	if (m_controlOwner != nullptr) m_controlOwner->ControlDecrRef();
	// The source's ref is released by the MAIN attribute wrapper's dtor (SourceDecrRef), not here.
	// sys_lock release intentionally tied to source LIFETIME, not form
	// lifetime — m_lockHandle on the source RAII-DELETEs the row
	// when the source's last ref drops (form's DecrRef above is one
	// such ref; scripts holding the value contribute others). While
	// any holder is alive the source is still "in use" by someone, so
	// keeping the lock matches user-visible semantics. See
	// docs/private/record-locks.md Phase B.3.
}

void ibValueForm::DoInvalidateNames() const
{
	if (m_formCollectionControl != nullptr)
		m_formCollectionControl->InvalidateNames();
	if (m_formCollectionAttribute != nullptr)
		m_formCollectionAttribute->InvalidateNames();
	if (m_formCollectionCommand != nullptr)
		m_formCollectionCommand->InvalidateNames();
}

// What the client was offered: the control's own State, and every control it stands inside — a disabled group or a hidden
// page takes what it holds with it.
static bool IsFocusable(const ibValueFrame* control)
{
	for (const ibValueFrame* node = control; node != nullptr; node = node->GetParent()) {
		if (!node->IsVisible() || !node->IsEnabled())
			return false;
	}
	return true;
}

bool ibValueForm::DispatchEvent(const ibFormId& controlId, ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibValueFrame* const control = controlId == GetControlId() ? this : FindControlById(controlId);
	if (control == nullptr)
		return false;

	// The host holding the form for the client — a form not open there takes no events.
	ibFormVisualDocument* const document = GetVisualDocument();
	ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr;
	if (host == nullptr)
		return false;

	if (!IsFocusable(control))
		return false;

	// Picked out — the client's click on it, as the window host's was.
	if (event == ibProtocol::ibEvent::ibKind::Focus) {
		m_activeControl = control;
		host->SelectControl(control);
		// …and a composite the form lies in (the start page) learns which of its children has the focus.
		if (ibDocument* const parent = document->GetDocParent())
			parent->SetActiveChild(document);
		return true;
	}
	// What happened to it is what it shows now — the cursor it carries, the editor it opened.
	host->UpdateControl(control);
	return control->OnClientEvent(event, args);
}

void ibValueForm::SetActiveControl(ibValueFrame* control)
{
	if (!IsFocusable(control))
		ibBackendRuntimeException::Error(_("'%s' cannot be made current: it, or what it stands in, is hidden or disabled"), control->GetControlName());

	// None while the form is on its way to be shown: its opening code says where it begins.
	ibFormVisualDocument* const document = GetVisualDocument();
	ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr;
	// Everything it stands in is picked out with it: what has to come up for that - a page - brings itself up.
	for (ibValueFrame* node = control; node != nullptr; node = node->GetParent())
		node->OnSelected(host);

	m_activeControl = control;
	m_shownControl = control->GetControlId();
	++m_activeVersion;
	if (host != nullptr)
		host->UpdateControl(this);   // its State says it
}

void ibValueForm::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	// The lock is asked about again on the same pulse — the holder may have let go, or changed. The lock alone: an
	// update of the form has its tables read their rows again (UpdateForm), which no frame drawn means.
	RefreshLockBadge();

	state.SetValue(ibProtocol::ibForm::ibState::Title, GetControlTitle());
	state.SetValue(ibProtocol::ibForm::ibState::Enabled, IsEnabled());
	state.SetValue(ibProtocol::ibForm::ibState::ViewOnly, IsViewOnly());
	state.SetValue(ibProtocol::ibForm::ibState::Modified, IsModified());
	if (!m_lockBadgeHolder.IsEmpty())
		state.SetValue(ibProtocol::ibForm::ibState::LockedBy, m_lockBadgeHolder);
	if (m_activeVersion != 0) {
		state.SetValue(ibProtocol::ibForm::ibState::ActiveControl, m_shownControl);
		state.SetValue(ibProtocol::ibForm::ibState::ActiveVersion, m_activeVersion);
	}
	if (HasCommandBar())
		GetCommandBar()->Update(state.Child(ibProtocol::ibForm::ibCommandBar::CommandBar), host);
}

//**********************************************************************************
//*                                   Data		                                   *
//**********************************************************************************

bool ibValueForm::ReadData(const ibDataNode& node)
{
	m_propertyTitle->SetNodeValue(node.GetProperty(m_propertyTitle->GetName()));
	m_propertyOrient->SetNodeValue(node.GetProperty(m_propertyOrient->GetName()));
	m_propertyFG->SetNodeValue(node.GetProperty(m_propertyFG->GetName()));
	m_propertyBG->SetNodeValue(node.GetProperty(m_propertyBG->GetName()));
	m_propertyEnabled->SetNodeValue(node.GetProperty(m_propertyEnabled->GetName()));

	// The numbering goes on where it was saved — and never below what the ctor has given out already (an object form's
	// main attribute), before anything read here asks it for one.
	m_nextId = std::max<ibMetaId>(m_nextId, node.GetValue<std::int32_t>(ibProtocol::ibForm::NextId));
	if (!ReadAttributes(node))
		return false;
	ReadFormCommands(node);
	// Its command bar — the "Layers" block a composite control keeps it in (ibValueWindowComposite::ReadData); a form
	// saved without it keeps the bar it is made with.
	if (ibValueCommandBar* bar = GetCommandBar()) {
		if (auto layers = node.FindChild(ibProtocol::ibForm::ibCommandBar::Layers)) {
			if (auto barNode = layers->FindChild(ibProtocol::ibForm::ibCommandBar::CommandBar))
				bar->ReadData(*barNode);
		}
	}
	return ibValueFrame::ReadData(node);
}

bool ibValueForm::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyTitle->GetName(), m_propertyTitle->GetNodeValue());
	node.SetProperty(m_propertyOrient->GetName(), m_propertyOrient->GetNodeValue());

	node.SetProperty(m_propertyFG->GetName(), m_propertyFG->GetNodeValue());
	node.SetProperty(m_propertyBG->GetName(), m_propertyBG->GetNodeValue());
	node.SetProperty(m_propertyEnabled->GetName(), m_propertyEnabled->GetNodeValue());

	node.SetValue(ibProtocol::ibForm::NextId, (std::int32_t)m_nextId);
	// An incomplete attribute refuses the write — after the form is written whole (WriteAttributes).
	const bool attributes = WriteAttributes(node);
	WriteFormCommands(node);
	// …and its command bar, as a composite control writes its own (ibValueWindowComposite::WriteData): a command put on
	// it was lost with the next drawing of the form (2026-10-15).
	if (ibValueCommandBar* bar = GetCommandBar())
		bar->WriteData(node.Child(ibProtocol::ibForm::ibCommandBar::Layers).Child(ibProtocol::ibForm::ibCommandBar::CommandBar));
	return ibValueFrame::WriteData(node) && attributes;
}

// Copy/paste carries ONLY the attribute store — the form's own properties (Title/Orient/…)
// already ride the generic property walk in Copy/PasteNode, so re-emitting them here (as
// WriteData does) would double-write. Attributes are the one form-level datum that walk skips —
// with the numbering they and the elements were given (a pasted form's elements keep their ids).
bool ibValueForm::CopyData(ibDataNode& node) const
{
	node.SetValue(ibProtocol::ibForm::NextId, (std::int32_t)m_nextId);
	WriteAttributes(node);
	return WriteFormCommands(node);
}

bool ibValueForm::PasteData(const ibDataNode& node)
{
	m_nextId = std::max<ibMetaId>(m_nextId, node.GetValue<std::int32_t>(ibProtocol::ibForm::NextId));
	ReadAttributes(node);
	return ReadFormCommands(node);
}


//**********************************************************************************
//*                                   Other                                        *
//**********************************************************************************

ibSourceDataObject* ibValueForm::GetSourceObject() const
{
	// Prefer the source held by the MAIN attribute (the owner). The source
	// object passed on open was assigned into it (InitializeForm); controls and
	// their dot-walk read it from here. Fall back to the legacy field when no
	// main attribute holds a source (sourceless / studio / not yet assigned).
	if (ibFormAttributeValue* mainAttr = GetMainAttribute()) {
		return mainAttr->GetValueAsSource();
	}

	return nullptr;
}

const ibMetaData* ibValueForm::GetMetaData() const
{
	// The form metaobject (creator) is the SKELETON — its application is authoritative, so consult it FIRST. The
	// SOURCE object provides the metadata ONLY as a fallback, when the form has NO metaobject (a dynamically-
	// built form with no skeleton). Order matters: asking the SOURCE first recursed — a form-local dynamic-list
	// source resolves its OWN metadata back THROUGH this form (attach-owner holder → attribute → owner form →
	// here), so source-first looped GetMetaData → GetSourceMetaData → … → stack overflow. Metaobject-first
	// short-circuits that for every form that has a creator (which is all metadata-defined forms).
	if (m_metaFormObject != nullptr)
		return m_metaFormObject->GetMetaData();

	const ibSourceDataObject* sourceObject = GetSourceObject();
	return sourceObject != nullptr ? sourceObject->GetSourceMetaData() : nullptr;
}

ibFormType ibValueForm::GetTypeForm() const
{
	return m_metaFormObject != nullptr ?
		m_metaFormObject->GetTypeForm() :
		m_formType;
}

bool ibValueForm::IsEditable() const
{
	const ibSourceDataObject* sourceObject = GetSourceObject();

	if (sourceObject != nullptr) {
		const ibValueMetaObject* metaObject = sourceObject->GetSourceMetaObject();
		if (metaObject != nullptr)
			return metaObject->IsEditable();
	}

	return m_metaFormObject != nullptr ?
		m_metaFormObject->IsEditable() :
		true;
}

bool ibValueForm::IsViewOnly() const
{
	if (m_viewOnly)
		return true;   // opened explicitly view-only

	// The OUTER matryoshka shell, TWO gates from outer to inner. AccessRight_Modify is the GENERIC "can change"
	// predicate (twin of AccessRight_Show), read polymorphically; either gate denying makes the whole form
	// view-only (browse / open / copy, no edit). The finer PER-SOURCE right (a writable form carrying a
	// read-only NON-main object) lives in IsWritableBinding, keyed on each control's own binding.
	//
	// Gate 1 — the FORM metaobject (the metaobject that spawned this form). It may be absent (a form built
	// straight from a source); then fall through to the source.
	if (m_metaFormObject != nullptr && !m_metaFormObject->AccessRight_Modify())
		return true;

	// Gate 2 — the MAIN source's metaobject. A record maps Modify to its Write role; an object with no modify
	// concept (data tool / report) stays true (never gated).
	const ibSourceDataObject* sourceObject = GetSourceObject();
	if (sourceObject != nullptr) {
		const ibValueMetaObjectGenericData* metaObject = sourceObject->GetSourceGenericObject();
		if (metaObject != nullptr && !metaObject->AccessRight_Modify())
			return true;
	}
	return false;
}

static bool HoldsControl(const ibValueFrame* frame, const ibValueFrame* control)
{
	if (frame == control)
		return true;
	for (unsigned int idx = 0; idx < frame->GetChildCount(); idx++) {
		if (HoldsControl(frame->GetChild(idx), control))
			return true;
	}
	return false;
}

ibValueFrame* ibValueForm::GetActiveControl() const
{
	// One that has left the form since — a control removed at run time, a form rebuilt — is not answered.
	return m_activeControl != nullptr && HoldsControl(this, m_activeControl) ? m_activeControl : nullptr;
}

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

enum Prop {
	eThisForm = 0,
	eControls,
	eDataSource,
	eModified,
	eFormOwner,
	eUniqueKey,
	eCloseOnChoice,
	eCloseOnOwnerClose,
	eReadOnly,
	eCurrentItem,
	eFormName,
};

enum Func
{
	enShow = 0,
	enActivate,
	enUpdate,
	enClose,
	enIsShown,
	enAttachIdleHandler,
	enDetachIdleHandler,

	enNotifyChoice,
	// ⚠ APPENDED AT THE END, and that is not a style choice: these are INDEXES into the order the
	// members are registered in below. Inserting one in the middle renumbers every method after it.
	enCheckFilling,
	enRead,
};

void ibValueForm::FillFormMembers(ibMemberTable& helper) const
{
	// Properties + Events come from ibValueFrame::FillFrameProperties / FillFrameEvents (base binds).
	// Here the form adds only its OWN members.
	// ThisForm / Controls / DataSource are BOUND in formObject (context / export).
	// The bind is the single source; surfacing to editor + runtime is the
	// infrastructure's job — no manual AppendProp here.
	helper.AppendProp(ibT("Modified"), eModified);
	helper.AppendProp(ibT("FormOwner"), eFormOwner);
	helper.AppendProp(ibT("UniqueKey"), eUniqueKey);

	helper.AppendProp(ibT("CloseOnChoice"), eCloseOnChoice);
	helper.AppendProp(ibT("CloseOnOwnerClose"), eCloseOnOwnerClose);
	helper.AppendProp(ibT("ReadOnly"), eReadOnly);   // runtime read/write — open a form read-only (or read the mode)
	helper.AppendProp(ibT("CurrentItem"), eCurrentItem);   // the control the person is in; set, it takes them there
	helper.AppendProp(ibT("FormName"), true, false, eFormName);   // the form's full metadata name; refused as a target

	helper.AppendProc(ibT("Show"), ibT("Show()"));
	helper.AppendProc(ibT("Activate"), ibT("Activate()"));
	helper.AppendProc(ibT("Update"), ibT("Update()"));
	helper.AppendFunc(ibT("Close"), ibT("Close()"));
	helper.AppendFunc(ibT("IsShown"), ibT("IsShown()"));
	helper.AppendProc(ibT("AttachIdleHandler"), 3, ibT("AttachIdleHandler(procedureName : string, interval : number, single : boolean)"));
	helper.AppendProc(ibT("DetachIdleHandler"), 1, ibT("DetachIdleHandler(procedureName : string)"));
	helper.AppendProc(ibT("NotifyChoice"), 1, ibT("NotifyChoice(value)"));
	// ⭐ IS EVERY REQUIRED ATTRIBUTE FILLED — see ibValueForm::CheckFilling. A FUNCTION, because the
	// answer is the point: it reports what is missing and lets the caller decide to stop.
	helper.AppendFunc(ibT("CheckFilling"), ibT("CheckFilling()"));
	// ⭐ THE OBJECT READ AGAIN — see ibValueForm::ReadForm. What was changed and not written is dropped: a module that
	// calls it means it, so it asks nothing.
	helper.AppendProc(ibT("Read"), ibT("Read()"));

	// The module's names AND the export binds (ThisForm.Controls / DataSource) come
	// from ibValueModuleDataObject, bound first — NOT here.
}

// ⭐ WHAT IS REALLY ON THE FORM IS ITS MEMBER — its attributes and its own properties; everything else is reached through
// its own namespace: a control through Controls, a command through Commands (Max, 2026-12-01).
// (⛔ `FillFormControls` STOOD HERE — every control a member of the form, so in its module a control was a bare name
//  beside the attributes, `ListUse.` offering what `Controls.ListUse.` offers.)

// Form source attributes — ThisForm.<attrName>. Data = the attribute's STABLE id (not the
// store index): the index shifts on delete, which would make ThisForm.<attr> resolve to a
// different attribute (controls bind by GetControlId for the same reason).
void ibValueForm::FillFormAttributes(ibMemberTable& helper) const
{
	for (const auto& av : m_attributes)
		helper.AppendProp(av->GetName(), av->GetId());
}

// The frame's rows (its properties, Events, CommandBar) are the frame's; an attribute's is the form's, found by its filler, and so
// are its own properties; every other row is its module's — a Public variable or a binding (Controls / DataSource).
bool ibValueForm::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameProperties) != ibNOT_FOUND ||
		m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameEvents) != ibNOT_FOUND ||
		m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameLayers) != ibNOT_FOUND)
		return ibValueFrame::SetPropVal(lPropNum, varPropVal);

	if (const std::int64_t id = m_members.GetPropData(lPropNum, this, &ibValueForm::FillFormAttributes); id != ibNOT_FOUND) {
		// INTO THE VALUE THE ATTRIBUTE HOLDS — the cell the module's bare <name> writes through its bind.
		// SetValue is the variant's own, inherited by the holder: it copied the value over the HOLDER, so
		// `ThisForm.<name> = …` turned the entry into the primitive and the attribute never saw it.
		// Through the attribute's one write, as a field writes it: what is chosen within it is emptied (issue #259).
		ibFormAttributeValue* const attr = FindAttributeById(id);
		return attr != nullptr && attr->SetValueByPath({}, varPropVal);
	}

	switch (m_members.GetPropData(lPropNum, this, &ibValueForm::FillFormMembers)) {
	case eModified:
		Modify(varPropVal.GetBoolean());
		return true;
	case eCloseOnChoice:
		m_closeOnChoice = varPropVal.GetBoolean();
		return true;
	case eCloseOnOwnerClose:
		m_closeOnOwnerClose = varPropVal.GetBoolean();
		return true;
	case eReadOnly:
		SetViewOnly(varPropVal.GetBoolean());
		RefreshForm();   // re-render live — controls re-Update (re-read writability) and command bars rebuild,
		                 // so a runtime ThisForm.ReadOnly = True takes effect WITHOUT reopening the form
		return true;
	case eCurrentItem: {
		ibValueFrame* control = nullptr;
		if (!varPropVal.ConvertToValue(control) || !HoldsControl(this, control))
			ibBackendRuntimeException::Error(_("'%s' is not an element of the form"), varPropVal.GetString());
		SetActiveControl(control);
		return true;
	}
	}
	return ibValueModuleDataObject::SetPropVal(lPropNum, varPropVal);
}

bool ibValueForm::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameProperties) != ibNOT_FOUND ||
		m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameEvents) != ibNOT_FOUND ||
		m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameLayers) != ibNOT_FOUND)
		return ibValueFrame::GetPropVal(lPropNum, pvarPropVal);

	if (const std::int64_t id = m_members.GetPropData(lPropNum, this, &ibValueForm::FillFormAttributes); id != ibNOT_FOUND) {
		ibFormAttributeValue* const attr = FindAttributeById(id);
		if (attr == nullptr)
			return false;
		attr->GetValue(pvarPropVal);
		return true;
	}

	// `ThisForm.DataSource` arrives at the module's row, through the default.
	switch (m_members.GetPropData(lPropNum, this, &ibValueForm::FillFormMembers)) {
	case eModified:
		pvarPropVal = IsModified();
		return true;
	case eFormOwner:
		pvarPropVal = dynamic_cast<ibValue*>(m_controlOwner);
		return true;
	case eUniqueKey:
		pvarPropVal = new ibValueGuid(m_formKey);
		return true;
	case eCloseOnChoice:
		pvarPropVal = m_closeOnChoice;
		return true;
	case eCloseOnOwnerClose:
		pvarPropVal = m_closeOnOwnerClose;
		return true;
	case eReadOnly:
		pvarPropVal = IsViewOnly();   // reflects the explicit flag OR the rights-derived mode
		return true;
	case eCurrentItem:
		pvarPropVal = static_cast<ibValue*>(GetActiveControl());
		return true;
	case eFormName:
		// The name the call stack shows for the form's module; a form made in code has none.
		pvarPropVal = m_metaFormObject != nullptr ? m_metaFormObject->GetFullName() : ibString();
		return true;
	}
	return ibValueModuleDataObject::GetPropVal(lPropNum, pvarPropVal);
}

// The form's own verbs — the rows FillFormMembers appended; the module's, bound first, go to the base.
bool ibValueForm::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueForm::FillFormMembers))
	{
	case enShow: ShowForm();
		return true;
	case enActivate: ActivateForm();
		return true;
	case enUpdate: UpdateForm();
		return true;
	case enAttachIdleHandler: {
		// Seconds, as the script says them: a fraction is the script's way of saying "right after", so it is not
		// cut to a whole number - read as one, "0.5" was 0 and attached nothing, and nobody was told.
		const double seconds = paParams[1]->GetDouble();
		const std::chrono::milliseconds interval(seconds > 0 ? static_cast<std::int64_t>(std::ceil(seconds * 1000)) : 0);
		AttachIdleHandler(paParams[0]->GetString(), interval, paParams[2]->GetBoolean());
		return true;
	}
	case enDetachIdleHandler: DetachIdleHandler(paParams[0]->GetString());
		return true;
	case enNotifyChoice:
		NotifyChoice(*paParams[0]);
		return true;
	case enRead:
		ReadForm();
		return true;
	}

	return ibValueModuleDataObject::CallAsProc(lMethodNum, paParams, lSizeArray);
}

bool ibValueForm::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueForm::FillFormMembers))
	{
	case enClose:
		pvarRetValue = CloseForm();
		return true;
	case enIsShown:
		pvarRetValue = IsShown();
		return true;
	case enCheckFilling:
		pvarRetValue = CheckFilling();
		return true;
	}

	return ibValueModuleDataObject::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

S_CONTROL_TYPE_REGISTER(ibValueForm, "ClientForm", "Form", g_controlFormCLSID);