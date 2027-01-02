#include "tableBox.h"
#include "backend/composition/drivers/spreadsheetComposeDriver.h"   // the SAME driver a report's sheet is drawn by
#include "core/spreadsheet/spreadsheetObject.h"  // ibSpreadsheetObject — the document the list is printed into
#include "backend/session/session.h"            // ibSession::CurrentFrame — the door a finished document is shown through
#include "backend/system/value/valueArray.h"    // ibValueArray — a choice of several rows
#include "backend/system/systemManager.h"       // ibValueSystemFunction::Message — the platform's own way to speak
#include "backend/backend_mainFrame.h"          // ibBackendDocFrame — ShowSpreadsheetDocument lives on it
#include "backend/backend_exception.h"          // ibBackendException — a list that could not be output, or was stopped
#include "backend/job/jobManager.h"             // ibJobManager::StartBackground — the run a list is put out on
#include "backend/composition/ramComposer.h"    // ibDataRamComposer — the composer a table of values prints through
#include <algorithm>
#include <memory>
#include "backend/metaCollection/partial/commonObject.h"
#include "core/picturePredefined.h"          // g_pic*CLSID — the TableBox composes the standard command band
#include "backend/backend_picture.h"           // ibBackendPicture::SendPicture — a request's picture, by its id
#include "backend/backend_composition.h"        // the description the quick filter writes into + ibStoreValue
#include "backend/appData.h"
#include "backend/settings/settingsComposer.h"  // the reader's shelf — ibSettingsCategory::List, restore / save
#include "backend/choiceRequest.h"              // ibRequestChoice — the columns printed
#include "frmserver/win/dlgs/settings/savedSettings.h"   // ibDialogSavedSettings — the reader's shelf
#include "frmserver/win/dlgs/settings/list/listSettings.h"   // ibDialogListSettings — the reader's settings window
#include "frmserver/win/dlgs/settings/settingsRequest.h"   // Advanced search asked as a settings window: its fields, a value chosen
#include "backend/metadataSerialization.h"   // ibDeserializeValue — the value Advanced search is answered with
#include "protocol/protocol.h"     // ibProtocol::ibRequest::ibKind::ViewMode — the client's window of the view mode
#include "core/serialize/dataBuilder.h"      // ibDataNode — a request and its answer
#include "form.h"

// ⭐ A FILTER CHANGES WHICH ROWS EXIST, AND THE ROW THE PERSON WAS READING MUST NOT GO WITH THEM
// (Max, 2026-09-16: *"I put a filter on and take it off again, and the value flies away somewhere -
// and it is the one we were looking at"*). Taking a filter off puts back every row it had been
// hiding, so a list that comes back looking at the same TOP row is looking somewhere else entirely.
//
// The box already knows which row that is — GetCurrentLine(), kept for every other purpose — and it
// is what a reset with no anchor reads around (ibValueModelTableBox::Fetch). So nothing is captured
// or remembered by the commands below: the rows are re-read, the client resets, and the current row
// comes back into view. A row the new filter excludes is simply not found, and the list opens at the
// top - the only honest answer there.

//****************************************************************************
//*                              actionData                                  *
//****************************************************************************

// The TableBox composes its command interface the way a form does (formAction.cpp): it MERGES the bound model's
// OWN narrow command set and DECORATES it with the standard, table-generic band — Select (choice), the search (Find,
// FindAdvanced, FindCancel), ViewMode, Filter (Configure list). The ids are the TableBox's own (high base, like
// the form's enClose) so they never collide with a model's object-command ids; unknown ids are OBJECT commands and go
// to the model.
enum
{
	enTableSelect = 20000,
	enTableFilter,
	// «Find: <column> - <value>» took the place of «Filter by column» — and its number, so a bar item bound to the old
	// verb runs the one that replaced it.
	enTableFind,
	// the number after Find was Filter clear's, taken off (Max, 2026-11-15: the search's submenu does not need it, and
	// Configure list clears a filter): kept unused, so the verbs after it keep theirs
	enTableViewMode = enTableFind + 2,
	// ⭐ THE READER'S OWN SETTINGS — a LIST HAS THEM TOO (Max, 2026-08-26). Not the variants question,
	// which a list legitimately has none of: a variant is something the AUTHOR named in the
	// application, while these are what THIS person arranged and chose to keep. They live under
	// their own category, addressed by this control's guid rather than by a composer's.
	enTableSettingsRestore,
	enTableSettingsSave,
	// ⭐⭐ OUTPUT LIST — what is on the screen, as a spreadsheet document. A verb of the TABLE, so every
	// list and every table of values has it for nothing (Max, 2026-08-29). It READS: the same rows, the
	// same filter, the same sort and the same groupings, printed the way a report is.
	enTableOutputList,
	enTableFindAdvanced,
	enTableFindCancel,
	enTableSearch,   // the button of the three's menu
};

