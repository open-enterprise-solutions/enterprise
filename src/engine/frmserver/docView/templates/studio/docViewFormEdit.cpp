#include "docViewFormEdit.h"
#include "docViewComposerEdit.h"   // ibFetchComposerRequest — what a composition's panel asks
#include "backend/propertyManager/propertyObject.h"   // ibPropertyGate — a value set through the one door (SetProperty)

#include "backend/backend_exception.h"   // a form handed back that does not read whole is refused in words
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metaData.h"   // GetCompileCache — the form the application compiled, when it has one
#include "backend/metadataApplication.h"   // the session's application — the form's object is in it
#include "backend/session/session.h"
#include "backend/backend_picture.h"   // ibBackendPicture::SendPicture — a class's picture, by its id
#include "core/diagnostics/journal.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/client/clientFrame.h"         // ibClientFrame::ShowProperties — the form's object's rows, in the inspector
#include "frmserver/client/propertyInspector.h"   // a control's rows, as the studio's inspector writes them
#include "frmserver/visualView/controlCtor.h"     // ibCtorControlTypeBase::IsControlSystem — not offered to place
#include "frmserver/visualView/ctrl/formAttribute.h"   // ibFormAttributeValue — an attribute's rows (FetchProperties)
#include "frmserver/visualView/ctrl/formCommand.h"     // ibFormCommandValue — a form command's
#include "frmserver/visualView/layers/commandBar.h"   // ibValueCommandBar — a control's command bar, its rows
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibFormDesigner, ibProtocol::ibView::ibModule

namespace {

// THE FORM AS ITS OBJECT HOLDS IT, read into `form` — opened by it, and taken back to it.
// ⭐⭐ EMPTY IS NOT BROKEN — IT IS NEW, and it is built from its kind (the desktop editor's, where it says why).
bool ReadStoredForm(const ibValueMetaObjectFormBase& creator, ibValueForm& form)
{
	if (!creator.GetFormData().IsEmpty())
		return creator.LoadFormData(&form);
	form.BuildForm(creator.GetTypeForm());
	return true;
}

} // namespace

// ----------------------------------------------------------------------------
// ibFormDesignView implementation
// ----------------------------------------------------------------------------

bool ibFormDesignView::OnCreate(ibDocument* doc, long flags)
{
	if (!ibModuleTextView::OnCreate(doc, flags))
		return false;
	return LoadForm();
}

void ibFormDesignView::OnClosingDocument()
{
	// The document is closing — the controls are cleaned up while the view still holds the form.
	ClearVisualHost();
}

