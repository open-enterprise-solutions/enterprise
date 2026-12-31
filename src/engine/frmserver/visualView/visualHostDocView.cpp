#include "visualHost.h"

#include "backend/featureOption/featureOptionGate.h"   // is what a page is of used by this base
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaData.h"                         // GetAnyArrayObject — the objects that may stand beside a form
#include "backend/system/systemManager.h"
#include "backend/system/value/valueType.h"           // AllowValue — may a leading attribute hold the form's object

#include <algorithm>   // std::none_of

//********************************************************************************************
//*                                       The registry                                       *
//********************************************************************************************

namespace {

// By its class, not by GetValueForm: a composite answers that with a child's form (the start page — its cell under the
// focus), and that form would be found a second time, its idle handlers run twice.
void CollectFormDocuments(ibDocument* document, std::vector<ibFormVisualDocument*>& documents)
{
	if (ibFormVisualDocument* const formDocument = dynamic_cast<ibFormVisualDocument*>(document))
		documents.push_back(formDocument);
	for (ibDocument* child : document->GetChildDocuments())
		CollectFormDocuments(child, documents);
}

// The current client's form documents. A form opened on its own is one of its manager's documents; a form opened
// FROM another (a selection form, a form its owner closes with it) is that document's child — so the manager's
// documents and their children, all the way down, ARE the forms the client has open. There is no second list to
// keep in step with them.
std::vector<ibFormVisualDocument*> OpenFormDocuments()
{
	std::vector<ibFormVisualDocument*> documents;
	if (ibDocManager* const manager = ibDocManager::GetDocumentManager()) {
		for (ibDocument* document : manager->GetDocumentsVector())
			CollectFormDocuments(document, documents);
	}
	return documents;
}

// The first open form document `match` accepts — null when none does.
template <class Match>
ibFormVisualDocument* FindFormDocument(Match match)
{
	for (ibFormVisualDocument* document : OpenFormDocuments()) {
		if (match(document))
			return document;
	}
	return nullptr;
}

} // namespace

//********************************************************************************************
//*                                        Document                                          *
//********************************************************************************************

ibFormVisualDocument::ibFormVisualDocument(ibValueForm* valueForm)
	: m_valueForm(valueForm)
{
	if (m_valueForm != nullptr)
		ibFormVisualDocument::SetCommandProcessor(new ibFormVisualCommandProcessor);
}

ibFormVisualDocument::~ibFormVisualDocument()
{
}

ibFormVisualEditView* ibFormVisualDocument::GetFirstView() const
{
	return dynamic_cast<ibFormVisualEditView*>(ibDocument::GetFirstView());
}

const ibUniqueKey& ibFormVisualDocument::GetFormKey() const
{
	return m_valueForm->GetFormKey();
}

bool ibFormVisualDocument::CompareFormKey(const ibUniqueKey& formKey) const
{
	return m_valueForm->CompareFormKey(formKey);
}

ibValueForm* ibFormVisualDocument::GetValueForm() const
{
	return m_valueForm;
}

const ibMetaData* ibFormVisualDocument::GetMetaData() const
{
	return m_valueForm != nullptr ? m_valueForm->GetMetaData() : nullptr;
}