ibValueModelTableBox::ibStandardCommandSet ibValueModelTableBox::GetStandardCommands(const ibFormType& formType)
{
	// Resolve the model: the created one, or (unbound path) the bound form-attribute's - a model only if it is one, as
	// the table takes it (CreateModel): asked (ConvertToValue), not cast - the cast refuses anything else outside the
	// studio.
	ibValue resolved;
	ibValueModel* model = m_tableModel;
	if (model == nullptr && !m_propertySource->IsEmptyProperty() && m_formOwner != nullptr &&
		m_formOwner->GetValueByAttributePath(m_propertySource->GetValueAsSourceDesc(), resolved))
		resolved.ConvertToValue(model);

	if (model == nullptr)
		return ibStandardCommandSet();

	ibStandardCommandSet actionData(this);

	// 1) Select — always FIRST, only when this table is a picker (the TableBox's own affordance). View-state,
	//    not a data change → stays live in a view-only form. The picker's default button, as Save and close is an
	//    object's (Max, 2026-11-12: "no default button" on a choice list).
	if (IsChoiceMode())
		actionData.AddAction(ibT("Select"), _("Select"), g_picSelectCLSID, true, enTableSelect).SetModify(false).SetDefault(true);

	// 2) The model's OWN command set, merged in — the model is just a command STORE (GetCommandCollection), the TableBox
	//    lays it out into the real action (name / caption / picture / separators), carrying each command's modify and
	//    default flags and its key.
	std::vector<ibCommandItem> commands;
	model->GetCommandCollection(formType, commands);

	for (const ibCommandItem& c : commands) {
		if (c.m_actionId == ibNOT_FOUND)
			actionData.AddSeparator();
		else
			actionData.AddAction(c.m_name, c.m_caption, c.m_pictureDescription, c.m_pictureAndText, c.m_actionId)
				.SetKind(c.m_kind).SetModify(c.m_modifiesData).SetRowAction(c.m_rowAction).SetDefault(c.m_default).SetShortcut(c.m_shortcut);
	}

	// 3) The standard view-state band — the search, the shelf, Output list, ViewMode, Configure list — never changes
	//    DATA, so it stays live in a view-only form (only the model's Add / Delete / Copy row greys out). The search
	//    comes first, Configure list last (Max, 2026-11-15): a person narrows a list by looking for something far more
	//    often than by setting it up.
	//
	// ⭐ THE SEARCH, ONE SUBMENU (Max, 2026-11-15): by the current cell, in a window, and taken off — the field at the
	// bar's end being the fourth way in. What it narrows to is the search's, not the reader's setting: nothing is saved,
	// and Cancel search gives back what was there. Cancel is greyed while there is nothing to cancel.
	actionData.AddSeparator();
	actionData.AddAction(ibT("Search"), _("Search"), g_picFindCLSID, false, enTableSearch).SetModify(false);
	actionData.AddAction(ibT("Find"), _("Find"), g_picFindCLSID, false, enTableFind).SetModify(false)
		.SetKind(enTableSearch).SetShortcut(ibT("Ctrl+Alt+F"));
	actionData.AddAction(ibT("FindAdvanced"), _("Advanced search"), g_picFindCLSID, false, enTableFindAdvanced).SetModify(false)
		.SetKind(enTableSearch).SetShortcut(ibT("Alt+F"));
	actionData.AddAction(ibT("FindCancel"), _("Cancel search"), g_picFindCancelCLSID, false, enTableFindCancel).SetModify(false)
		.SetKind(enTableSearch).SetShortcut(ibT("Ctrl+Q")).SetEnabled(IsSearched());

	// …and the shelf: what this person kept, and where to put what they have now. Two verbs, because
	// they are opposite acts and a person reaches for one of them knowing which. View-state, like
	// everything in this band — a saved setting narrows what is READ and stores nothing of the data.
	actionData.AddSeparator();
	actionData.AddAction(ibT("RestoreSettings"), _("Restore settings"), g_picSelectCLSID, false, enTableSettingsRestore).SetModify(false);
	actionData.AddAction(ibT("SaveSettings"), _("Save settings"), g_picSaveCLSID, false, enTableSettingsSave).SetModify(false);

	// ⭐⭐ …AND WHAT IS ON THE SCREEN, AS A DOCUMENT. Every list and every table of values gets this for
	// nothing, because it asks the composition already in force — the same rows, the same filter, the same
	// order, the same groupings — and prints them the way a report is printed (Max, 2026-08-29). It READS,
	// so it stays live in a view-only form.
	actionData.AddSeparator();
	actionData.AddAction(ibT("OutputList"), _("Output list"), g_picPrintCLSID, false, enTableOutputList).SetModify(false);

	actionData.AddSeparator();
	actionData.AddAction(ibT("ViewMode"), _("View mode"), g_picHierarchyCLSID, false, enTableViewMode).SetModify(false);

	// …and, last, Configure list — named for what it does: the reader's whole setting, filter, order, grouping,
	// appearance, not one tab of it (Max, 2026-11-15). Its name stays Filter, what a script calls it by.
	// (⚠ NO VARIANTS HERE, and it is a fact about the ENTITY rather than a gap in this band. A
	//  variant is a setting the AUTHOR named and put in the application, and there is nowhere to
	//  name one for a list: the variants are edited in the composition's own window, which is the
	//  report's. A list's setting is what the reader themselves narrowed to, and there is one of it.
	//  Max, 2026-08-26, arriving at it while the button was being built: "for a report it is needed,
	//  truly" — so the verb lives on the composition and not on every control that shows rows.)
	actionData.AddSeparator();
	actionData.AddAction(ibT("Filter"), _("Configure list"), g_picComposerSettingsCLSID, false, enTableFilter).SetModify(false);

	return actionData;
}

