#ifndef __TABLE_BOX_H__
#define __TABLE_BOX_H__

#include "backend/tabularModel.h"   // ibValueModel, and through it ibDataViewItem
#include "backend/srcDataObject.h"  // ibSourceDataObject — the table box is a source: its field, the current row
#include "backend/compiler/enumUnit.h"   // ibValueEnumeration template + AddEnumeration

#include "frmserver/visualView/ctrl/window.h"
#include "frmserver/visualView/ctrl/typeControl.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode — a row as it was written last (m_changedRows)
#include "core/description/sourceDescription.h"   // ibSourceDescription (full [head, field] binding path)

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

// The two choices a table's own properties make — what the cursor highlights and how a source with
// folders or parents is shown. Values of the PROPERTIES, so they are the model's; a client reads them
// off the frame and draws accordingly.
enum ibDataViewSelectionMode {
	ibDataViewSelectCell = 0,
	ibDataViewSelectRow  = 1,
};
// How many rows are picked out at a time (ibProtocol::ibForm::ibTable::ibSelectionMode).
enum ibTableSelectionMode {
	ibTableSelectionMode_SingleRow = 0,
	ibTableSelectionMode_MultiRow  = 1,
};
enum ibDataViewViewMode {
	ibDataViewTree,
	ibDataViewHierarchical,
	ibDataViewList,
};

// Column groups: the placement (ibColumnGroupKind) — a property of the group control; the geometry it
// decides is the client's.
#include "core/graphics/geometry.h"

struct ibSettingsDescription;   // compositionDescription.h — the reader's setting a list is narrowed by
struct ibFilterNodeDescription;   // …and one node of a filter — what a search narrows the table's read by

//********************************************************************************************
//*                                 define commom clsid									     *
//********************************************************************************************

//COMMON TABLE & COLUMN
constexpr ibClassId g_controlTableBoxCLSID = control_to_clsid("CT_TABL");
constexpr ibClassId g_controlTableBoxColumnCLSID = control_to_clsid("CT_TBLC");
constexpr ibClassId g_controlTableBoxColumnGroupCLSID = control_to_clsid("CT_TBCG");

// The table box's field (ibValueModelTableBox::GetSourceExplorer): the current row. A table's own nodes are negative
// multiples of 8 (g_settingsFilterId -8 … -24) — the next free one.
constexpr ibSourceId g_tableBoxCurrentRowId = -32;

//********************************************************************************************
//*                                 Value TableBox                                           *
//********************************************************************************************

class ibValueEnumTableBoxRowSelectionMode :
	public ibValueEnumeration<ibDataViewSelectionMode> {
	public:
	ibValueEnumTableBoxRowSelectionMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibDataViewSelectionMode::ibDataViewSelectCell, ibT("SelectCell"), ibTRANSLATE("Select cell"));
		AddEnumeration(ibDataViewSelectionMode::ibDataViewSelectRow, ibT("SelectRow"), ibTRANSLATE("Select row"));
	}
private:
};

class ibValueEnumTableBoxSelectionMode :
	public ibValueEnumeration<ibTableSelectionMode> {
	public:
	ibValueEnumTableBoxSelectionMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibTableSelectionMode::ibTableSelectionMode_SingleRow, ibT("SingleRow"), ibTRANSLATE("Single row"));
		AddEnumeration(ibTableSelectionMode::ibTableSelectionMode_MultiRow, ibT("MultiRow"), ibTRANSLATE("Several rows"));
	}
private:
};

class ibValueEnumTableBoxViewMode :
	public ibValueEnumeration<ibDataViewViewMode> {
	public:
	ibValueEnumTableBoxViewMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibDataViewViewMode::ibDataViewHierarchical, ibT("Hierarchical"), ibTRANSLATE("Hierarchical"));
		AddEnumeration(ibDataViewViewMode::ibDataViewTree, ibT("Tree"), ibTRANSLATE("Tree"));
		AddEnumeration(ibDataViewViewMode::ibDataViewList, ibT("List"), ibTRANSLATE("List"));
	}
private:
};

class ibValueModelTableBox : public ibValueWindowCompositeSearch,
	public ibTypeControlFactory, public ibSourceDataObject, public ibBackendSourceHolder {
	public:

	////////////////////////////////////////////////////////////////////////////////////////
	void SetSource(const ibSourceId& id) { m_propertySource->SetValue(id); ibValueModelTableBox::RefreshModel(true); }
	// Full binding path [headAttrId, tableSection, ...] — the resolve walks the attribute.
	void SetSource(const std::vector<ibSourceId>& path) { m_propertySource->SetValue(ibSourceDescription(path)); ibValueModelTableBox::RefreshModel(true); }
	ibSourceId GetSource() const { return m_propertySource->GetValueAsSource(); }
	// This tablebox's own bound path ([headAttr, tableSection] or [headAttr]) — a child column's
	// path is this prefix + its own field id(s); the row-relative tail is what the resolve walks.
	const std::vector<ibSourceHop>& GetSourcePath() const { return m_propertySource->GetValueAsPath(); }
	////////////////////////////////////////////////////////////////////////////////////////

	ibValueModelTableBox();

	//get model
	ibValueModel* GetTableModel() const { return m_tableModel; }

	// Choice mode = this table is a VALUE PICKER (opened to return a selection to a caller). The TableBox owns
	// this affordance (like a form owns Close / Update): when on, GetStandardCommands composes Select FIRST.
	// The front-owned property is the SOLE source of truth — set at form-build from the source explorer's choice
	// flag (autobuild) or by the runtime open-as-choice path (SetChoiceMode). The dumb model carries no choice.
	bool IsChoiceMode() const { return m_propertyChoiceMode->GetValueAsBoolean(); }
	// Set at FORM-BUILD time from the source explorer (a picker source stamps its main table node — see
	// ibSourceExplorer::IsChoiceMode); this is the source-of-truth for the runtime open-as-choice path.
	void SetChoiceMode(bool on = true) { m_propertyChoiceMode->SetValue(on); }

	// Single point: resolve a dot-path column's value for ONE row (asked per shown cell by the column's
	// UpdateCell, and by Find for the value it looks for). First hop via the DUMB model (GetValueByMetaId),
	// deeper hops walk the reference; a header column through the form. Returns false for a plain column
	// (model resolves it).
	bool ResolveCellValue(const ibDataViewItem& item, const class ibValueModelTableBoxColumn* column, ibValue& out) const;

	// A dot-path column — its binding reaches PAST the tablebox prefix + one row column. Such a
	// column is resolved through the dot: read-only, so its cells take no editing (the column's ReadOnly).
	bool IsPathColumn(const class ibValueModelTableBoxColumn* column) const;

	// A FOREIGN-root column — its path is NOT under this tablebox's own bound prefix, so it is rooted
	// at a different form source: the object ABOVE the table (its header). Such a column lives in the
	// tablebox alongside the real columns but reads from the form, CONSTANT across every row of the
	// tabular section (the header doesn't vary per line). Read-only, like a dot-path column. (Mode 2)
	bool IsForeignColumn(const class ibValueModelTableBoxColumn* column) const;

	//methods & attributes
	void FillControlMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)

	//support icons
	static ibPicture GetIconGroup();

	//other
	void AddColumn();
	// Add a GROUP of columns — the columns then move into it.
	void AddColumnGroup();

	// ⭐ WHERE A COLUMN WITH THIS GROUP NAME HANGS — this table for an empty name, else the
	// group of that name, made on the first ask and found again on every later one.
	//
	// THE one description of "when a group opens", shared by both builders — the auto-built
	// form (ibValueForm::BuildForm) and a table given a source (CreateColumnCollection). Written
	// twice, they would drift; and finding the group BY NAME rather than by remembering a run also
	// means the source may hand its columns out in any order.
	//
	// `created` (optional) says a group control was just made, which the studio needs in
	// order to tell its editor about it.
	ibValueFrame* GetColumnGroupHolder(const ibString& group, bool* created = nullptr);

	// ⭐ THE DEFAULT COLUMNS, built anew whenever the table is given a source (OnPropertyChanged — the inspector, a
	// script, a drop in the studio) and when code hands it a value whose model names its own (AutoCreateColumn).
	// Bound by a path — a column per field of what the path reaches, bound through the path; bound by none — a column
	// per column of the model, reading it. The columns it had go first.
	void CreateColumnCollection();

	void CreateTable(bool recreateModel = false);

	void CreateModel(bool recreateModel = false);
	void RefreshModel(bool recreateModel = false);

	// get current line if exist
	ibValueModel::ibValueModelReturnLine* GetCurrentLine() const { return m_tableCurrentLine; }
	// …and the rows picked out, in the order they stand: those the client said with the current one, while they are the rows
	// it was shown (m_selectedRows); otherwise the current row alone. A heading of a grouping is no row, picked out or current;
	// none in a table with no other.
	std::vector<ibDataViewItem> GetSelectedItems() const;

	// Single source of truth for programmatic current-line mutation. Every path that puts the
	// table on a row — the client moving its cursor (OnCurrentRowChanged), a created value found among the
	// rows (OnUpdate) or the owner control's (OnCreated), a row the model just added, the script's
	// CurrentRow — routes through here. Pass nullptr for `line` to clear. The client is told by the
	// next frame (CurrentRow), and by the next fetch that hands the row out.
	void ApplyCurrentLine(ibValueModel::ibValueModelReturnLine* line);