bool ibFormVisualDocument::OnCreate(const ibString& path, long flags)
{
	const ibSourceDataObject* sourceObject = m_valueForm->GetSourceObject();

	if (sourceObject != nullptr && !IsVisualDemonstrationDoc()) {
		const ibValueMetaObjectGenericData* genericObject = sourceObject->GetSourceGenericObject();
		if (genericObject != nullptr) {
			ibFormVisualDocument::SetIcon(ibPictureDescription(genericObject->GetClassType()));
			ibFormVisualDocument::SetFilename(genericObject->GetFileName());
		}
	}
	else {
		const ibValueMetaObjectFormBase* creator = m_valueForm->GetFormMetaObject();
		if (creator != nullptr) {
			ibFormVisualDocument::SetIcon(ibPictureDescription(creator->GetClassType()));
			ibFormVisualDocument::SetFilename(creator->GetFileName());
		}
	}
	ibFormVisualDocument::SetTitle(m_valueForm->GetCaption());

	// A page has none of its own: it stands beside its form's.
	if (!m_page.IsOk())
		GetPages(sourceObject, m_pageArray);

	if (!ibDocument::OnCreate(path, flags))
		return false;

	// The forms its form opened before it had a document — from its onOpen: they stood on their own, and are its
	// children from now, as any opened later is (ibValueForm::ShowForm).
	for (ibFormVisualDocument* const document : OpenFormDocuments()) {
		const ibControlFrame* const owner = document->GetValueForm()->GetOwnerControl();
		if (document->GetDocParent() != nullptr || owner == nullptr || owner->GetVisualDocument() != this)
			continue;
		GetDocumentManager()->RemoveDocument(document);
		document->SetDocParent(this);
	}
	return true;
}

bool ibFormVisualDocument::OnSaveModified()
{
	if (m_valueForm != nullptr && !m_valueForm->CanCloseDocForm())
		return false;
	return ibDocument::OnSaveModified();
}

bool ibFormVisualDocument::OnCloseDocument()
{
	if (m_valueForm != nullptr)
		m_valueForm->m_formModified = false;

	// The form it was opened over takes the client back — a selection form closing returns to the form that
	// asked for the choice.
	ibDocManager* const documentManager = GetDocumentManager();
	const ibDocument* const documentParent = m_documentParent;
	if (documentManager != nullptr && documentParent != nullptr)
		documentManager->ActivateView(documentParent->GetFirstView());

	return ibDocument::OnCloseDocument();
}

bool ibFormVisualDocument::GetPages(std::vector<ibPage>& pages) const
{
	pages = m_pageArray;
	return !pages.empty();
}

// What the object leads: each attribute that says so (GetLeadingAttributeArrayObject) and takes a reference to it.
bool ibFormVisualDocument::GetPages(const ibSourceDataObject* sourceObject, std::vector<ibPage>& pages)
{
	pages.clear();
	const ibValuePtr<ibValue> reference(sourceObject != nullptr ? sourceObject->GetSourceReference() : nullptr);
	if (reference == nullptr)
		return false;
	for (const ibValueMetaObjectGenericData* const object : sourceObject->GetSourceMetaData()->GetAnyArrayObject<ibValueMetaObjectGenericData>()) {
		if (!object->AccessRight_Show() || !ibFeatureOptionGate::IsAvailable(object))
			continue;
		for (const ibValueMetaObjectAttributeBase* const attribute : object->GetLeadingAttributeArrayObject()) {
			if (ibValueTypeDescription::AllowValue(attribute->GetTypeDesc(), reference->GetClassType(), object->GetMetaData()))
				pages.push_back({ attribute->GetAppMetaId(), object->GetSynonym() });
		}
	}
	return !pages.empty();
}

ibFormVisualDocument* ibFormVisualDocument::FindPage(const ibAppMetaId& page) const
{
	return FindFormDocument([this, &page](const ibFormVisualDocument* document) {
		return document->GetDocParent() == this && document->GetPage() == page && !document->IsClosing();
	});
}