void ibValueModelTableBox::CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm)
{
	if (m_tableModel == nullptr || appData->StudioMode())
		return;

	// The TABLE owns the rows a command runs against — read them once here. m_selection = the current row
	// (edit / copy target), m_selectedItemArray = every row picked out (deleted, marked, posted by whoever gets them).
	// m_anchor = WHERE a new element is created — CREATE always anchors here, NEVER on the selection — resolved PER
	// VIEW MODE (GetCreateAnchor).
	ibDataViewCommandContext ctx;
	ctx.m_selection = m_tableCurrentLine != nullptr ? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	ctx.m_selectedItemArray = GetSelectedItems();
	ctx.m_anchor = GetCreateAnchor();

	// …and the COLUMN the cursor stands on, the one the model's commands read.
	// It travels as the column itself — name, synonym and the source description — never as a number: a
	// column bound to a HOP ("Product.Vendor") is a whole path, and its name is the dotted field a sort is
	// written against.
	if (const ibValueModelTableBoxColumn* const columnControl = FindColumn(m_currentColumn)) {
		ctx.m_column.m_name = columnControl->GetSourceFieldName();
		ctx.m_column.m_synonym = columnControl->GetCaption();
		ctx.m_column.m_source = columnControl->GetSourceDesc();
	}

	switch (lNumAction)
	{
	case enTableSelect:         Command_Choose(srcForm);             break;   // returns the current ReturnLine
	case enTableFind:           Command_Find();                      break;   // the current cell → the search
	case enTableFindAdvanced:   Command_FindAdvanced();              break;   // the client's window → the search
	case enTableFindCancel:     Command_FindCancel();                break;
	case enTableOutputList:     Command_OutputList();                break;   // → a spreadsheet document
	case enTableViewMode:       Command_ShowViewMode();              break;   // direct → control
	case enTableSettingsRestore: Command_ShowSavedSettings(/*restore*/true);  break;
	case enTableSettingsSave:    Command_ShowSavedSettings(/*restore*/false); break;
	case enTableFilter:         Command_ShowListSettings();          break;   // direct → the settings window
	default: {
		// THE FORM IS ASKED BEFORE A ROW IS ADDED OR TAKEN AWAY (#1068) - here, where every road of a person's comes: the
		// bar, the context menu, a key, the form's own bar. A script adds and deletes past it, at the model. A handler that
		// gave the table other rows (`Controls.Goods.Value = …`) has answered too: the rows asked about are not among them.
		const ibValuePtr<ibValueModel> asked = m_tableModel;
		if (!CallBeforeRowAction(GetStandardCommands(GetTypeForm()).GetRowActionById(lNumAction), ctx) || m_tableModel != asked)
			break;

		// The model runs its command against the rows as-is (its Edit id has the eStartEditingFlag bit baked
		// in, so its own `case eEditValue` matches — a list opens the object form, a value-table does nothing there).
		m_tableModel->CallAsCommand(lNumAction, ctx, srcForm);

		// …and when that bit is set, the row's editor opens — on the cell FindEditableColumn answers; on a row
		// with none (a list's) there is nothing to open. So it does on a row the command made in a table held in memory (Add,
		// Copy): the current one by now (OnRowAdded) and given to no client yet - after a deletion the table stands on one the
		// client has. It is begun from its first column, wherever the cursor stood.
		const ibDataViewItem row = m_tableCurrentLine != nullptr ? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
		if (row.IsOk() && !(row == ctx.m_selection) && FindRowHandle(row) == 0 && !m_tableModel->HasKeyedRows())
			m_currentColumn = ibFormId();
		else if ((lNumAction & eStartEditingFlag) == 0)
			break;
		if (const ibValueModelTableBoxColumn* const column = FindEditableColumn(row)) {
			m_editRow = HandCurrentRow();
			m_editColumn = m_currentColumn = column->GetControlId();
		}
		break;
	}
	}
}

// Asked when there is something to do: a copy of no row, a deletion of none does nothing, and a handler reading the
// current row would find none. Once for all the rows picked out - the handler reads SelectedRows. The rows were read
// before it (ctx), and those are the ones deleted: a handler that deleted the row itself leaves its neighbour the
// current one, and nobody was asked about that.
bool ibValueModelTableBox::CallBeforeRowAction(ibRowAction action, const ibDataViewCommandContext& ctx)
{
	ibValue cancel = false;
	switch (action) {
	case ibRowAction::None:
		return true;
	case ibRowAction::Copy:
		if (!ctx.m_selection.IsOk())
			return true;
		[[fallthrough]];
	case ibRowAction::Add:
	case ibRowAction::AddFolder:
		CallAsEvent(m_eventBeforeAddRow,
			GetValue(), // control
			cancel, // cancel
			ibValue(action == ibRowAction::Copy), // clone
			ibValue(action == ibRowAction::AddFolder) // folder
		);
		break;
	case ibRowAction::Delete:
		if (ctx.m_selectedItemArray.empty())
			return true;
		CallAsEvent(m_eventBeforeDeleteRow,
			GetValue(), // control
			cancel // cancel
		);
		break;
	}
	return !cancel.GetBoolean();
}

// WHERE A NEW ELEMENT IS CREATED, per view mode:
//   List         → flat, no hierarchy → no anchor (a new element lands at the root).
//   Hierarchical → the folder the client has drilled INTO (the Parent of its last reset). Empty at the root →
//                  a new element lands at the root.
//   Tree         → the folder the person stands in: the current row if it IS a folder, else its parent folder.
ibDataViewItem ibValueModelTableBox::GetCreateAnchor() const
{
	switch (GetViewMode()) {
	case ibDataViewHierarchical:
		return m_drillItem;
	case ibDataViewTree: {
		const ibDataViewItem current = m_tableCurrentLine != nullptr
			? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
		return current.IsContainer() ? current : current.GetParentItem();
	}
	case ibDataViewList:
	default:
		return ibDataViewItem();   // flat list — no anchor
	}
}


//****************************************************************************
//*   Command handlers — the view-state band, driven DIRECTLY on the table   *
//****************************************************************************

void ibValueModelTableBox::Command_Choose(ibBackendValueForm* srcForm)
{
	if (srcForm == nullptr)
		return;

	// The picker returns the row's SELECT value — a reference / key, defined PER LINE TYPE (GetSelectValue), not the
	// generic row value; or, where there is none, the ReturnLine itself, which pins the model alive for as long as the
	// caller (the opener) holds it. NotifyChoice hands it over; no reference re-resolution on the model.
	std::vector<ibValue> values;
	for (const ibDataViewItem& item : GetSelectedItems()) {
		const ibValuePtr<ibValueModel::ibValueModelReturnLine> line(m_tableModel->GetRowAt(item));
		values.push_back(line->GetSelectValue());
	}
	if (values.empty())
		return;   // no row, or a heading of a grouping: the form stays, nothing is chosen

	// ⭐ A TABLE THAT TAKES SEVERAL ROWS ANSWERS WITH AN ARRAY OF THEM (Max, 2026-12-27) — of one, when one is picked out: whoever
	// opened it knows by the table's SelectionMode what comes back, and not by how many a person happened to pick.
	ibValue selectValue = values.front();
	if (m_propertySelectionMode->GetValueAsEnum() == ibTableSelectionMode_MultiRow)
		selectValue = new ibValueArray(values);
	srcForm->NotifyChoice(selectValue);
}

void ibValueModelTableBox::Command_ShowListSettings()
{
	// ⭐ A COPY OF THE ACTIVE SETTING GOES IN, AND ON OK IT IS SET BACK ON THE MODEL — that is the whole of it, and the
	// window's own door does it (ibDialogListSettings::ShowUserSettings). …and the APPLICATION is handed in by the
	// box: it knows which one it is showing. Another setting is another set of rows — the model's reset says so to every
	// view, this one too (ibTableModelView::AfterReset).
	ibDialogListSettings::ShowUserSettings(m_tableModel, GetMetaData());
}