public:

	virtual ~ibValueModelTableBox();

	// Available sources = the owning form's attributes of THIS control's kind (table).
	virtual bool GetSourceList(std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id) const override;

	// Unbound (no source picked) -> the table is not shown (ibValueWindow::Update writes Visible off).
	// Ask the PROPERTY (IsEmptyProperty), NOT GetSourceDesc — the latter walks the source and can be
	// broken; the property flag is cheap and safe.
	virtual bool IsUnbound() const override { return m_propertySource->IsEmptyProperty(); }
	// On a field or a TABULAR SECTION this base does not use -> not available, and not shown by the same
	// gate. Body in tableBox.cpp — a section is no column.
	virtual bool IsAvailable() const override;
	// READ-ONLY — its rows take no change: the form is view-only, or the table said so (its ReadOnly). Asked by its columns
	// and by the commands that change rows.
	virtual bool IsReadOnly() const override { return ibValueWindowCompositeSearch::IsReadOnly() || m_propertyReadOnly->GetValueAsBoolean(); }
	virtual ibSelectorDataType GetFilterDataType() const { return ibSelectorDataType::ibSelectorDataType_table; }
	virtual ibSourceDataType GetFilterSourceDataType() const { return ibSourceDataType::ibSourceDataType_table; }

	//Get source object
	virtual ibSourceDataObject* GetSourceObject() const;

	// A cell of its current row stands on that row and on the object above it — for its columns and for a field
	// bound through the row (Box.CurrentRow.X).
	virtual ibChoiceHolder GetChoiceHolder() const override;

	// This tablebox's bound path ([headAttr, tableSection] or [headAttr] for a list) — MUTABLE ref (like
	// GetTypeDesc): read it, or assign to bind (GetSourceDesc() = desc). A child column composes its own
	// path as THIS path + its column id.
	virtual ibSourceDescription& GetSourceDesc() const override { return m_propertySource->GetValueAsSourceDesc(); }

#pragma region _source_data_

	// ⭐ THE TABLE BOX IS A SOURCE ITSELF (Max, 2026-12-01): its field Box.CurrentRow (g_tableBoxCurrentRowId) — a field,
	// not a table — leads to the row it stands on; what a row holds is read off the model's columns. Counted as the
	// control value is; its metaobject is its model's. Bodies in tableBox.cpp.
	virtual const ibMetaData* GetSourceMetaData() const override { return GetMetaData(); }
	virtual ibClassId GetSourceClassType() const override;
	virtual ibString GetSourceCaption() const override { return GetString(); }
	virtual void SourceIncrRef() override { ibValue::IncrRef(); }
	virtual void SourceDecrRef() override { ibValue::DecrRef(); }
	virtual bool IsEmpty() const override { return false; }
	virtual const ibUniqueKey& GetSourceGuid() const override;
	virtual const ibValueMetaObjectCompositeData* GetSourceMetaObject() const override;
	virtual const ibSourceExplorer* GetSourceExplorer() const override;
	// …and the record it stands on, named outside it — what a typed command of its form runs on: the current row's
	// reference, as Select hands it back. No row, none.
	virtual ibValue* GetSourceReference() const override;
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;
	// …and what a field under CurrentRow says: its model's column says it, as its row holds the value.
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const override;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const override;
	virtual ibString GetMask(const ibSourceId& id) const override;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const override;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const override;

	// ⭐ …AND A HOLDER OF ITS FORM'S, as the form's attributes are (ibBackendSourceHolder): a field binds through it. Its
	// own name, its id from the form's one count, a TABLE's kind — what it is; a field walks through it to its current
	// row and never takes it whole (ibValueForm::GetSourceList) — never the main one; the source it holds is itself.
	virtual ibString GetName() const override { return GetControlName(); }
	virtual ibFormId GetId() const override { return GetControlId(); }
	virtual ibSourceDataType GetSourceDataType() const override { return ibSourceDataType::ibSourceDataType_table; }
	virtual bool IsMain() const override { return false; }
	virtual const ibSourceDataObject* GetSourceValue() const override { return this; }

#pragma endregion

	//get form owner
	virtual ibValueForm* GetOwnerForm() const { return m_formOwner; }
	// …and the source view a command pressed on its bar runs on — the box itself, a source of its own (its current row).
	virtual ibSourceDataObject* GetSourceView() const override { return const_cast<ibValueModelTableBox*>(this); }

	//get metaData
	virtual const ibMetaData* GetMetaData() const;

	//get type description
	virtual ibTypeDescription& GetTypeDesc() const {
		return m_propertySource->GetValueAsTypeDesc();
	}

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	// before run — the model
	virtual bool InitializeControl() { CreateModel(); return true; }

	// ⭐ CREATED — the form has opened: the model taken again, the reader's own setting marked "restore on open"
	// put on it, and a choice form's list standing on the value it was opened for. The window's OnCreated.
	// Just made by the studio (firstCreated), with no source — bound to a fresh attribute first (the desktop's).
	virtual void OnCreated(ibVisualHost* host, bool firstCreated) override;
	// …and the form closed: the table lets go of its model's view (the window's Cleanup).
	virtual void OnCleanup(ibVisualHost* host) override;

	//get title
	virtual ibString GetControlTitle() const {

		if (!m_propertySource->IsEmptyProperty()) {
			ibValue pvarPropVal;
			if (m_propertySource->GetDataValue(pvarPropVal))
				return _("Table") + ibT(": ") + stringUtils::GenerateSynonym(pvarPropVal.GetString());
		}

		return _("Table") + ibT(": ") + _("<empty source>");
	}

	// The window's state and the command bar's, then what the table decides at run time: the
	// current row as a handle the client was given (CurrentRow, absent while that row has not been
	// handed out), the column the cursor stands on (CurrentColumn), the cell whose editor is open
	// (Edit {Row, Column} — the client opens its editor there, and closes one the table did not take),
	// ChoiceMode and ViewMode. When the Version is new, State may also carry Rows once — the first page,
	// as Fetch would give it — so the frame that names that Version need not be followed by a fetch. A
	// client that finds no Rows still asks Fetch, as before. The model's view is attached here, and a
	// value just created from this list is looked for among the rows — what the window used to do
	// whenever it was redrawn.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;

	// Auto: the room there is, both ways — the rows scroll in it.
	virtual int GetAutoStretch(int along) const override { return ibOrientation_Horizontal | ibOrientation_Vertical; }

	// The table's own: Row — the cursor moved (Row: a handle; Column — across to it); Open without a
	// Column — a row activated; Sort, Move and Resize — a column's header (Column). A CELL'S are its
	// column's, the field's events on a row (OnCellEvent). Everything else is the composite's (the
	// command bar).
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;
	// Row always — the row the cursor stands on is the server's current row; Input while the script handles
	// OnActivateRow, which a cell's Input moving the cursor fires; Open while it handles Selection, which may keep the
	// platform's editor shut. A cell's editor opens only when the table takes it (Edit in the frame that answers).
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const override;
	// A value handed back by a form opened with the table as its owner (ibValueForm::ChoiceDocForm) — raised as the
	// table's ChoiceProcessing (#759). A cell's choice is its column's.
	virtual void ChoiceProcessing(ibValue& selected) override;

	// ⭐ THE ROWS A CLIENT SHOWS, written by the table itself. `request`: Direction (std::int32_t: 0 reset,
	// 1 forward, -1 backward), Anchor (std::int32_t row handle; 0 none), Count (std::int32_t, 1..500), Parent (std::int32_t handle
	// of the container whose children are asked for; 0 the top level). `response`: one child per row
	// (metaId = its handle) with Container, Group (a group row's caption), ReadOnly (no cell of it can be
	// edited) and one child per SHOWN column (metaId = the column's control id) carrying the cell (the
	// column's UpdateCell); End when that side is exhausted; CurrentRow when the current row is among them.
	// Direction 3 (Shown) — the rows handed out so far, in the order they are shown, a folder's under it (Parent, its
	// handle): nothing is read and nothing moves — neither the cursor, nor the folder, nor what the client holds.
	virtual bool Fetch(const ibDataNode& request, ibDataNode& response) override;

	//get component type
	virtual int GetComponentType() const { return COMPONENT_TYPE_WINDOW; }

	// Its columns and their groups.
	virtual bool FilterChild(const ibClassId& clsid) const override {
		return clsid == g_controlTableBoxColumnCLSID || clsid == g_controlTableBoxColumnGroupCLSID;
	}

	// A table bound to the form's MAIN attribute doesn't carry its own command bar — the form's
	// toolbar already serves those commands, so a table bar would just duplicate them (Add / Mark
	// as delete twice). Suppress it: no toolbar layer, no "Command interface" node, no AutoFill.
	virtual bool HasCommandBar() const override;

	// This table IS the form's main source — its WHOLE binding path is the main attribute (a single hop). THE
	// authoritative "am I the main view" fact: HasCommandBar reads it (a main view shows no bar of its own —
	// the form toolbar serves it), and the form's command-provider resolve finds it by this (formAction.cpp).
	// A nested source (a tabular section, path [mainAttr, section]) has the main attribute only as its HEAD —
	// not main-bound; it keeps its own bar.
	virtual bool IsMainSourceBound() const override;

	//support icons
	virtual ibPicture GetIcon() const;

	/**
	* Property events
	*/
	virtual void OnPropertyCreated(ibProperty* property);
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

	/**
	* Override actionData
	*/

	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType);
	// The command bar calls this (generic id, form). The TableBox reads the rows a command runs against — its
	// current row plus the create ANCHOR (resolved per view mode, see CallAsAction) — and either runs a view-state
	// command DIRECTLY against the table (Command_*), or forwards the OBJECT command to the model as
	// CallAsCommand(id, {selection, anchor, column}, form) — the ibStandardCommandTabular contract.
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm);

	//contol value
	virtual bool HasValueInControl() const {
		return m_propertySource->IsEmptyProperty();
	}

	virtual bool GetControlValue(ibValue& pvarControlVal) const;
	virtual bool SetControlValue(const ibValue& varControlVal = ibValue());