bool ibFormVisualDocument::ShowPage(const ibAppMetaId& page)
{
	if (ibFormVisualDocument* const document = page.IsOk() ? FindPage(page) : this) {
		document->Activate();
		return true;
	}

	// For the object, once it is written — before that nothing can be kept of it.
	const ibSourceDataObject* const source = m_valueForm->GetSourceObject();
	if (source == nullptr || source->IsNewObject())
		return false;
	// A page this form has: which one is asked for is the client's word.
	if (std::none_of(m_pageArray.begin(), m_pageArray.end(), [&page](const ibPage& one) { return one.m_page == page; }))
		return false;
	const ibValueMetaObjectAttributeBase* const attribute = source->GetSourceMetaData()->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(page, true);
	const ibValueMetaObjectGenericData* object = nullptr;
	if (attribute == nullptr || !attribute->GetParent()->ConvertToValue(object))
		return false;
	// The object goes as what narrows a choice does: a list is made with it (ibNewList) and a row added there is filled from it, a data
	// tool or a report has it written in (ibValueMetaObjectRecordData::GetFormByCommandType).
	ibFormRequest request;
	request.m_create.m_condition.m_parameters[attribute->GetName()] = source->GetSourceReference();
	const ibFormPtr<ibBackendValueForm> opened = object->GetFormByCommandType(ibInterfaceCommandType::ibInterfaceCommandType_Default, request);
	ibValueForm* form = nullptr;
	if (!opened || !opened->GetImplValueRef()->ConvertToValue(form))
		return false;
	form->ShowForm(this);
	ibFormVisualDocument* const document = form->GetVisualDocument();
	if (document == nullptr)
		return false;   // its beforeOpen refused
	document->SetPage(page);
	return true;
}

bool ibFormVisualDocument::IsCloseOnOwnerClose() const
{
	if (m_page.IsOk())
		return true;   // it stands in its owner's tab
	if (m_valueForm != nullptr)
		return m_valueForm->IsCloseOnOwnerClose();
	return true;
}

void ibFormVisualDocument::Modify(bool modify)
{
	if (m_valueForm != nullptr)
		m_valueForm->m_formModified = modify;

	if (modify != m_documentModified) {
		m_documentModified = modify;

		// The view puts the mark into the title.
		if (ibFormVisualEditView* const view = GetFirstView())
			view->OnChangeFilename();
	}
}

bool ibFormVisualDocument::Save()
{
	ibSourceDataObject* sourceObject = m_valueForm != nullptr ? m_valueForm->GetSourceObject() : nullptr;

	bool success = true;

	try {
		success = sourceObject != nullptr ? sourceObject->SaveModify() : true;
	}
	catch (const ibCoreException&) {
		// Every refusal — no right, a version conflict, the object's own OnWrite — was reported where it
		// happened, with its own reason (ProcessExceptionError hands it to the frame); saying it again here
		// puts one failure in the messages twice.
		success = false;
	}

	if (success)
		ibFormVisualDocument::Modify(false);

	// Refused is said: «save changes?» answered Yes keeps the form open when the object was not written.
	return success;
}

ibCommandProcessor* ibFormVisualDocument::GetCommandProcessor() const
{
	// While the form's active control is a document of its own, the undo is that document's.
	const ibValueFrame* const control = m_valueForm != nullptr ? m_valueForm->GetActiveControl() : nullptr;
	if (const ibView* const view = control != nullptr ? control->GetControlView() : nullptr)
		return view->GetDocument()->GetCommandProcessor();
	return ibDocument::GetCommandProcessor();
}

void ibFormVisualDocument::SetDocParent(ibDocument* docParent)
{
	ibDocument::SetDocParent(docParent);

	// Detached from its owner, the form lets go of the control that opened it.
	if (docParent == nullptr &&
		(m_valueForm != nullptr && m_valueForm->m_controlOwner != nullptr)) {
		m_valueForm->m_controlOwner->ControlDecrRef();
		m_valueForm->m_controlOwner = nullptr;
	}
}

ibView* ibFormVisualDocument::DoCreateView()
{
	return new ibFormVisualEditView(this);
}

//********************************************************************************************
//*                                    Registry lookups                                      *
//********************************************************************************************

ibUniqueKey ibFormVisualDocument::CreateFormUniqueKey(const ibBackendControlFrame* ownerControl, const ibSourceDataObject* sourceObject, const ibUniqueKey& formKey)
{
	if (formKey.isValid())
		return formKey;                          // 1. the key the caller set
	if (ownerControl != nullptr)
		return ownerControl->GetControlGuid();   // 2. the owner control's
	if (sourceObject != nullptr)
		return sourceObject->GetSourceGuid();    // 3. the object's
	return ibNewUniqueGuid;                      // 4. a new one
}

