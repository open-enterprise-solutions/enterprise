////////////////////////////////////////////////////////////////////////////
//	The FILTER editor — shared by both settings worlds
////////////////////////////////////////////////////////////////////////////

#include "frmclient/win/dlgs/settings/settingsFilterEditor.h"
#include "frmclient/win/dlgs/settings/settingsFieldTree.h"
#include "frmclient/win/dlgs/settings/settingsStyle.h"
#include "frmclient/win/dlgs/settings/valueList.h"         // ibDialogValueList — what a comparison with a list compares with
#include "frmclient/win/dlgs/settings/filterTreeModel.h"   // the filter is a TREE — model + column ids
#include "frmclient/win/dlgs/callbackDropTarget.h"         // the same-process drag: the source knows what moved

#include "frmclient/backend/appData.h"
#include "frmclient/backend/system/value/valueValueList.h"             // ibValueValueList — a list on the right side
#include "frmclient/backend/system/value/valueType.h"                  // ibValueTypeDescription::AdjustValue

#include "deskgui/univ/ctrl/textCtrl.h"
#include "frmclient/visualView/ctrl/typeControl.h"
#include "frmclient/visualView/ctrl/frame.h"
#include "frmclient/visualView/ctrl/tableBoxColumnRenderer.h"  // ibDataViewValueRenderer — the cell is drawn by the TABLE's renderer

#include <wx/menu.h>
#include <wx/sizer.h>
#include "deskgui/univ/splitterWindow.h"
#include "deskgui/univ/ctrl/staticText.h"

// Filter COMMANDS — raised by the toolbar and by the context menu alike, so both
// roads end in one handler and cannot drift apart. (The filter's column ids live
// with its model, in filterTreeModel.h.)
enum {
	kFilterCmdAdd = wxID_HIGHEST + 400,
	kFilterCmdAddGroup,
	kFilterCmdCopy,
	kFilterCmdRemove,
	kFilterCmdMoveUp,
	kFilterCmdMoveDown,
	kFilterCmdGroup,
	kFilterCmdUngroup,
};

// ===========================================================================
//  The value cell each side of a condition is edited through
// ===========================================================================