private:

	// ⭐ THE SEARCH FIELD'S DOOR — the text typed into it (ibValueWindowCompositeSearch): the rows are read anew from the
	// top, narrowed to the ones holding it. The narrowing is this table's READ's alone (Fetch scopes its reads to
	// GetSearchCondition): a script walking the same rows — a posting over a tabular section — never meets it.
	virtual void Search(const ibString& text) override;

	// WHAT THE CLIENT DID — the table's model methods its events map onto (OnClientEvent); each keeps
	// the model half of what the window's handler did.

	// The cursor moved to a row: the row becomes the current line, and then the script hears OnActivateRow — with
	// CurrentRow the new row, which is what a panel beside the table reads. True, and nothing heard, when it already
	// is. False — an unknown handle.
	bool OnCurrentRowChanged(std::int32_t rowHandle);
	// ⭐ A CELL'S EVENT — Input, Change, Select, Open, Clear naming Row and Column: the field's events,
	// and the column's. Its editor and its buttons work on the current line's value, as the window's
	// did, so the row named becomes the current line first.
	bool OnCellEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args);
	// …and the column it stands on across — what the by-column verbs and the Edit command read.
	void OnCurrentColumnChanged(const ibFormId& columnId);
	// A header clicked: sort by that column's field — flipped when it already is the sole sort — and
	// re-read. False when the model does not sort or the column has no field to sort by.
	bool OnColumnClick(const ibFormId& columnId);
	// A column dragged to another place, possibly into another group (`holderId` 0 = the table itself):
	// the control tree is brought to the same story.
	bool OnColumnMoved(const ibFormId& columnId, const ibFormId& holderId, unsigned int position);
	// A column's header edge dragged: the width the column ASKS for is recorded.
	void OnColumnResized(const ibFormId& columnId, int width);
	// The person switched list / tree / hierarchy.
	void OnViewModeChanged(ibDataViewViewMode viewMode);
	// …and the view the table shows NOW: the one its property holds, and while it is searched a flat List — a row
	// found deep in a folder is shown where it is found, not behind the folder holding it.
	ibDataViewViewMode GetViewMode() const;

	// Something is looked for — the text typed or a condition of Find, Advanced search.
	bool IsSearched() const;
	// ⭐ THE CONDITION THE SEARCH IS — an AND group of what Find and Advanced search put on columns
	// (m_searchConditions) and, while text is typed, what it looks for (m_searchTextCondition). A group with no lines
	// while nothing is searched.
	ibFilterNodeDescription GetSearchCondition() const;
	// The fields of what a column shows that hold text, the ones text is looked for in — see the body. None: a number,
	// a date, a flag — compared as values (Search).
	std::vector<ibString> GetTextFields(const class ibValueModelTableBoxColumn* column) const;
	// ⭐ FIND — Find pressed over the table (its event Find: Text, Down, MatchCase, WholeWord): the next row it shows —
	// below the current one, or above it — holding the text in a cell shown, as the cell reads, becomes the current one;
	// nothing is narrowed. None holds it: said.
	void OnFind(const ibDataNode& args);
	// Double-click / Enter on a row, which becomes the current line. The script's Selection first — the row, the
	// column the cursor stands on, and standard processing, which off leaves the row to it. Then the platform's own:
	// choice → the row is returned; a row with an editable cell → that cell's editor opens (Edit); a read-only row →
	// the model opens the row's value (a list opens its object form).
	void OnRowActivated(std::int32_t rowHandle);
	// May the client open its inline editor on this cell?
	bool OnCellEditStarting(std::int32_t rowHandle, const ibFormId& columnId) const;

	// What the model said happened to its rows — the model's view (ibTableModelView) calls these.
	// A row appended or inserted becomes the current line and the script hears OnAddRow; a row deleted
	// is heard by OnDeleteRow and is no longer handed out.
	void OnRowAdded(const ibDataViewItem& item);
	void OnRowDeleted(const ibDataViewItem& item);
	// …and whatever it said, the rows are others than the client read: their version goes up (see m_rowsVersion).
	void OnRowsChanged();
	// …but a value of one of them, which moves none: that row alone is written again (m_changedRows).
	void OnRowChanged(const ibDataViewItem& item, ibModelId col);

	// The form asked before a command adds or deletes rows - BeforeAddRow, BeforeDeleteRow. False: it refused.
	bool CallBeforeRowAction(ibRowAction action, const struct ibDataViewCommandContext& ctx);

	// The commands of the view-state band the TableBox composes — run DIRECTLY against the table and its
	// model (no model → notifier shim).
	void Command_Choose(ibBackendValueForm* srcForm);
	void Command_ShowListSettings();
	// ⭐ THE SEARCH'S OWN COMMANDS — «Find: <column> - <value>»: the rows whose field holds what the current cell does;
	// «Advanced search»: what to look for and where, asked in the client's window (ibRequest::ibSearch); «Cancel
	// search»: the text and every condition gone. Each reads the rows anew as typing into the field does (Search).
	void Command_Find();
	void Command_FindAdvanced();
	void Command_FindCancel();
	// The reader's own saved settings — restore one, or save what is in force. Both open the
	// composer world's shelf, under the List category.
	void Command_ShowSavedSettings(bool restore);

	void Command_ShowViewMode();
	// ⭐ WHAT IS ON THE SCREEN, AS A DOCUMENT: the composition in force, printed by the report's own sheet
	// driver into a spreadsheet document, which is then shown. `chosen` — the columns to print (control
	// ids); empty = every shown column. See the body.
	void Command_OutputList();
	// THE CONTEXT MENU AS IT STANDS NOW — the desktop's OnContextMenu: the table's standard commands into `state`'s
	// ContextMenu, a group's under one entry, each with its key; a view-only form greys the ones that modify data.
	void UpdateContextMenu(ibDataNode& state);
	// The rows written again in place, into the State (Changed).
	void UpdateChangedRows(ibDataNode& state);

	// ⭐ WHERE THIS LIST'S SAVED SETTINGS LIVE — the guid of the METAOBJECT behind the attribute this
	// box is bound to, asked of the attribute's own source (Max, 2026-08-26: *"the unique identifier
	// of the attribute it is bound to, from the source — it is there"*). Not the control's guid: the
	// settings belong to what is shown, so the box may be redrawn without losing them. Empty when
	// nothing is bound, and then there is no shelf.
	ibGuid SettingsObjectKey() const;

	// The double-click's decision (see OnRowActivated); the column id to edit, 0 when none.
	ibFormId ActivateRow(const ibDataViewItem& item);
	// The cell the inline editor opens on for `item`: the current column when its cell is editable, else
	// the first shown column whose cell is. Null when no cell of the row is (a list row).
	class ibValueModelTableBoxColumn* FindEditableColumn(const ibDataViewItem& item) const;
	// This table's column with that control id, wherever it hangs (groups included); null when none.
	class ibValueModelTableBoxColumn* FindColumn(const ibFormId& columnId) const;

	// WHERE A NEW ELEMENT IS CREATED — the anchor a create command runs against, per view mode: the folder
	// drilled into (Hierarchical), the folder the current row is or stands in (Tree), none (List).
	ibDataViewItem GetCreateAnchor() const;

	// THE MODEL'S VIEW — added to the model's data view (what the window's AssociateModel did), once per
	// model: a model handed over since the last time takes it over, and a real model swap forgets the
	// rows and the current line of the old one.
	void AttachModelView();
	void DetachModelView();

	// THE ROWS HANDED OUT — a handle per row, from a counter, never another row's: a row handed out already keeps its
	// handle, and hangs under `parentHandle` from here (`added` — it did not).
	std::int32_t HandRow(const ibDataViewItem& item, std::int32_t parentHandle, bool& added);
	// …and the current line's, handed out when it was not yet; 0 - it stands on none.
	std::int32_t HandCurrentRow();
	ibDataViewItem FindRow(std::int32_t handle) const;
	// The handle of a row the client was given — by its object, else by its identity (a row re-read as a
	// new object, a restore stub). 0 when it was not handed out.
	std::int32_t FindRowHandle(const ibDataViewItem& item) const;
	void ForgetRow(std::int32_t handle);           // …the row and the rows handed out under it
	void ForgetChildRows(std::int32_t handle);
	void ForgetAllRows();
	// Over the limit, the rows furthest from where the client is reading go: the end opposite to the
	// direction just fetched (`fromBack` after a backward fetch). `keep` — the top-level row the fetch was
	// under, never forgotten by it.
	void TrimRows(bool fromBack, std::int32_t keep);

	// The columns under `parent` in the order they are shown — walked depth-first, a column group's too.
	static void CollectColumns(const ibValueFrame* parent, std::vector<class ibValueModelTableBoxColumn*>& out);

	// The model's view, defined in tableBox.cpp.
	class ibTableModelView;
	// …and the writer of a fetch's rows, there too.
	class ibRowWriter;

	// One row handed out: the row, the container it was fetched under (0 = the top level) and the rows
	// fetched under it.
	struct ibFetchedRow {
		ibDataViewItem m_item;
		std::int32_t m_parent = 0;
		std::vector<std::int32_t> m_children;
	};