ibValueForm* ibFormVisualDocument::FindFormByUniqueKey(const ibBackendControlFrame* ownerControl, const ibSourceDataObject* sourceObject, const ibUniqueKey& formKey)
{
	return FindFormByUniqueKey(CreateFormUniqueKey(ownerControl, sourceObject, formKey));
}

ibValueForm* ibFormVisualDocument::FindFormByUniqueKey(const ibUniqueKey& formKey)
{
	if (!formKey.isValid())
		return nullptr;
	ibFormVisualDocument* const document = FindDocByUniqueKey(formKey);
	return document != nullptr ? document->GetValueForm() : nullptr;
}

ibValueForm* ibFormVisualDocument::FindFormByControlUniqueKey(const ibUniqueKey& formKey)
{
	if (!formKey.isValid())
		return nullptr;
	ibFormVisualDocument* const document = FindFormDocument([&formKey](const ibFormVisualDocument* visualDoc) {
		const ibControlFrame* const ownerControl = visualDoc->GetValueForm()->GetOwnerControl();
		return ownerControl != nullptr && formKey == ownerControl->GetControlGuid();
	});
	return document != nullptr ? document->GetValueForm() : nullptr;
}

ibValueForm* ibFormVisualDocument::FindFormBySourceUniqueKey(const ibUniqueKey& formKey)
{
	if (!formKey.isValid())
		return nullptr;
	ibFormVisualDocument* const document = FindFormDocument([&formKey](const ibFormVisualDocument* visualDoc) {
		const ibSourceDataObject* const sourceObject = visualDoc->GetValueForm()->GetSourceObject();
		return sourceObject != nullptr && formKey == sourceObject->GetSourceGuid();
	});
	return document != nullptr ? document->GetValueForm() : nullptr;
}

ibValueForm* ibFormVisualDocument::FindFormByGuid(const ibGuid& guid)
{
	if (!guid.isValid())
		return nullptr;
	// The key's guid — the stable identity UpdateFormUniqueKey finds a form by, whatever its key values.
	ibFormVisualDocument* const document = FindFormDocument([&guid](const ibFormVisualDocument* visualDoc) {
		return visualDoc->GetFormKey().GetGuid() == guid;
	});
	return document != nullptr ? document->GetValueForm() : nullptr;
}

void ibFormVisualDocument::RunIdleHandlers()
{
	for (ibFormVisualDocument* document : OpenFormDocuments()) {
		if (ibFormVisualEditView* const view = document->GetFirstView())
			view->OnIdle();
		document->GetValueForm()->RunIdleHandlers();
	}
}

ibFormVisualDocument* ibFormVisualDocument::FindDocByUniqueKey(const ibUniqueKey& formKey)
{
	return FindFormDocument([&formKey](const ibFormVisualDocument* visualDoc) {
		return visualDoc->CompareFormKey(formKey);
	});
}

bool ibFormVisualDocument::UpdateFormUniqueKey(const ibUniqueKeyPair& formKey)
{
	// Found by the STABLE identity — the instance guid the form's key shares with the object's manager — not by
	// the composite key: the key values change when a dimension is edited, and the form still holds the OLD ones
	// at this point. Writing the new ones onto the form is what this is for.
	ibFormVisualDocument* const document = FindFormDocument([&formKey](const ibFormVisualDocument* visualDoc) {
		return visualDoc->GetFormKey().GetGuid() == formKey.GetGuid();
	});
	if (document == nullptr)
		return false;
	document->GetValueForm()->m_formKey = formKey;
	return true;
}

// Every open form whose source shows the kind is updated, not the first found: a list is its own in every window
// (GetSourceGuid), and all of them show its register (GetTypeGuid).
void ibFormVisualDocument::UpdateFormByTypeGuid(const ibUniqueKey& typeGuid)
{
	if (!typeGuid.isValid())
		return;
	for (ibFormVisualDocument* document : OpenFormDocuments()) {
		ibValueForm* const form = document->GetValueForm();
		const ibSourceDataObject* const sourceObject = form->GetSourceObject();
		if (sourceObject != nullptr && typeGuid == sourceObject->GetTypeGuid())
			form->UpdateForm();
	}
}

