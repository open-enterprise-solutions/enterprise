#include "commandReceiver.h"

#include <vector>
#include "frmserver/visualView/ctrl/frame.h"        // ibValueFrame — CallAsAction / GetStandardCommands / GetOwnerForm / GetSourceView
#include "frmserver/visualView/ctrl/form.h"         // ibValueForm — the gate (CallAsEvent); IS-A ibBackendValueForm
#include "frmserver/visualView/ctrl/formCommand.h"   // ibFormCommandValue — a form command resolved BY ID (caption / Action)
#include "frmserver/visualView/visualHost.h"         // ibFormVisualDocument — the form's object written before a command runs on it
#include "backend/backend_mainFrame.h"               // …the person asked first
#include "backend/session/session.h"
#include "protocol/protocol.h"                       // ibStyle — the question's buttons
#include "backend/metaCollection/metaCommandObject.h" // ibValueMetaObjectCommand — the leaf command
#include "backend/metaCollection/metaObject.h"     // g_metaCommandCLSID
#include "backend/backend_picture.h"                // ibBackendPicture::GetServerPicture (every command's picture)
#include "backend/srcDataObject.h"                  // ibSourceDataObject — a source view (GetSourceReference: the command parameter)
#include "core/description/typeDescription.h"                // ibTypeDescription::GetClsidList (command parameter type)
#include "backend/system/value/valueType.h"         // ibValueTypeDescription::AllowValue — a barrier parameter takes its members
#include "backend/compiler/value.h"                 // ibValue (the resolved command parameter)
#include "backend/backend_command.h"              // ibBackendCommandSender::ResolveCommandPath — the SERVER walk (starts on the form)
#include "frmserver/visualView/layers/commandBar.h" // GatherFormCommands / ibCommandSourceEntry — reliable fallback for WalkCommand

// The command PARAMETER, resolved FROM WHERE IT WAS PRESSED — a "parameterizable" command (its Parameter type names a
// reference) runs ON the record the SOURCE VIEW it was pressed on names (GetSourceView → GetSourceReference): a table's
// bar its table's current row, the form's bar or a button the form's — its object's reference, or its main table's
// current row's. Among tens of tables, each linked to the next, the one whose bar was pressed answers. A non-reference
// (untyped) command takes no parameter. Answers whether the command runs, `out` filled with what it runs on; the caller
// hands it to the command as CommandParameter.
// A typed command with NOTHING to run on — a list with no row — is not run at all: pressed, it does nothing, where its
// handler was handed Undefined and a print module failed on `Ref.Number` ("a variable is not an aggregate object").
//
// ⭐ AND IT RUNS ON WHAT THE BASE HOLDS. Pressed on the form's own object with changes not written, it asks for them to be
// written first, as a closing form does; No - it is not run. A new object had no reference to run on at all: the command
// got an empty one and failed deep in its module (Max, 2026-12-30, a time sheet printed before it was written).
static bool ResolveCommandParameter(const ibValueForm* gate, const ibSourceDataObject* source, const ibValueMetaObjectCommand* cmd, ibValue& out)
{
	const ibTypeDescription& paramType = cmd->GetParameterType();
	if (!paramType.ContainKind(ibClassKind_Reference))
		return true;    // untyped / primitive-typed command — runs with no parameter
	if (source == nullptr)
		return false;

	// The parameter type is asked of THAT value.
	//
	// ⚠ THE TYPE WAS ASKED OF ONE VALUE AND ANOTHER WAS HANDED: the reference type of the source's metaobject was
	// checked, and the source itself went to the command. A list form handed the dynamic list whole (`Ref.Number`:
	// "'Number' is a global function", 2026-09-15), an object form the document object, which a print query took
	// as `&Ref` and asserted "GuidOf: the value carries no guid" (2026-11-26).
	//
	// ⚠ THE FORM'S SOURCE WAS ASKED, AND THEN ITS CONTROLS — not the place the command was pressed in. A list form's
	// source is the dynamic list, which names no record; its controls were asked their values, a table's being the model
	// it is bound to, so a command pressed in a list form ran with CommandParameter undefined (#795) — while a field's
	// being its own, a command typed for another catalog ran on whichever field held one.
	out = source->GetSourceReference();
	if (!ibValueTypeDescription::AllowValue(paramType, out.GetClassType(), source->GetSourceMetaData()))
		return false;

	// The form's own bar and buttons: their source view is the form (GetSourceView), a table's is the table. A new object
	// names nothing yet; a list is never modified, and one with no row was let go above.
	ibFormVisualDocument* const document = source == gate ? gate->GetVisualDocument() : nullptr;
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (document == nullptr || frame == nullptr || !(document->IsModified() || out.IsEmpty()))
		return true;
	namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
	if (frame->ShowModalMessage(ibString::Format(_("%s has changes that are not written, and the command runs on what is written.\nWrite it and go on?"),
			document->GetUserReadableName()), ibString(), style::YesNo | style::IconQuestion | style::Centre) != style::Yes || !document->Save())
		return false;
	out = source->GetSourceReference();
	return true;
}