class ibFilterEditor::ibFilterValueRenderer : public ibDataViewValueRenderer,
	public ibControlFrame, public ibTypeControlFactory {
	ibFilterEditor* m_editor;
	unsigned int m_side;   // kFilterColLeft or kFilterColRight
	// Storage for the two mutable-reference getters the factory line demands.
	mutable ibTypeDescription   m_typeDesc;
	mutable ibSourceDescription m_sourceDesc;
public:

	// --- ibTypeControlFactory — the gate's questions -----------------------------
	// No metadata COLUMN behind this cell: a filter line binds a path the user picked,
	// not a form attribute. The type below is what the gate actually consults.
	virtual ibSourceObject* GetSourceObject() const override { return nullptr; }
	virtual ibSourceDescription& GetSourceDesc() const override { return m_sourceDesc; }
	virtual const ibMetaData* GetMetaData() const override { return activeMetaData; }

	// ASK THE ROW. The left side admits exactly one type — a composition field — and
	// the right side admits whatever the chosen field lends it (the left side's type).
	virtual ibTypeDescription& GetTypeDesc() const override {
		// ⚠ THE ROW IS TYPED BEFORE IT IS ASKED. A condition often arrives carrying only the PATH of its
		// field, and read raw it answers "no types at all" — which is how a cell came to say it admits
		// nothing while the value already in it plainly had a type (2026-09-24). Idempotent.
		if (m_editor != nullptr)
			m_editor->TypeFieldOperands();

		// EACH COLUMN ITS OWN: the left a field, the right a value of the left field's type, a comparison and a display
		// mode the enumeration they hold. Answered with the left field's type for all three, the comparison and the
		// display mode opened under that type's mask — a date's skeleton over "Normal" (Max, 2026-12-07).
		const ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			m_typeDesc = ibTypeDescription();
		else if (m_side == kFilterColLeft)
			m_typeDesc = ibTypeDescription(g_compositionFieldCLSID);
		else if (m_side == kFilterColRight)
			m_typeDesc = item->m_left.m_type;
		else
			m_typeDesc = ibTypeDescription(SideValue(item).GetClassType());
		return m_typeDesc;
	}


	// WHICH SIDE this renderer edits. The two sides are the same kind of thing —
	// a value that may be a field — so they get the same renderer, told apart by
	// the column it was built for. Without that it could only ever edit the right
	// one, which is how the flat filter used to work.
	ibFilterValueRenderer(ibFilterEditor* editor, unsigned int side)
		// NO TABLE COLUMN behind this cell — the renderer guards on that everywhere
		// (it only uses the column to refresh the owning form), so a filter cell and
		// a table cell are drawn by the very same code.
		: ibDataViewValueRenderer(nullptr), m_editor(editor), m_side(side) {
	}

	// (Render / GetSize / SetValue / GetValue / FinishSelecting / the accessible
	// description all come from ibDataViewValueRenderer — the renderer a TABLE
	// column uses. They were copied here when this cell was written; the copy is
	// what made a number left-aligned in the filter and right-aligned everywhere
	// else, and what made the cell keep painting the old text after a value was
	// written behind the model's back. Only the two questions this cell answers
	// differently are left below.
	virtual bool HasEditorCtrl() const override { return true; }

	// A CELL RENDERS AS A CELL. Opening the editor on the first click turned the
	// whole column into edit boxes as soon as a row was selected: the text got
	// clipped by the buttons and the column stopped reading as a column. The
	// editor opens on activation (double-click / Enter), like everywhere else.

	virtual wxWindow* CreateEditorCtrl(wxWindow* dv,
		wxRect labelRect,
		const ibVariant& value) override {

		if (m_editor != nullptr)
			m_editor->SetEditedRow(m_item);   // the window holds it — see ibFilterEditor::SetEditedRow

		ibTextCtrl* textEditor = new ibTextCtrl;

		// create the window hidden to prevent flicker
		textEditor->Show(false);

		// WHAT CAN BE TYPED — the mask the side's TYPE gives, as a form's field of that type has it (Max, 2026-11-23: an
		// Amount's right value took `0.0155`). The text the cell shows is the type's own format (ibFilterValueText) —
		// the text a field's editor starts from — laid into it: an unset date's is empty, and starts from the skeleton.
		// A list is a text of several, laid into no mask.
		ibInputMask mask;
		if (!HoldsList())
			ibInputMask::FromTypeDesc(GetTypeDesc(), mask);

		bool result = textEditor->Create(dv, wxID_ANY, mask.Apply(value.GetString()).ToWxString(),
			labelRect.GetPosition(),
			labelRect.GetSize());

		if (!result)
			return nullptr;

		textEditor->SetMask(mask);
		textEditor->ShowSelectButton(true);
		textEditor->ShowClearButton(true);
		textEditor->ShowOpenButton(false);

		ibDataViewCtrl* parentWnd = dynamic_cast<ibDataViewCtrl*>(dv->GetParent());
		if (parentWnd != nullptr) {
			textEditor->SetBackgroundColour(parentWnd->GetBackgroundColour());
			textEditor->SetForegroundColour(parentWnd->GetForegroundColour());
			textEditor->SetFont(parentWnd->GetFont());
		}
		else {
			textEditor->SetBackgroundColour(dv->GetBackgroundColour());
			textEditor->SetForegroundColour(dv->GetForegroundColour());
			textEditor->SetFont(dv->GetFont());
		}

		// ALWAYS EDITABLE AS A CONTROL. SetEditable(false) is the read-only
		// policy and it locks the Select / Clear buttons too — which is precisely
		// how the field cell ended up with a picker that could not be opened. A
		// field still cannot be typed into meaningfully: the model refuses text for
		// that column, so what the user types is simply not taken.
		textEditor->SetEditable(true);

		textEditor->Bind(wxEVT_CONTROL_BUTTON_SELECT, &ibFilterValueRenderer::OnSelectButtonPressed, this);
		textEditor->Bind(wxEVT_CONTROL_BUTTON_CLEAR, &ibFilterValueRenderer::OnClearButtonPressed, this);

		textEditor->Show(true);

		textEditor->SelectAll();   // …as a table's own text cell (ibDataViewTextRenderer): what is typed replaces what was there

		// 🛑 AND NOTHING IS OPENED FROM HERE. A gate called OpensOnActivation stood below this, meant to
		// let a cell with nothing typeable open its chooser on the same click. The grid makes an editor
		// for its own reasons too — notably the instant after a value is written — so opening from here
		// opened it forever, over a cell that read momentarily empty (measured 2026-09-24). The gate then
		// sat unused with half a comment above it, which reads exactly like a thing that fires.
		return textEditor;
	}

	virtual bool GetValueFromEditorCtrl(wxWindow* ctrl, ibVariant& value) override {
		ibTextCtrl* textEditor = wxDynamicCast(ctrl, ibTextCtrl);
		if (textEditor == nullptr || HoldsList())
			return false;   // …a list is edited in its window, its text read back as nothing
		const ibInputMask& mask = textEditor->GetMask();
		const wxString text = textEditor->GetValue();

		// 🛑⭐⭐ CLOSING AN EDITOR IS NOT AN EDIT. The grid takes the editor's TEXT whenever the editor goes
		// away — and it goes away the instant a modal choice form opens. That text is the PRESENTATION of
		// the value already standing in the cell, so handing it on rewrites the cell from its own label:
		// with ONE admitted type the search below found the same reference again and nothing was lost,
		// with a COMPOSITE one there is no single type to search by, the search failed, and the reference
		// was replaced by its own text (Max, 2026-09-25: "when the choice form opens, the value is
		// cleared" — and it is why one type worked while a composite did not).
		//
		// Nothing typed = nothing to write. What the person actually types differs from the label, and
		// that road carries on below unchanged.
		if (const ibFilterNodeDescription* item = GetSelectedItem()) {
			const ibValue held = SideValue(item);
			// …compared with the text the CELL shows, which is the text the editor opened on (ibFilterValueText) — laid
			// into the mask, when there is one.
			const wxString shown = m_side == kFilterColRight ? ibFilterValueText(held, item->m_left.m_type)
				: m_side == kFilterColLeft ? ibFilterValueText(held, item->m_right.m_type) : held.GetString().ToWxString();
			if (!held.IsEmpty() && mask.Apply(ibString(shown)).ToWxString() == text)
				return false;   // the model has nothing to take — what is held stands
		}

		// A masked text is read back as the value's (`0.5` out of `.5`, no blanks, no literals the mask leaves out); one
		// typed only in part is no value, and what is held stands.
		ibString stripped;
		if (!mask.Strip(ibString(text), stripped))
			return false;

		// ⭐⭐ A TYPED TEXT IS LOOKED FOR, as a form's field and a table's cell look for it (FindValue:
		// by code or by description, the best answer first). Handed on raw, "66" reached the condition
		// as a STRING against an account field and matched nothing - the search "did not work" because
		// it was never asked (Max, 2026-09-16). What the field's TYPE makes of the text - a reference or
		// an enumeration found by it, a number or a date read from it (ibValue::FindValue) - is written
		// as the value itself, the one road a form's field takes; a text the type cannot read goes on
		// as text, for the model to take as before.
		// (A reference or an enumeration found by the text is the base's to look for — the server's, asked as the choice
		// of a value is; a number or a date is read from the text by the model, AdjustValue.)
		value = stripped;
		return true;
	}

	// Counter reference — the renderer is not ref-counted (owned by the column).
	virtual void ControlIncrRef() {}
	virtual void ControlDecrRef() {}

public:

	// THE SIDE THIS RENDERER EDITS — both of these feed the quick choice, so a
	// left-hand cell that reported the right-hand value would offer the wrong
	// choices and then write them to the wrong place.
	virtual bool GetControlValue(ibValue& pvarControlVal) const override {
		if (GetSelectedGroup() != nullptr || GetSelectedRoot() != nullptr) {
			pvarControlVal = GroupValue();
			return true;
		}
		const ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			return false;
		pvarControlVal = SideValue(item);
		return true;
	}

	virtual bool SetControlValue(const ibValue& varValue = ibValue()) override {
		// A GROUP HAS NOTHING TO CLEAR — its operator always has a value. An empty
		// value here comes from the Clear button, and converting it to the
		// enumeration RAISES ("variable type does not support this operation"),
		// which is what crashed the form on "×" over a group row.
		if (ibFilterDescription* root = GetSelectedRoot()) {
			if (varValue.IsEmpty())
				return true;
			root->m_rootKind = varValue.ConvertToEnumValue<ibFilterGroupKind>();
			NotifyRowChanged();
			return true;
		}
		if (ibFilterNodeDescription* group = GetSelectedGroup()) {
			if (varValue.IsEmpty())
				return true;
			group->m_groupKind = varValue.ConvertToEnumValue<ibFilterGroupKind>();
			NotifyRowChanged();
			return true;
		}
		ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			return false;
		// ⭐⭐ HANDED OVER AS IT CAME. The value is narrowed ONCE, by SetSideValue, and by the thing that
		// has the right to narrow it: the FIELD on the left. Narrowing here as well was the same rule
		// applied twice — this call went through the cell's own factory, which is the very same door
		// (ibValueTypeDescription::AdjustValue), so a value was adjusted, handed on, and adjusted again.
		//
		// 🛑 AND THE SECOND ONE ASKED THE WRONG DESCRIPTION. This cell answered GetTypeDesc with the LEFT
		// FIELD's types whichever column it was (each column answers its own since 2026-12-07), so a COMPARISON
		// or a DISPLAY MODE — an enumeration member, neither of them a value of the field — was run through a
		// description that cannot contain it.
		//
		// A test stood in front of it ("…but a value the row already admits goes straight through"),
		// written when re-choosing a composite value cleared it. That clearing came from somewhere else
		// — the grid handing back the editor's TEXT as the editor closed, see GetValueFromEditorCtrl —
		// and the test only hid one road's half of it. The engine already answers this: a value of an
		// admitted type comes back from AdjustValue unchanged.
		SetSideValue(item, varValue);
		return true;
	}

	virtual bool HasQuickChoice() const {
		ibValue selValue; GetControlValue(selValue);
		// A FIELD HAS ONE — its own (the source tree). Saying no here is what kept
		// the platform from ever reaching the type's picker.
		if (selValue.GetClassType() == g_compositionFieldCLSID)
			return true;
		// ASK THE TYPE. This cell is not a form control and has no base to inherit the answer from —
		// but it does not need one: the ctor answers for itself.
		// (The desktop asked the active application's ctor; on the client a number and a date have one — the calculator,
		// the calendar — and a value that offers what it is picked among (a flag, an enumeration's member) has one too.)
		const ibValueTypes vt = ibValue::GetVTById(selValue.GetClassType());
		if (vt == ibValueTypes::TYPE_NUMBER || vt == ibValueTypes::TYPE_DATE)
			return true;
		std::vector<ibValue> offered;
		return selValue.FindValue(wxEmptyString, offered);
	}

private:

	// ⭐ THE ROW THIS CELL IS EDITING — ONE SOURCE, and it is not this object. The window holds it
	// (ibFilterEditor::SetEditedRow), because a cell is made and destroyed by the grid at will and a
	// modal picker does both while it is up. It used to be asked of three places in turn — the cell's
	// own copy, the grid's current item, the selection — each true at a different moment, so after a
	// picker closed there was no right answer left and the next press did nothing at all.
	ibDataViewItem EditedRow() const {
		return m_editor != nullptr ? m_editor->GetEditedRow() : ibDataViewItem();
	}

	// The currently-selected CONDITION, or nullptr — a group row is not one, and
	// neither is an empty selection. The row resolves its PATH into the description
	// (filterTreeModel.h), so this is a question to the row, not arithmetic on a
	// row number: a tree has no 1-based index to reverse.
	ibFilterNodeDescription* GetSelectedItem() const {
		const ibDataViewItem item = EditedRow();
		if (!item.IsOk())
			return nullptr;
		const ibFilterTreeNode* node = static_cast<const ibFilterTreeNode*>(item.GetId());
		ibFilterNodeDescription* line = node != nullptr ? node->Resolve() : nullptr;
		return (line != nullptr && line->m_kind == ibFilterNodeKind_Condition) ? line : nullptr;
	}

	// Does THIS side hold a field right now?
	bool HoldsField() const {
		const ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			return false;
		return (m_side == kFilterColRight ? item->m_right : item->m_left).IsField();
	}

	// …or is it the list its comparison takes?
	bool HoldsList() const {
		const ibFilterNodeDescription* item = GetSelectedItem();
		return m_side == kFilterColRight && item != nullptr && ibComparisonTakesList(item->m_comparison) && !HoldsField();
	}

	// The selected GROUP — the other kind of row this column serves. The ROOT is one
	// too: its operator is the description's own, which is why the row exists.
	ibFilterNodeDescription* GetSelectedGroup() const {
		const ibDataViewItem item = EditedRow();
		if (!item.IsOk() || m_side != kFilterColLeft)
			return nullptr;
		const ibFilterTreeNode* node = static_cast<const ibFilterTreeNode*>(item.GetId());
		ibFilterNodeDescription* line = node != nullptr ? node->Resolve() : nullptr;
		return (line != nullptr && line->m_kind == ibFilterNodeKind_Group) ? line : nullptr;
	}

	// …and the ROOT row, whose operator lives on the description itself.
	ibFilterDescription* GetSelectedRoot() const {
		const ibDataViewItem item = EditedRow();
		if (!item.IsOk() || m_side != kFilterColLeft)
			return nullptr;
		const ibFilterTreeNode* node = static_cast<const ibFilterTreeNode*>(item.GetId());
		return (node != nullptr && node->IsRoot()) ? m_editor->GetFilter() : nullptr;
	}

	// EVERY EDITABLE CELL OF A CONDITION IS A VALUE, and its type says how it is
	// picked: a comparison is a ComparisonKind enumeration, a display mode is a
	// FilterDisplayMode one, a side is whatever the user put there. All three are
	// registered types, so the runtime's own quick choice offers the right list —
	// no per-column drop-down with the labels spelled a second time in this file.
	// A GROUP ROW answers with its OPERATOR in the left cell — that is the value
	// this cell edits there, and it is why the quick choice opens on it.
	ibValue GroupValue() const {
		if (const ibFilterDescription* root = GetSelectedRoot())
			return ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(root->m_rootKind);
		const ibFilterNodeDescription* group = GetSelectedGroup();
		return group != nullptr
			? ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(group->m_groupKind)
			: ibValue();
	}

	// A SIDE AS THE VALUE IT IS — a field becomes the field value the picker speaks,
	// a literal is itself. One shape out, so the cell never asks which it got.
	static ibValue OperandValue(const ibFilterOperandDescription& side) {
		if (!side.IsField())
			return ibStoredValue(side.m_value, nullptr);
		ibValueCompositionField* field = new ibValueCompositionField(side.m_path, side.m_presentation);
		field->SetTypeInfo(side.m_leafId, side.m_type);
		return ibValue(field);
	}

	// …and back. A field arriving on a side REPLACES it whole — path, label, and the
	// type the picker resolved, which is what makes the other side editable.
	static void SetOperand(ibFilterOperandDescription& side, const ibValue& value) {
		ibValueCompositionField* field = nullptr;
		if (value.ConvertToValue(field) && field != nullptr) {
			side.m_path         = field->GetPath();
			side.m_presentation = field->GetPresentation();
			side.m_leafId       = field->GetLeafId();
			side.m_type         = field->GetTypeDescription();
			side.m_value        = ibDataNode();
			return;
		}
		side = ibFilterOperandDescription();

		// ⭐⭐ A REFERENCE IS STORED BY ITS IDENTITY, NOT BY THE CHOOSER'S HANDLE. Copying an object value
		// does not copy the object: ibValue::Copy's TYPE_VALUE arm turns the copy into a REFFER pointing
		// at the SOURCE ibValue (compiler/value.cpp). So what would be kept here is a handle to whatever
		// the chooser happened to be holding — and a chooser's value lives as long as its window, while
		// this description has to outlive it. When the choice form's views went away the operand read
		// back as Undefined with nothing having written it (measured 2026-09-25, journal `ui.filter`:
		// one node, val.vt 200 -> 0 in 83 ms, no SET in between, `left` intact).
		//
		// Re-made through the registry it holds an object somebody owns. Identity is the metaobject plus
		// the guid — the same two facts this operand is SERIALISED by, so nothing is being invented here:
		// it is stored now the way it has always been stored on disk.
		// On the client a reference IS its identity already — the node the server wrote it as (ibValue::FromNode); there is
		// no handle to outlive.
		ibStoreValue(side.m_value, value);
	}

	// WHAT A COMPARISON WITH A LIST COMPARES WITH — what is in the list; one value is a list of one, and the empty value of the
	// field's type, which a line is born with, is none.
	std::vector<ibValue> GetListValues(const ibFilterNodeDescription* item, const ibValue& value) const {
		ibValueValueList* list = nullptr;
		if (value.ConvertToValue(list) && list != nullptr)
			return list->m_listValue;
		if (value.IsEmpty() || value == ibValueTypeDescription::AdjustValue(item->m_left.m_type, m_editor->GetMetaData()))
			return {};
		return { value };
	}

	// WHAT THE RIGHT SIDE IS GIVEN, AS ITS LINE TAKES IT — in the field's type, and as many as the comparison compares with:
	// a list of one where a value was given and a list is taken, the first of a list where one value is. A field stays one.
	ibValue RightValue(const ibFilterNodeDescription* item, const ibValue& value) const {
		ibValueCompositionField* asField = nullptr;
		if (value.ConvertToValue(asField))
			return value;
		const ibTypeDescription& type = item->m_left.m_type;
		const ibMetaData* const metaData = m_editor->GetMetaData();
		if (ibComparisonTakesList(item->m_comparison)) {
			std::vector<ibValue> values = GetListValues(item, value);
			for (ibValue& each : values)
				each = ibValueTypeDescription::AdjustValue(type, each, metaData);
			return ibValue(new ibValueValueList(values));
		}
		ibValueValueList* list = nullptr;
		if (!value.ConvertToValue(list) || list == nullptr)
			return ibValueTypeDescription::AdjustValue(type, value, metaData);
		return list->m_listValue.empty() ? ibValueTypeDescription::AdjustValue(type, metaData)
			: ibValueTypeDescription::AdjustValue(type, list->m_listValue.front(), metaData);
	}

	ibValue SideValue(const ibFilterNodeDescription* item) const {
		switch (m_side) {
		case kFilterColComparison:
			return ibValue::CreateEnumObject<ibValueEnumComparisonKind>(item->m_comparison);
		case kFilterColDisplayMode:
			return ibValue::CreateEnumObject<ibValueEnumFilterDisplayMode>(item->m_display);
		case kFilterColRight:
			return OperandValue(item->m_right);
		default:
			return OperandValue(item->m_left);
		}
	}
	void SetSideValue(ibFilterNodeDescription* item, const ibValue& value) const {
		// A NEW FIELD ON THE LEFT INVALIDATES THE RIGHT. The right-hand side holds a
		// value OF THE LEFT FIELD'S TYPE — filter by a date and the value is a date;
		// change the field to a reference and that date means nothing, so it goes.
		// Only when the TYPE actually changes: re-picking the same field must not
		// wipe what the user already entered.
		if (m_side == kFilterColLeft) {
			const ibTypeDescription before = item->m_left.m_type;
			SetOperand(item->m_left, value);
			const ibTypeDescription after = item->m_left.m_type;
			// NOT EMPTY — THE TYPE'S OWN DEFAULT. An empty right-hand side reads as
			// "nothing chosen yet", which for a Boolean is a lie: there is no third
			// state to choose. AdjustValue answers what the type itself considers
			// empty — False for a Boolean, an empty reference of the right kind, 0
			// for a number — so the row is complete the moment the field is picked.
			if (before.GetFirstClsid() != after.GetFirstClsid()) {
				SetOperand(item->m_right, RightValue(item, ibValueTypeDescription::AdjustValue(after, m_editor->GetMetaData())));
			}
			NotifyRowChanged();
			return;
		}

		switch (m_side) {
		// THE ENUMERATION CARRIES ITS OWN VALUE BACK — the chosen member IS the
		// kind, so nothing here maps a label or an index to a meaning.
		case kFilterColComparison:
			item->m_comparison = value.ConvertToEnumValue<ibComparisonKind>();
			SetOperand(item->m_right, RightValue(item, OperandValue(item->m_right)));   // …one value and a list, each into the other
			break;
		case kFilterColDisplayMode:
			item->m_display = value.ConvertToEnumValue<ibFilterDisplayMode>();
			break;
		// ⭐⭐ NORMALISED TO THE FIELD'S TYPE, like every OTHER path that writes this cell.
		//
		// What an editor hands back is not always the value the condition is about: picking from a
		// list yields the LIST ROW, and a row is not a reference. Stored raw it fails validation on
		// OK — "The value of condition 'Recorder' does not fit the field's type" — with a value the
		// user did choose correctly, from the picker the field itself opened.
		//
		// The two neighbouring writers (the field-change path above, the row-add path below) already
		// go through AdjustValue; this one was the odd one out. AdjustValue answers what the TYPE
		// makes of a value — a row becomes the reference it stands for, an empty becomes the type's
		// own empty — so the cell holds what the comparison will actually be made with.
		case kFilterColRight:
			// The FIELD's type decides what the value becomes — that is the whole point, so the type
			// description leads and the written value follows it (the two-argument overload above
			// asks only "what does this type consider empty", which is a different question).
			//
			// A FIELD chosen here stays a field: `Price > Cost` is the shape the two-sided condition
			// exists for, so the operand takes whatever it was given and decides for itself.
			SetOperand(item->m_right, RightValue(item, value));
			break;
		default: SetOperand(item->m_left, value); break;
		}

		NotifyRowChanged();
	}

	// AND SAY SO. Writing the object is not enough — the cell paints what the
	// MODEL reports, so a value changed behind its back leaves the old text on
	// screen and the whole cell reads as "nothing happened".
	void NotifyRowChanged() const {
		ibDataViewCtrl* view = m_editor->GetFilterView();
		ibFilterTreeModel* model = m_editor->GetFilterModel();
		if (view == nullptr || model == nullptr)
			return;
		const ibDataViewItem row = EditedRow();
		if (row.IsOk())
			model->ValueChanged(row, m_side);

		// 🛑 NO SELECTING AND NO FOCUS-GRABBING HERE. A Select + SetFocus posted onto the loop stood
		// here, on the theory that a modal had left the grid without a current row. It had not: the
		// probe read `selected=1 focused=1` while the row was plainly missing, because the row nobody
		// could see was the one in the CHOICE LIST, which stands on the value the cell hands it. Focus
		// is managed where the runtime manages it — ApplyCurrentLine, which takes it as a parameter
		// (Max, 2026-09-24: "then set the focus where focus is managed by the runtime").
	}

	//events
	void OnSelectButtonPressed(wxCommandEvent& event) {
		// A GROUP OWNS ONE THING — its operator — and it is a FilterGroupKind value,
		// so it is picked exactly like a comparison is: the runtime's quick choice
		// over the registered enumeration, not a list spelled out here.
		if (GetSelectedGroup() != nullptr || GetSelectedRoot() != nullptr) {
			ibTypeControlFactory::ChooseValue(this, {}, GetEditorCtrl());
			return;
		}

		ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			return;

		// A FIELD IS PICKED FROM THE SOURCE TREE, and this cell is the only thing
		// that knows which source — so this one branch stays here instead of
		// becoming a hook on the shared factory that nothing else would ever answer.
		ibValue current; GetControlValue(current);
		// ASKED FIRST, NOT INSIDE THE OR. `m_side == Left || current.ConvertToValue(f)`
		// short-circuits on the left side — the cell that ALWAYS holds a field — so
		// the field was never read and the picker opened knowing nothing about the
		// current value.
		ibValueCompositionField* asField = nullptr;
		const bool holdsField = current.ConvertToValue(asField);
		if (m_side == kFilterColLeft || holdsField) {
			// The editor closes BEFORE the modal picker opens — see the row-value
			// cell: a live editor keeps the mouse, and the picker's tree stops
			// responding to the clicks that expand a reference.
			wxWindow* parent = m_editor;
			FinishSelecting();
			const wxString held = (asField != nullptr) ? asField->GetPath() : ibString();
			// …and nothing has to be put back afterwards: the row is the window's, and the window is
			// still standing (SetEditedRow). This used to save it, restore it around the write and clear
			// it again, because the cell's own copy did not survive the picker.
			if (ibValueCompositionField* chosen = m_editor->ChooseField(parent, held))
				SetControlValue(ibValue(chosen));
			return;
		}

		// A LIST HAS A WINDOW OF ITS OWN — opened once the editor is closed, as the field's picker is.
		if (HoldsList()) {
			ibFilterEditor* const editor = m_editor;
			// Asked of the cell, not read off the line: a setting opened again names its field and not the field's type, and
			// with none the window took nothing that was typed.
			const ibTypeDescription type = GetTypeDesc();
			std::vector<ibValue> values = GetListValues(item, current);
			FinishSelecting();
			if (ibDialogValueList::ShowValueListDialog(editor, type, editor->GetMetaData(), values)) {
				item->m_use = true;
				SetControlValue(ibValue(new ibValueValueList(values)));
			}
			return;
		}

		// EVERYTHING ELSE takes the shared route — the one a text control and a
		// table column walk: settle the type, then choose the value of that type.
		// Null form = the metaobject generates its default.
		//
		// AND NOTHING IS CLOSED HERE. The choice is not over when this returns: a
		// quick choice is a popup that lives ON the editor, and a selection form is
		// a window the user is still standing in. Tearing the editor down now takes
		// the popup with it — which is exactly why a boolean's drop-down appeared
		// for an instant and vanished. The editor closes when the value arrives
		// (ChoiceProcessing), like it does for every other control.
		ibTypeControlFactory::ChooseValue(this, {}, GetEditorCtrl());
	}

	// CLEARING IS THE SAME ONE CALL every control makes — SetControlValue with
	// nothing in it. What "empty" then means is the TYPE's business, not this
	// cell's: a single-typed cell ends up with the empty value of that type (an
	// empty reference is still a reference), a composite one with Undefined, which
	// is the state that makes the next Select ask for the type again.
	void OnClearButtonPressed(wxCommandEvent& event) {
		SetControlValue();
		FinishSelecting();
	}

	// THE SIDE THAT WAS EDITED gets the value. Writing the right-hand side no
	// matter which cell was open is how the left one came to look inert.
	virtual void ChoiceProcessing(ibValue& vSelected) {
		// The group's operator comes back the same way any chosen value does — and the
		// ROOT's operator lives on the description, which is the only difference.
		if (ibFilterDescription* root = GetSelectedRoot()) {
			root->m_rootKind = vSelected.ConvertToEnumValue<ibFilterGroupKind>();
			NotifyRowChanged();
			FinishSelecting();
			return;
		}
		if (ibFilterNodeDescription* group = GetSelectedGroup()) {
			group->m_groupKind = vSelected.ConvertToEnumValue<ibFilterGroupKind>();
			NotifyRowChanged();
			FinishSelecting();
			return;
		}

		ibFilterNodeDescription* item = GetSelectedItem();
		if (item == nullptr)
			return;
		SetSideValue(item, vSelected);
		item->m_use = true;
		FinishSelecting();
	}
};