void ibFormDesignView::OnDraw(ibDataNode& frame)
{
	ibModuleTextView::OnDraw(frame);

	// The card's title — the desktop host's SetCaption: the form's caption, else the object's synonym and the form's,
	// else the form's. The object is the form's main attribute's (GetMetaObject — in the studio, by its type).
	if (m_valueForm == nullptr)
		return;
	ibString caption = m_valueForm->GetCaption();
	if (caption.IsEmpty()) {
		const ibValueMetaObjectFormBase* const metaFormObject = m_valueForm->GetFormMetaObject();
		const ibValueMetaObjectGenericData* const genericObject = m_valueForm->GetMetaObject();
		if (genericObject != nullptr && metaFormObject != nullptr)
			caption = genericObject->GetSynonym() + ibT(": ") + metaFormObject->GetSynonym();
		else if (metaFormObject != nullptr)
			caption = metaFormObject->GetSynonym();
	}
	if (!frame.FindChild(ibProtocol::ibView::State))
		return;
	ibDataNode* const state = &frame.Child(ibProtocol::ibView::State);   // the one there
	state->SetValue(ibProtocol::ibView::ibFormDesigner::Caption, caption);

	// ⭐ WHAT THE TAB IS OPENED WITH RIDES THE FRAME THAT OPENS IT — once (Opening): the form, the classes and the module's
	// text, as its Text fetch answers them. The client makes the editor without asking.
	if (m_openingDrawn) {
		// ⭐ …AND THE FORM AGAIN, WHOLE, WHEN THE APPLICATION UNDER IT CHANGED SINCE THE CLIENT WAS HANDED IT (Redraw) —
		// compared as the tab is drawn, which only the active one is: a field's type, its attribute's in another tab, is
		// in what the client holds — its canvas, its controls' rows — as it was drawn. Not compared, the tab showed the type
		// the field had when it was opened until it was opened again (2026-12-17).
		const ibMetaData* const metaData = m_valueForm->GetMetaData();
		if (metaData != nullptr && metaData->GetFactoryCountChanges() != m_formVersion) {
			UpdateControl(m_valueForm);
			WriteForm(state->Child(ibProtocol::ibView::ibFormDesigner::Redraw));
		}
		return;
	}
	m_openingDrawn = true;
	ibDataNode request;
	request.SetValue(ibProtocol::ibView::ibFormDesigner::Kind, static_cast<std::int32_t>(ibProtocol::ibView::ibModule::ibRequest::Text));
	Fetch(request, state->Child(ibProtocol::ibView::ibFormDesigner::Opening));

	// …and the form's object's rows, which its Code page shows in the inspector (the tree's row it was opened from): the
	// application's tree names it by tab 0; an external file's tree is a tab of its own, and its page reads them.
	ibValueMetaObject* const metaObject = GetDocument()->GetMetaObject();
	ibClientFrame* const clientFrame = ibClientFrame::GetFrame();
	if (metaObject != nullptr && clientFrame != nullptr
		&& metaObject->GetMetaData() == clientFrame->GetSession()->GetMetaData())
		clientFrame->ShowProperties(metaObject, 0);
}

bool ibFormDesignView::Fetch(const ibDataNode& request, ibDataNode& response)
{
	// ⭐ A FORM CHANGED HERE IS WRITTEN INTO ITS METAOBJECT AT ONCE, as a Change writes it (OnClientEvent) — one a door
	// changed, one the request handed: the client takes the form it is answered as the one held, and hands it no more.
	// A form not editable is not written.
	const auto written = [this](bool changed) {
		ibMetaDocument* const document = GetDocument();
		const ibValueMetaObjectFormBase* const creator =
			document != nullptr ? document->ConvertMetaObjectToType<ibValueMetaObjectFormBase>() : nullptr;
		if (changed && creator != nullptr && creator->IsEditable()) {
			SaveForm();
			document->Modify(true);
		}
		return changed;
	};

	// Asked about a form the client edited and has not handed (a control's state over its edit, a layer's edit) — it is
	// loaded first. One about the form as it stands carries none: the client handed it as it drew it (Change).
	if (const auto form = request.FindChild(ibProtocol::ibView::ibFormDesigner::Form)) {
		ibJournalStopwatch loading;
		loading.Resume();
		if (!written(LoadForm(*form)))
			return false;
		loading.Pause();
		ibJournalInfo(ibT("client"), ibT("      the form handed back loaded %lld ms"), loading.Ms());
	}

	const std::int32_t kind = request.GetValue<std::int32_t>(ibProtocol::ibView::ibFormDesigner::Kind);
	switch (static_cast<ibProtocol::ibView::ibFormDesigner::ibRequest>(kind)) {
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Control:        return written(FetchControl(request, response));
	case ibProtocol::ibView::ibFormDesigner::ibRequest::BoundControl:   return written(FetchBoundControl(request, response));
	case ibProtocol::ibView::ibFormDesigner::ibRequest::CommandControl: return written(FetchCommandControl(request, response));
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Rows:           return FetchRows(request, response);
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Composition:    return FetchComposition(request, response);
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Editor:         return FetchEditor(request, response);
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Attribute:      return written(FetchAttribute(request, response));
	case ibProtocol::ibView::ibFormDesigner::ibRequest::FormCommand:    return written(FetchFormCommand(request, response));
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Properties:     return FetchProperties(request, response);
	case ibProtocol::ibView::ibFormDesigner::ibRequest::Form:           WriteForm(response); return true;
	default:
		break;
	}

	// …AND A COMPOSITION AN ATTRIBUTE HOLDS, as its cell's window asks the application (ibPropertyDataComposition): the
	// fields of its query, of a reference's targets, of a dynamic list — the composer tab's own requests, over the form's
	// application.
	switch (static_cast<ibProtocol::ibView::ibComposer::ibRequest>(kind)) {
	case ibProtocol::ibView::ibComposer::ibRequest::Fields:
	case ibProtocol::ibView::ibComposer::ibRequest::Expand:
	case ibProtocol::ibView::ibComposer::ibRequest::Source: {
		const ibMetaDocument* const document = GetDocument();
		const ibValueMetaObject* const metaObject = document != nullptr ? document->GetMetaObject() : nullptr;
		return ibFetchComposerRequest(request, response, metaObject != nullptr ? metaObject->GetMetaData() : nullptr);
	}
	default:
		break;
	}

	if (static_cast<ibProtocol::ibView::ibModule::ibRequest>(kind) != ibProtocol::ibView::ibModule::ibRequest::Text)
		return ibModuleTextView::Fetch(request, response);

	if (!ibModuleTextView::Fetch(request, response))
		return false;
	WriteForm(response);
	WriteClasses(response);
	return true;
}