// ⭐⭐ THE SAME SHELF A REPORT HAS, addressed the same way: by the LEAF OF THE BINDING, so the
// settings belong to what is shown rather than to the control showing it. They live in a category of
// their own, so a list's "Sales" and a report's can never be the same row (Max, 2026-08-26).
//
// The window and the two verbs are the composer's; nothing here is a second implementation. Which
// verb is which is the argument: restore asks WHICH one to put on, save asks WHERE to put what is in
// force.
void ibValueModelTableBox::Command_ShowSavedSettings(bool restore)
{
	if (m_tableModel == nullptr)
		return;

	if (restore) {
		if (ibDialogSavedSettings::Show(m_tableModel->GetModelComposer(), ibDialogSavedSettings::Mode::Restore,
				ibSettingsCategory::List, SettingsObjectKey(), GetMetaData())) {
			// ⚠ A LIST IS NOT A REPORT: it re-reads AT ONCE. The report's sheet stays the one that was built until
			// somebody says Compose; here the rows on screen are the answer to the setting that was just replaced,
			// so leaving them would show the previous setting's rows — and from the top, the group drilled into left
			// (ibTableModelView::AfterReset).
			m_tableModel->RefetchAll();
		}
		return;
	}

	ibDialogSavedSettings::Show(m_tableModel->GetModelComposer(), ibDialogSavedSettings::Mode::Save,
		ibSettingsCategory::List, SettingsObjectKey(), GetMetaData());
}

// ⭐ «FIND: <COLUMN> - <VALUE>» — the rows whose field holds what the current cell does, by equality: a reference is
// the same object, a text the same text. A condition of the SEARCH, not of the reader's setting (it took the place of
// «Filter by column», which wrote the setting): nothing is saved, and Cancel search takes it off with the rest.
void ibValueModelTableBox::Command_Find()
{
	if (m_tableModel == nullptr)
		return;

	// Current row + current column are the table's own — the model never pulls them.
	const ibDataViewItem sel = m_tableCurrentLine != nullptr
		? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	const ibValueModelTableBoxColumn* const column = FindColumn(m_currentColumn);
	const ibString field = column != nullptr ? column->GetSourceFieldName() : ibString();
	if (!sel.IsOk() || field.IsEmpty())
		return;

	// The cell's value — through the column's own binding, as the grid resolves it: a column that walks a
	// reference («Ref.Supplier») is not the model's, and asked of the model it is empty.
	ibValue value;
	if (!ResolveCellValue(sel, column, value))
		m_tableModel->GetValueByMetaId(sel, column->GetModelColumn(), value);
	ibFilterNodeDescription condition;
	condition.m_left.m_path = field;
	condition.m_comparison = ibComparisonKind_Equal;
	condition.m_right.m_value = ibStoreValue(value);
	m_searchConditions[column->GetControlId()] = condition;
	Search(GetSearchText());
}

// ⭐ ADVANCED SEARCH — a settings window over one condition (ibRequest::ibSearch), asked as a list's settings are: the
// columns shown are its fields, where to look begins at the one the cursor stands on and what for at its cell's value; a
// value of the server's choosing is chosen on the way (Act Choose — the window asked again with it, Chosen). Answered with
// the condition: By value — the field equal to the value chosen; the text — «contains» over the fields of it that hold
// text (GetTextFields), its pattern saying how: from the start is `text%` (a value holding a `%` is the LIKE pattern as
// written — ibComposerContainsPattern), the whole field — equality. Nothing given, the column's condition is taken off.
void ibValueModelTableBox::Command_FindAdvanced()
{
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	const ibMetaData* const metaData = GetMetaData();
	if (m_tableModel == nullptr || frame == nullptr)
		return;

	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::Search));
	request.SetValue(ibProtocol::ibRequest::ibSearch::Picture, ibBackendPicture::SendPicture(g_picFindCLSID));
	std::vector<ibValueModelTableBoxColumn*> columns;
	CollectColumns(this, columns);
	std::vector<ibTypeDescription> types;
	ibDataNode& fields = request.Child(ibProtocol::ibRequest::ibSearch::Fields);
	const ibDataViewItem sel = m_tableCurrentLine != nullptr ? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	for (const ibValueModelTableBoxColumn* column : columns) {
		const ibString field = column->GetSourceFieldName();
		if (!column->IsColumnShown() || field.IsEmpty())
			continue;
		// …a field each, named for what its header says, numbered by the column — and what the current row holds in it,
		// and how it reads: the window takes it as the column is picked, the cursor's first
		ibDataNode& written = ibWriteSettingsField(fields, field, column->GetControlTitle(),
			column->GetControlId(), column->GetTypeDesc(), true, ibPictureDescription(), metaData);
		types.push_back(column->GetTypeDesc());
		if (!sel.IsOk())
			continue;
		ibValue value;
		if (!ResolveCellValue(sel, column, value))
			m_tableModel->GetValueByMetaId(sel, column->GetModelColumn(), value);
		ibDataNode& held = written.Child(ibProtocol::ibRequest::ibSearch::Value);
		value.Serialize(held);
		held.SetValue(ibProtocol::ibRequest::ibListSettings::Presentation, ibString(value.GetString()));
	}
	if (types.empty())
		return;
	ibWriteSettingsReferences(request.Child(ibProtocol::ibRequest::ibSearch::References), types, metaData);

	// Where the cursor stands: its column, and how a column of that type is looked in first — a text by a part of it,
	// anything else by its value.
	request.SetValue(ibProtocol::ibRequest::ibSearch::Column, m_currentColumn);
	const ibValueModelTableBoxColumn* const current = FindColumn(m_currentColumn);
	const bool text = current == nullptr || current->GetTypeDesc().GetClsidCount() == 0
		|| current->GetTypeDesc().ContainType(ibValueTypes::TYPE_STRING);
	request.SetValue(ibProtocol::ibRequest::ibSearch::How, static_cast<std::int32_t>(text
		? ibProtocol::ibRequest::ibSearch::ibHow::Contains : ibProtocol::ibRequest::ibSearch::ibHow::Value));

	// The value being chosen — held while the window is up, let go with it.
	ibListSettingsChoosing choosing;

	ibDataNode response;
	for (;;) {
		response = ibDataNode();
		if (!frame->Request(request, response))
			return;
		if (!response.Has(ibProtocol::ibRequest::ibListSettings::Act))
			break;
		// ON THE WAY — a value of the column's type to choose: chosen, and the window asked again, with it when the choice
		// was made at once.
		if (static_cast<ibProtocol::ibRequest::ibListSettings::ibAct>(response.GetValue<std::int32_t>(ibProtocol::ibRequest::ibListSettings::Act))
			== ibProtocol::ibRequest::ibListSettings::ibAct::Choose) {
			ibChooseSettingsValue(response, metaData, choosing.m_choice);
			if (choosing.m_choice != nullptr)
				choosing.m_choice->WriteChosen(request);
		}
	}
	if (!response.FindField(ibProtocol::ibRequest::ibSearch::Column))
		return;   // closed

	const ibValueModelTableBoxColumn* const column = FindColumn(response.GetValue<ibFormId>(ibProtocol::ibRequest::ibSearch::Column));
	const ibString field = column != nullptr ? column->GetSourceFieldName() : ibString();
	if (field.IsEmpty())
		return;
	const auto how = static_cast<ibProtocol::ibRequest::ibSearch::ibHow>(response.GetValue<std::int32_t>(ibProtocol::ibRequest::ibSearch::How));

	// Nothing given — the column's condition is taken off.
	ibFilterNodeDescription condition;
	bool given = false;
	if (how == ibProtocol::ibRequest::ibSearch::ibHow::Value) {
		// BY VALUE — the field equal to it; an empty reference too (the rows that have none), Undefined — nothing chosen.
		ibValue value;
		if (const auto written = response.FindChild(ibProtocol::ibRequest::ibSearch::Value)) {
			try {
				value = ibDeserializeValue(*written, metaData);
			}
			catch (const ibCoreException&) {
			}
		}
		given = value.GetType() != ibValueTypes::TYPE_EMPTY;
		condition.m_left.m_path = field;
		condition.m_comparison = ibComparisonKind_Equal;
		condition.m_right.m_value = ibStoreValue(value);
	}
	else {
		const ibString text = response.GetValue<ibString>(ibProtocol::ibRequest::ibSearch::Value);
		const bool exact = how == ibProtocol::ibRequest::ibSearch::ibHow::Exact;
		const ibString pattern = how == ibProtocol::ibRequest::ibSearch::ibHow::Begins ? text + ibT("%") : text;
		condition.m_kind = ibFilterNodeKind_Group;
		condition.m_groupKind = ibFilterGroupKind_Or;
		for (const ibString& one : GetTextFields(column))
			ibFilterDescription::Append(condition.m_children, one, exact ? ibComparisonKind_Equal : ibComparisonKind_Contains,
				ibStoreValue(ibValue(exact ? text : pattern)));
		given = !condition.m_children.empty() && (exact || !text.IsEmpty());
	}
	if (given)
		m_searchConditions[column->GetControlId()] = condition;
	else
		m_searchConditions.erase(column->GetControlId());
	Search(GetSearchText());
}