// ===========================================================================
//  ibFilterEditor
// ===========================================================================

ibFilterEditor::ibFilterEditor(wxWindow* parent, ibFilterDescription* filter, ibSettingsFieldTree* fields)
	: ibPanel(parent, wxID_ANY), m_filter(filter), m_fieldSource(fields)
{
	// Draggable split: LEFT = available-fields tree (dot-walkable), RIGHT = the composed filter.
	ibSplitterWindow* splitter = new ibSplitterWindow(this, wxID_ANY,
		wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE | wxSP_3DSASH);
	splitter->SetMinimumPaneSize(FromDIP(120));

	// ---- LEFT pane: available fields (a reference field expands into its target's fields) ----
	ibPanel* leftPane = new ibPanel(splitter);
	wxBoxSizer* leftSizer = new wxBoxSizer(wxVERTICAL);
	leftSizer->Add(new ibStaticText(leftPane, wxID_ANY, _("Available fields")), 0, wxALL, FromDIP(4));
	m_fieldCtrl = new ibTreeCtrl(leftPane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_NO_LINES | wxTR_TWIST_BUTTONS);
	leftSizer->Add(m_fieldCtrl, 1, wxLEFT | wxRIGHT | wxBOTTOM | wxEXPAND, FromDIP(4));
	leftPane->SetSizer(leftSizer);

	// ---- RIGHT pane: the filter TREE — Use / Left / Comparison / Right / Display / Presentation ----
	ibPanel* rightPane = new ibPanel(splitter);
	wxBoxSizer* rightSizer = new wxBoxSizer(wxVERTICAL);

	// THE COMMANDS LIVE ON A TOOLBAR, and the context menu offers the same ones.
	// One set of verbs, one implementation — a user who learns either has learned
	// both.
	m_toolbar = new ibAuiToolBar(rightPane, wxID_ANY, wxDefaultPosition, wxDefaultSize, ibAUI_TB_HORIZONTAL);
	// 16×16 — a settings surface's toolbar sits above a grid, and the stock toolbar
	// size (24 or 32, per theme) makes it the loudest thing on the page.
	m_toolbar->SetToolBitmapSize(FromDIP(wxSize(16, 16)));
	m_toolbar->AddTool(kFilterCmdAdd, _("New item"),
		ibSettingsArt(wxASCII_STR(wxART_NEW), this), _("New item (Ins)"));
	m_toolbar->AddTool(kFilterCmdAddGroup, _("New group"),
		ibSettingsArt(wxASCII_STR(wxART_FOLDER), this), _("New group (Ctrl+F9)"));
	m_toolbar->AddTool(kFilterCmdCopy, _("Copy"),
		ibSettingsArt(wxASCII_STR(wxART_COPY), this), _("Copy (F9)"));
	m_toolbar->AddTool(kFilterCmdRemove, _("Delete"),
		ibSettingsArt(wxASCII_STR(wxART_DELETE), this), _("Delete (Del)"));
	m_toolbar->AddSeparator();
	m_toolbar->AddTool(kFilterCmdMoveUp, _("Move up"),
		ibSettingsArt(wxASCII_STR(wxART_GO_UP), this), _("Move up (Ctrl+Shift+Up)"));
	m_toolbar->AddTool(kFilterCmdMoveDown, _("Move down"),
		ibSettingsArt(wxASCII_STR(wxART_GO_DOWN), this), _("Move down (Ctrl+Shift+Down)"));
	m_toolbar->AddSeparator();
	m_toolbar->AddTool(kFilterCmdGroup, _("Group conditions"),
		ibSettingsArt(wxASCII_STR(wxART_LIST_VIEW), this), _("Group conditions"));
	m_toolbar->AddTool(kFilterCmdUngroup, _("Ungroup"),
		ibSettingsArt(wxASCII_STR(wxART_NORMAL_FILE), this), _("Ungroup"));
	m_toolbar->Realize();
	// Same margins as the grid below it.
	rightSizer->Add(m_toolbar, 0, wxLEFT | wxRIGHT | wxTOP | wxEXPAND, FromDIP(4));

	m_view = new ibDataViewCtrl(rightPane, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	ibStyleSettingsGrid(m_view);
	m_view->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, &ibFilterEditor::OnFilterItemActivated, this);

	// ⚠⚠ AND AGAIN WHEN THE WINDOW IS SHOWN. The expansion posted from the load
	// (RefreshFilterTree -> CallAfter) runs while the window is still being BUILT: the control has
	// not fetched a single row yet, so expanding its root is a no-op and a reopened settings window
	// showed the filter folded shut — exactly the state that reads as "nothing set".
	//
	// Show is the first moment the rows genuinely exist, and one more turn of the loop after it is
	// where they have been laid out. Both are posted, so neither is a paint inside a paint.
	Bind(wxEVT_SHOW, [this](wxShowEvent& event) {
		event.Skip();
		if (event.IsShown())
			CallAfter(&ibFilterEditor::ExpandFilterTree);
	});

	// (NO local choice lists any more. A comparison and a display mode are
	// registered ENUMERATIONS — ComparisonKind / FilterDisplayMode in listFilter.h
	// — so their members and captions live there, once. Spelling them again here
	// meant an order that had to match an enum by hand and a second place to
	// translate.)

	m_view->GetRootColumnGroup()->AppendToggleColumn(_("Use"), kFilterColUse,
		wxDATAVIEW_CELL_ACTIVATABLE, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	// LEFT is the expander column: the tree hangs off it, and a group's caption
	// starts here and flows across the columns it has no value in.
	// THE LEFT CELL SERVES BOTH KINDS OF ROW, because both keep something there: a
	// condition its FIELD, a group its OPERATOR. It is the control-backed cell (an
	// ibControlFrame and a type factory), so the operator goes through the runtime's
	// quick choice and the field through the source-tree picker — one column, the
	// row decides.
	ibDataViewColumn* leftColumn = new ibDataViewColumn(_("Left value"),
		new ibFilterValueRenderer(this, kFilterColLeft), kFilterColLeft, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	m_view->GetRootColumnGroup()->AppendColumn(leftColumn);
	ibDataViewColumn* cmpColumn = new ibDataViewColumn(_("Comparison"),
		new ibFilterValueRenderer(this, kFilterColComparison),
		kFilterColComparison, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	m_view->GetRootColumnGroup()->AppendColumn(cmpColumn);
	ibDataViewColumn* valColumn = new ibDataViewColumn(_("Right value"),
		new ibFilterValueRenderer(this, kFilterColRight), kFilterColRight, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	m_view->GetRootColumnGroup()->AppendColumn(valColumn);
	// HELD, because a reader has no use for it — see SetAuthoring. It is the author's decision about
	// what the reader sees, so it is not a cell the reader is offered.
	m_columnDisplayMode = new ibDataViewColumn(_("Display mode"),
		new ibFilterValueRenderer(this, kFilterColDisplayMode),
		kFilterColDisplayMode, wxNOT_FOUND, wxAlignment::wxALIGN_LEFT);
	m_view->GetRootColumnGroup()->AppendColumn(m_columnDisplayMode);
	// (NO "Presentation" COLUMN YET — the model answers kFilterColPresentation, but nothing reads a line's
	//  presentation back to a reader, so the cell edited a word that went nowhere. Hidden until it does
	//  (Max, 2026-09-30: "hide it for now, it does not work yet").)
	// A TREE, not a list. The control defaults to ibDataViewList — it fetches the
	// children and then draws them all at one level, so a nested filter reads as a
	// flat one and the group a line sits in is invisible. That default is why the
	// hierarchy has to be said out loud here.
	m_view->SetViewMode(ibDataViewTree);
	// THE EXPANDER STAYS ON THE FIRST COLUMN — NOT on "Left value". A click in the
	// expander column belongs to the tree (open / close), so the grid refuses to
	// start editing there (datavgen.cpp): hanging the tree off "Left value" is
	// exactly what made the left-hand cell impossible to edit while the right one
	// worked. The Use column carries the indent instead.
	if (m_view->GetColumnCount() > 0)
		m_view->SetExpanderColumn(m_view->GetColumn(0));
	rightSizer->Add(m_view, 1, wxALL | wxEXPAND, FromDIP(4));
	rightPane->SetSizer(rightSizer);

	// WIDE ENOUGH FOR WHAT THE FIELDS ARE CALLED. At 180 a name like "Account dimension Dr1"
	// is cut after "Account dimension", so eight distinct slots read as eight identical rows and
	// the only way to tell them apart is to count positions. The pane is user-resizable; what
	// changes here is what it shows BEFORE anyone resizes it.
	splitter->SplitVertically(leftPane, rightPane, FromDIP(260));
	wxBoxSizer* panelSizer = new wxBoxSizer(wxVERTICAL);
	panelSizer->Add(splitter, 1, wxEXPAND);
	SetSizer(panelSizer);

	// Populate the available-fields tree + wire it: references expand lazily, double-click adds.
	if (m_fieldSource != nullptr) {
		m_fieldSource->Populate(m_fieldCtrl);
		m_fieldSource->Attach(m_fieldCtrl);
	}
	m_fieldCtrl->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& e) { AddFilterForField(e.GetItem()); });
	rightPane->SetDropTarget(new ibCallbackDropTarget([this] {
		if (m_fieldSource != nullptr) AddFilterForField(m_fieldSource->GetDragItem());
	}));

	// The toolbar and the context menu raise the SAME command ids, so both roads
	// end in one handler.
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterAdd, this, kFilterCmdAdd);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterAddGroup, this, kFilterCmdAddGroup);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterCopy, this, kFilterCmdCopy);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterRemove, this, kFilterCmdRemove);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterMoveUp, this, kFilterCmdMoveUp);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterMoveDown, this, kFilterCmdMoveDown);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterGroupSelected, this, kFilterCmdGroup);
	m_toolbar->Bind(wxEVT_TOOL, &ibFilterEditor::OnFilterUngroup, this, kFilterCmdUngroup);
	// …and a third, the keys the menu and the bar write
	ibBindToolKeys(m_view->GetMainWindow(), m_toolbar, {
		{ wxACCEL_NORMAL, WXK_INSERT, kFilterCmdAdd },
		{ wxACCEL_CTRL, WXK_F9, kFilterCmdAddGroup },
		{ wxACCEL_NORMAL, WXK_F9, kFilterCmdCopy },
		{ wxACCEL_NORMAL, WXK_DELETE, kFilterCmdRemove },
		{ wxACCEL_CTRL | wxACCEL_SHIFT, WXK_UP, kFilterCmdMoveUp },
		{ wxACCEL_CTRL | wxACCEL_SHIFT, WXK_DOWN, kFilterCmdMoveDown } });

	m_model = new ibFilterTreeModel(m_fieldSource);
	m_model->SetFilter(m_filter);
	m_view->AssociateModel(m_model.get());
	m_view->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibFilterEditor::OnContextMenu, this);
	m_view->Bind(ibEVT_DATAVIEW_ITEM_START_EDITING, &ibFilterEditor::OnStartEditing, this);
	// THE OTHER HALF OF "IT CHANGED": a CELL edit writes the buffer without touching the tree's
	// shape, so it never reaches RefreshFilterTree. One bind covers every column.
	m_view->Bind(ibEVT_DATAVIEW_ITEM_VALUE_CHANGED, [this](ibDataViewEvent& e) {
		e.Skip();
		if (!m_reloading && m_onChanged)
			m_onChanged();
	});
}