// The forms are the ones open when the call came, held for the walk: a form a handler opens is not told by this call,
// and one an earlier handler closed is not told at all. A form whose module has no NotificationProcessing is passed by
// (CallAsEvent). A handler's failure goes to whoever sent the notification, as an event's does (#887).
void ibFormVisualDocument::NotifyForms(const ibString& name, const ibValue& parameter, const ibValue& source)
{
	std::vector<ibValuePtr<ibValueForm>> forms;
	for (ibFormVisualDocument* document : OpenFormDocuments())
		forms.emplace_back(document->GetValueForm());
	for (const ibValuePtr<ibValueForm>& form : forms) {
		const std::vector<ibFormVisualDocument*> open = OpenFormDocuments();
		if (std::find(open.begin(), open.end(), form->GetVisualDocument()) == open.end())
			continue;   // closed by a handler that ran before it
		ibValue eventName = name, eventParameter = parameter, eventSource = source;
		form->CallAsEvent(ibT("NotificationProcessing"), eventName, eventParameter, eventSource);
	}
}

//********************************************************************************************
//*                                          View                                            *
//********************************************************************************************

ibValueForm* ibFormVisualEditView::GetValueForm() const
{
	return m_document->GetValueForm();
}

bool ibFormVisualEditView::OnCreate(ibDocument* /*doc*/, long /*flags*/)
{
	// The form has opened — its beforeOpen / onOpen ran before its document was made (ibValueForm::CreateDocForm):
	// its controls are created. Nothing is drawn: the frame is written when a client asks for it (OnDraw).
	CreateVisualHost();
	return true;
}

void ibFormVisualEditView::OnDraw(ibDataNode& frame)
{
	// The key a client names this form by when it is not its tab's own — a cell of the start page.
	frame.SetValue(ibProtocol::ibForm::Key, GetValueForm()->GetFormKey().GetGuid().str());
	UpdateVisualHost(frame);
}

void ibFormVisualEditView::OnDrawTab(ibDataNode& tab) const
{
	if (m_document->GetPage().IsOk()) {
		tab.SetValue(ibProtocol::ibFrame::ibTab::Page, m_document->GetPage());
		return;
	}
	std::vector<ibFormVisualDocument::ibPage> pages;
	if (!m_document->GetPages(pages))
		return;
	ibDataNode& strip = tab.Child(ibProtocol::ibFrame::ibTab::Pages);
	ibMetaId place = 1;
	ibDataNode& form = strip.AddChild(0, place);
	form.SetValue(ibProtocol::ibFrame::ibTab::Title, ibGETTEXT_IN_CONTEXT("form page", "Main"));
	form.SetValue(ibProtocol::ibFrame::ibTab::Enabled, true);
	// …beside it nothing, until the object is written: there is nothing they could be of.
	const bool written = !GetValueForm()->GetSourceObject()->IsNewObject();
	for (const ibFormVisualDocument::ibPage& page : pages) {
		ibDataNode& node = strip.AddChild(0, ++place);
		node.SetValue(ibProtocol::ibFrame::ibTab::Page, page.m_page);
		node.SetValue(ibProtocol::ibFrame::ibTab::Title, page.m_title);
		node.SetValue(ibProtocol::ibFrame::ibTab::Enabled, written);
	}
}

bool ibFormVisualEditView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	if (event != ibProtocol::ibEvent::ibKind::Page)
		return false;
	m_document->ShowPage(args.GetValue<ibAppMetaId>(ibProtocol::ibEvent::Page));
	return true;
}