#pragma region __property_define_h__

	ibPropertyCategory* m_categoryInfo = ibPropertyObject::CreatePropertyCategory(ibT("Info"), _("Info"));
	ibPropertyBoolean* m_propertyHeader = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInfo, ibT("Header"), _("Header"),
		_("Whether the column headers are shown above the rows. On by default; clicking a header sorts by that column."), true);
	ibPropertyUInteger* m_propertyHeaderHeight = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryInfo, ibT("HeaderHeight"), _("Header height"),
		_("The header's height in text lines. At least 1, and never less than the column groups need, so a grouped header always fits."), 1);
	ibPropertyBoolean* m_propertyFooter = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInfo, ibT("Footer"), _("Footer"),
		_("Whether a footer row is shown under the rows, carrying each column's footer text (a total, for example). Off by default."), false);
	ibPropertyUInteger* m_propertyFooterHeight = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryInfo, ibT("FooterHeight"), _("Footer height"),
		_("The footer's height in text lines, used when the footer is shown. Default 1."), 1);
	ibPropertyUInteger* m_propertyFreezeRow = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryInfo, ibT("FreezeRow"), _("Freeze row"),
		_("How many leading rows stay in place while the rest scroll vertically. 0 (the default): none."), 0);
	ibPropertyUInteger* m_propertyFreezeCol = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryInfo, ibT("FreezeCol"), _("Freeze column"),
		_("How many leading columns stay in place while the rest scroll horizontally - keeps a name column visible in a wide table. 0 (the default): none."), 0);
	ibPropertyBoolean* m_propertyHorizontalLines = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInfo, ibT("HorizontalLines"), _("Horizontal lines"),
		_("Whether a line is drawn between two rows. On by default. Off, the rows run on unlined - a list of names reads as a list; the header and the footer keep their own lines, and the current row keeps its highlight."), true);
	ibPropertyBoolean* m_propertyVerticalLines = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInfo, ibT("VerticalLines"), _("Vertical lines"),
		_("Whether a line is drawn between two columns. On by default. Off, the cells of a row stand side by side unlined - a table of one or two columns needs none; the header keeps its own lines, and the current cell keeps its highlight."), true);
	ibPropertyCategory* m_categoryData = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertySource* m_propertySource = ibPropertyObject::CreateProperty<ibPropertySource>(m_categoryData, ibT("Source"), _("Source"),
		_("The form attribute the table shows: a dynamic list, a value table or tree, or a tabular section of the form's object. The table's columns are bound to its fields, and its command bar gets the source's commands."));
	ibPropertyBoolean* m_propertyReadOnly = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryData, ibT("ReadOnly"), _("Read only"),
		_("Whether the table's rows are shown but not edited. Off by default. On, a cell is entered as a field only viewed: its text can be read whole and copied and what it refers to opened, and nothing in it is changed; the commands that change the rows - Add, Copy, Edit, Delete, moving a row - are greyed on its bar and in its context menu. For rows the program fills by itself."), false);
	ibPropertyEnum<ibValueEnumTableBoxSelectionMode>* m_propertySelectionMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumTableBoxSelectionMode>>(m_categoryData, ibT("SelectionMode"), _("Selection mode"),
		_("How many rows can be picked out at a time. Single row (the default): the current one. Several rows: Ctrl and a click add a row, Shift takes the rows between; the table's SelectedRows holds them, deleting, marking and posting are done to all of them, and Select of a choice form answers with an array of them."),
		ibTableSelectionMode::ibTableSelectionMode_SingleRow);
	ibPropertyEnum<ibValueEnumTableBoxRowSelectionMode>* m_propertyRowSelectionMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumTableBoxRowSelectionMode>>(m_categoryData, ibT("RowSelectionMode"), _("Row selection mode"),
		_("What the cursor highlights. Select cell (the default): one cell, moved cell by cell - suits a table edited in place. Select row: the whole row - suits a list rows are picked or opened from."),
		ibDataViewSelectionMode::ibDataViewSelectCell);
	ibPropertyEnum<ibValueEnumTableBoxViewMode>* m_propertyViewMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumTableBoxViewMode>>(m_categoryData, ibT("ViewMode"), _("View mode"),
		_("How a source with folders or parents is shown. Hierarchical (the default): one level at a time, entering a folder to see its contents. Tree: an expandable tree. List: every row flat, hierarchy ignored. The user can switch it at run time."),
		ibDataViewViewMode::ibDataViewHierarchical);
	// Value-picker flag: when set (or when the bound list-model is a picker), the Select command is composed FIRST.
	ibPropertyBoolean* m_propertyChoiceMode = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryData, ibT("ChoiceMode"), _("Choice mode"),
		_("Whether the table works as a picker: double-click or Enter hands the current row back to whoever opened the form, instead of opening or editing it, and a Select command leads its command bar. Set automatically on a choice form's list."),
		false);
	ibPropertyCategory* m_categoryEvent = ibPropertyObject::CreatePropertyCategory(ibT("Event"), _("Event"));
	ibEventControl* m_eventSelection = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("Selection"), _("Selection"), _("On a double click or Enter on a row, before the platform opens, edits or chooses it. Field is the column the cursor stands on; turning standard processing off leaves the row to the handler."), std::vector<ibString>{ ibT("Control"), ibT("RowSelected"), ibT("Field"), ibT("StandardProcessing") });
	ibEventControl* m_eventOnActivateRow = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnActivateRow"), _("Activate row"), _("When a row has become the current one: the table's CurrentRow is that row."), std::vector<ibString>{ {ibT("Control")} });
	ibEventControl* m_eventBeforeAddRow = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("BeforeAddRow"), _("Before add row"), _("When a person adds a row - by the bar, the context menu or a key - and before there is one; in a list, before the new item's form opens. Cancel = True: nothing is added. Clone: it is a copy of the current row. Folder: it is a folder or a group. A row added by code does not raise it."), std::vector<ibString>{ ibT("Control"), ibT("Cancel"), ibT("Clone"), ibT("Folder") });
	ibEventControl* m_eventBeforeDeleteRow = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("BeforeDeleteRow"), _("Before delete row"), _("When a person deletes rows, and before they are gone: CurrentRow and SelectedRows are the ones to be deleted. It comes once for all of them. Cancel = True: they stay. A row marked for deletion or deleted by code does not raise it."), std::vector<ibString>{ ibT("Control"), ibT("Cancel") });
	// After-add / after-delete pair — fires when the MODEL says a row was added / deleted (the model's
	// view, ibTableModelView: whatever added it — a command, the script), so script observes creation
	// regardless of source.
	ibEventControl* m_eventOnAddRow = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnAddRow"), _("On add row"), _("When a new row has been inserted"), std::vector<ibString>{ ibT("Control"), ibT("RowAdded") });
	ibEventControl* m_eventOnDeleteRow = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnDeleteRow"), _("On delete row"), _("When a row has been deleted"), std::vector<ibString>{ ibT("Control"), ibT("RowDeleted") });
	ibEventControl* m_eventChoiceProcessing = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("ChoiceProcessing"), _("Choice processing"), _("When a form opened with the table as its owner hands a value back (NotifyChoice, or a choice in a picker list): items picked into the table's list. The handler does with the value what the form needs: the table itself does nothing with it. The form's own ChoiceProcessing runs first."), std::vector<ibString>{ ibT("Control"), ibT("ValueSelected") });

#pragma endregion

	ibValuePtr<ibValueModel> m_tableModel;
	ibValuePtr<ibValueModel::ibValueModelReturnLine> m_tableCurrentLine;

	// THE MODEL'S VIEW and the model it was added to. The model owns the view once it is added (and deletes
	// it when it goes); it is HELD here so that it cannot go while the view is on it.
	ibTableModelView* m_modelView;
	ibValuePtr<ibValueModel> m_viewModel;

	// THE ROWS HANDED OUT — by handle, by row object (the reverse lookup), and the top-level ones in display
	// order (the ends a trim takes from). At most s_maxFetchedRows of them.
	std::map<std::int32_t, ibFetchedRow> m_fetchedRows;
	std::map<const ibDataViewObject*, std::int32_t> m_fetchedHandles;
	std::deque<std::int32_t> m_topRows;
	std::int32_t m_nextRowHandle;

	// The folder the client has drilled into in the Hierarchical view (the Parent of its last reset) —
	// where a new element is created, and what Output list is delimited by. Empty at the top.
	ibDataViewItem m_drillItem;
	// …and the folder the client stands in as it read it (the Parent of that reset): the level the server left is said
	// back (Parent in the State) only while the client still stands in one. 0 = the top.
	std::int32_t m_clientParent = 0;
	// The column the cursor stands on across (OnCurrentColumnChanged); 0 = none said.
	ibFormId m_currentColumn;
	// The row the client's cursor stands on — as it told (OnCurrentRowChanged) or was told (CurrentRow): what the
	// current row is not said back as. 0 = none yet.
	std::int32_t m_clientRow;
	// …and the column, the same way: told (OnCurrentColumnChanged) or told it (CurrentColumn — one Find moved to).
	ibFormId m_clientColumn;
	// THE ROWS THE CLIENT SAID ARE PICKED OUT with m_clientRow, by their handles, and the Version it was shown them in: asked
	// (GetSelectedItems), they hold while both are what they were, so nobody has to remember to let them go.
	struct ibSelectedRows {
		std::vector<std::int32_t> m_rows;
		std::int32_t m_currentRow = 0;
		std::int32_t m_version = 0;
	} m_selectedRows;
	// ⭐ THE CELL WHOSE EDITOR IS OPEN — what the window's editor was: opened by a row activated, the Edit
	// command or the client's own Input the table took; over with the text committed (Change) or the cursor
	// moved off it (Row). 0 = none.
	std::int32_t m_editRow;
	ibFormId m_editColumn;
	// A sort changed the order: the next reset reads from the top instead of around the current row,
	// whose position was a position in the OLD order.
	bool m_fetchFromTop;
	// ⭐ WHAT FIND AND ADVANCED SEARCH LOOK FOR — a condition per column (by its control id), a second on the same
	// column in the first one's place. The search's, as its text is: ANDed with it (GetSearchCondition), never the
	// reader's setting, gone with Cancel search.
	std::map<ibFormId, ibFilterNodeDescription> m_searchConditions;
	// …and what the text typed looks for: an OR group, a line per field (Search) — read once as it is typed, since a
	// reference is found by asking the base.
	ibFilterNodeDescription m_searchTextCondition;
	// IsSearched as of the last Search — a list form's bar is drawn again as it turns (Search).
	bool m_searched = false;

	// THE ROWS' VERSION — up whenever the model says its rows changed (a sort, a filter, a value written, a
	// row added or deleted), written in the State: a client reads its rows again when it is another than it
	// read them at. A fetch's own reads leave it as it is (m_fetching).
	std::int32_t m_rowsVersion = 1;
	// The Version whose Rows were last written into State — so the first page rides one frame, not every later one.
	std::int32_t m_rowsSentVersion = -1;
	// THE ROWS WRITTEN AGAIN IN PLACE since the client was told that Version (State's Changed) — each as it was written last,
	// said with every frame: one the client did not get is made up for by the next, and the patch carries those that differ
	// alone. None yet: changed since, the next frame writes it. They hold while the Version is theirs.
	struct ibChangedRows {
		std::map<std::int32_t, std::optional<ibDataNode>> m_rows;
		std::int32_t m_version = 0;
	} m_changedRows;
	bool m_fetching = false;
	unsigned int m_formUpdates = 0;   // the form's updates this table has had its rows read again for

	// (NO SETTING KEPT HERE — see the gridbox: the ACTIVE one lives on the model, in its composer.)
};