// ⭐ CANCEL SEARCH — the text typed and every condition Find and Advanced search put: the rows read anew as they were,
// and the field emptied with the next state.
void ibValueModelTableBox::Command_FindCancel()
{
	if (!IsSearched())
		return;
	m_searchConditions.clear();
	SetSearchText(ibString());
}

// ⭐ THE CONTEXT MENU — the desktop's OnContextMenu: the table's standard commands, picked back as Action {Id}; a group's
// gathered under one entry where the first of them stands, a submenu; a read-only table greys the ones that modify data
// here too, as its toolbar does. Find says it is about the cell the cursor is on, and the client adds that cell to its
// caption: where the cursor stands is the client's to know at the moment the menu opens.
void ibValueModelTableBox::UpdateContextMenu(ibDataNode& state)
{
	if (m_formOwner == nullptr)
		return;
	const ibStandardCommandSet actions = GetStandardCommands(m_formOwner->GetTypeForm());
	const bool readOnly = IsReadOnly();
	ibDataNode& menu = state.Child(ibProtocol::ibForm::ibTable::ContextMenu);
	const auto append = [&](ibDataNode& parent, const ibActionId& id) -> ibDataNode& {
		ibDataNode& entry = parent.AddChild(0, 0);
		entry.SetValue(ibProtocol::ibForm::ibCommandBar::Id, static_cast<std::int32_t>(id));
		entry.SetValue(ibProtocol::ibForm::ibCommandBar::Caption, actions.GetCaptionById(id));
		entry.SetValue(ibProtocol::ibForm::ibCommandBar::Picture, ibBackendPicture::SendPicture(actions.GetPictureById(id), GetMetaData()));
		entry.SetValue(ibProtocol::ibForm::ibCommandBar::Enabled, actions.IsEnabled(id) && !(readOnly && actions.GetModifiesDataById(id)));
		if (const ibString shortcut = actions.GetShortcutById(id); !shortcut.IsEmpty())
			entry.SetValue(ibProtocol::ibForm::ibCommandBar::Shortcut, shortcut);
		if (id == enTableFind)
			entry.SetValue(ibProtocol::ibForm::ibCommandBar::CurrentCell, true);
		return entry;
	};
	for (unsigned int idx = 0; idx < actions.GetCount(); idx++) {
		const ibActionId id = actions.GetId(idx);
		if (id == ibNOT_FOUND || actions.GetKindById(id) != id)
			continue;   // …one of another's menu stands there
		ibDataNode& entry = append(menu, id);
		const std::vector<ibCommandItem> under = actions.GetSubMenuById(id);
		if (!under.empty())
			entry.SetValue(ibProtocol::ibForm::ibCommandBar::Kind, static_cast<std::int32_t>(ibProtocol::ibForm::ibCommandBar::ibKind::Group));
		for (const ibCommandItem& member : under)
			append(entry, member.m_actionId);
	}
}