// ⭐ VIEW ONLY — see the header. The toolbar is disabled (and so stops looking clickable), the
// context menu declines to appear at all, and a cell refuses to open its editor. The field tree on
// the left is left alone on purpose: browsing what a filter COULD name is reading, not editing.
void ibFilterEditor::SetReadOnly(bool readOnly)
{
	m_readOnly = readOnly;
	if (m_toolbar != nullptr)
		m_toolbar->Enable(!readOnly);
	// …and the "Use" tick, which no veto reaches — the model is its only gate.
	if (m_model != nullptr)
		m_model->SetReadOnly(readOnly);
}

void ibFilterEditor::OnStartEditing(ibDataViewEvent& event)
{
	if (m_readOnly)
		event.Veto();
	else
		event.Skip();
}

const ibMetaData* ibFilterEditor::GetMetaData() const
{
	return m_fieldSource != nullptr ? m_fieldSource->GetMetaData() : activeMetaData;
}

ibValueCompositionField* ibFilterEditor::ChooseField(wxWindow* parent, const wxString& held) const
{
	if (m_fieldSource == nullptr)
		return nullptr;
	return m_fields ? m_fieldSource->ChooseField(parent, held, *m_fields) : m_fieldSource->ChooseField(parent, held);
}

void ibFilterEditor::SetFilter(ibFilterDescription* filter)
{
	m_filter = filter;
	TypeFieldOperands();
	Reload();
}