bool ibFormDesignView::FetchProperties(const ibDataNode& request, ibDataNode& response)
{
	// The rows of an attribute, of a form command, as the inspector writes them — the client's holder of it shows them.
	const ibFormId attributeId = request.GetValue<ibFormId>(ibProtocol::ibView::ibFormDesigner::Attribute);
	const ibFormId commandId = request.GetValue<ibFormId>(ibProtocol::ibView::ibFormDesigner::FormCommand);
	// …and of a value table's column of an attribute (Column): the column is the property object.
	const ibMetaId columnId = request.GetValue<std::int32_t>(ibProtocol::ibView::ibFormDesigner::Column);
	ibPropertyObject* object = nullptr;
	if (attributeId.IsOk() && columnId != 0)
		object = FindColumnById(m_valueForm->FindAttributeById(attributeId), columnId);
	else if (attributeId.IsOk())
		object = m_valueForm->FindAttributeById(attributeId);
	else if (commandId.IsOk())
		object = m_valueForm->FindFormCommandById(commandId);
	if (object == nullptr)
		return false;

	ibPropertyInspector inspector;
	inspector.SelectObject(object, attributeId.IsOk() ? attributeId : commandId, 0);
	inspector.OnDraw(response);
	if (columnId != 0)
		response.SetValue(ibProtocol::ibView::ibFormDesigner::Column, static_cast<std::int32_t>(columnId));
	return true;
}

bool ibFormDesignView::FetchRows(const ibDataNode& request, ibDataNode& response)
{
	ibValueFrame* const control = m_valueForm->FindControlById(request.GetValue<ibFormId>(ibProtocol::ibView::ibFormDesigner::Control));
	if (control == nullptr)
		return false;
	// …and the control as the form so edited draws it — its State is the server's (enabled with its form, shown where
	// available and bound): what an edit of the client's changes there, the client does not decide. A class's shape
	// (WriteClasses): Node, Controls.
	ibDataNode& drawn = response.Child(ibProtocol::ibView::ibFormDesigner::Node);
	drawn = ibDataNode(control->GetClassType(), control->GetControlId());
	RefreshControl(control, drawn);
	// Its rows — its sizer item's among them, attached.
	WriteRows(control, response.Child(ibProtocol::ibView::ibFormDesigner::Controls));
	return true;
}