//********************************************************************************************
//*                            TableBox column GROUP                                         *
//********************************************************************************************

// The orientation, as the user picks it. A TYPE rather than a flag: the grid asks
// what KIND a group is, and a third kind (say, one that wraps) is a member here and
// a case in the layout, not a second boolean somewhere.
class ibValueEnumTableBoxColumnGrouping :
	public ibValueEnumeration<ibColumnGroupKind> {
	public:
	ibValueEnumTableBoxColumnGrouping() : ibValueEnumeration() {}
	virtual void CreateEnumeration() {
		AddEnumeration(ibColumnGroupHorizontal, ibT("Horizontal"), ibTRANSLATE("Horizontal"));
		AddEnumeration(ibColumnGroupVertical, ibT("Vertical"), ibTRANSLATE("Vertical"));
		AddEnumeration(ibColumnGroupInCell, ibT("InCell"), ibTRANSLATE("In cell"));
	}
private:
};

// A GROUP OF COLUMNS — a header that owns columns, plus the direction they run in.
//
// It renders NOTHING of its own in the rows: it is a title in the header and a
// decision about where its columns go. Horizontal keeps them side by side under one
// title (the classic look); Vertical stacks them inside one width, so the row grows
// taller instead of wider — twelve account-dimension columns become three, and the
// titles stop being cut to "Account di...".
//
// Groups nest, so "Amount (Qty Dr / Qty Cr / currency amount)" beside
// "Account Dr (its dimensions under it)" is just two of them side by side.
class ibValueModelTableBoxColumnGroup : public ibValueControl {
public:

	ibValueModelTableBoxColumnGroup();

	// The table this group serves — groups nest, so it is looked for up the tree.
	ibValueModelTableBox* GetOwner() const;

	// The same lines a notebook writes to add a page.
	void AddColumn();
	void AddColumnGroup();

	// Building a group from code takes exactly two things: what it is called and
	// which way its columns run. The caption goes in as written — every language at
	// once — and comes out so (else its name); GetControlTitle reads it in one.
	void SetCaption(const ibString& caption) { m_propertyTitle->SetValue(caption); }
	ibString GetCaption() const;
	void SetGrouping(ibColumnGroupKind kind) { m_propertyGrouping->SetValue(kind); }
	ibColumnGroupKind GetGrouping() const { return m_propertyGrouping->GetValueAsEnum(); }
	// Does the title take a band of the header (Show title) — the client's group asks the same of what it was sent.
	bool IsTitleShown() const { return m_propertyShowTitle->GetValueAsBoolean(); }

	// Shown — its own Visible and the feature options; what it holds goes with it.
	virtual bool IsVisible() const override;

	//support icons
	static ibPicture GetIconGroup();

public:

	//get metaData
	virtual const ibMetaData* GetMetaData() const;

	//get title
	virtual ibString GetControlTitle() const;

	// Caption (its title, else its name) and Visible (IsVisible). Its kind, alignment and whether
	// the title is shown are the schema's: the client reads them off the properties as saved.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;

	//get component type — a header, not a window
	virtual int GetComponentType() const { return COMPONENT_TYPE_ABSTRACT; }

	// What a table takes — columns, and groups of their own.
	virtual bool FilterChild(const ibClassId& clsid) const override {
		return clsid == g_controlTableBoxColumnCLSID || clsid == g_controlTableBoxColumnGroupCLSID;
	}

	//support icons
	virtual ibPicture GetIcon() const;

	//load & save object in control
	virtual bool ReadData(const ibDataNode& node);
	virtual bool WriteData(ibDataNode& node) const;

private:

	ibPropertyCategory* m_categoryInfo = ibPropertyObject::CreatePropertyCategory(ibT("Info"), _("Info"));
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryInfo, ibT("Title"), _("Title"),
		_("The group's title in the header, shown when Show title is on (an in-cell group always shows it as its one header cell). Can be written per language."), ibT(""));
	// VERTICAL by default — stacking the columns is what a group is added FOR. Side by
	// side is what they already do without one.
	ibPropertyEnum<ibValueEnumTableBoxColumnGrouping>* m_propertyGrouping = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumTableBoxColumnGrouping>>(m_categoryInfo, ibT("Grouping"), _("Grouping"),
		_("Where the group's columns go. Vertical (the default): stacked within one width, so the row grows taller instead of wider. Horizontal: side by side under the group's title. In cell: side by side but merged under one header cell, reading as one field. Groups nest."),
		ibColumnGroupVertical);
	// OFF by default: the plain use of a group is to STACK or MERGE its columns, and
	// that needs no title. Turned on, the group takes a band of the header above them
	// and they read as one thing under it.
	ibPropertyBoolean* m_propertyShowTitle = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInfo, ibT("ShowTitle"), _("Show title"),
		_("Whether the group's title takes a band of the header above its columns. Off (the default): the group only arranges its columns and costs the header no height."),
		false);

	ibPropertyCategory* m_categoryStyle = ibPropertyObject::CreatePropertyCategory(ibT("Style"), _("Style"));
	ibPropertyEnum<ibValueEnumHorizontalAlignment>* m_propertyHeaderAlign = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumHorizontalAlignment>>(m_categoryStyle, ibT("HeaderAlign"), _("Header align"),
		_("How the group's title is aligned in its header cell: left, center (the default) or right."), ibAlignment_Center);
	ibPropertyBoolean* m_propertyVisible = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryStyle, ibT("Visible"), _("Visible"),
		_("Whether the group and all its columns are shown. Hidden columns keep their data and can be shown again from code."), true);
};

class ibValueModelTableBoxColumn;

// ⭐ WHAT A COLUMN'S VIEW DOES — the field's scheme in a row (field.h, ibFieldViewProvider; docs/private/
// form-column-view.md): the column's View makes this child, attached — its properties and events show as the column's —
// and it answers the cells' events; the cells are the column's, each client draws them as the view is, and the view adds
// what it draws by. Made for a view by Create — the one place that knows the views.
class ibColumnViewProvider : public ibPropertyObject {
public:

	virtual ~ibColumnViewProvider() = default;

	// …answering as its column: outside, the column is the one object.
	virtual ibString GetClassName() const override;
	virtual ibString GetObjectTypeName() const override;
	virtual bool IsEditable() const override;
	virtual const ibMetaData* GetMetaData() const override;

	// Its part of a cell (ibValueModelTableBoxColumn::UpdateCell): a boolean's truth, `Checked` — an Input's tick and
	// check box, a Flag's box; a view that shows only text adds none.
	virtual void UpdateCell(const ibVariant& value, ibDataNode& cell) const;
	// What it does with an event of a cell of its column, on the table's current row.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) { return false; }
	// Read-only by the view's own word (a Label), over the binding's.
	virtual bool IsReadOnly() const { return false; }
	// Its part of the column's State — an Input's: what a text being typed may be.
	virtual void OnUpdate(ibDataNode& state) const {}
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const { return false; }

	// How the cells are shown and typed — an Input's own format and mask over the ones its column has: a view with none of
	// its own has no format (the model column's shows) and the mask written on its model column, else its type's.
	virtual const ibTranslateString& GetFormat() const;
	virtual class ibInputMask GetMask() const;

	// THE CHOICE — an Input's; any other view answers with the column's own, its type's and its attribute's.
	virtual bool HasQuickChoice() const;
	virtual ibSelectMode GetChoiceSelectMode() const;
	virtual const ibChoiceTypeLinkDescription& GetTypeLink() const;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const;
	virtual const ibChoiceParametersDescription& GetChoiceParameters() const;
	virtual ibChoiceCondition GetChoiceCondition() const;
	virtual void ChoiceProcessing(ibValue& selected) {}

	// Its properties and events, read from and written into the column's own node.
	virtual bool ReadData(const ibDataNode& node) = 0;
	virtual bool WriteData(ibDataNode& node) const = 0;

	ibValueModelTableBoxColumn* GetColumn() const { return m_column; }

	// …and from the studio's copy blob, once the column is of the pasted view (ibValueModelTableBoxColumn::PasteData).
	bool PasteData(const ibDataNode& node) { return PasteProperty(node); }

	// The child of a view; null for a number no view has (a later version's, a damaged form's).
	static std::unique_ptr<ibColumnViewProvider> Create(ibColumnView view, ibValueModelTableBoxColumn* column);

protected:

	explicit ibColumnViewProvider(ibValueModelTableBoxColumn* column) : m_column(column) {}