// The front-end door is now THIN — it does NOT resolve command paths (that is the SERVER walk's job). It STARTS
// ibBackendCommandSender::ResolveCommandPath on the FORM (the command source) and switches on the resolved LEAF:
// run it (execute), read its look (resolve), or expand it (sub-commands). The 5-case endpoint ladder is GONE — each
// hop self-describes on the backend (form -> its command / an application command / a section / a tablebox's action),
// exactly as a source path self-describes through GetValueBySourceHop.

// The gate — the form of the frame whose commands the door runs.
ibValueForm* ibFrontendCommandReceiver::GetCommandGateForm() const
{
	const ibValueFrame* const view = GetCommandView();
	return view != nullptr ? view->GetOwnerForm() : nullptr;
}

// Start the SERVER walk on the form and RUN the resolved leaf.
bool ibFrontendCommandReceiver::ExecuteValueByPath(const ibCommandDescription& desc) const
{
	ibValueForm* const gate = GetCommandGateForm();   // the form is the command SOURCE + the ExecuteParameters a handler gets
	if (gate == nullptr || !desc.IsOk())
		return false;
	ibValue start;
	start = static_cast<const ibValue*>(gate);   // the FORM is the walk's entry (command source)
	ibValue leaf;
	if (!ibBackendCommandSender::ResolveCommandPath(start, desc.GetPath(), 0, leaf))
		return false;

	// (1) a FORM COMMAND — run its Action (a form-runtime procedure); an EMPTY Action is a placeholder.
	ibFormCommandValue* fc = nullptr;
	if (leaf.ConvertToValue(fc) && fc != nullptr) {
		// Fire the Action through the event OBJECT, not its name: GetDispatcher() routes a named
		// handler OR a lambda polymorphically (an unset Action dispatches to a no-op). The initiating
		// COMMAND is passed as the handler's first argument -- Procedure(Command) / Function(cmd) -- so a
		// handler can read who fired it, mirroring how a control event hands over its source. `leaf` IS
		// that command value (the walk just resolved it). CallAsProc copies min(passed, formal params),
		// so a handler that declares fewer parameters (or none) still runs; the named contract holds.
		gate->CallAsEvent(fc->GetActionEvent(), leaf);
		return true;
	}
	// (2) a COMMAND / OBJECT ITEM (both ibBackendCommandItem) — Execute by the desc's command type. A command runs
	// its handler ON the form value its Parameter type names; an object item opens its own form. Execute is CONST.
	ibBackendCommandItem* item = nullptr;
	if (leaf.ConvertToValue(item) && item != nullptr) {
		ibValue cmdParam;
		ibValueMetaObjectCommand* cmd = nullptr;
		if (leaf.ConvertToValue(cmd) && cmd != nullptr && !ResolveCommandParameter(gate, GetCommandView()->GetSourceView(), cmd, cmdParam))
			return true;   // nothing to run on — no row, or not written: the press does nothing
		item->Execute(desc.GetCommandType(), gate, cmd != nullptr ? &cmdParam : nullptr);
		return true;
	}
	// (3) a STANDARD ACTION — the resolved FRAME (the form / a tablebox) is the action's runtime; run it there.
	ibValueFrame* frame = nullptr;
	if (leaf.ConvertToValue(frame) && frame != nullptr) {
		frame->CallAsAction((ibActionId)desc.GetLeaf(), gate);
		return true;
	}
	return false;
}