bool ibFormDesignView::FetchEditor(const ibDataNode& request, ibDataNode& response)
{
	// What a control's property's editor reads beside its row, as the editor opens — the property's to write, its editor
	// the reader (GetProtocolValue); the row carries what the cell shows.
	ibValueFrame* const control = m_valueForm->FindControlById(request.GetValue<ibFormId>(ibProtocol::ibView::ibFormDesigner::Control));
	ibProperty* const property = control != nullptr
		? control->GetProperty(request.GetValue<ibString>(ibProtocol::ibView::ibFormDesigner::Name)) : nullptr;
	return property != nullptr && property->GetProtocolValue(response, ibProperty::ibReader::Editor);
}

bool ibFormDesignView::SetProperty(ibPropertyObject* object, const ibDataNode& request)
{
	const ibString name = request.GetValue<ibString>(ibProtocol::ibView::ibFormDesigner::Name);
	auto value = request.FindProperty(ibProtocol::ibView::ibFormDesigner::Value);
	if (!value)
		value = request.FindField(ibProtocol::ibView::ibFormDesigner::Value);
	if (object == nullptr || !value)
		return false;

	// ⭐ THROUGH THE ONE DOOR (ibPropertyGate), as MCP and the metadata's inspector set a value: the owner asked with the
	// value as the property read it, whatever its kind — this door asked a string alone, and a field's View, a number,
	// went past the field's veto (2026-11-23: a Gauge set on a String) — then set, the owner told, and the change carried
	// up to the holder (OnChildChanged): a list's Source makes the list anew over it, its main table and its columns. An
	// event — the handler a form command runs (Action) — through the event's pair.
	if (ibEvent* const event = object->GetEvent(name))
		return ibPropertyGate::SetEvent(event->GetPropertyObject(), event, *value);

	// …any other property, its own owner's — the attribute's, or its value's (a dynamic list's Source).
	ibProperty* const property = object->GetProperty(name);
	return property != nullptr && ibPropertyGate::SetValue(property->GetPropertyObject(), property, *value);
}

bool ibFormDesignView::LoadForm()
{
	ibMetaDocument* const document = GetDocument();
	const ibValueMetaObjectFormBase* const creator =
		document != nullptr ? document->ConvertMetaObjectToType<ibValueMetaObjectFormBase>() : nullptr;

	if (creator == nullptr)
		return false;

	const ibMetaData* metaData = creator->GetMetaData();
	ibASSERT(metaData);

	ibValueForm* compiledForm = nullptr;
	auto* cc = metaData->GetCompileCache();
	if (cc && cc->FindCompileModule(creator, compiledForm)) {
		m_valueForm = compiledForm;
	}
	else {
		m_valueForm = new ibValueForm(ibFormRequest(), creator, nullptr);

		if (!ReadStoredForm(*creator, *m_valueForm)) {
			m_valueForm = nullptr;
			ibJournalWarning(ibT("studio"), _("Form editor: the form \"%s\" could not be loaded (its stored data is unreadable)."),
				creator->GetName().c_str());
			return false;
		}
	}

	if (m_valueForm == nullptr) {
		ibJournalWarning(ibT("studio"), _("Form editor: the form \"%s\" could not be opened."), creator->GetName().c_str());
		return false;
	}

	// first create control
	CreateVisualHost();
	return true;
}

void ibFormDesignView::GetStandartProcedures(ibStandartProcedureList& list) const
{
	if (m_valueForm == nullptr)   // its form did not load (LoadForm): the module's own
		ibModuleTextView::GetStandartProcedures(list);
	else
		m_valueForm->GetStandartProcedures(list);
}

