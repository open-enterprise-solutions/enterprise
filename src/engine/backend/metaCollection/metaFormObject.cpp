////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : metaform object
////////////////////////////////////////////////////////////////////////////

#include "metaFormObject.h"
#include "core/serialize/dataBuilder.h"
#include "backend/metaData.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/appData.h"
#include "backend/system/systemManager.h"

// ibDeferredForm impl — defined here where ibValueMetaObjectGenericData
// (parent's CreateObjectForm) and formWrapper are fully visible.
ibValue ibDeferredForm::Construct() const
{
	if (m_form == nullptr || !m_build)
		return ibValue();
	// PURE lazy build — no metadata side effect. The re-home is automatic: m_build() reads the control blob through
	// LoadControl, which routes to PasteNode by the blob's OWN self-describing tag (PasteFormat, stamped by SaveControl
	// at copy time), independent of any live paste mark → each guid source hop re-homes onto the pasted object via
	// GetIdByGuid. A raw blob (no tag) reads plainly via LoadNode. The holder hands its form over as the value.
	return m_build();
}

// -----------------------------------------------------------------------
// ibBackendCommandItem
// -----------------------------------------------------------------------

#include "backend/system/systemManager.h"

bool ibBackendCommandItem::Execute(ibInterfaceCommandType cmdType, ibBackendValueForm* /*srcForm*/, ibValue* /*commandParameter*/) const
{
	// A form that failed to show goes with its holder — nobody else took it.
	try {

		const ibFormPtr<ibBackendValueForm> valueForm = GetFormByCommandType(cmdType);

		if (!valueForm)
			return false;   // default (form) behaviour; a command OVERRIDES Execute to run its handler

		valueForm->ShowForm();
	}
	catch (const ibBackendAccessException& err) {
		// Already reported where it happened (ProcessExceptionError hands it to the frame) - saying it
		// again puts one failure in the pane twice.
		return false;
	}
	catch (const ibCoreException&) {
		return false;
	}

	return true;
}

// -----------------------------------------------------------------------
// ibValueMetaObjectFormBase
// -----------------------------------------------------------------------


//***********************************************************************
//*                          common value object                        *
//***********************************************************************

bool ibValueMetaObjectFormBase::LoadFormData(ibBackendValueForm* valueForm) const {
	return valueForm->LoadForm(GetFormData());
}

bool ibValueMetaObjectFormBase::SaveFormData(ibBackendValueForm* valueForm) {
	ibMemoryBuffer memoryBuffer;
	if (valueForm->SaveForm(memoryBuffer)) {
		SetFormData(memoryBuffer);
		// Studio's form-edit commit (the visual form editor, an assistant's form step; runtime never reaches here):
		// the compile-cache entry follows what was saved — kept when it is the value saved, rebuilt by the stored
		// ibDeferredForm on the next FindCompileModule when it is not.
		if (auto* cc = m_metaData ? m_metaData->GetCompileCache() : nullptr)
			cc->InvalidateCompileModule(this, valueForm->GetImplValueRef());
		return !memoryBuffer.IsEmpty();
	}
	return false;   // form refused to serialize (e.g. a dynamic list with no queryable source) — don't commit
}

//***********************************************************************

#pragma region _form_creator_h_