// ⭐⭐ A CONDITION THAT CAME WITHOUT ITS TYPE IS TYPED HERE, FROM THE FIELD IT NAMES. The picker writes a
// field with its type; three other roads write only the path — a setting read back (the type is not
// packed: compositionDescription.cpp), "filter by this cell" (tableBoxAction.cpp) and a list narrowed in
// code (AddFilter). And the right side is edited THROUGH the left side's type, so such a line had nothing
// to choose a value by: the picker offered nothing (2026-09-24, the journal: `offered 0 type(s)`).
//
// ⭐ ASKED OF THE FIELDS THIS WINDOW OFFERS — the one list that knows the source — by the walk the picker's
// own tree makes, so a condition is typed exactly as picking its field again would type it. Called from
// both doors, the filter's and the fields', because the lines and the fields arrive in either order.
void ibFilterEditor::TypeFieldOperands()
{
	if (m_filter == nullptr || m_fieldSource == nullptr || m_fieldCtrl == nullptr)
		return;

	const auto typeOf = [this](ibFilterOperandDescription& side) {
		if (!side.IsField() || side.m_type.GetClsidCount() > 0)
			return;
		const ibValuePtr<ibValueCompositionField> field(
			ibSettingsFieldTree::FieldAt(m_fieldCtrl, m_fieldSource->FindByPath(m_fieldCtrl, side.m_path)));
		if (!field)
			return;
		side.m_type = field->GetTypeDescription();
		if (side.m_leafId == wxNOT_FOUND)
			side.m_leafId = field->GetLeafId();
	};

	const std::function<void(std::vector<ibFilterNodeDescription>&)> walk =
		[&](std::vector<ibFilterNodeDescription>& nodes) {
			for (ibFilterNodeDescription& node : nodes) {
				typeOf(node.m_left);
				typeOf(node.m_right);
				walk(node.m_children);
			}
		};
	walk(m_filter->m_nodes);
}