bool ibFormDesignView::LoadForm(const ibDataNode& node)
{
	if (m_valueForm == nullptr)
		return false;

	// The desktop's LoadForm over the node: the controls held go first, the form reads its own (its attributes and its
	// commands with it) and builds its children anew (LoadNode), its names made again.
	ibDataNode handed = node;
	ClearVisualHost();
	for (unsigned int idx = m_valueForm->GetChildCount(); idx > 0; idx--) {
		if (ibValueFrame* const child = m_valueForm->GetChild(idx - 1))
			m_valueForm->RemoveChild(child);
	}
	const ibValueMetaObjectFormBase* const creator = m_valueForm->GetFormMetaObject();
	try {
		if (!m_valueForm->LoadNode(handed))
			ibBackendException::Error(_("Form editor: the form \"%s\" handed back could not be read whole."),
				creator != nullptr ? creator->GetName() : ibString());
	}
	catch (...) {
		// ⚠ ONE THAT DOES NOT READ WHOLE TAKES NOTHING OF THE FORM WITH IT: the form is read again as its object holds it,
		// where every change is written as it is made, and the person is told — the edit is not in it. Left as far as it had
		// been read, it was a form without its controls, the next door saved that, and only the journal knew (2026-12-23).
		if (creator != nullptr)
			ReadStoredForm(*creator, *m_valueForm);
		m_valueForm->InvalidateNames();
		CreateVisualHost();
		throw;
	}
	m_valueForm->InvalidateNames();
	CreateVisualHost();
	return true;
}

bool ibFormDesignView::SaveForm()
{
	ibMetaDocument* const document = GetDocument();
	ibValueMetaObjectFormBase* const creator =
		document != nullptr ? document->ConvertMetaObjectToType<ibValueMetaObjectFormBase>() : nullptr;

	if (creator != nullptr && m_valueForm != nullptr)
		creator->SaveFormData(m_valueForm);

	return true;
}

void ibFormDesignView::WriteForm(ibDataNode& response)
{
	if (m_valueForm == nullptr)
		return;

	// The form as it stands — drawn anew where it changed since it was last written: a control added (CreateControl) or
	// updated; the whole of it when the door that changed it marked the form (FetchAttribute, FetchFormCommand), and when
	// it was loaded (LoadForm). Marked whole here, every control's state was read again at every control dropped.
	UpdateVisualHost(response.Child(ibProtocol::ibView::ibFormDesigner::Form));

	// …and the trees beside it — its attributes, its commands.
	ibJournalStopwatch attributes, commands;
	attributes.Resume();
	FillAttributeTree(response.Child(ibProtocol::ibView::ibFormDesigner::AttributeTree));
	attributes.Pause();
	commands.Resume();
	FillCommandTree(response.Child(ibProtocol::ibView::ibFormDesigner::CommandTree));
	commands.Pause();
	ibJournalInfo(ibT("client"), ibT("      the form's attribute tree written %lld ms, its command tree %lld ms"),
		attributes.Ms(), commands.Ms());

	// …at the version of the application it was drawn at — the client holds it so from here (OnDraw compares it).
	if (const ibMetaData* const metaData = m_valueForm->GetMetaData())
		m_formVersion = metaData->GetFactoryCountChanges();
}

