////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : form host
////////////////////////////////////////////////////////////////////////////

#include "form.h"
#include "formAttribute.h"                                        // ibFormAttributeValue COMPLETE — GetMainAttribute()->GetSourceValue()/GetTypeDesc()
#include "formCommand.h"                                           // ibFormCommandValue COMPLETE — a form command resolved BY ID (the walk's leaf)
#include "backend/metaCollection/partial/commonObject.h"
#include "frmserver/visualView/visualHost.h"
#include "backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject::ConvertToMetaIds (main attr Type -> object)
#include "backend/metaData.h"                                      // FindAnyObjectByFilter (resolve the object metaobject)
#include "backend/metaCollection/metaCommandObject.h"              // ibValueMetaObjectCommand — command-capable leaf (GetCommandByHop)
#include "backend/metaCollection/metaObject.h"                     // g_metaSharedCommandCLSID / g_metaCommandCLSID

#include "backend/appData.h"
#include "frmserver/settings/formSettings.h"                       // ibRestoreFormData / ibSaveFormData — the values a form remembers

#define runFlag 0x000000
#define demoFlag 0x000001

//////////////////////////////////////////////////////////////

void ibValueForm::Modify(bool modify)
{
	// Shown, the form's document holds the mark and writes it on the form — a demonstration's takes none; not shown yet,
	// the form holds it, and its document takes it when made (CreateDocForm).
	if (IsShown())
		GetVisualDocument()->Modify(modify);
	else
		m_formModified = modify;
	// Its State says it, and the command bar what it lets through now.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(this);
}

ibFormVisualDocument* ibValueForm::GetVisualDocument() const
{
	return ibFormVisualDocument::FindDocByUniqueKey(m_formKey);
}

void ibValueForm::RefreshForm()
{
	// What it shows may have changed anywhere — its data, what a handler made of it.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(this);
	RefreshDocForm();
}

bool ibValueFrame::CallAsEvent(const ibEvent* event, ibValue** ppParams, const long lSizeArray) const
{
	if (event == nullptr)
		return false;
	if (!HasHandler(event))
		return true;   // undefined -> no-op, the event just proceeds
	ibEventDispatcher* const dispatcher = event->GetDispatcher();
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(GetOwnerForm());
	ibValue eventCancel = false;
	// ⭐ AN EVENT'S FAILURE GOES TO WHOEVER RAISED IT (#887): a script's Try takes it, or the run says it as it leaves.
	// Kept here and answered as false, it was said by nobody: inside a running script the event's frames are not the
	// run's first.
	return dispatcher->Dispatch(GetFormProcUnit(), ppParams, lSizeArray, eventCancel);
}

bool ibValueFrame::CallAsEvent(const ibString& functionName, ibValue** ppParams, const long lSizeArray) const
{
	if (!HasHandler(functionName))
		return true;   // undefined -> no-op, as above
	std::shared_ptr<ibProcUnit> formProcUnit = GetFormProcUnit();
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(GetOwnerForm());
	formProcUnit->CallAsProc(functionName, ppParams, lSizeArray);   // a failure goes to whoever raised it, as above
	return true;
}

bool ibValueFrame::HasHandler(const ibEvent* event) const
{
	const ibEventDispatcher* const dispatcher = event != nullptr ? event->GetDispatcher() : nullptr;
	return dispatcher != nullptr && !dispatcher->IsEmpty();
}

bool ibValueFrame::HasHandler(const ibString& functionName) const
{
	const std::shared_ptr<ibProcUnit> formProcUnit = GetFormProcUnit();
	return formProcUnit != nullptr && formProcUnit->GetByteCode() != nullptr
		&& formProcUnit->GetByteCode()->FindMethod(functionName) != ibNOT_FOUND;
}

