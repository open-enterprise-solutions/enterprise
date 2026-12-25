////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : frame action
////////////////////////////////////////////////////////////////////////////

#include "form.h"
#include "backend/appData.h"
#include "backend/srcDataObject.h"        // ibSourceDataObject COMPLETE — the dynamic_cast<ibStandardCommandSource*>(GetSourceObject())
#include "core/picturePredefined.h"    // g_pic*FormCLSID — the form-level chrome commands
#include "backend/metaCollection/partial/commonObject.h"   // ibValueRecordDataObjectRef — the object a form reads again
#include "backend/session/session.h"        // ibSession::CurrentFrame — whom the question goes to
#include "backend/backend_mainFrame.h"
#include "protocol/protocol.h"              // ibStyle — the question's buttons and the one pressed

enum
{
	enClose = 10000,
	enUpdate,
	enHelp,

	enChange,
	enRead,
};

//****************************************************************************
//*                              actionData                                     *
//****************************************************************************

// Find WHERE the form's MAIN attribute currently lives — the control that reports IsMainSourceBound (its WHOLE
// binding IS the main attribute). Asks the BASE virtual ibValueFrame::IsMainSourceBound (false by default; a view
// bound single-hop to the main attribute overrides it) — no per-type cast. "Search by source": move the main
// attribute from table-1 to table-2 and the very next walk finds table-2, because IsMainSourceBound re-reads the
// holder's Main flag live. Never cached — nothing to go stale in the studio. null on an object form. Among the controls
// under `top`, not `top` itself — a form is never its own command view — so a const form finds it too.
static ibValueFrame* FindMainCommandView(const ibValueFrame* top)
{
	for (unsigned int idx = 0; idx < top->GetChildCount(); idx++) {
		ibValueFrame* const child = top->GetChild(idx);
		if (child->IsMainSourceBound())
			return child;
		if (ibValueFrame* const found = FindMainCommandView(child))
			return found;
	}
	return nullptr;
}

// The form's command provider — ALWAYS an ibStandardCommandSource: the main data VIEW (a control that IS-A
// ibStandardCommandSource via ibValueFrame, adapting its dumb ibStandardCommandTabular model — view-state band + current
// row + dispatch), or — an object form — the self-commanding source object itself (both ibSourceDataObject and
// ibStandardCommandSource). The form NEVER touches the dumb ibStandardCommandTabular directly: composing/dispatching
// table commands is the view's own job.
ibStandardCommandSource* ibValueForm::GetCommandProvider()
{
	if (ibValueFrame* mainView = FindMainCommandView(this))
		return mainView;   // ibValueFrame IS-A ibStandardCommandSource
	return dynamic_cast<ibStandardCommandSource*>(ibValueForm::GetSourceObject());
}

// What a typed command of the form runs on, named as a source names its record — from where its commands are served:
// the command view's source view (a table: the row it stands on), else the form's object.
ibValue* ibValueForm::GetSourceReference() const
{
	if (const ibValueFrame* const view = FindMainCommandView(this))
		return view->GetSourceView()->GetSourceReference();
	const ibSourceDataObject* const source = ibValueForm::GetSourceObject();
	return source != nullptr ? source->GetSourceReference() : nullptr;
}

ibValueForm::ibStandardCommandSet ibValueForm::GetStandardCommands(const ibFormType& formType)
{
	ibStandardCommandSet actionData(this);

	// The form is a WRAPPER: it surfaces its command provider's set, then adds the form-level chrome. The
	// provider distributes internally (a tablebox: its own view-state band vs its model's object commands).
	// Their keys stay theirs, not copied (AppendFrom); the window's own, added below, have theirs (Update — F5).
	if (ibStandardCommandSource* provider = GetCommandProvider())
		actionData.AppendFrom(provider->GetStandardCommands(formType));

	// ⭐ A RULE OFF THE SUBJECT'S VERBS. What the provider gave is about the DATA (compose it, post
	// it, add a row); what follows is about the WINDOW. Run together they read as one list of
	// equals, and the eye has to know the vocabulary to tell them apart (Max, 2026-08-20: "and
	// there is no separator").
	// ⭐ …AND THE OBJECT READ AGAIN, the last of them (#946): what the form shows is the object's, as it stands in the
	// database now — after a write met a newer version, or something else wrote it. An object not written yet has
	// nothing to read: shown, not run.
	if (FindMainCommandView(this) == nullptr) {
		if (const ibValueRecordDataObjectRef* const object = dynamic_cast<const ibValueRecordDataObjectRef*>(GetSourceObject()))
			actionData.AddAction(ibT("Read"), _("Read again"), enRead).SetModify(false).SetEnabled(!object->IsNewObject());
	}

	if (actionData.GetCount() > 0)
		actionData.AddSeparator();

	// Form chrome is navigation / view — never data-modifying — so it stays live in a view-only form.
	actionData.AddAction(ibT("Close"), _("Close"), g_picCloseFormCLSID, false, enClose).SetModify(false);
	actionData.AddAction(ibT("Update"), _("Update"), g_picUpdateFormCLSID, false, enUpdate).SetModify(false).SetShortcut(ibT("F5"));
	actionData.AddAction(ibT("Help"), _("Help"), g_picHelpFormCLSID, false, enHelp).SetModify(false);

	actionData.AddSeparator();
	actionData.AddAction(ibT("Change"), _("Change form"), g_picChangeFormCLSID, false, enChange).SetModify(false);

	return actionData;
}

void ibValueForm::CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm)
{
	if (appData->StudioMode()) {
		return;
	}

	switch (lNumAction)
	{
	case enClose:
		CloseForm();
		break;
	case enUpdate:
		UpdateForm();
		break;
	case enHelp:
		HelpForm();
		break;
	case enChange:
		ChangeForm();
		break;
	case enRead:
		// What was changed and not written is lost, so a person is asked first; code that reads again does not ask.
		if (IsModified()) {
			namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
			ibBackendDocFrame* const frame = ibSession::CurrentFrame();
			if (frame == nullptr || frame->ShowModalMessage(_("The changes will be lost. Read the object again?"),
				_("Question"), style::Yes | style::No | style::IconQuestion) != style::Yes)
				break;
		}
		ReadForm();
		break;
	default:
		// Not a form-level id — hand it to the command provider. A tablebox routes it internally (a view-state
		// Command_* or down to its model's CallAsCommand with the front-owned row); an object source runs its
		// own object command.
		if (ibStandardCommandSource* provider = GetCommandProvider())
			provider->CallAsAction(lNumAction, srcForm);
		break;
	}
}

// The search field of the form's bar is its command view's, passed on as its commands are — an object form has none.
bool ibValueForm::HasSearch() const
{
	const ibValueFrame* const view = FindMainCommandView(this);
	return view != nullptr && view->HasSearch();
}

const ibString& ibValueForm::GetSearchText() const
{
	const ibValueFrame* const view = FindMainCommandView(this);
	return view != nullptr ? view->GetSearchText() : ibEmptyString;
}

void ibValueForm::SetSearchText(const ibString& text)
{
	if (ibValueFrame* const view = FindMainCommandView(this))
		view->SetSearchText(text);
}