// The READ twin — start the SAME walk, then read the resolved leaf's own default look (caption + picture) and whether it may
// be run now. outEnabled is optional.
bool ibFrontendCommandReceiver::ResolveValueByPath(const ibCommandDescription& desc, ibString& outCaption, ibPictureDescription& outPicture,
	bool* outEnabled, bool* outPictureAndText, ibString* outShortcut) const
{
	ibValueForm* const gate = GetCommandGateForm();
	if (gate == nullptr || !desc.IsOk())
		return false;
	ibValue start;
	start = static_cast<const ibValue*>(gate);
	ibValue leaf;
	if (!ibBackendCommandSender::ResolveCommandPath(start, desc.GetPath(), 0, leaf))
		return false;

	// A view-only form greys every command that changes data.
	const bool viewOnly = gate->IsViewOnly();

	// Default DISPLAY: text + picture. Only a standard action carries its own "picture-only" default (Close / Update),
	// read below; form / metaobject / object commands always show their text.
	if (outPictureAndText != nullptr)
		*outPictureAndText = true;

	// (1) form command — its own Caption + Picture, and its own word on whether it changes data (#919).
	ibFormCommandValue* fc = nullptr;
	if (leaf.ConvertToValue(fc) && fc != nullptr) {
		outCaption = fc->GetCaption();
		outPicture = fc->IsEmptyPicture() ? ibPictureDescription() : fc->GetPictureDesc();
		if (outEnabled != nullptr)
			*outEnabled = !(viewOnly && fc->GetModifiesData());
		if (outShortcut != nullptr)
			*outShortcut = fc->GetShortcut();
		return true;
	}
	// (2) command metaobject — rendered text = SYNONYM (name when empty); no picture -> text-only.
	ibValueMetaObjectCommand* cmd = nullptr;
	if (leaf.ConvertToValue(cmd) && cmd != nullptr) {
		outCaption = cmd->GetSynonym().IsEmpty() ? cmd->GetName() : cmd->GetSynonym();
		outPicture = cmd->IsEmptyPicture() ? ibPictureDescription() : cmd->GetPictureDesc();
		if (outEnabled != nullptr)
			*outEnabled = !(viewOnly && cmd->GetModifiesData());
		if (outShortcut != nullptr)
			*outShortcut = cmd->GetShortcut();
		return true;
	}
	// (3) object item (a business object, NOT a command) — its SYNONYM (+ a "Create" tag), icon BY METATYPE (GetIcon).
	ibValueMetaObject* obj = nullptr;
	if (leaf.ConvertToValue(obj) && obj != nullptr) {
		outCaption = obj->GetSynonym();
		if (desc.GetCommandType() == ibInterfaceCommandType_Create)
			outCaption += ibT(": ") + ibString(_("Create"));
		outPicture = ibPictureDescription(obj->GetClassType());
		return true;
	}
	// (4) standard action — its caption + picture + whether it may be run off the resolved frame's bus.
	ibValueFrame* frame = nullptr;
	if (leaf.ConvertToValue(frame) && frame != nullptr) {
		auto actions = frame->GetStandardCommands(frame->GetTypeForm());
		outCaption = actions.GetCaptionById((ibActionId)desc.GetLeaf());
		outPicture = actions.GetPictureById((ibActionId)desc.GetLeaf());
		if (outEnabled != nullptr)
			*outEnabled = actions.IsEnabled((ibActionId)desc.GetLeaf()) && !(frame->IsReadOnly() && actions.GetModifiesDataById((ibActionId)desc.GetLeaf()));
		// A standard action's OWN default display — Close / Update are picture-only, Add / Post picture+text.
		if (outPictureAndText != nullptr)
			*outPictureAndText = actions.IsCreatePictureAndText((ibActionId)desc.GetLeaf());
		// …and its key, where the action is the WINDOW's: the form's set holds those alone (ibValueForm::
		// GetStandardCommands); another frame's — a table's verb — keeps its key to its view.
		if (outShortcut != nullptr && frame == gate)
			*outShortcut = actions.GetShortcutById((ibActionId)desc.GetLeaf());
		return true;
	}
	return false;
}

// HUB — the resolved leaf is a GROUP when it holds sub-commands or opens a menu. The SAME walk resolves it; each comes back
// as the path of a command. False (empty `out`) for a plain leaf.
bool ibFrontendCommandReceiver::ResolveSubCommands(const ibCommandDescription& desc, std::vector<ibCommandDescription>& out) const
{
	ibValueForm* const gate = GetCommandGateForm();
	if (gate == nullptr || !desc.IsOk())
		return false;
	ibValue start;
	start = static_cast<const ibValue*>(gate);
	ibValue leaf;
	if (!ibBackendCommandSender::ResolveCommandPath(start, desc.GetPath(), 0, leaf))
		return false;
	// (1) a STANDARD ACTION — the actions of its menu, each reached as it is: by its own id on the same frame.
	ibValueFrame* frame = nullptr;
	if (leaf.ConvertToValue(frame) && frame != nullptr) {
		for (const ibCommandItem& entry : frame->GetStandardCommands(frame->GetTypeForm()).GetSubMenuById((ibActionId)desc.GetLeaf()))
			out.emplace_back(desc).m_listCommand.back().m_id = entry.m_actionId;
		return !out.empty();
	}
	// (2) a COMMAND holding others — each a DIRECT 1-hop path.
	ibValueMetaObjectCommand* group = nullptr;
	if (!leaf.ConvertToValue(group) || group == nullptr || !group->HasSubCommands())
		return false;
	for (const ibValueMetaObject* sub : group->GetSubCommands())
		out.emplace_back(sub->GetAppMetaId());
	return !out.empty();
}