// ⭐⭐ WHAT IS ON THE SCREEN, AS A DOCUMENT — «Output list».
//
// The whole feature is a JOINING, not an engine: the list already HAS a composition (its filter, its order,
// its groupings), a composition already knows how to print itself onto a sheet (the report's own
// ibSpreadsheetComposeDriver), and a finished sheet already knows how to be shown (ShowSpreadsheetDocument).
// This asks the first, hands it to the second and gives the result to the third.
//
// ⭐ A COMPOSER OF ITS OWN, seeded from what is in force (Max, 2026-08-29: *"take the settings that exist and
// drive them into your own separate composer"*). The list goes on reading while this one runs, and a second
// pass over the LIST's composer would be a second reader of one object — it registers parameters while it
// builds a filter, and the list fetches on another thread.
//
// ⭐ AND THE COLUMNS ARE CHOSEN. The sheet repeats the box's own column layout, so what it may repeat is what
// the box shows; a person ticks off the ones they want — asked as the desktop asks, every one ticked to begin with
// (ibRequestChoice, several) — and the rest take no column at all (the driver reads
// ibCompositionOutputInfo::m_shown, which is what the selected-fields table becomes). Cancelled — nothing is output.
void ibValueModelTableBox::Command_OutputList()
{
	if (m_tableModel == nullptr)
		return;

	// The columns this box shows, in the order it shows them — the layout the sheet repeats. Walked, not
	// looped: a column may sit inside a column GROUP, and groups nest (the same walk CreateTable makes).
	std::vector<ibValueModelTableBoxColumn*> columns;
	CollectColumns(this, columns);

	std::vector<ibChoiceItem> names;
	std::vector<ibValueModelTableBoxColumn*> offered;
	for (ibValueModelTableBoxColumn* column : columns) {
		if (column == nullptr || !column->GetVisibleColumn() || column->GetSourceFieldName().IsEmpty())
			continue;   // a hidden column is not on the screen; a column bound to nothing has no field to print
		ibChoiceItem item;
		item.id = static_cast<std::int32_t>(offered.size());
		item.caption = column->GetControlTitle();   // what its header says
		item.selected = true;   // everything shown, ticked — the answer most people want is the default
		names.push_back(item);
		offered.push_back(column);
	}
	if (offered.empty())
		return;

	std::vector<std::int32_t> chosen;
	if (!ibRequestChoice(_("Which columns do you want to see?"), names, chosen))
		return;

	std::vector<ibValueModelTableBoxColumn*> printed;
	for (const std::int32_t index : chosen)
		printed.push_back(offered[static_cast<std::size_t>(index)]);

	// The settings in force, with the chosen columns as the fields to print — HUNG AS THE BOX HANGS THEM: a column
	// group of the box is a group of the selected fields, the two one to one (docs/private/selected-field-groups.md
	// §5.7), so the sheet stands as the list does. Its title is its caption as written, every language at once — a
	// translation, as a selected group's title is (GetCaption) — an in-cell group's always, being its one header cell;
	// any other group's only while it shows a title. Its placement is its own.
	// A hidden group goes with its columns, and a group with no column chosen has nothing to head.
	ibSettingsDescription settings = m_tableModel->GetModelComposer().GetCurrentSettingsDesc();
	settings.m_selected.clear();
	const auto hang = [&printed](const auto& self, const ibValueFrame* parent,
		std::vector<ibSelectedFieldDescription>& into) -> void {
		for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {
			ibValueFrame* child = parent->GetChild(idx);
			// A QUESTION asked of every child — ConvertToValue answers "no"; ConvertToType would raise on it.
			ibValueModelTableBoxColumn* column = nullptr;
			if (child->ConvertToValue(column)) {
				if (std::find(printed.begin(), printed.end(), column) != printed.end())
					into.push_back(ibSelectedFieldDescription::Field(column->GetSourceFieldName()));
				continue;
			}
			const ibValueModelTableBoxColumnGroup* group = nullptr;
			if (!child->ConvertToValue(group) || !group->IsVisible())
				continue;
			const bool titled = group->GetGrouping() == ibColumnGroupInCell || group->IsTitleShown();
			ibSelectedFieldDescription row = ibSelectedFieldDescription::Group(
				titled ? group->GetCaption() : ibString(), group->GetGrouping());
			self(self, group, row.m_children);
			if (!row.m_children.empty())
				into.push_back(std::move(row));
		}
	};
	hang(hang, this, settings.m_selected);


	// ⭐⭐ A COPY OF THE LIST'S OWN COMPOSER, and that is more faithful than building one (Max, 2026-08-29:
	// *"we can just copy the composer that exists and give it a new output"*). A settings description is not
	// the whole of what a list is reading: the GROUPING LADDER set imperatively (AddGroup / ClearGroups)
	// lives in the composer's own store, not in the setting, so a composer assembled from the setting alone
	// would print without a grouping the screen plainly shows. The copy carries everything — the source it
	// is bound to included, which is why the kind is asked for and nothing is re-bound.
	//
	// ⚠ …AND TWO THINGS IT MUST NOT INHERIT: the DRIVERS on its outputs (they point at whatever the original
	// was last printed into) and the per-read scope with its registered parameters (the engine's own
	// condition for ONE fetch — the folder somebody drilled into). Cleared here, so the copy is what the
	// list READS and nothing of how it happened to be reading it.
	std::unique_ptr<ibDataComposer> own(m_tableModel->GetModelComposer().Clone());
	if (!own)
		return;

	for (ibDataComposer::Output& output : own->Outputs())
		output.m_driver = nullptr;
	own->ClearScope();
	// …and what the person searched for IS what they are looking at: the scope of the copy's read, which is the whole
	// print — as the list's is each of its fetches (Fetch).
	if (const ibFilterNodeDescription searched = GetSearchCondition(); !searched.m_children.empty())
		own->ScopeTo(searched);

	// ⭐⭐ …AND THE GROUPING BECOMES A LADDER OF LEVELS. A LIST does not need one: it draws its own tree and
	// reads a level at a time as somebody drills, so its grouping lives in the SETTING and the ladder stays
	// empty. A SHEET is not drilled — it is printed whole — and the driver lays out headings and the rows
	// under them from the LEVELS. With none, the read folded by the setting and the sheet got one column of
	// headings and no detail records at all (Max, 2026-08-29: *"it seems to output the grouping, and the
	// detail records do not appear"*).
	//
	// `WantsDetails` asks the ladder too, so without this the rows were not merely unprinted — they were
	// never read. One level per grouping line, in order, through the ordinary door.
	// ⭐⭐ THE VIEW MODE DECIDES, AND IT WINS OVER A STORED GROUPING — the same rule the model's own read
	// follows (a flat List view passes the ignore-parent sentinel, and the grouping is off: *"the user set
	// the Flat view → a flat table, even with a grouping configured"*). So a box showing a FLAT list prints
	// a flat list — every row a detail record — whatever the setting still holds (Max, 2026-08-29).
	//
	// ⭐ ASKED OF THE PROPERTY. The `ViewMode` PROPERTY is what the runtime sets, and a person's switch on the
	// client is written back onto it (OnViewModeChanged) — the same one the next fetch reads, so it is what
	// the person is actually looking at.
	const bool flatView = (GetViewMode() == ibDataViewList);

	// ⭐⭐ …AND THE FOLDER SOMEBODY IS STANDING IN IS THE DELIMITER. Drilled into a group and pressed
	// «output list» means that group — not the whole catalog (Max, 2026-08-29). It goes in as a FILTER LINE
	// on the copy's settings, not as a scope: a scope is the engine's own condition for one fetch, while
	// this is the person's own answer to "what am I looking at", and it must survive the whole print.
	//
	// `InHierarchy` rather than `=`: membership that walks DOWN, so the sub-folders under the one they
	// opened come with their contents instead of standing empty.
	// ⭐⭐ …AND A GROUP SOMEBODY HAS OPENED IS THE DELIMITER TOO. "Where am I" was asked of ONE road —
	// the hierarchical-drill crumb, which `SetTopParent` fills when a person walks into a FOLDER. A
	// tree of GROUPINGS sets no crumb (it is empty in List and Tree mode by definition), so standing
	// inside a group and pressing «output list» printed the whole table from the root and folded it
	// afresh: the list was reading `WHERE Attribute4 = <group> TOTALS BY Attribute3` and the sheet
	// rendered `TOTALS BY Attribute4, Attribute3` with no WHERE at all (journal, 2026-08-30).
	//
	// Hence "it works on catalogs" — a catalog folder IS the crumb road — and hence Max's reading of
	// the sheet: *"the value is wrong… when you enter a group you should print the top element once
	// and expand the current one fully"*.
	//
	// ⭐ THE NODE ALREADY KNOWS. A row of this model IS an ibComposerNode (`ibDataViewItem(this)`),
	// and a node carries the rungs it stands under — root → itself. One equality per rung, against
	// the grouping line of the same depth, and the rows come out matched by the filter exactly as the
	// hierarchy shows them (Max: *"they will simply match by the filter"*). The levels above print
	// once as the top; the level you are in expands.
	if (!flatView) {

		// 🛑 THE ENGINE'S SCOPE CANNOT BE ASKED HERE, and a probe proved it: it read 0 conditions
		// while the fetch a second earlier carried both. The model overlays the scope for ONE fetch
		// and takes it straight back (`MarkScope` … restore, tabularModelDb.cpp) — the right tier,
		// the wrong moment.
		//
		// ⭐ WHAT SURVIVES IS THE NODE. The model builds that very scope out of the browsed node's
		// GROUP PATH (`pnode->GetGroupPath()`), so the path IS the position, and it lasts as long as
		// the tree does. One equality per rung, against the grouping line of the same depth: the
		// levels above print once as the top, the level you stand in expands, and the rows come out
		// matched by the filter exactly as the hierarchy shows them.
		// ⭐ THE BOX ALREADY HOLDS THE CURRENT ROW — `m_tableCurrentLine`, kept in step with the
		// client's cursor (Max, 2026-08-30: *"the current row you can get from the box itself"*). One
		// holder of that fact, and the print reads the same one every other command on this band reads.
		//
		// ⭐⭐ …AND WHAT DELIMITS IS THE GROUP THE ROW STANDS IN, not the row. A heading's path ends with its
		// own value, so standing on a heading printed that one group alone, while a person means the level
		// they are looking at (Max, 2026-09-29: *"not where you stand, but which group you are in"*). The
		// group a row stands in is its parent in the tree; a top-level heading has none, and the whole list
		// is printed.
		const ibValueModel::ibValueModelReturnLine* const line = GetCurrentLine();
		const ibDataViewItem where = line != nullptr ? line->GetLineItem() : ibDataViewItem();
		const ibDataViewItem in = m_tableModel->GetParent(where);
		const ibComposerNode* const node = m_tableModel->GetViewData<ibComposerNode>(in);
		const std::vector<ibValue> path = node != nullptr ? node->GetGroupPath() : std::vector<ibValue>();
		// …against the grouping IN FORCE, which is what the tree's rungs were built from: a line switched off or on an
		// unavailable field folds nothing, and counted here it would pair a rung with the wrong line.
		const std::vector<ibGroupLineDescription> rungs = m_tableModel->GetModelComposer().GetAvailableGroupDesc().m_lines;

		size_t fixed = 0;
		for (size_t at = 0; at < path.size() && at < rungs.size(); ++at) {
			if (rungs[at].m_path.IsEmpty())
				continue;
			settings.m_filter.Append(rungs[at].m_path, ibComparisonKind_Equal, ibStoreValue(path[at]));
			fixed++;
		}

		// The probe separates the ways this comes back empty, because they want different answers:
		// no current item, a row standing at the root, and a group that is not a node.
		ibJournalInfo(ibT("ui.list"),
			ibT("output list: item %s, in %s, %u rung(s) deep, %u grouping line(s), %u filter(s)"),
			where.IsOk() ? ibT("ok") : ibT("none"),
			!in.IsOk() ? ibT("the root") : node != nullptr ? ibT("a group") : ibT("not a node"),
			static_cast<unsigned>(path.size()), static_cast<unsigned>(rungs.size()), static_cast<unsigned>(fixed));

		// 🛑 …AND ONLY WHEN WHAT WE ARE INSIDE IS A ROW. `InHierarchy` below is stated over the
		// source's PRIMARY KEY — "this document is inside that folder" — so the value handed to it
		// has to be a row of this source. A GROUPING heading is not: its value is an attribute
		// (`Attribute4`), and `Ref InHierarchy <an Attribute4>` matches nothing at all, which is why
		// drilling into a grouped tree printed an empty sheet rather than a wrong one (Max,
		// 2026-08-30: *"as soon as the hierarchical view appears it stops outputting anything"*).
		//
		// A node that IS a row says so — it carries the source's key. A heading carries none. The folder
		// drilled into is the one the client read its level of last (m_drillItem, Hierarchical only).
		const ibDataViewItem drilled = m_drillItem;
		const ibComposerNode* const inside = m_tableModel->GetViewData<ibComposerNode>(drilled);
		if (drilled.IsOk() && inside != nullptr && !inside->GetRowKey().empty())
			if (const std::shared_ptr<const ibBackendQueryable> queryable = m_tableModel->GetSourceQueryable()) {
				// …stated over the REFERENCE, like the hierarchy level above: "this row is inside that
				// folder" is a fact about the row, and the engine walks the parent map to answer it.
				const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = queryable->GetPrimaryKeyColumns();
				if (!key.empty() && key.front() != nullptr) {
					ibValuePtr<ibValueModel::ibValueModelReturnLine> folder(m_tableModel->GetRowAt(drilled));
					if (folder != nullptr)
						settings.m_filter.Append(key.front()->GetName(),
							ibComparisonKind_InHierarchy, ibStoreValue(folder->GetSelectValue()));
				}
			}
	}

	// The setting is put on AFTER the view mode has had its say — it is what the read composes on, so
	// clearing the grouping in the copy above and then assigning the old one back would undo it.
	own->SetUserSettingsDesc(settings);

	// ⭐⭐ …AND THE LADDER IS ASKED FOR, NOT ASSEMBLED HERE. Everything that used to stand in this place —
	// the row's identity, whether the source has a tree, which grouping becomes which level, where the
	// records go — is a question about the COMPOSITION and its SOURCE, and this control knows neither. It
	// answered them anyway, and the report answered them differently, which is how one state came to print
	// two different sheets (Max, 2026-08-29: *"our job is to bring these two paths together"*, and:
	// *"one serious divergence and everything falls apart"*).
	//
	// What is passed is what only the box knows: whether a person is looking at a tree or at a flat table.
	own->BuildPrintLevels(!flatView, m_tableModel->GetSourceQueryable());

	// The sheet is titled by the FORM it was output from — that is what a person will call this page a
	// week later; the control's own name means nothing outside the studio.
	const ibString title = m_formOwner != nullptr && !m_formOwner->GetCaption().IsEmpty()
		? m_formOwner->GetCaption() : ibString(_("List"));

	// The composer goes with the work: a copy, and nobody else's.
	const auto compose = [composer = std::shared_ptr<ibDataComposer>(std::move(own)), title](ibSpreadsheetObject& sheet) {
		ibSpreadsheetComposeDriver driver(&sheet);
		driver.SetTitle(title);

		// The ONE-DRIVER entrance — "the short way in for a caller holding a single driver — a list", which is
		// exactly what this is. A list has one output and says so at the call.
		if (!composer->Run(driver))
			ibBackendException::Error(_("The list could not be output"));
	};

	// ⭐ THE TAB FIRST, THE SHEET AS IT COMES (Max, 2026-12-23: "the output of a list is asynchronous by itself — the window
	// appears first, its wheel turning, and it must not block the interface"): composed on a rented run into a sheet of its
	// own, which the one on show takes whole, on the session's thread. Composed inside the press, a list of a few thousand
	// rows held the window twelve seconds, and every other list of the session with it.
	// A table held in memory is composed here: its rows are the session's own, which goes on changing them, and nothing is
	// read for them. So is a list with nothing to rent.
	std::shared_ptr<ibSpreadsheetObject> sheet = std::make_shared<ibSpreadsheetObject>();
	ibSession* const session = ibSession::Current();
	ibJobManager* const jobs = m_tableModel->GetSourceQueryable() != nullptr ? ibApplicationInstance::GetJobManager() : nullptr;
	if (jobs != nullptr && session != nullptr) {
		try {
			const std::shared_ptr<ibBackgroundRun> run = jobs->StartBackground(
				[compose, shown = std::weak_ptr<ibSpreadsheetObject>(sheet), session = session->shared_from_this()](ibSession*) -> ibValue {
					auto composed = std::make_shared<ibSpreadsheetObject>();
					ibString failure;
					try {
						compose(*composed);
					}
					catch (const ibBackendInterruptException&) {
						composed.reset();   // stopped: whoever stopped it is the one who asked
					}
					catch (const ibCoreException& err) {
						composed.reset();
						failure = err.GetErrorDescription();
					}
					session->Submit([shown, composed, failure]() {
						const std::shared_ptr<ibSpreadsheetObject> sheet = shown.lock();
						if (sheet == nullptr)
							return;   // its tab was closed
						if (composed != nullptr)
							*sheet = std::move(*composed);
						else
							sheet->SetComposeError(failure);   // said over it, where the wheel turned; none — stopped
						if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
							frame->RefreshFrame();   // nobody asked for this frame, so nobody would see it until they asked for another
					});
					return ibValue();
				},
				_("composing a list"), ibJobTenancy::Tenant);
			sheet->SetComposing(std::shared_ptr<void>(run.get(), [run](void*) { run->Cancel(); }));
		}
		catch (const ibCoreException&) {
			// Nothing to rent — composed here.
		}
	}
	if (!sheet->IsComposing())
		compose(*sheet);

	if (ibBackendDocFrame* const frame = ibSession::CurrentFrame())
		frame->ShowSpreadsheetDocument(title, sheet);
}

// The desktop's ibTableViewCtrl::ShowViewMode, its window the client's (wxTableViewModeDialog): the mode in force sent,
// the one chosen put on as the control's own change of it is.
void ibValueModelTableBox::Command_ShowViewMode()
{
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		return;

	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::ViewMode));
	request.SetValue(ibProtocol::ibRequest::ibViewMode::Picture, ibBackendPicture::SendPicture(g_picHierarchyCLSID));
	request.SetValue(ibProtocol::ibRequest::ibViewMode::Mode, static_cast<std::int32_t>(m_propertyViewMode->GetValueAsEnum()));

	ibDataNode response;
	if (!frame->Request(request, response) || !response.FindField(ibProtocol::ibRequest::ibViewMode::Mode))
		return;   // cancelled

	const std::int32_t chosen = response.GetValue<std::int32_t>(ibProtocol::ibRequest::ibViewMode::Mode);
	if (chosen >= ibDataViewTree && chosen <= ibDataViewList)
		OnViewModeChanged(static_cast<ibDataViewViewMode>(chosen));
}