// ⭐ WHOSE WINDOW THIS IS — see the header. The model decides what to enumerate, so it is told and
// the tree is re-read; the DISPLAY MODE column goes with it, since a reader has no use for a choice
// they cannot make and whose only two other values mean the same thing to them.
void ibFilterEditor::SetAuthoring(bool authoring)
{
	m_authoring = authoring;
	if (m_model != nullptr)
		m_model->SetAuthoring(authoring);
	if (m_columnDisplayMode != nullptr)
		m_columnDisplayMode->SetHidden(!authoring);
	Reload();
}

void ibFilterEditor::Reload()
{
	// QUIET: filling the editor from the buffer is not somebody editing it. Nested-safe (restores
	// rather than clears) so a reload reached from inside another one cannot un-quiet the outer.
	const bool wasReloading = m_reloading;
	m_reloading = true;
	RefreshFilterTree();
	m_reloading = wasReloading;
}

void ibFilterEditor::ReloadFields()
{
	if (m_fieldSource != nullptr && m_fields)
		m_fieldSource->Populate(m_fieldCtrl, *m_fields);
	else if (m_fieldSource != nullptr)
		m_fieldSource->Populate(m_fieldCtrl);
	TypeFieldOperands();
}

void ibFilterEditor::SetFields(std::optional<std::vector<ibSettingsPlainField>> fields)
{
	m_fields = std::move(fields);
	ReloadFields();
}

// OPEN ON THE ROOT, AND ON EVERY GROUP UNDER IT. A collapsed root hides the whole filter behind one
// line that reads as "nothing set", and a collapsed inner group hides the conditions the author just
// wrote. A filter is short by nature — there is nothing here worth folding away, and a person who
// wants it folded can fold it.
//
// ⚠ DEPTH-FIRST, PARENT BEFORE CHILD: a container's children do not exist for the view until its
// parent is open, so asking a grandchild to expand first does nothing at all.
void ibFilterEditor::ExpandFilterTree()
{
	if (m_model == nullptr || m_view == nullptr)
		return;

	const ibDataViewItem rootItem = m_model->RootItem();
	if (!rootItem.IsOk())
		return;

	std::function<void(const ibDataViewItem&)> openAll = [&](const ibDataViewItem& parent) {
		m_view->Expand(parent);
		ibDataViewItemArray children;
		m_model->GetFirstFetch(parent, ibDataViewItem(), -1, children);
		for (const ibDataViewItem& child : children)
			if (m_model->IsContainer(child))
				openAll(child);
	};
	openAll(rootItem);
}