ibFormPtr<ibBackendValueForm> ibValueMetaObjectFormBase::CreateAndBuildForm(const ibFormRequest& request, const ibValueMetaObjectFormBase* creator,
	ibBackendControlFrame* ownerControl, ibSourceDataObject* srcObject)
{
	return CreateAndBuildForm(request, creator,
		creator != nullptr ? creator->GetTypeForm() : defaultFormType, ownerControl, srcObject);
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectFormBase::CreateAndBuildForm(const ibFormRequest& request, const ibValueMetaObjectFormBase* creator, const ibFormType& form_id,
	ibBackendControlFrame* ownerControl, ibSourceDataObject* srcObject)
{
	const ibSourcePtr<ibSourceDataObject> sourceGuard(srcObject);   // held across the build

	// ⭐ THE ONE ALREADY OPEN UNDER THIS KEY IS THE FORM ASKED FOR — its window holds it, this is one more reference. Asked here,
	// where every form is made, of an object and of none alike. A form of no source is told by itself: its owner's key is one
	// for all the owner opened.
	ibBackendValueForm* const opened = ibBackendValueForm::FindFormByUniqueKey(ownerControl, srcObject, request.m_formGuid);
	if (opened != nullptr && (srcObject != nullptr || opened->GetFormMetaObject() == creator))
		return ibFormPtr<ibBackendValueForm>(opened);

	// HELD FROM THE START — the studio cache's form, or a new one born owned. A form that fails below goes with
	// this holder (a cached one only loses this reference; the cache keeps its own).
	ibFormPtr<ibBackendValueForm> result;

	if (creator != nullptr) {
		const ibMetaData* metaData = creator->GetMetaData();
		ibASSERT(metaData);
		auto* cc = metaData->GetCompileCache();
		ibBackendValueForm* cached = nullptr;
		if (cc && cc->FindCompileModule(creator, cached)) {
			result = ibFormPtr<ibBackendValueForm>(cached);
		}
		else {
			result = ibBackendValueForm::CreateNewForm(request, creator, ownerControl, srcObject);
			if (creator->IsEmptyForm())
				result->BuildForm(form_id);
			else if (!creator->LoadFormData(result.Get()))
				return nullptr;
		}
	}
	else {
		result = ibBackendValueForm::CreateNewForm(request, nullptr, ownerControl, srcObject);
		result->BuildForm(form_id);
	}

	if (result) {

		bool success = true;

		try {
			success = result->InitializeFormModule();
		}
		catch (const ibCoreException& err) {
			// Surface it — don't let a form-module compile/run error or a missing
			// required binding vanish (the old catch(...) made the form silently
			// fail to open with no clue why).
			ibValueSystemFunction::Message(err.GetErrorDescription(),
				ibStatusMessage::ibStatusMessage_Error);
			success = false;
		}
		catch (...) {
			success = false;
		}

		if (!success)
			return nullptr;

		// ⭐ THE FORM IS GOT — FormGetProcessing(Form, Cancel) of its object's manager, in its module and in its event
		// handlers: the form just made, its rights passed and its runtime initialised above, nothing of it shown yet.
		// Every form of an object is made here, whatever shows it (a desktop, a web page), so an application catches
		// them all in one place — of one object, or of every one of a kind (`CatalogManager`). The owner is the one
		// its source names; a shared form has none, and no manager. Cancel: the form is not handed out.
		const ibSourceDataObject* const source = result->GetSourceObject();
		if (const ibValueMetaObjectGenericData* const owner = source != nullptr ? source->GetSourceGenericObject() : nullptr) {
			ibValue form = result;
			ibValue cancel = false;
			ibValue* params[] = { &form, &cancel };
			ibRuntimeModuleDataObject::ExecAsManagerEvent(owner, ibT("FormGetProcessing"), params, 2);
			if (cancel.GetBoolean())
				return nullptr;
		}

		if (srcObject != nullptr) result->Modify(srcObject->IsModified());
	}

	return result;
}

#pragma endregion

///////////////////////////////////////////////////////////////////////////

// node <-> runtime-blob shim. The form blob IS the binary-provider node format (each
// control's SaveNode subtree), so the adapter is a straight provider round-trip.
ibDataValue ibValueMetaObjectFormBase::FormBlobToNode(const ibMemoryBuffer& blob)
{
	if (blob.GetDataLen() == 0)
		return ibDataValue();
	auto node = std::make_shared<ibDataNode>();
	ibReaderMemory reader(blob);
	ibBinaryProvider().Read(reader, *node);
	return ibDataValue::Child(node);
}

ibMemoryBuffer ibValueMetaObjectFormBase::FormNodeToBlob(const ibDataValue& formNode)
{
	if (formNode.Kind() != ibDataKind::Child)
		return ibMemoryBuffer();
	const auto node = formNode.AsChild();
	if (!node)
		return ibMemoryBuffer();
	ibWriterMemory writer;
	ibBinaryProvider().Write(*node, writer);
	return writer.buffer();
}

// The LIVE form's control tree AS a transparent node (Child) — the blob never hits disk. The form metaobject (this)
// is in COPY mode here (ibControlCopyGuard stamped it), so SaveForm routes SaveControl → CopyNode: the source hops
// ride their metaobject copy-guids (the copy/paste binary), so a paste re-homes them onto the pasted objects.
ibDataValue ibValueMetaObjectFormBase::CopyFormData() const
{
	ibBackendValueForm* valueForm = nullptr;
	auto* cc = m_metaData->GetCompileCache();
	if (cc && cc->FindCompileModule(this, valueForm)) {
		ibMemoryBuffer blob;
		if (valueForm->SaveForm(blob))
			return FormBlobToNode(blob);
	}
	return ibDataValue();
}

// Intentional no-op. The paste's own work — storing the copy/paste blob — is done by ibPropertyForm::PasteNodeValue
// (it materialises the node into the form-data cell). The RE-HOMING happens later, on first form access: the form
// object does not exist yet here, so ibDeferredForm re-arms the paste mark and the deferred build reads the blob via
// PasteNode. Kept as the symmetric hook to CopyFormData / an extension point.
bool ibValueMetaObjectFormBase::PasteFormData()
{
	return true;
}

///////////////////////////////////////////////////////////////////////////

ibValueMetaObjectFormBase::ibValueMetaObjectFormBase(const ibString& name, const ibString& synonym, const ibString& comment) :
	ibValueMetaObjectModuleBase(name, synonym, comment)
{
}

// Its own events. What reaches a form from the object its main attribute holds the form adds itself, from its main
// attribute as it stands (ibValueForm::GetStandartProcedures) — the form is what knows it.
void ibValueMetaObjectFormBase::GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind) const
{
	list.SetDefaultProcedure(ibT("BeforeOpen"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
	list.SetDefaultProcedure(ibT("OnOpen"), ibContentHelper::eProcedureHelper);
	list.SetDefaultProcedure(ibT("BeforeClose"), ibContentHelper::eProcedureHelper, { ibT("Cancel") });
	list.SetDefaultProcedure(ibT("OnClose"), ibContentHelper::eProcedureHelper);
	list.SetDefaultProcedure(ibT("OnReOpen"), ibContentHelper::eProcedureHelper);
	list.SetDefaultProcedure(ibT("ChoiceProcessing"), ibContentHelper::eProcedureHelper, { ibT("SelectedValue"), ibT("ChoiceSource") });
	list.SetDefaultProcedure(ibT("RefreshDisplay"), ibContentHelper::eProcedureHelper);
	list.SetDefaultProcedure(ibT("NotificationProcessing"), ibContentHelper::eProcedureHelper,
		{ ibT("EventName"), ibT("Parameter"), ibT("Source") });
	// The values the form remembers between opens (its attributes marked RememberValue), as one Structure by name.
	list.SetDefaultProcedure(ibT("OnSaveData"), ibContentHelper::eProcedureHelper, { ibT("Data") });
	list.SetDefaultProcedure(ibT("OnRestoreData"), ibContentHelper::eProcedureHelper, { ibT("Data") });
}


//***********************************************************************
//*                            Metaform                                 *
//***********************************************************************

ibValueMetaObjectForm::ibValueMetaObjectForm(const ibString& name, const ibString& synonym, const ibString& comment) : ibValueMetaObjectFormBase(name, synonym, comment)
{
}

bool ibValueMetaObjectForm::ReadData(const ibDataNode& node)
{
	m_properyFormType->SetNodeValue(node.GetProperty(m_properyFormType->GetName()));
	m_propertyForm->SetNodeValue(node.GetProperty(m_propertyForm->GetName()));
	return true;
}

bool ibValueMetaObjectForm::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_properyFormType->GetName(), m_properyFormType->GetNodeValue());
	node.SetProperty(m_propertyForm->GetName(), m_propertyForm->GetNodeValue());
	return true;
}