// THE one command resolve — see the header. EVERY projection (button Update / bar BuildCommands / the inspector
// cell via WalkCommand) routes through here, so existence + look are decided in ONE place, not guessed per-surface.
bool ibFrontendCommandReceiver::ResolveCommand(const ibCommandDescription& desc, ibString& outCaption,
	ibPictureDescription& outPicture, bool* outEnabled, ibString* outPath, bool* outPictureAndText, ibString* outShortcut) const
{
	// (1) The walk on THIS door — the authoritative caption / picture / enabled / default display / key for a FORM or
	// GLOBAL command. picAndText defaults true (a command shows its text); a standard action overrides (Close = picture
	// only).
	bool enabled = true;
	bool picAndText = true;
	const bool walked = ResolveValueByPath(desc, outCaption, outPicture, &enabled, &picAndText, outShortcut);
	bool exists = walked && !outCaption.IsEmpty();
	// The gather below is a FULL recursive application walk. Skip it on the hot path — the button's Update, the bar's
	// BuildCommands, the inspector cell's OnSetValue all pass outPath == nullptr, and when the walk already resolved a
	// real caption its icon / enabled / default-display are authoritative (the gather would only re-confirm existence).
	// Only the fragile tablebox case (walk resolves the hop but vends an EMPTY caption) and WalkCommand (needs the full
	// PATH name for the <not found> cell) fall through to the gather.
	if (exists && outPath == nullptr) {
		if (outEnabled != nullptr) *outEnabled = enabled;
		if (outPictureAndText != nullptr) *outPictureAndText = picAndText;
		return true;
	}
	// (2) The RELIABLE gather — a TABLEBOX command's walk resolves the hop but vends an empty caption / no icon
	// (fragile in the studio preview); the gather (the SAME set the picker offered) fills the readable name + icon
	// and PROVES the command still exists. Only a truly gone command misses BOTH.
	if (ibValueForm* form = GetCommandGateForm())
		for (const ibCommandSourceEntry& e : GatherFormCommands(form))
			if (e.desc == desc) {
				exists = true;
				if (outCaption.IsEmpty())               outCaption = e.label;      // readable name (button / bar text)
				if (outPicture.IsEmptyPicture())        outPicture = e.picture;
				if (outPath != nullptr)                 *outPath   = e.fullName.IsEmpty() ? e.label : e.fullName;
				break;
			}
	if (outEnabled != nullptr) *outEnabled = enabled;
	if (outPictureAndText != nullptr) *outPictureAndText = picAndText;      // the command's OWN default display
	if (outPath != nullptr && outPath->IsEmpty()) *outPath = outCaption;   // form/global: no gather path -> the name
	return exists;
}

// ibBackendCommandReceiver — the command-source variant validates a binding here. Thin wrapper over ResolveCommand;
// the inspector cell shows the full PATH name, "<not found>" when the command is gone.
bool ibFrontendCommandReceiver::WalkCommand(const ibCommandDescription& desc, ibString* outText) const
{
	ibString caption; ibPictureDescription picture; ibString path;
	if (!ResolveCommand(desc, caption, picture, nullptr, &path))
		return false;
	if (outText != nullptr)
		*outText = path;
	return true;
}

ibCommandDescription ibFrontendCommandReceiver::WalkCommand(const ibString& path) const
{
	ibString offered;
	if (ibValueForm* const form = GetCommandGateForm())
		for (const ibCommandSourceEntry& entry : GatherFormCommands(form)) {
			const ibString& name = entry.fullName.IsEmpty() ? entry.label : entry.fullName;
			if (name.IsSameAs(path, false) || entry.label.IsSameAs(path, false))
				return entry.desc;
			offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << name;
		}
	ibBackendRuntimeException::Error(_("There is no command called '%s' here. It offers: %s"), path, offered);
}

void ibFrontendCommandReceiver::WriteCommandTree(ibDataNode& node) const
{
	::WriteCommandTree(node, GetCommandGateForm());
}