	// The column's source changed — a view that holds something of its type checks it.
	virtual void OnViewChanged() = 0;

private:

	ibValueModelTableBoxColumn* const m_column;

	friend class ibValueModelTableBoxColumn;
};

// ⭐ A TABLE'S COLUMN — a field in a row: what its cells are for is its View (Input, Flag, Label — the field's words, an
// enumeration of its own, ibColumnView), a child it makes (ibColumnViewProvider); the source, the title, the header and
// the footer are its own.
class ibValueModelTableBoxColumn : public ibValueControl,
	public ibTypeControlFactory {
public:

	////////////////////////////////////////////////////////////////////////////////////////

	ibModelId GetModelColumn() const {
		const ibModelId id = m_model_id != ibNOT_FOUND ? m_model_id : GetSource();
		return id != ibNOT_FOUND ? id : m_controlId.GetValue();
	}
	void SetModelColumn(const ibModelId& id) { m_model_id = id; }

	////////////////////////////////////////////////////////////////////////////////////////

	// A BUILDER BINDS A COLUMN — and the column takes the view its type gives (SetDefaultView).
	void SetSource(const ibSourceId& id) { m_propertySource->SetValue(id); SetDefaultView(); }
	// Full binding path [headAttrId, tableSection, column, ...] — the resolve walks the attribute.
	void SetSource(const std::vector<ibSourceId>& path) { m_propertySource->SetValue(ibSourceDescription(path)); SetDefaultView(); }
	// Type-carrying entry: the hops (with any pinned composite types) go in as-is — no id-stripping.
	void SetSource(const ibSourceDescription& desc) { m_propertySource->SetValue(desc); SetDefaultView(); }
	ibSourceId GetSource() const { return m_propertySource->GetValueAsSource(); }
	// The column's FULL binding path (tablebox prefix + the column's own field id(s)); the
	// tablebox strips its own prefix to get the row-relative tail it walks per row.
	const std::vector<ibSourceHop>& GetSourcePath() const { return m_propertySource->GetValueAsPath(); }
	// (THE BINDING WHOLE — `GetSourceDesc()`, and it is NOT declared here: the column already has it, as
	//  ibBackendTypeSourceFactory's own pure virtual. A second one differing only in return type is not an
	//  override, it is a redefinition — the verb was already there under the name I was about to give it.)

	// The column's bound source as a composer FIELD — its dotted NAME (e.g. "Product.SKU"), row-relative to
	// the bound table. Universal: whatever addresses a column by field (sort, filter, group) uses it. Straight
	// off m_propertySource. GetString renders the FULL form-rooted path; the composer's queryable is the bound
	// TABLE, so drop the tablebox's own prefix (one name segment per prefix id) to make it row-relative — the
	// same seam ResolveCellValue uses. prefix 0 (model bound directly) drops nothing.
	ibString GetSourceFieldName() const {
		ibString name = m_propertySource->GetValueAsString();
		const ibValueModelTableBox* owner = GetOwner();
		for (size_t prefix = owner != nullptr ? owner->GetSourcePath().size() : 0; prefix > 0; --prefix)
			name = name.AfterFirst(ibT('.'));
		return name;
	}

	////////////////////////////////////////////////////////////////////////////////////////

	void SetCaption(const ibString& caption) { return m_propertyTitle->SetValue(caption); }
	ibString GetCaption() const { return m_propertyTitle->GetValueAsTranslateString(); }

	void SetVisibleColumn(bool visible = true) const { m_propertyVisible->SetValue(visible); }
	bool GetVisibleColumn() const { return m_propertyVisible->GetValueAsBoolean(); }

	// SHOWN — its own Visible, a binding to show (a source, or a model column it stands on), the
	// feature options, and every group above it shown. A column that is not shown has no cells
	// in a fetch.
	bool IsColumnShown() const;
	// …its own part of that alone: the group above says its own.
	virtual bool IsVisible() const override;

	void SetWidthColumn(int width) const { m_propertyWidth->SetValue(width); }
	int GetWidthColumn() const { return m_propertyWidth->GetValueAsUInteger(); }
	// …dragged by the person: theirs, kept for the next time they open the form.
	void OnResized(int width);

	///////////////////////////////////////////////////////////////////////

	// Its own format — its view's (an Input's Format); none where the view has none.
	const ibTranslateString& GetFormat() const { return m_provider->GetFormat(); }

	// The tablebox this column belongs to. NOT simply the parent any more: a column
	// may sit inside a column GROUP (and groups nest), so the table is looked for UP
	// the tree. Everything that resolves a cell goes through here, which is why
	// grouping a column must not change the answer.
	ibValueModelTableBox* GetOwner() const;

	ibValueModel::ibValueModelReturnLine* GetCurrentLine() const {
		const ibValueModelTableBox* tableBox = GetOwner();
		return tableBox != nullptr ?
			tableBox->GetCurrentLine() : nullptr;
	}

	///////////////////////////////////////////////////////////////////////

	ibValueModelTableBoxColumn();

	// THE FORMAT THE COLUMN SHOWS ITS CELLS WITH — its own where it has one, else the one its model column
	// gives (the attribute's, else its type's). Null while the column stands in no table model.
	const ibFormatString* GetCellFormat() const;
	// …AND THE MASK ITS CELLS ARE TYPED THROUGH — its view's: an Input's own, else the one written on its model column
	// (the attribute's), else the one its type gives (docs/private/input-mask.md); none in an Input's multi-line mode.
	class ibInputMask GetMask() const;
	// …and the text its cell's editor starts from under it — the value through the format its type gives (a long date,
	// digit groups are not typed over), a string as it is, an empty date none: its skeleton.
	ibString GetEditText(const ibVariant& value) const;

	// ⭐ ONE CELL OF THIS COLUMN, AS THE CLIENT SHOWS IT — the value of `item` in this column: resolved
	// through the dot or the form (ibValueModelTableBox::ResolveCellValue) when the column reaches past
	// the row, else the model's own. `Text` — through the column's format (GetCellFormat), a string through
	// the mask; `Number` — a number, aligned right; `Value` — in a cell that may be edited (a Label's never), and
	// `EditText` beside it where the text is not the one the mask is typed over; and the view's part
	// (ibColumnViewProvider::UpdateCell): `Checked`, a boolean's truth, where the view draws it.
	// A fetch passes what it found once for the column — its format, its mask, whether it is read-only
	// (`readOnly`: asked per cell, the form's view-only walked the application's objects for every one); the
	// short form finds them itself.
	void UpdateCell(const ibDataViewItem& item, ibDataNode& cell) const;
	void UpdateCell(const ibDataViewItem& item, ibDataNode& cell, const ibFormatString* format, const class ibInputMask& mask,
		bool readOnly) const;

	// May this column's cell of `item` be edited — the column is not read-only (IsReadOnly) and the model
	// lets the row's cell be (a group heading, a list row never are).
	bool IsCellEditable(const ibDataViewItem& item) const;

	//support icons
	static ibPicture GetIconGroup();

public:

	//Get source object
	virtual ibSourceDataObject* GetSourceObject() const { return GetOwner(); }

	// Own bound source path ([headAttr, table, column]) — its leaf is this column. MUTABLE ref (like
	// GetTypeDesc): read it, or assign to bind (GetSourceDesc() = desc). No separate setter.
	virtual ibSourceDescription& GetSourceDesc() const override { return m_propertySource->GetValueAsSourceDesc(); }

	virtual ibSelectorDataType GetFilterDataType() const { return ibSelectorDataType::ibSelectorDataType_reference; }
	virtual ibSourceDataType GetFilterSourceDataType() const { return ibSourceDataType::ibSourceDataType_tableColumn; }

	// Available sources = the owning form's attributes of THIS control's kind (table).
	virtual bool GetSourceList(std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id) const override;

	//get form owner
	virtual ibValueForm* GetOwnerForm() const { return m_formOwner; }

	//get metaData
	virtual const ibMetaData* GetMetaData() const;

	//get type description 
	virtual ibTypeDescription& GetTypeDesc() const { return m_propertySource->GetValueAsTypeDesc(); }

	//get title
	virtual ibString GetControlTitle() const;

	// A column on a field this base does not use is not available — asked of the column's field (ibPropertySource).
	// An empty binding is not a reason here: a column may stand on the model rather than a source (IsColumnShown).
	virtual bool IsAvailable() const override { return m_propertySource->IsAvailable() && ibValueControl::IsAvailable(); }

	// READ-ONLY — its cells take no editing: its view says so (a Label), the table is read-only, the column reaches past
	// the row (a dot-path or a foreign-root column — resolved, not stored), or the table's own binding cannot be
	// written (an object this person may not change, a section read through a reference).
	virtual bool IsReadOnly() const override;

	// The header as it shows now: Caption (its title, else the bound field's synonym, else its name),
	// FooterText, Representation (Auto resolved: picture and text) with HeaderPicture / FooterPicture where
	// pictures are shown, Visible (its own Visible, a binding, the feature options), ReadOnly, Sortable
	// (the model sorts and the column has a field to sort by) and Sort (1 ascending / -1 descending, when
	// the composer's active sort is on this column's field). Width and alignment are the schema's — and, with
	// no width set, Chars: the characters its type needs (GetWidthFromColumn), which a client turns into pixels. A view
	// the column does not take gives way to Input first.
	virtual void OnUpdate(ibDataNode& state, ibVisualHost* host) override;
	// A value given by code to its cell of the current row, as a person gives one (ibBackendControlFrame).
	virtual bool Enter(const ibValue& value) override;
	// WHAT THE PERSON DID IN A CELL of this column — on the table's current row, which the client made current first.
	// The table receives the events (a column gets none of its own) and hands a cell's here: its view's.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const override;

	virtual bool CanDeleteControl() const;

	//get component type
	virtual int GetComponentType() const { return COMPONENT_TYPE_ABSTRACT; }

	//support icons
	virtual ibPicture GetIcon() const;

	// A view the column does not take is refused (IsViewAllowed).
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue) override;
	// View changed — the child of the new view takes its place.
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	// The view first — it makes the child whose properties the rest of the node holds.
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	//get control value
	virtual bool SetControlValue(const ibValue& varControlVal = ibValue());
	virtual bool GetControlValue(ibValue& pvarControlVal) const;

	// A column stands on the ROW being edited: its neighbours are the other cells of that row.
	virtual ibChoiceHolder GetChoiceHolder() const override;

	// The choice — its view's (an Input's own word over its type's and its attribute's, #259, and its own links, #616).
	virtual bool HasQuickChoice() const override;
	virtual ibSelectMode GetChoiceSelectMode() const override;
	virtual const ibChoiceTypeLinkDescription& GetTypeLink() const override;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters() const override;
	virtual ibChoiceCondition GetChoiceCondition() const override;
	virtual ibValue AdjustValue(const ibValue& varValue) const override;   // by its own link by type first (#616)
	virtual void ChoiceProcessing(ibValue& vSelected);