void ibFilterEditor::RefreshFilterTree(const ibFilterPath& select)
{
	// A STRUCTURAL change (added, removed, grouped) is not a value change: rows
	// appear and disappear, so the view re-reads the shape. The ROWS survive it —
	// they are keyed by their PATH — which is what lets the cursor land back on the
	// right line below.
	if (m_model == nullptr || m_view == nullptr)
		return;
	// THE FILTER IS RE-STATED, not assumed: this is also the path taken when the
	// settings are first loaded, and at that point the page has already been built
	// with whatever filter existed then (usually none). SetFilter keeps the rows
	// when the tree is the same one, so this costs nothing on an edit.
	m_model->SetFilter(m_filter);

	// ⚠⚠ EXPANDED ON THE NEXT TURN OF THE EVENT LOOP, not here. Expanding a row the view has not
	// FETCHED yet is a no-op — and during a refresh (and on the very first load, before the first
	// paint) it has not. Called inline, the root stayed shut and read as "no filter".
	CallAfter(&ibFilterEditor::ExpandFilterTree);

	// Rows only exist once fetched, so this asks AFTER the model re-read them. An
	// EMPTY path is the root, which is never what a command wants to land on — so
	// "nothing to select" is said by not calling with a path at all.
	const ibDataViewItem sel = select.empty() ? ibDataViewItem() : m_model->ItemFor(select);
	if (sel.IsOk()) {
		m_view->ExpandAncestors(sel);
		m_view->Select(sel);
		m_view->EnsureVisible(sel);
	}

	// ⭐ AND SAY IT CHANGED. Every structural mutation comes through here — added, removed, grouped,
	// ungrouped, moved — so this is the one place that has to say so, rather than nine handlers each
	// remembering to. The exception is spelled out and is the only one: RELOADING walks the same
	// refresh and is not an edit.
	if (!m_reloading && m_onChanged)
		m_onChanged();
}

// WHERE A LINE JUST APPENDED SITS — the owning group's path plus the last index.
// Said once, because every add wants the cursor on what it added, and computing it
// per command is how one of them ends up landing somewhere else.
static ibFilterPath ibAppendedPath(ibFilterPath owner, const std::vector<ibFilterNodeDescription>& into)
{
	if (into.empty())
		return ibFilterPath();
	owner.push_back(into.size() - 1);
	return owner;
}

// Add a filter row on the chosen field-tree node — its dot-path + leaf id/type come
// straight from the node, so even a DEEP path (Supplier.Region.Country) resolves its
// value editor. New row: default comparison Equal, empty typed value.
// ⚠ VIEW ONLY is guarded HERE because this is where the roads meet: the toolbar, the context menu,
// a double-click on the field tree and a drop on the pane all end in this one function. The field
// tree itself stays browsable — reading what a filter COULD name is reading.
void ibFilterEditor::AddFilterForField(const wxTreeItemId& item)
{
	if (m_readOnly)
		return;
	// INTO THE GROUP THE USER IS STANDING IN — the selected group, or the owner of
	// the selected condition, or the top level. A new line landing at the bottom of
	// the whole filter would silently mean something else than where they pointed.
	const ibDataViewItem sel = m_view->GetSelection();
	std::vector<ibFilterNodeDescription>* target = m_model != nullptr
		? m_model->GetTargetChildren(sel) : nullptr;
	if (target == nullptr)
		return;

	// The tree's own label is the PRESENTATION — that is what the user picked and
	// what the filter line should read back, rather than the technical path.
	ibValuePtr<ibValueCompositionField> field(ibSettingsFieldTree::FieldAt(m_fieldCtrl, item));
	if (!field)
		return;

	ibFilterNodeDescription& added = ibFilterDescription::Append(*target,
		field->GetPath(), ibComparisonKind_Equal, ibDataNode(), true);
	added.m_left.m_presentation = field->GetPresentation();
	added.m_left.m_leafId       = field->GetLeafId();
	added.m_left.m_type         = field->GetTypeDescription();
	// THE FIELD IS KNOWN, SO THE VALUE'S TYPE IS KNOWN — seed the right-hand side
	// with what that type calls empty (False for a Boolean, an empty reference of
	// the right kind) rather than with nothing. Same rule as re-picking the field
	// in the Left cell, so both roads leave the row in the same state.
	ibStoreValue(added.m_right.m_value, ibValueTypeDescription::AdjustValue(added.m_left.m_type, GetMetaData()));
	RefreshFilterTree(ibAppendedPath(m_model->GetTargetPath(sel), *target));
}

// A NEW LINE IS EMPTY. Taking whatever happens to be selected in the field tree
// invents a condition the user did not ask for — and worse, fixes its TYPE, so the
// right-hand side is already narrowed before anything was chosen. The line appears
// blank and the picker fills it in, which is also what makes "add into this group"
// mean what it says.
void ibFilterEditor::OnFilterAdd(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	const ibDataViewItem sel = m_view->GetSelection();
	std::vector<ibFilterNodeDescription>* target = m_model->GetTargetChildren(sel);
	if (target == nullptr)
		return;
	ibFilterDescription::Append(*target, wxEmptyString, ibComparisonKind_Equal, ibDataNode(), true);
	RefreshFilterTree(ibAppendedPath(m_model->GetTargetPath(sel), *target));
}

void ibFilterEditor::OnFilterRemove(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;

	const ibDataViewItem sel = m_view->GetSelection();
	if (!sel.IsOk())
		return;

	// The ROOT is not removable — an empty filter is an empty root group, not the
	// absence of one, and taking it away would leave nowhere to add.
	std::vector<ibFilterNodeDescription>* owner = m_model->GetOwnerChildren(sel);
	const ibFilterPath path = m_model->GetPath(sel);
	if (owner == nullptr || path.empty())
		return;

	const size_t idx = path.back();
	if (idx < owner->size())
		owner->erase(owner->begin() + idx);

	RefreshFilterTree();
}

void ibFilterEditor::OnFilterAddGroup(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	const ibDataViewItem sel = m_view->GetSelection();
	std::vector<ibFilterNodeDescription>* target = m_model->GetTargetChildren(sel);
	if (target == nullptr)
		return;
	// AND by default — the operator most groups keep, and the one the drop-down in
	// the group's own row changes when it is not.
	ibFilterDescription::AppendGroup(*target, ibFilterGroupKind_And);
	RefreshFilterTree(ibAppendedPath(m_model->GetTargetPath(sel), *target));
}

void ibFilterEditor::OnFilterCopy(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	const ibDataViewItem sel = m_view->GetSelection();
	const ibFilterNodeDescription* source = m_model->GetNode(sel);
	std::vector<ibFilterNodeDescription>* target = m_model->GetTargetChildren(sel);
	if (source == nullptr || target == nullptr)
		return;

	// A COPY IS A NEW LINE WITH THE SAME ANSWERS — one assignment, because a node
	// carries everything about itself, its children included. Copying it field by
	// field is how a copy comes to be missing whatever was added last.
	//
	// ⚠ TAKEN BEFORE THE APPEND. `source` points INTO the vector being grown, and a
	// push_back that reallocates leaves it dangling — the copy would then be made
	// from freed memory, which is the kind of defect that shows up as a value that
	// is nearly right.
	const ibFilterNodeDescription copy = *source;
	target->push_back(copy);
	RefreshFilterTree(ibAppendedPath(m_model->GetTargetPath(sel), *target));
}