//***********************************************************************

bool ibValueMetaObjectForm::FillGenericFormType(ibPropertyList* prop)
{
	const ibValueMetaObjectGenericData* geneticObject = m_parent != nullptr ?
		m_parent->ConvertToType<ibValueMetaObjectGenericData>() : nullptr;

	if (geneticObject != nullptr) {

		ibFormTypeList formList = geneticObject->GetFormType();
		for (unsigned int idx = 0; idx < formList.GetItemCount(); idx++) {
			prop->AppendItem(
				formList.GetItemName(idx),
				formList.GetItemLabel(idx),
				formList.GetItemHelp(idx),
				formList.GetItemId(idx),
				GetClassType(),
				formList.GetItemName(idx)
			);
		}

		return true;
	}

	return false;
}

//***********************************************************************
//*                             event object                            *
//***********************************************************************

bool ibValueMetaObjectForm::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObjectFormBase::OnCreateMetaObject(metaData, flags))
		return false;

	if ((flags & newObjectFlag) != 0) {

		// ⭐⭐ IT NO LONGER ASKS ANYBODY. This used to call SelectFormType — the engine putting a
		// DIALOG in the middle of a create and waiting on a person, so a host with nobody to ask
		// could not make a form at all, and a create could be undone by somebody closing a window.
		//
		// The form is made, and its KIND is set afterwards by whoever knows it: a tool passes it in `properties`, and the
		// person was asked before it was made (ibSchemaMetaData's Create) — both put it through the ordinary property door.
		//
		// ⚠ The layout is laid out by the OWNER once the kind is known, so that moved with it —
		// building it here would build it against a kind nobody had chosen yet.
	}

	return true;
}