protected:

	// The studio's paste makes the column of the pasted view first.
	virtual bool PasteData(const ibDataNode& node) override;

private:

	// …the edit is over: the form refreshes and the rows are read again (a row edited out of the filter,
	// or into another group, moves).
	void OnEditingDone();

	ibColumnView GetView() const { return m_propertyView->GetValueAsEnum(); }
	// The child of `view` takes the place of the one there: what the two have by the same name crosses over.
	void SetView(ibColumnView view);
	// The view the type gives — one Boolean a Flag, any other an Input — set through the door.
	void SetDefaultView();
	// Whether the column takes `view`: Input and Label of any type, a Flag of one Boolean.
	bool IsViewAllowed(ibColumnView view) const;

	std::unique_ptr<ibColumnViewProvider> m_provider;

	ibModelId m_model_id;
	// ⭐ THE TEXT A VALUE WRITTEN INTO THE CELL READS AS — what the desktop's column put into its open editor itself
	// (SetControlValue): a choice, a clear. Said ONCE, in the next State (EditText), and gone; the client puts it into
	// the cell's editor when one is open. Left in the editor as it stood, the old text went back with the edit's end and
	// wrote the old value again — a flag chosen True came back False.
	std::optional<ibString> m_editText;

	ibPropertyCategory* m_categoryInfo = ibPropertyObject::CreatePropertyCategory(ibT("Info"), _("Info"));
	// The views offered are those the column's type allows (IsViewAllowed, the property's filter).
	ibPropertyEnum<ibValueEnumColumnView, &ibValueModelTableBoxColumn::IsViewAllowed>* m_propertyView = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumColumnView, &ibValueModelTableBoxColumn::IsViewAllowed>>(m_categoryInfo, ibT("View"), ibGETTEXT_IN_CONTEXT("field", "View"),
		_("What the column's cells are for: Input - typed into; Flag - on or off, a check box; Label - shown, not edited. Allowed by the column's type: Input and Label for any, Flag for a Boolean; a column of another type turns into an Input. Each view has its own properties and events; the source, the title, the header and the footer are the column's in every view."),
		ibColumnView::ibColumnView_Input);
	ibPropertyTString* m_propertyTitle = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryInfo, ibT("Title"), _("Title"),
		_("The column's header text. Empty: the synonym of the bound field, or the column's name when nothing is bound. Can be written per language."), ibT(""));
	ibPropertyTString* m_propertyFooterText = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryInfo, ibT("FooterText"), _("Footer text"),
		_("The text in this column's footer cell, shown when the table's footer is on - a label or a total set from code. Can be written per language."), ibT(""));

	ibPropertyCategory* m_categoryData = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertySource* m_propertySource = ibPropertyObject::CreateProperty<ibPropertySource>(m_categoryData, ibT("Source"), _("Source"),
		_("The field of the table's source this column shows and edits. A path through a reference (such as Owner.Description) is shown read-only."),
		ibValueTypes::TYPE_STRING);
	ibPropertyBoolean* m_propertyReadOnly = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryData, ibT("ReadOnly"), _("Read only"),
		_("Whether the column's cells are shown but not edited. Off by default. On, a cell shows its value as an input would and opens no editor: nothing can be typed, chosen or cleared in it, and a double click or Enter goes to the row, as on a row that is not edited."), false);

	ibPropertyCategory* m_categoryStyle = ibPropertyObject::CreatePropertyCategory(ibT("Style"), _("Style"));
	ibPropertyUInteger* m_propertyWidth = ibPropertyObject::CreateProperty<ibPropertyUInteger>(m_categoryStyle, ibT("Width"), _("Width"),
		_("The column's starting width, in pixels, or 0 for the width its type needs. The user can change it when the column is resizable."), 0);
	ibPropertyEnum<ibValueEnumHorizontalAlignment>* m_propertyHeaderAlign = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumHorizontalAlignment>>(m_categoryStyle, ibT("HeaderAlign"), _("Header align"),
		_("How the header text is aligned: left (the default), center or right."), ibAlignment_Left);
	ibPropertyEnum<ibValueEnumHorizontalAlignment>* m_propertyFooterAlign = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumHorizontalAlignment>>(m_categoryStyle, ibT("FooterAlign"), _("Footer align"),
		_("How the footer text is aligned: left (the default), center or right. Right suits a total under a numeric column."), ibAlignment_Left);
	ibPropertyEnum<ibValueEnumRepresentation>* m_propertyRepresentation = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumRepresentation>>(m_categoryStyle, ibT("Representation"), _("Representation"),
		_("What the header and footer cells show: text, picture, or both. Auto: the title and the picture, whichever are set."),
		ibRepresentation::ibRepresentation_Auto);
	ibPropertyPicture* m_propertyHeaderPicture = ibPropertyObject::CreateProperty<ibPropertyPicture>(m_categoryStyle, ibT("HeaderPicture"), _("Header picture"),
		_("An icon in the column's header cell, beside or instead of the title (see Representation). A narrow flag column often shows only a picture."));
	ibPropertyPicture* m_propertyFooterPicture = ibPropertyObject::CreateProperty<ibPropertyPicture>(m_categoryStyle, ibT("FooterPicture"), _("Footer picture"),
		_("An icon in the column's footer cell, beside or instead of the footer text (see Representation)."));

	ibPropertyColour* m_propertyHeaderColour = ibPropertyObject::CreateProperty<ibPropertyColour>(m_categoryStyle, ibT("HeaderColour"), _("Header colour"),
		_("The colour of the column's title in the header. Default: the header's."));
	ibPropertyBoolean* m_propertyVisible = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryStyle, ibT("Visible"), _("Visible"),
		_("Whether the column is shown. A hidden column keeps its data and can be shown again from code."), true);
	ibPropertyBoolean* m_propertyResizable = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryStyle, ibT("Resizable"), _("Resizable"),
		_("Whether the user can change the column's width by dragging its header edge. On by default."), true);
	//ibPropertyBoolean* m_propertySortable = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryStyle, ibT("Sortable"), _("Sortable"), false);
	ibPropertyBoolean* m_propertyReorderable = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryStyle, ibT("Reorderable"), _("Reorderable"),
		_("Whether the user can move the column to another place by dragging its header. On by default."), true);

	// The table receives the events of its cells and hands each to the column it was in, and makes its model's columns of
	// the view their type gives.
	friend class ibValueModelTableBox;
};

// ⭐ INPUT — typed into: the cell's editor, its properties, its events and its handling of the client, standing in the
// column's slot (the field's ibFieldViewInput, in a row).
class ibColumnViewInput : public ibColumnViewProvider {
public:

	explicit ibColumnViewInput(ibValueModelTableBoxColumn* column) : ibColumnViewProvider(column) {}

	// Change — the text, or the value with its type, committed; Toggle — a boolean's check box committed; Select / Open /
	// Clear — the editor's three buttons.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;

	virtual void OnUpdate(ibDataNode& state) const override;
	virtual bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const override;

	// Its own format and mask; no mask in multi-line mode.
	virtual const ibTranslateString& GetFormat() const override { return m_propertyFormat->GetValueAsFormatString(); }
	virtual class ibInputMask GetMask() const override;

	// The column's own word over its type's and its attribute's (issue #259), and its own links (#616).
	virtual bool HasQuickChoice() const override;
	virtual ibSelectMode GetChoiceSelectMode() const override;
	virtual const ibChoiceTypeLinkDescription& GetTypeLink() const override { return m_propertyTypeLink->GetValueAsLinkDesc(); }
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const override { return m_propertyChoiceParameterLinks->GetValueAsParameterLinksDesc(); }
	virtual const ibChoiceParametersDescription& GetChoiceParameters() const override { return m_propertyChoiceParameters->GetValueAsParametersDesc(); }
	virtual ibChoiceCondition GetChoiceCondition() const override;
	virtual void ChoiceProcessing(ibValue& selected) override;

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	// What is offered and hidden is asked of the column's type.
	virtual void OnPropertyRefresh() override;

protected:

	// Nothing is set again: the choice form is checked against the column where it is read (GetValueAsMetaId).
	virtual void OnViewChanged() override {}

private:

	// What the person did in a cell of the column, on the table's current row. Typed text arrives as it stands and is
	// parsed by the value's type; a value with its type (ibValue::Serialize) is the same commit. A read-only column takes
	// none of it.
	bool TextProcessing(const ibString& typed);
	// …told as it is typed: what it may be, offered.
	void OnAutoComplete(const ibString& typed);
	bool ValueProcessing(const ibDataNode& node);
	void OnSelectButtonPressed();
	void OnOpenButtonPressed();
	void OnClearButtonPressed();