namespace {

// The classes a control adds in itself from its menu — the old desktop's PrepareDefaultMenu (notebook, table box,
// column group), its items' titles as they were.
struct ibControlMenuItem {
	const char* control;
	const char* added;
	const char* title;
};

const ibControlMenuItem s_controlMenu[] = {
	{ ibProtocol::ibForm::ibType::Pages,        ibProtocol::ibForm::ibType::Page,         ibTRANSLATE("Add page") },
	{ ibProtocol::ibForm::ibType::Table,        ibProtocol::ibForm::ibType::TableColumn,  ibTRANSLATE("Add column") },
	{ ibProtocol::ibForm::ibType::Table,        ibProtocol::ibForm::ibType::ColumnLayout, ibTRANSLATE("Add column group") },
	{ ibProtocol::ibForm::ibType::ColumnLayout, ibProtocol::ibForm::ibType::TableColumn,  ibTRANSLATE("Add column") },
	{ ibProtocol::ibForm::ibType::ColumnLayout, ibProtocol::ibForm::ibType::ColumnLayout, ibTRANSLATE("Add column group") },
};

// The rows of each command and submenu under `holder` (a bar, a submenu), at any depth, into `rows` — each by its name,
// one namespace on the bar.
void WriteCommandBarRows(const ibValueLayerObject* holder, ibFormId controlId, ibDataNode& rows)
{
	for (unsigned int idx = 0; idx < holder->GetChildCount(); idx++) {
		ibValueLayerObject* const child = holder->GetChild(idx);
		ibDataNode& childRows = rows.AddChild(0, 0);
		childRows.SetValue(ibProtocol::ibView::ibFormDesigner::Name, child->GetName());
		ibPropertyInspector inspector;
		inspector.SelectObject(child, controlId, 0);
		inspector.OnDraw(childRows);
		if (child->IsLayerContainer())
			WriteCommandBarRows(child, controlId, rows);
	}
}

// …and a new one's rows, `key` — those of `added`, which the bar makes to be written and takes off again — with the node
// it is (Node), of its type: the client adds it in the control's node as it is.
void WriteCommandBarTemplate(ibValueCommandBar* bar, ibValueLayerObject* added, ibFormId controlId, ibDataNode& described, const char* key)
{
	ibDataNode& rows = described.Child(key);
	ibPropertyInspector inspector;
	inspector.SelectObject(added, controlId, 0);
	inspector.OnDraw(rows);
	ibDataNode& node = rows.Child(ibProtocol::ibView::ibFormDesigner::Node);
	node.SetClsid(added->GetClassType());
	added->WriteData(node);
	bar->RemoveChild(added);
}

} // namespace

void ibFormDesignView::WriteClasses(ibDataNode& response)
{
	// The classes a control may be made of, with their pictures — the editor's palette and its trees' icons; one the
	// desktop did not offer to place (IsControlSystem — a page, a column) is not Visible. Each is made by the
	// server (Control — its palette, its paste), so nothing of one is written but what is shown.
	ibDataNode& classes = response.Child(ibProtocol::ibView::ibFormDesigner::Classes);
	for (const ibCtorAbstractType* ctor : ibValue::GetListCtorsByType(ibCtorObjectType::ibCtorObjectType_object_control)) {
		const ibString className = ctor->GetClassName();
		ibDataNode& described = classes.AddChild(0, 0);
		described.SetValue(ibProtocol::ibView::ibFormDesigner::Name, className);
		described.SetValue(ibProtocol::ibView::ibFormDesigner::Picture, ibBackendPicture::SendPicture(ctor->GetClassType()));
		const ibCtorControlTypeBase* const controlCtor = dynamic_cast<const ibCtorControlTypeBase*>(ctor);
		if (controlCtor == nullptr)
			continue;
		described.SetValue(ibProtocol::ibView::ibFormDesigner::Type, controlCtor->GetTypeControlName());

		// …its menu made once: Child adds a node each time it is called (a table's "Add column" was lost to its group's).
		ibDataNode* menu = nullptr;
		for (const ibControlMenuItem& item : s_controlMenu) {
			if (className != item.control)
				continue;
			if (menu == nullptr)
				menu = &described.Child(ibProtocol::ibView::ibFormDesigner::Menu);
			ibDataNode& entry = menu->AddChild(0, 0);
			entry.SetValue(ibProtocol::ibView::ibFormDesigner::Name, ibString(item.added));
			entry.SetValue(ibProtocol::ibView::ibFormDesigner::Title, ibGetTranslation(item.title));
		}

		if (controlCtor->IsControlSystem())
			described.SetValue(ibProtocol::ibView::ibFormDesigner::Visible, false);
	}
}