const ibValueMetaObjectGenericData* ibValueForm::GetMetaObject() const
{
	// The form's data object is ALWAYS its MAIN attribute's object — the one flagged main. Nothing else, no
	// application-tree walk: the form asks its main attribute, exactly the "source OR metadata, no third variant" rule.
	ibFormAttributeValue* mainAttr = GetMainAttribute();
	if (mainAttr == nullptr)
		return nullptr;
	// (a) RUNTIME — the main holds a LIVE source that knows its metaobject directly.
	if (const ibSourceDataObject* src = mainAttr->GetSourceValue())
		if (const ibValueMetaObjectGenericData* obj = src->GetSourceGenericObject())
			return obj;
	// (b) STUDIO — no live value; resolve the main's TYPE (an object reference) to the object metaobject through
	// the form's own application. Same resolve the attribute tree uses (ConvertToMetaIds) — metadata, not a live value.
	const ibMetaData* metaData = GetMetaData();
	if (metaData != nullptr) {
		const std::vector<ibAppMetaId> targets = ibValueReferenceDataObject::ConvertToMetaIds(mainAttr->GetTypeDesc().GetClsidList(), metaData);
		if (!targets.empty())
			return metaData->FindAnyObjectByFilter<ibValueMetaObjectGenericData>(targets.front(), true);
	}
	return nullptr;
}

// ibBackendCommandSender — the form is the ENTRY hop of a command path. Resolve the id to an application command /
// object command (a command METAOBJECT — itself command-capable, so a group / section then hops WITHIN itself),
// through the form's OWN metadata (never the global active tree). CONST: walking / executing never mutates — the
// command metaobject is const, Execute spawns a TRANSIENT runtime for the call. A form-command / action leaf is the
// front-end door's concern; here the form vends the METADATA commands (the "melting pot" of common + object commands).
bool ibValueForm::GetCommandByHop(const ibCommandHop& hop, ibValue& out)
{
	// (1) the form's OWN command (a form-local event) — the "current command of the form". Terminal (the caller runs
	// its Action). A form command is an ibValue (ibValueLayerObject), so it is a valid leaf of the walk.
	if (ibFormCommandValue* fc = FindFormCommandById(hop.m_id)) {
		out = static_cast<const ibValue*>(fc);   // non-owning view — the form owns the command
		return true;
	}
	// (2) else HAND CONTROL to the next hop: an application command / object command (a command metaobject — itself
	// command-capable, so a group / section then hops WITHIN itself), resolved through the form's OWN metadata.
	const ibMetaData* metaData = GetMetaData();
	if (metaData == nullptr)
		return false;
	if (const ibValueMetaObjectCommand* cmd = metaData->FindAnyObjectByFilter<ibValueMetaObjectCommand>(
			hop.m_id, { g_metaSharedCommandCLSID, g_metaCommandCLSID }, true)) {
		out = static_cast<const ibValue*>(cmd);   // const-ref to the command metaobject — itself command-capable
		return true;
	}
	// (3) an OBJECT ITEM (a catalog / register / constant checked into a section) — opens its own form by the desc's
	// command type. A command IS-A command-item too, so exclude commands by clsid (they went to (2)); the item is
	// the leaf (a business object, an ibBackendCommandItem).
	if (const ibValueMetaObject* obj = metaData->FindAnyObjectByFilter<ibValueMetaObject>(hop.m_id, true))
		if (obj->GetClassType() != g_metaSharedCommandCLSID && obj->GetClassType() != g_metaCommandCLSID
			&& dynamic_cast<const ibBackendCommandItem*>(obj) != nullptr) {
			out = static_cast<const ibValue*>(obj);
			return true;
		}
	// (4) DESCEND into a bound child control (a composite — a tablebox, itself command-capable; the next hop runs there).
	if (const ibValueFrame* child = FindControlByAttributeId(hop.m_id)) {
		out = static_cast<const ibValue*>(child);
		return true;
	}
	// (5) a standard ACTION on the FORM's OWN bus — the form is the action's runtime (the caller runs CallAsAction).
	auto actions = GetStandardCommands(GetTypeForm());
	if (!actions.GetNameById((ibActionId)hop.m_id).IsEmpty()) {
		out = static_cast<const ibValue*>(this);
		return true;
	}
	return false;
}

//////////////////////////////////////////////////////////////

ibString ibValueForm::GetControlTitle() const
{
	if (m_propertyTitle->IsEmptyProperty()) {

		const ibValueMetaObjectGenericData* metaSource = GetMetaObject();
		if (metaSource != nullptr) return metaSource->GetSynonym();

		const ibValueMetaObjectFormBase* metaForm = GetFormMetaObject();
		if (metaForm != nullptr) return metaForm->GetSynonym();
	}

	return m_propertyTitle->GetValueAsTranslateString();
}

//////////////////////////////////////////////////////////////

#include "frmserver/docView/docView.h"