	// What is offered for the text being typed; none — nothing told, or it is committed.
	std::optional<ibTextCompletion> m_completion;

	ibPropertyCategory* m_categoryInput = ibPropertyObject::CreatePropertyCategory(ibT("Input"), ibGETTEXT_IN_CONTEXT("field view", "Input"));
	ibPropertyBoolean* m_propertyPasswordMode = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInput, ibT("PasswordMode"), _("Password mode"), _("Whether the cell editor hides what is typed behind placeholder characters, for secrets such as passwords. Off by default."), false);
	ibPropertyBoolean* m_propertyMultilineMode = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInput, ibT("MultilineMode"), _("Multiline mode"), _("Whether the cell editor accepts several lines of text (Enter starts a new line). Off by default: Enter finishes the edit."), false);
	ibPropertyBoolean* m_propertyTexteditMode = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryInput, ibT("TexteditMode"), _("Textedit mode"), _("Whether the value can be typed into the cell. Off: it can only be picked with the Select button or cleared. On by default; a read-only column never takes typing."), true);
	ibPropertyFormat* m_propertyFormat = ibPropertyObject::CreateProperty<ibPropertyFormat>(m_categoryInput, ibT("Format"), _("Format"),
		_("How the column shows its cells, written per language: digits after the point, separators, a date pattern. Empty: the bound attribute's format, and without one a number shows as many digits after the point as its type keeps."), ibT(""));
	ibPropertyString* m_propertyMask = ibPropertyObject::CreateProperty<ibPropertyString>(m_categoryInput, ibT("Mask"), _("Mask"),
		_("What can be typed into the column's cells, written as an attribute's Mask is: 0 9 # L l A a C c for the positions, > < <> for the case, \\ for a character as written, ! first for a value's shape (!#9999.99 a number, !dd.MM.yyyy a date); then ;1 or ;0 and the character an empty position shows. Empty: the bound attribute's mask, and without one a number takes as many digits as its type keeps and a date its digits. Not used in multi-line mode."), ibT(""));

	ibPropertyCategory* m_categoryChoice = ibPropertyObject::CreatePropertyCategory(ibT("Choice"), _("Choice"));
	ibPropertyChoiceForm* m_propertyChoiceForm = ibPropertyObject::CreateProperty<ibPropertyChoiceForm>(m_categoryChoice, ibT("ChoiceForm"), _("Choice form"),
		_("Which form opens when the user presses Select in the cell: one of the forms of the value's type. Empty: the bound attribute's choice form, and without one the type's default choice form."));
	ibPropertyEnum<ibValueEnumQuickChoiceMode>* m_propertyQuickChoice = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumQuickChoiceMode>>(m_categoryChoice, ibT("QuickChoice"), _("Quick choice"),
		_("How a reference is picked into the cell when Select is pressed. Auto: as its type says (the catalog's or the document's own Quick choice). Use: a drop-down of the matching items. Don't use: the list form."),
		ibQuickChoiceMode::ibQuickChoiceMode_Auto);
	ibPropertyEnum<ibValueEnumChoiceFoldersAndItems>* m_propertyChoiceFoldersAndItems = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumChoiceFoldersAndItems>>(m_categoryChoice, ibT("ChoiceFoldersAndItems"), _("Choice folders and items"),
		_("For a column referring to a hierarchical catalog: what may be picked into its cells - items, folders, or both. Auto: what the bound attribute's Select says."),
		ibChoiceFoldersAndItems::ibChoiceFoldersAndItems_Auto);
	// ⭐ THE COLUMN'S OWN LINKS (#616), as a form field's are — but read in its ROW (GetChoiceHolder): the cells beside
	// it and the object's fields through Ref, not what the form reaches.
	ibPropertyChoiceLink* m_propertyTypeLink = ibPropertyObject::CreateProperty<ibPropertyChoiceLink>(m_categoryChoice, ibT("TypeLink"), _("Link by type"),
		_("The field whose value decides the TYPE of a value written into the column's cell: a characteristic gives the type it declares, a field holding a type description gives that, and any other field gives the type of the value standing in it. Offered: the cells of its row and the object's fields through its reference (Ref.Kind). Empty: only the bound field's own link applies."));
	ibPropertyChoiceParameterLinks* m_propertyChoiceParameterLinks = ibPropertyObject::CreateProperty<ibPropertyChoiceParameterLinks>(m_categoryChoice, ibT("ChoiceParameterLinks"), _("Choice parameter links"),
		_("What is shown in the list when a reference is chosen into the column's cell, on top of what the bound field itself declares: a row per parameter - which field of the chosen object it filters, which field gives the value (a cell of the row, or a field of the object through its reference: Ref.Kind), and what becomes of a chosen value when that field changes; a field of the object changed empties the cells linked to it in every row."));
	ibPropertyChoiceParameters* m_propertyChoiceParameters = ibPropertyObject::CreateProperty<ibPropertyChoiceParameters>(m_categoryChoice, ibT("ChoiceParameters"), _("Choice parameters"),
		_("What is shown in the list when a reference is chosen into the column's cell, by a fixed value, on top of what the bound field itself declares: a row per parameter - which field of the chosen object it filters and the value it must hold. A link of the same parameter wins where its field is filled."));

	ibPropertyCategory* m_categoryButton = ibPropertyObject::CreatePropertyCategory(ibT("Button"), _("Button"));
	ibPropertyBoolean* m_propertySelectButton = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryButton, ibT("ButtonSelect"), _("Select button"),
		_("Whether the cell editor shows the Select button (...), which opens a choice form or list to pick the value from. On by default."), true);
	ibPropertyBoolean* m_propertyClearButton = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryButton, ibT("ButtonClear"), _("Clear button"),
		_("Whether the cell editor shows the Clear button (X), which empties the value. On by default."), true);
	ibPropertyBoolean* m_propertyOpenButton = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryButton, ibT("ButtonOpen"), _("Open button"),
		_("Whether the cell editor shows the Open button, which opens the value: a referenced object's form, any other value in a small window. On by default."), true);

	ibPropertyCategory* m_categoryEvent = ibPropertyObject::CreatePropertyCategory(ibT("Event"), _("Event"));
	ibEventControl* m_eventOnChange = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnChange"), _("Change"), std::vector<ibString>{ ibT("Control") });
	ibEventControl* m_eventStartChoice = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("StartChoice"), _("Start choice"), std::vector<ibString>{ ibT("Control"), ibT("StandardProcessing") });
	ibEventControl* m_eventStartListChoice = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("StartListChoice"), _("Start list choice"), std::vector<ibString>{ ibT("Control"), ibT("StandardProcessing") });
	ibEventControl* m_eventTextEditEnd = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("TextEditEnd"), _("Text edit end"),
		_("When the text typed is committed, before it is read as a value. A value list put into ChoiceData is the answer to it: its one value is set, of several the person picks. Turning standard processing off keeps the text from being read."), std::vector<ibString>{ ibT("Control"), ibT("Text"), ibT("ChoiceData"), ibT("StandardProcessing") });
	ibEventControl* m_eventAutoComplete = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("AutoComplete"), _("Auto complete"),
		_("While a text is typed, after a pause: what to offer under it. A value list put into ChoiceData is offered; with none, the values of the field's reference type found by the text. Turning standard processing off offers nothing; Wait is the pause before the next text, in seconds."), std::vector<ibString>{ ibT("Control"), ibT("Text"), ibT("ChoiceData"), ibT("Wait"), ibT("StandardProcessing") });
	ibEventControl* m_eventClearing = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("Clearing"), _("Clearing"), std::vector<ibString>{ ibT("Control"), ibT("StandardProcessing") });
	ibEventControl* m_eventOpening = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("Opening"), _("Opening"), std::vector<ibString>{ ibT("Control"), ibT("StandardProcessing") });
	ibEventControl* m_eventChoiceProcessing = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("ChoiceProcessing"), _("Choice processing"), std::vector<ibString>{ ibT("Control"), ibT("ValueSelected"), ibT("StandardProcessing") });
};

// ⭐ FLAG — on or off: the value's truth drawn as a check box, a Boolean written on a toggle.
class ibColumnViewFlag : public ibColumnViewProvider {
public:

	explicit ibColumnViewFlag(ibValueModelTableBoxColumn* column) : ibColumnViewProvider(column) {}

	// Toggle — the box clicked (Checked: the state the person toggled it to).
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

protected:

	// Nothing it holds is of the source's type.
	virtual void OnViewChanged() override {}

private:

	ibPropertyCategory* m_categoryEvent = ibPropertyObject::CreatePropertyCategory(ibT("Event"), _("Event"));
	ibEventControl* m_eventOnChange = ibPropertyObject::CreateEvent<ibEventControl>(m_categoryEvent, ibT("OnChange"), _("Change"), std::vector<ibString>{ ibT("Control") });
};

// ⭐ LABEL — shown, not edited: the cell's text — a boolean's too — no editor and no events of its own (opening a row is
// the table's, on a double click).
class ibColumnViewLabel : public ibColumnViewProvider {
public:

	explicit ibColumnViewLabel(ibValueModelTableBoxColumn* column) : ibColumnViewProvider(column) {}

	// The text alone: a boolean shows as its format writes it, not a tick.
	virtual void UpdateCell(const ibVariant& value, ibDataNode& cell) const override {}
	virtual bool IsReadOnly() const override { return true; }

	virtual bool ReadData(const ibDataNode& node) override { return true; }
	virtual bool WriteData(ibDataNode& node) const override { return true; }

protected:

	// Nothing it holds is of the source's type.
	virtual void OnViewChanged() override {}
};

#endif