void ibFormDesignView::WriteRows(ibValueFrame* control, ibDataNode& controls)
{
	// What its state hides not sent (OnRefresh); no Tab: an edit of them is the client's.
	ibDataNode& described = controls.AddChild(0, 0);
	described.SetValue(ibProtocol::ibView::ibFormDesigner::Control, control->GetControlId());
	{
		ibPropertyInspector inspector;
		inspector.SelectObject(control, control->GetControlId(), 0);
		inspector.OnDraw(described);
	}

	// …and its command bar's — the desktop's "Command interface" node: the bar's rows, each command's and submenu's of it
	// at any depth by its name (Items — what its command is called, its picture: the desktop's inspector read them off the
	// command itself), and a new command's and a new submenu's with the node each is (AddCommandItem, AddSubmenu). They
	// are the client's to add, in the control's node; one made here to be written is taken off again.
	if (control->HasCommandBar()) {
		ibValueCommandBar* const bar = control->GetCommandBar();
		ibDataNode& barRows = described.Child(ibProtocol::ibView::ibFormDesigner::CommandBar);
		{
			ibPropertyInspector inspector;
			inspector.SelectObject(bar, control->GetControlId(), 0);
			inspector.OnDraw(barRows);
		}
		WriteCommandBarRows(bar, control->GetControlId(), barRows.Child(ibProtocol::ibView::ibFormDesigner::Items));
		WriteCommandBarTemplate(bar, bar->AddCommandItem(), control->GetControlId(), described, ibProtocol::ibView::ibFormDesigner::CommandBarItem);
		WriteCommandBarTemplate(bar, bar->AddSubmenu(), control->GetControlId(), described, ibProtocol::ibView::ibFormDesigner::CommandBarSubmenu);
	}
}

bool ibFormDesignView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	// A CELL'S "..." over this tab — a filter value of an attribute's list settings: chosen by the frame, through the
	// form's application (ibClientFrame::ChooseValue).
	if (event == ibProtocol::ibEvent::ibKind::Select) {
		const ibValueMetaObject* const metaObject = GetDocument()->GetMetaObject();
		ibClientFrame::GetFrame()->ChooseValue(args, metaObject != nullptr ? metaObject->GetMetaData() : nullptr);
		return true;
	}

	const auto form = args.FindChild(ibProtocol::ibView::ibFormDesigner::Form);
	if (!form)
		return ibModuleTextView::OnClientEvent(event, args);

	// The form tested — as it stands on the client, shown as the runtime shows it (the desktop's TestForm).
	if (event == ibProtocol::ibEvent::ibKind::Command &&
		static_cast<ibProtocol::ibView::ibModule::ibCommand>(args.GetValue<std::int32_t>(ibProtocol::ibView::ibModule::Id)) == ibProtocol::ibView::ibModule::ibCommand::TestForm) {
		if (!LoadForm(*form))
			return false;
		// Down to the doc/view side explicitly: ibMetaDocument IS-A ibBackendMetaDocument AND an ibDocument, so both
		// ShowForm overloads would match it equally well.
		return m_valueForm->ShowForm(static_cast<ibDocument*>(GetDocument()), false);
	}
	if (event != ibProtocol::ibEvent::ibKind::Change)
		return ibModuleTextView::OnClientEvent(event, args);

	ibMetaDocument* const document = GetDocument();
	const ibValueMetaObjectFormBase* const creator =
		document != nullptr ? document->ConvertMetaObjectToType<ibValueMetaObjectFormBase>() : nullptr;
	if (creator == nullptr || !creator->IsEditable() || !LoadForm(*form))
		return false;

	// …and written into its metaobject at once, the application modified: it is saved from its tree too, past this
	// document.
	SaveForm();
	document->Modify(true);
	return true;
}

// ----------------------------------------------------------------------------
// ibFormDesignDocument implementation
// ----------------------------------------------------------------------------

bool ibFormDesignDocument::Save()
{
	// The server's save writes the application without asking the document (ibMetaDocument::Save) — so the form goes
	// into its metaobject first, as the desktop's did on save.
	if (ibFormDesignView* const view = GetFirstView())
		view->SaveForm();
	return ibModuleTextDocument::Save();
}

ibFormDesignView* ibFormDesignDocument::GetFirstView() const
{
	return dynamic_cast<ibFormDesignView*>(ibModuleTextDocument::GetFirstView());
}