void ibFilterEditor::OnFilterGroupSelected(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	const ibDataViewItem sel = m_view->GetSelection();
	if (!sel.IsOk())
		return;

	// The selected line's OWNER is where the new group goes — grouping wraps lines,
	// it does not move them somewhere else.
	std::vector<ibFilterNodeDescription>* owner = m_model->GetOwnerChildren(sel);
	const ibFilterPath path = m_model->GetPath(sel);
	if (owner == nullptr || path.empty())
		return;

	const size_t idx = path.back();
	if (idx >= owner->size())
		return;

	// IN PLACE OF THE LINE, holding it — so its order relative to everything else
	// is kept, which is what "group this" means and what a push_back would lose.
	ibFilterNodeDescription wrapper;
	wrapper.m_kind = ibFilterNodeKind_Group;
	wrapper.m_groupKind = ibFilterGroupKind_And;
	wrapper.m_children.push_back((*owner)[idx]);
	(*owner)[idx] = wrapper;

	// The cursor stays on the LINE that was grouped, not on the wrapper: the user
	// asked to put that line in a group, and it is still the line they were on.
	ibFilterPath inside = path;
	inside.push_back(0);
	RefreshFilterTree(inside);
}

void ibFilterEditor::OnFilterUngroup(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	const ibDataViewItem sel = m_view->GetSelection();
	const ibFilterNodeDescription* group = m_model->GetNode(sel);
	if (group == nullptr || group->m_kind != ibFilterNodeKind_Group)
		return;   // only a group can be ungrouped

	std::vector<ibFilterNodeDescription>* owner = m_model->GetOwnerChildren(sel);
	const ibFilterPath path = m_model->GetPath(sel);
	if (owner == nullptr || path.empty())
		return;   // the ROOT has no owner to lift its children into

	const size_t idx = path.back();
	if (idx >= owner->size())
		return;

	// THE CHILDREN TAKE THE GROUP'S PLACE, in their own order — spliced in where it
	// stood, so ungrouping is exactly the inverse of grouping and nothing jumps to
	// the end of the list. Copied out first: the splice reallocates the vector the
	// group itself lives in.
	const std::vector<ibFilterNodeDescription> children = (*owner)[idx].m_children;
	owner->erase(owner->begin() + idx);
	owner->insert(owner->begin() + idx, children.begin(), children.end());

	RefreshFilterTree();
}

// ONE STEP, WITHIN ITS OWN LIST. A line does not change parent by moving — that
// would change what it means without the user asking for it. The editor says which
// line and which way, and gets back the PATH to put the cursor on.
static ibFilterPath ibMoveSelectedFilterChild(ibFilterTreeModel* model, ibDataViewCtrl* view, int delta)
{
	if (model == nullptr || view == nullptr)
		return ibFilterPath();
	const ibDataViewItem sel = view->GetSelection();
	if (!sel.IsOk())
		return ibFilterPath();

	std::vector<ibFilterNodeDescription>* owner = model->GetOwnerChildren(sel);
	ibFilterPath path = model->GetPath(sel);
	if (owner == nullptr || path.empty())
		return ibFilterPath();   // the root line has nowhere to move within

	const size_t idx = path.back();
	if (idx >= owner->size())
		return ibFilterPath();
	// THE NEXT LINE THE TREE LISTS is the one traded with — a line applied and not shown keeps its
	// place, so one press always moves what the person sees.
	int target = static_cast<int>(idx) + delta;
	while (target >= 0 && target < static_cast<int>(owner->size())
		&& !model->IsListed((*owner)[static_cast<size_t>(target)]))
		target += delta;
	if (target < 0 || target >= static_cast<int>(owner->size()))
		return ibFilterPath();   // already at that end

	std::swap((*owner)[idx], (*owner)[static_cast<size_t>(target)]);
	// THE LINE TRAVELS WITH THE CURSOR. Moving a row and leaving the selection
	// behind reads as "nothing happened" — the next press then moves a different
	// row, which is worse than doing nothing.
	path.back() = static_cast<size_t>(target);
	return path;
}

void ibFilterEditor::OnFilterMoveUp(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	RefreshFilterTree(ibMoveSelectedFilterChild(m_model.get(), m_view, -1));
}

void ibFilterEditor::OnFilterMoveDown(wxCommandEvent&)
{
	if (m_model == nullptr || m_view == nullptr)
		return;
	RefreshFilterTree(ibMoveSelectedFilterChild(m_model.get(), m_view, +1));
}

void ibFilterEditor::OnFilterItemActivated(ibDataViewEvent& event)
{
	// The row a person just clicked is THE row being edited, said before the editor exists — so a cell
	// that is made, destroyed and made again while a picker is up always has the same answer.
	m_editedRow = event.GetItem();
	if (m_view != nullptr)
		m_view->EditItem(event.GetItem(), event.GetDataViewColumn());
	event.Skip();
}

// THE SAME VERBS AS THE TOOLBAR, raising the same ids — one implementation, and a
// user who learns either road has learned both. The accelerators are spelled out
// because that is where people look for them.
void ibFilterEditor::OnContextMenu(ibDataViewEvent&)
{
	// VIEW ONLY — the second road to the verbs the toolbar above already refuses. No menu at all
	// rather than a menu of greyed items: a disabled item still invites the click.
	if (m_readOnly)
		return;

	ibMenu menu;

	// ONE PICTURE PER VERB — the same art ids the toolbar raises, through the same
	// helper. Spelled bare here once, the menu drifted from its own toolbar: the
	// identical command wore a picture on one road and none on the other.
	ibAppendCmd(menu, kFilterCmdAdd, _("New item") + wxT("\tIns"),
		wxASCII_STR(wxART_NEW), this);
	ibAppendCmd(menu, kFilterCmdAddGroup, _("New group") + wxT("\tCtrl+F9"),
		wxASCII_STR(wxART_FOLDER), this);
	menu.AppendSeparator();
	ibAppendCmd(menu, kFilterCmdCopy, _("Copy") + wxT("\tF9"),
		wxASCII_STR(wxART_COPY), this);
	ibAppendCmd(menu, kFilterCmdRemove, _("Delete") + wxT("\tDel"),
		wxASCII_STR(wxART_DELETE), this);
	menu.AppendSeparator();
	ibAppendCmd(menu, kFilterCmdMoveUp, _("Move up") + wxT("\tCtrl+Shift+Up"),
		wxASCII_STR(wxART_GO_UP), this);
	ibAppendCmd(menu, kFilterCmdMoveDown, _("Move down") + wxT("\tCtrl+Shift+Down"),
		wxASCII_STR(wxART_GO_DOWN), this);
	menu.AppendSeparator();
	ibAppendCmd(menu, kFilterCmdGroup, _("Group conditions"),
		wxASCII_STR(wxART_LIST_VIEW), this);
	ibAppendCmd(menu, kFilterCmdUngroup, _("Ungroup"),
		wxASCII_STR(wxART_NORMAL_FILE), this);

	// GREYED, NOT HIDDEN — a command that disappears reads as "this build cannot
	// do that"; a greyed one reads as "not here", which is the truth.
	const ibDataViewItem sel = m_view->GetSelection();
	// The row IS the node — one question answers both: a group can be ungrouped, a condition copied.
	const ibFilterNodeDescription* node = m_model != nullptr ? m_model->GetNode(sel) : nullptr;
	const bool isGroup = node != nullptr && node->m_kind == ibFilterNodeKind_Group;
	const bool isRoot  = sel.IsOk() && m_model != nullptr && !m_model->GetParent(sel).IsOk();
	menu.Enable(kFilterCmdCopy, node != nullptr && node->m_kind == ibFilterNodeKind_Condition);
	menu.Enable(kFilterCmdRemove, sel.IsOk() && !isRoot);
	menu.Enable(kFilterCmdMoveUp, sel.IsOk() && !isRoot);
	menu.Enable(kFilterCmdMoveDown, sel.IsOk() && !isRoot);
	menu.Enable(kFilterCmdGroup, sel.IsOk() && !isRoot);
	menu.Enable(kFilterCmdUngroup, isGroup && !isRoot);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterAdd(e); }, kFilterCmdAdd);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterAddGroup(e); }, kFilterCmdAddGroup);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterCopy(e); }, kFilterCmdCopy);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterRemove(e); }, kFilterCmdRemove);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterMoveUp(e); }, kFilterCmdMoveUp);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterMoveDown(e); }, kFilterCmdMoveDown);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterGroupSelected(e); }, kFilterCmdGroup);
	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) { OnFilterUngroup(e); }, kFilterCmdUngroup);

	m_view->PopupMenu(&menu);   // on the view: an ib menu shows over an ib window, the panel is native
}