void ibFormVisualEditView::SetCaption(const ibString& strCaption)
{
	const ibValueForm* handler = m_document->GetValueForm();

	if (m_document->IsVisualDemonstrationDoc()) {
		if (strCaption.IsEmpty()) {
			const ibSourceDataObject* srcObject = handler->GetSourceObject();
			if (srcObject != nullptr) {
				const ibValueMetaObjectFormBase* creator = handler->GetFormMetaObject();
				const ibValueMetaObjectGenericData* genericObject = srcObject->GetSourceGenericObject();
				if (genericObject != nullptr) {
					m_document->SetTitle(genericObject->GetSynonym() + ibT(": ") + creator->GetSynonym());
					m_document->SetFilename(genericObject->GetFileName(), true);
				}
				else if (creator != nullptr) {
					m_document->SetTitle(creator->GetSynonym());
					m_document->SetFilename(creator->GetFileName(), true);
				}
			}
			else {
				const ibValueMetaObjectFormBase* creator = handler->GetFormMetaObject();
				if (creator != nullptr) {
					m_document->SetTitle(creator->GetSynonym());
					m_document->SetFilename(creator->GetFileName(), true);
				}
			}
		}
		else {
			m_document->SetTitle(strCaption);
			m_document->SetFilename(ibEmptyString, true);
		}
	}
	else if (strCaption.IsEmpty()) {
		const ibSourceDataObject* srcObject = handler->GetSourceObject();
		if (srcObject != nullptr && !m_document->IsVisualDemonstrationDoc()) {
			m_document->SetTitle(srcObject->GetSourceCaption());
			const ibValueMetaObjectGenericData* genericObject = srcObject->GetSourceGenericObject();
			if (genericObject != nullptr) {
				m_document->SetFilename(genericObject->GetFileName(), true);
			}
			else {
				m_document->SetFilename(srcObject->GetSourceCaption(), true);
			}
		}
		else {
			const ibValueMetaObjectFormBase* creator = handler->GetFormMetaObject();
			if (creator != nullptr && !m_document->IsVisualDemonstrationDoc()) {
				m_document->SetTitle(creator->GetSynonym());
				m_document->SetFilename(creator->GetFileName(), true);
			}
		}
	}
	else if (m_document != nullptr && !m_document->IsVisualDemonstrationDoc()) {
		m_document->SetTitle(strCaption);
		m_document->SetFilename(ibEmptyString, true);
	}
}

void ibFormVisualEditView::OnUpdate(ibView* /*sender*/)
{
	// The next frame drawn reads the form as it is; there is nothing kept to refresh.
}

ibView* ibFormVisualEditView::GetActiveControlView() const
{
	const ibValueForm* const form = GetValueForm();
	const ibValueFrame* const control = form != nullptr ? form->GetActiveControl() : nullptr;
	return control != nullptr ? control->GetControlView() : nullptr;
}

void ibFormVisualEditView::OnActivateView(bool activate, ibView* /*activeView*/, ibView* deactiveView)
{
	if (ibView* view = GetActiveControlView())
		view->OnActivateView(activate, view, deactiveView);
}

bool ibFormVisualEditView::OnClose(bool deleteFrame)
{
	// A COMPOSED form cannot close itself: it shows in its parent's frame, and only the parent takes it down.
	// THIS is where every teardown passes — the Close command, a forced close from the object, a manager sweep —
	// so refusing here is what keeps a composed part from ending up empty.
	const ibDocument* const document = GetDocument();
	if (document != nullptr && document->IsEmbedded() && !document->IsClosedByParent())
		return false;

	// The form's own handlers ran before this, in the work of its close (ibClientChildFrame::Close); a client leaving runs
	// none — nobody is there to answer.

	// A composed form's frame is its parent's: it is let go of, never taken down.
	if (document != nullptr && document->IsEmbedded())
		SetFrame(nullptr);

	return ibView::OnClose(deleteFrame);
}

void ibFormVisualEditView::OnClosingDocument()
{
	// The document is closing — whoever closes it (a tab, the client leaving): the controls are cleaned up
	// while it still holds the form, as the window host's teardown did.
	ClearVisualHost();
}