bool ibValueForm::CreateDocForm(ibDocument* docParent, bool createContext)
{
	ibFormVisualDocument* const visualFoundedDoc = GetVisualDocument();
	if (visualFoundedDoc != nullptr) {
		ActivateForm();
		return true;
	}

	if (createContext) {
		// "This one is already open — bring it up instead of opening a second copy." An
		// element placed on the start page carries an identity of its OWN, so it never
		// answers here and never blocks the same thing from being opened for real.
		const ibSourceDataObject* srcData = GetSourceObject();
		if (srcData == nullptr || !srcData->IsNewObject()) {
			ibFormVisualDocument* foundedVisualDocument =
				ibFormVisualDocument::FindDocByUniqueKey(m_formKey);
			if (foundedVisualDocument != nullptr) {
				foundedVisualDocument->Activate();
				return true;
			}
		}
	}

#pragma region __value_ref_guard_h__

	class ibValueFormControlGuard {
	public:
		ibValueFormControlGuard(ibValueForm* valueForm) : m_valueForm(valueForm) { valueForm->IncrRef(); }
		~ibValueFormControlGuard() { m_valueForm->DecrRef(); }
	private:
		ibValueForm* m_valueForm;
	};

	ibValueFormControlGuard enter(this);

#pragma endregion

	if (createContext) {

		// What the person had in the remembered attributes last time comes back first, so BeforeOpen already sees it
		// and may still decide otherwise.
		ibRestoreFormData(this);

		ibValue bCancel = false;

		if (!CallAsEvent(ibT("beforeOpen"), bCancel))
			return false;

		if (bCancel.GetBoolean())
			return false;

		CallAsEvent(ibT("onOpen"));
	}

	ibFormVisualDocument* visualCreatedDoc = createContext ?
		new ibFormVisualDocument(this) :
		new ibFormVisualDocumentDemo(this);

	// A form opened FROM another is that document's child and goes with it; one opened on its own is one of the
	// client's documents.
	if (docParent != nullptr)
		visualCreatedDoc->SetDocParent(docParent);
	else if (docManager != nullptr)
		docManager->AddDocument(visualCreatedDoc);

	if (visualCreatedDoc->OnCreate(m_formKey, createContext ? runFlag : demoFlag)) {

		if (createContext)
			visualCreatedDoc->Modify(m_formModified);

		RefreshForm();
		return true;
	}

	// The document may be already destroyed, this happens if its view
	// creation fails as then the view being created is destroyed
	// triggering the destruction of the document as this first view is
	// also the last one. However if OnCreate() fails for any reason other
	// than view creation failure, the document is still alive and we need
	// to clean it up ourselves to avoid having a zombie document.

	visualCreatedDoc->DeleteAllViews();
	return false;
}

void ibValueForm::ActivateDocForm()
{
	ibFormVisualDocument* const ownerDocForm = GetVisualDocument();
	if (ownerDocForm != nullptr) {
		CallAsEvent(ibT("onReOpen"));
		ownerDocForm->Activate();
	}
}

void ibValueForm::ChoiceDocForm(ibValue& vSelected)
{
	if (m_controlOwner != nullptr) {
		ibValueForm* ownerForm = m_controlOwner->GetOwnerForm();
		if (ownerForm != nullptr)
			ownerForm->CallAsEvent(ibT("choiceProcessing"), vSelected, GetValue());
		m_controlOwner->ChoiceProcessing(vSelected);
		if (ownerForm != nullptr)
			ownerForm->UpdateForm();
	}
}

void ibValueForm::RefreshDocForm()
{
	if (!appData->StudioMode()) {
		CallAsEvent(ibT("refreshDisplay"));
	}
}

bool ibValueForm::CanCloseDocForm()
{
	ibValue bCancel = false;
	const ibFormVisualDocument* const visualDoc = GetVisualDocument();
	if (!appData->StudioMode() && visualDoc != nullptr && !visualDoc->IsVisualDemonstrationDoc()) {
		CallAsEvent(ibT("beforeClose"), bCancel);
	}
	return !bCancel.GetBoolean();
}

void ibValueForm::CloseDocForm()
{
	const ibFormVisualDocument* const visualDoc = GetVisualDocument();
	if (!appData->StudioMode() && visualDoc != nullptr && !visualDoc->IsVisualDemonstrationDoc()) {
		CallAsEvent(ibT("onClose"));
		// …and what the form remembers is written once OnClose has had its say: the values as the form leaves them.
		ibSaveFormData(this);
	}
}