bool ibValueMetaObjectForm::OnLoadMetaObject(ibMetaData* metaData)
{
	return ibValueMetaObjectFormBase::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectForm::OnSaveMetaObject(int flags)
{
	return ibValueMetaObjectFormBase::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectForm::OnDeleteMetaObject()
{
	ibValueMetaObjectGenericData* metaObject = dynamic_cast<ibValueMetaObjectGenericData*>(m_parent);
	ibASSERT(metaObject);
	metaObject->OnRemoveMetaForm(this);

	return ibValueMetaObjectFormBase::OnDeleteMetaObject();
}

bool ibValueMetaObjectForm::AccessRight_Show() const
{
	const ibValueMetaObjectGenericData* const owner = m_parent != nullptr ?
		m_parent->ConvertToType<ibValueMetaObjectGenericData>() : nullptr;
	return owner == nullptr || owner->AccessRight_Show();
}

ibFormPtr<ibBackendValueForm> ibValueMetaObjectForm::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	// The owner is what knows the source a form of this kind must be bound to (and it checks
	// the access right on the way, exactly as the shared form's own answer does). A form with
	// no owning object cannot be materialised at all.
	const ibValueMetaObjectGenericData* const owner =
		dynamic_cast<const ibValueMetaObjectGenericData*>(GetParent());

	return owner != nullptr ? owner->CreateObjectForm(this, request) : nullptr;
}

bool ibValueMetaObjectForm::OnBeforeRunMetaObject(int flags)
{
	return ibValueMetaObjectFormBase::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectForm::OnAfterRunMetaObject(int flags)
{
	if (auto* cc = m_metaData->GetCompileCache()) {

		ibValueMetaObjectGenericData* metaObject = dynamic_cast<ibValueMetaObjectGenericData*>(m_parent);
		ibASSERT(metaObject);

		// Defer the actual form build — passing an eager CreateObjectForm
		// result here would need session->m_root compiled, but CompileRoot
		// only fires after RunDatabase finishes. The cache stores a builder
		// and materializes it on first FindCompileModule lookup.
		// The build is DEFERRED but the paste RE-HOME is not: ibValueMetaObject::PasteObject forces this build at the
		// end of the paste, while the metaobject's paste mark is still live, so Construct re-homes the form's source
		// hops onto the pasted objects and normalizes the stored blob. A later lazy build just reads the raw blob.
		return cc->AddCompileModule(this, [deferred = ibDeferredForm(this, [metaObject, this]() -> ibFormPtr<ibBackendValueForm> {
				// Keyed by the METAFORM: this value IS the compile cache's, one per metaform.
				return metaObject->CreateObjectForm(this);
			})]() -> ibValue {
			return deferred.Construct();
			});
	}

	return ibValueMetaObjectFormBase::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectForm::OnBeforeCloseMetaObject()
{

	if (auto* cc = m_metaData->GetCompileCache()) {
		cc->RemoveCompileModule(this);
	}

	return ibValueMetaObjectFormBase::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectForm::OnAfterCloseMetaObject()
{
	return ibValueMetaObjectFormBase::OnAfterCloseMetaObject();
}

//***********************************************************************
//*                           SharedFormObject metaData                 *
//***********************************************************************


ibValueMetaObjectSharedForm::ibValueMetaObjectSharedForm(const ibString& name, const ibString& synonym, const ibString& comment) : ibValueMetaObjectFormBase(name, synonym, comment) {}

bool ibValueMetaObjectSharedForm::ReadData(const ibDataNode& node)
{
	m_propertyForm->SetNodeValue(node.GetProperty(m_propertyForm->GetName()));
	return true;
}

bool ibValueMetaObjectSharedForm::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyForm->GetName(), m_propertyForm->GetNodeValue());
	return true;
}

#include "backend/system/systemManager.h"

ibFormPtr<ibBackendValueForm> ibValueMetaObjectSharedForm::GetObjectForm(const ibFormRequest& request, ibBackendControlFrame* ownerControl) const
{
	if (!AccessRight_Use()) {
		ibBackendAccessException::Error(ibString::Format(_("opening form '%s'"), GetSynonym()));
		return nullptr;
	}

	return ibValueMetaObjectFormBase::CreateAndBuildForm(
		request,
		this,
		ownerControl,
		nullptr
	);
}

//***********************************************************************
//*                             event object                            *
//***********************************************************************

bool ibValueMetaObjectSharedForm::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	return ibValueMetaObjectModuleBase::OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectSharedForm::OnBeforeRunMetaObject(int flags)
{
	return ibValueMetaObjectModuleBase::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectSharedForm::OnAfterRunMetaObject(int flags)
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		// DEFER the build (same as an object form) — do NOT build eagerly here. OnAfterRun fires per-object mid-run,
		// so an eager build would resolve the form's attribute types / source hops while metaobjects that register
		// LATER in the pass are still invisible → an object-typed attribute silently collapsed to String. The deferred
		// builder runs on first FindCompileModule, after the whole application has run and everything is registered. A
		// shared form is standalone (no owning GenericData / source object), so it builds through CreateAndBuildForm
		// directly; the paste RE-HOME is forced by ibValueMetaObject::PasteObject at paste end (mark still live).
		if (cc->AddCompileModule(this, [deferred = ibDeferredForm(this, [this]() -> ibFormPtr<ibBackendValueForm> {
				return ibValueMetaObjectFormBase::CreateAndBuildForm(ibFormRequest(), this, defaultFormType);
			})]() -> ibValue {
			return deferred.Construct();
			})) {
			return ibValueMetaObjectModuleBase::OnAfterRunMetaObject(flags);
		}
		return false;
	}
	return ibValueMetaObjectModuleBase::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectSharedForm::OnBeforeCloseMetaObject()
{
	if (auto* cc = m_metaData->GetCompileCache()) {
		if (cc->RemoveCompileModule(this)) {
			return ibValueMetaObjectModuleBase::OnBeforeCloseMetaObject();
		}
		return false;
	}

	return ibValueMetaObjectModuleBase::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectSharedForm::OnAfterCloseMetaObject()
{
	return ibValueMetaObjectModuleBase::OnAfterCloseMetaObject();
}


//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectForm, "Form", g_metaFormCLSID);
METADATA_TYPE_REGISTER(ibValueMetaObjectSharedForm, "SharedForm", g_metaSharedFormCLSID);