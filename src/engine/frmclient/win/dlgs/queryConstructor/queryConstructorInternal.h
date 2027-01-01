#ifndef __QUERY_CONSTRUCTOR_INTERNAL_H__
#define __QUERY_CONSTRUCTOR_INTERNAL_H__

////////////////////////////////////////////////////////////////////////////
// The constructor's OWN INTERIOR - shared by its four translation units.
////////////////////////////////////////////////////////////////////////////
//
// queryConstructor.cpp grew past four thousand lines, which is not a size problem so much as a
// READING problem: building a page, filling it from the AST, and acting on what the user does to
// it are three different jobs, and reading any one of them meant scrolling past the other two.
// So the window is now four files that answer four questions:
//
//   queryConstructor.cpp      WHAT IS THERE  - the window, its tabs, its grids and trees
//   queryConstructorFill.cpp  WHAT IT SHOWS  - AST -> tabs, one Fill per pane, plus which
//                                              statement/branch is currently being shown
//   queryConstructorEdit.cpp  WHAT IT DOES   - every verb: add, remove, move, rename, edit
//   queryConstructorText.cpp  WHAT IT IS     - the text pane, the parse gate, OK, and the two
//                                              entry points the rest of the product opens it by
//
// The class is unchanged; this is where the file-local part of it lives so all four can see it.
// The include list is deliberately the WHOLE one rather than a per-file minimum: these four files
// are one window cut in four, and a header per cut would be four lists to keep in step.
//
////////////////////////////////////////////////////////////////////////////

#include "queryConstructor.h"
#include "queryJoinDiagram.h"
#include "queryLinkModel.h"
#include "querySelectionLinkModel.h"   // the PACKAGE's own links between named selections
#include "queryConditionModel.h"
#include "queryUnionModel.h"
#include "queryGridModel.h"
#include "queryExpressionDialog.h"

#include "core/query/queryParser.h"
#include "core/query/queryRender.h"
#include "core/query/queryRewrite.h"    // Clone — the engine's own deep copy of a select; ibQueryAggregatedColumns
#include "frmclient/backend/query/queryable.h"       // ibSourceMetaDataScope — WHICH application the names resolve against
#include "core/query/queryKeywords.h"      // the ACTIVE keyword table — the one spelling of a keyword, and the highlighter's word set
#include "core/query/queryAggregates.h"    // ibQueryAggregatesFor — the folds a field's type admits, as CheckNames reads them
#include "frmclient/backend/backend_exception.h"
#include "frmclient/backend/metaData.h"
#include "frmclient/backend/compiler/value.h"   // ibValue::GetIconGroup — the desktop's metaData.h brings it
#include "deskgui/artProvider.h"    // wxART_FRONTEND — the product's own pictures, asked for first

#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/statbox.h>
#include <wx/button.h>
#include "deskgui/univ/choiceDialog.h"   // ibGetSingleChoiceIndex — the fallback when no field is picked in a tree
#include "deskgui/univ/textEntryDialog.h"   // ibTextEntryDialog — a table's new name, a prompt
#include <wx/panel.h>
#include <wx/settings.h>
#include "deskgui/univ/splitterWindow.h"   // ibSplitterWindow — the tabs' panes
#include "deskgui/univ/aui/auibar.h"   // ibAuiToolBar — a pane's verbs
#include <wx/artprov.h>
#include <wx/dnd.h>
#include <wx/wupdlock.h>
#include "deskgui/univ/stc/stc.h"

#include "../callbackDropTarget.h"   // the same-process drag: a drop is a notification, the source knows what moved
#include "deskgui/univ/dataview/dataviewEditOnActivate.h"   // a double-click opens the cell
#include "queryFieldTree.h"   // the field row: its node, its walk, its drag — shared with the expression editor

#include "mainFrame/settings/fontcolorsettings.h"   // the engine's own font + colours, so this pane matches the code editor

#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include "deskgui/univ/ctrl/comboBox.h"

// The window's own small vocabulary - names it uses everywhere and nobody else needs.
namespace queryctor {


// (The unfold is shown in the LANGUAGE'S own words now — ibQueryKeywordText(Elements / Hierarchy /
// HierarchyOnly) — so the totals grid and the query text cannot call the same thing two names.)

// A source as a person reads it: the nested case says so instead of showing nothing, because a
// blank line in the table list is the one thing that makes a query unreadable.
// THE NAME A CHOSEN TABLE IS KNOWN BY — its alias when it has one, else the LAST segment of its
// path. Short on purpose: `Catalog.Products` is where it came FROM, and that belongs in the
// catalogue on the left; in the query it is `Products`, which is what every field of it is
// qualified with and what a rename replaces. Writing the whole dotted path here said the same
// thing twice and left no room for the part that varies.
// (It is ibQuerySourceLabel — this header held a byte-identical copy of what the constructor model
//  held on the other side of the DLL boundary. Both ask now.)


// A RENAME CARRIES ITS REFERENCES. Every field written against a table starts with that table's
// NAME, and the AST stores those paths as written — so changing the alias without rewriting them
// leaves ten broken references behind one deliberate edit. Rewrites this select only: an alias is
// scoped to the query that declares it, and a union branch means its own table by the same word.
// Body in queryConstructorFill.cpp, beside the collect walk it mirrors.
void ibQueryRenameSourceReferences(ibQuerySelect& select, const wxString& from, const wxString& to);

// A TABLE IS REMOVED, and everything written against it goes with it — its fields, the conditions
// that named it, the links that mentioned it. Explicit, because removal is: a path that breaks for
// any OTHER reason stays where it is and the engine speaks about it.
void ibQueryDropSourceReferences(ibQuerySelect& select, const wxString& source);

// THE TABS ABOUT THE WHOLE RESULT — its order, its totals, its index. A union has ONE of each, written
// after the last branch (or on the statement that materialises it), so no branch has its own: the
// strip is not offered on them, and moving onto one of them puts the tabs back on the statement. Asked
// of a branch, an ORDER BY or a TOTALS was written in the middle of the union and refused on the way back.
inline bool ibQueryTabIsWholeResult(const wxString& tab)
{
	return tab == _("Order") || tab == _("Totals") || tab == _("Index");
}

// THE TOTALS GO WHOLE — the flag, the figures, the levels, OVERALL and every SPLIT node. Taken apart in
// three places, and each of them forgot the nodes: a SPLIT left behind wrote `TOTALS … SPLIT …` with
// nothing before it, which the parser refuses.
void ibQueryDropTotals(ibQuerySelect& select);

// ⭐ A TOTALS ROW IS THE FIELD IT ANSWERS TO — its AS when it has one, else the field its call folds (`SUM(ToPay)` is
// ToPay's without saying so). A figure made of figures (`SUM(Accrued) - SUM(Deducted)`) folds no one field, so its
// name is the only thing that says whose it is. Empty = it answers to nothing yet.
wxString ibQueryTotalsFieldName(const ibQueryTotalAggregate& figure);
// …AND A NEW EXPRESSION KEEPS IT: the name the row had is written down when what it now holds no longer says it.
void ibQuerySetTotalsExpression(ibQueryTotalAggregate& figure, const wxString& text);
// …AND THE NAME IS ITS OWN: two figures that answer to one field are refused by the query, so the later of them is called by the field
// and a number - `SUM(Amount), SUM(Amount) OVER Item AS Amount1`.
void ibQueryNameTotalsFigure(ibQuerySelect& select, size_t index);

// ⭐⭐ A UNION IS PADDED, NOT REFUSED. Every branch ends up selecting the same fields, in the same
// order; a branch that has no column for one of them selects an EMPTY value under that name.
// Applied on the way out of the dialog, so the query it hands back is one the engine can read.
void ibQueryPadUnionBranches(const ibQuerySelectPtr& select);

// ⭐⭐ THE FIELDS A SOURCE NO LONGER HAS go with the change that removed them. `available` is what
// the source offers NOW; everything this query wrote about that source and is not in it is dropped,
// clause by clause, exactly as deleting the table drops what named it.
void ibQueryDropMissingFields(ibQuerySelect& select, const wxString& source,
                              const std::set<wxString>& available);

// An aggregate projection is one whose expression IS an aggregate call — the Grouping tab's
// second list is that subset of the projections, not a list of its own.
inline bool IsAggregateProjection(const ibQueryProjection& projection)
{
	return projection.m_expr && projection.m_expr->m_kind == ibQueryAstExprKind::Func;
}

// THE FIELDS OF A CELL THAT HOLDS SEVERAL — a totals level, a grouping, what a call is computed over: cut at the commas that
// stand outside brackets, so `DATEADD(Date, Day, 1), Item` is two of them.
std::vector<wxString> ibSplitLevelFields(const wxString& text);

// …and back: the fields by their texts, one after another.
wxString ibJoinLevelFields(const std::vector<wxString>& fields);

// ARROWS BUILT FROM CODE POINTS, never written as literals in this source. The file is UTF-8
// WITHOUT a BOM and MSVC then reads it in the system codepage — a literal ↑ came out as mojibake
// on the button, seen live 2026-08-06. A wxUniChar is codepage-proof.
inline wxString Glyph(int codePoint) { return wxString(wxUniChar(codePoint)); }

inline wxString ArrowRight() { return Glyph(0x203A); }   // the "forward" chevron
inline wxString ArrowLeft()  { return Glyph(0x2039); }   // the "back" chevron
inline wxString ArrowAllRight() { return Glyph(0x00BB); }   // …and all there is, each way
inline wxString ArrowAllLeft()  { return Glyph(0x00AB); }
// (No "field → alias" text any more: the alias has a COLUMN of its own where it is set — the
// Unions tab's field map — instead of being glued onto the end of a field's name.)

// A TEXT COLUMN, and whether it can be TYPED INTO. The fork's text renderer is INERT unless it is
// told otherwise — which is the whole reason the grids in this window opened as things to look at
// rather than things to edit. Made a helper so a new column cannot forget to ask.
inline ibDataViewColumn* TextColumn(const wxString& title, unsigned int col, int width, bool editable = false)
{
	return new ibDataViewColumn(title,
		new ibDataViewTextRenderer(ibDataViewTextRenderer::GetDefaultType(),
			editable ? wxDATAVIEW_CELL_EDITABLE : wxDATAVIEW_CELL_INERT),
		col, width, wxAlignment::wxALIGN_LEFT);
}

// A COLUMN THAT CARRIES THE FIELD PICTURE. The same picture the trees use, so a field reads as one
// thing whether it is being chosen on the left or listed on the right — which is what "everything
// should look the same" comes down to. INERT: these columns hold a PATH, and a path is changed in
// the expression editor, not typed over.
inline ibDataViewColumn* IconColumn(const wxString& title, unsigned int col, int width)
{
	return new ibDataViewColumn(title,
		new ibDataViewIconTextRenderer(ibDataViewIconTextRenderer::GetDefaultType(), wxDATAVIEW_CELL_INERT),
		col, width, wxAlignment::wxALIGN_LEFT);
}

// A CELL OVER A CLOSED SET IS A CHOICE, NOT A TYPED WORD. The unfold, the sort direction and the
// aggregate function are each a fixed set the LANGUAGE already names — so the cell offers exactly
// those words and cannot hold anything else. Typed text there would be a second, weaker spelling of
// an enumeration that exists, and the first misspelling would reach the parser as a syntax error
// about something the user was never free to choose.
//
// The words come from `ibQueryKeywordText`, so the list is the keyword table's, not a copy of it.
// ⭐ A CHOICE WHOSE LIST DEPENDS ON THE ROW. `SUM` over a string is not a mistake to be caught after
// the fact, it is a choice that should never have been offered — and which choices fit depends on
// the field THIS row aggregates, so the list cannot be fixed when the column is made.
//
// The words come from the ENGINE (ibQueryAggregatesFor), which is the same answer
// CheckNames reads as a refusal. Offering what the engine would reject is how a window teaches
// people to distrust it.
class ibRowChoiceRenderer : public ibDataViewChoiceRenderer
{
public:
	using Choices = std::function<wxArrayString()>;

	explicit ibRowChoiceRenderer(Choices choices, ibDataViewCellMode mode = wxDATAVIEW_CELL_EDITABLE)
		: ibDataViewChoiceRenderer(wxArrayString(), mode), m_choices(std::move(choices)) {}

	wxWindow* CreateEditorCtrl(wxWindow* parent, wxRect rect, const ibVariant& value) override
	{
		wxArrayString words = m_choices ? m_choices() : wxArrayString();

		// ⚠⚠ WHAT THE ROW ALREADY HOLDS IS ALWAYS IN THE LIST, even when the engine would not offer
		// it. The list is what FITS this row's field; the value is what the query SAYS. They differ
		// exactly when the query is wrong — `SUM` over a reference, where the offer is COUNT alone —
		// and that is the moment the author most needs to see what is written.
		//
		// Without this the cell opened EMPTY on a perfectly readable `SUM(Parent)`: the selection
		// silently failed to match, so the window hid the very thing the engine was complaining
		// about, and the complaint on the verdict line named a function nothing on screen showed.
		// A cell never loses what it holds; the refusal is the ENGINE's line to deliver, not a blank.
		const wxString held = value.GetString();
		if (!held.IsEmpty() && words.Index(held, false) == wxNOT_FOUND)
			words.Insert(held, 0);

		ibChoice* editor = new ibChoice(parent, wxID_ANY, rect.GetTopLeft(), rect.GetSize(), words);
		editor->SetStringSelection(held);
		return editor;
	}

	bool GetValueFromEditorCtrl(wxWindow* editor, ibVariant& value) override
	{
		ibChoice* choice = dynamic_cast<ibChoice*>(editor);
		if (choice == nullptr)
			return false;
		value = choice->GetStringSelection();
		return true;
	}

	// ⚠⚠ MEASURED BY THE VALUE, not by the list. The base measures the widest of its FIXED choices —
	// and this renderer has none, because its list is built per row. Constructed with an empty array
	// it reported a near-zero width, and the cell drew nothing at all: the Function and Expression
	// columns came up blank over perfectly good aggregates.
	wxSize GetSize() const override
	{
		ibVariant value;
		GetValue(value);
		const wxString text = value.GetString();
		wxSize size = text.IsEmpty() ? GetTextExtent(wxT("Wg")) : GetTextExtent(text);
		// Room for the drop-down button on the right, as the base allows for it.
		size.x += wxSystemSettings::GetMetric(wxSYS_VSCROLL_X);
		size.x += GetTextExtent(wxT("M")).x;
		return size;
	}

private:
	Choices m_choices;
};

// ⭐ AN EXPRESSION CELL: A LIST, A KEYBOARD AND A DOOR — all three, because an expression is not a
// closed set.
//
// The aggregate FUNCTION is a closed set and a plain dropdown is the whole of it (ibRowChoiceRenderer
// above). A totals EXPRESSION is not: `SUM(Qty)` is the common case and belongs in a list, but
// `SUM(CASE WHEN … END)` is a perfectly ordinary thing to want and no list can hold it. Offering only
// the list took the language away; offering only the text made the common case a typing exercise.
//
//   * the DROPDOWN — the ready calls over this row's field, filtered by what its type can be folded
//     by (the engine's own answer);
//   * the TEXT — editable, because it is an expression and the engine reads it either way;
//   * the "..." — the arbitrary-expression editor, with the fields, the palette and the parser.
//
// Nothing here decides for the author; it only makes the usual thing short.
class ibExpressionCellRenderer : public ibDataViewCustomRenderer
{
public:
	using Choices = std::function<wxArrayString()>;
	using Expand  = std::function<bool(wxString& text)>;   // "..." — true when it changed the text
	// ⭐ IS THIS ROW WRITTEN BY HAND? Asked per row, because "arbitrary" is a switch on the ROW and
	// not on the column. Null = every row is free, which is what the links and the totals want.
	using Freeform = std::function<bool()>;

	ibExpressionCellRenderer(Choices choices, Expand expand, ibDataViewCellMode mode,
	                         Freeform freeform = nullptr)
		: ibDataViewCustomRenderer(wxT("string"), mode, wxALIGN_LEFT | wxALIGN_CENTRE_VERTICAL)   // …on the line the cells beside it are on
		, m_choices(std::move(choices)), m_expand(std::move(expand))
		, m_freeform(std::move(freeform)) {}

	bool HasEditorCtrl() const override { return true; }

	// A CLICK HERE IS FOR THE EDITOR — the button is the whole point of the cell.
	bool EditOnSingleClick() const override { return true; }

	wxWindow* CreateEditorCtrl(wxWindow* parent, wxRect rect, const ibVariant& value) override
	{
		ibPanel* host = new ibPanel(parent, wxID_ANY, rect.GetTopLeft(), rect.GetSize());
		wxBoxSizer* row = new wxBoxSizer(wxHORIZONTAL);

		// ⭐ TWO SHAPES, ONE CELL — and the ROW decides which. Free, it is an editable box with the
		// "..." beside it: the author writes the condition. Not free, it is a CLOSED list of what the
		// engine can build over this query's fields, and neither typing nor the editor is offered —
		// because a row that says it is not arbitrary and then lets anything be typed into it is a
		// switch that does not switch anything.
		const bool freeform = !m_freeform || m_freeform();

		wxArrayString words = m_choices ? m_choices() : wxArrayString();

		// ⚠⚠ WHAT THE ROW ALREADY HOLDS IS ALWAYS IN THE LIST — the same rule ibRowChoiceRenderer
		// above states, and leaving it out of this cell is what made conditions disappear.
		//
		// A CLOSED list (the switch cleared) cannot show a string that is not one of its entries: the
		// selection silently fails, the box comes up EMPTY, and closing it writes that empty back. An
		// empty condition means "delete this row" to the model — so a condition the author never
		// touched vanished simply because the engine's offer did not happen to contain it word for
		// word. A cell never loses what it holds.
		const wxString held = value.GetString();
		if (!held.IsEmpty() && words.Index(held, false) == wxNOT_FOUND)
			words.Insert(held, 0);

		ibComboBox* combo = new ibComboBox(host, wxID_ANY, held,
			wxDefaultPosition, wxDefaultSize, words, freeform ? 0 : wxCB_READONLY);
		if (!freeform)
			combo->SetStringSelection(held);   // a read-only box shows its SELECTION, not its text
		row->Add(combo, 1, wxEXPAND);

		// THE DOOR OUT OF THE LIST, right next to it. Square and narrow: it is a way through, not a
		// verb of its own.
		if (freeform) {
			ibButton* more = new ibButton(host, wxID_ANY, wxT("..."), wxDefaultPosition,
				host->FromDIP(wxSize(24, 20)));
			more->Bind(wxEVT_BUTTON, [this, combo](wxCommandEvent&) {
				wxString text = combo->GetValue();
				if (m_expand && m_expand(text))
					combo->SetValue(text);
			});
			row->Add(more, 0, wxEXPAND);
		}

		// ⭐ LEFT FOR ANOTHER PLACE OF THIS WINDOW, THE CELL IS WRITTEN — as a cell of one control is. The grid hears the focus leave the
		// editor itself, and here it leaves a part of it: the box stood open over the lines an arrow had refilled, with what the line
		// held before. The list it drops and the window "..." opens are not a leaving.
		for (wxWindow* part : host->GetChildren())
			part->Bind(wxEVT_KILL_FOCUS, [this, host](wxFocusEvent& event) {
				event.Skip();
				wxWindow* const next = event.GetWindow();
				if (next != nullptr && !host->IsDescendant(next) && wxGetTopLevelParent(next) == wxGetTopLevelParent(host))
					FinishEditing();
			});

		host->SetSizer(row);
		host->Layout();
		return host;
	}

	bool GetValueFromEditorCtrl(wxWindow* editor, ibVariant& value) override
	{
		if (editor == nullptr)
			return false;
		for (wxWindow* child : editor->GetChildren())
			if (ibComboBox* combo = dynamic_cast<ibComboBox*>(child)) {
				// ⚠ A CLOSED BOX WITH NOTHING SELECTED WRITES NOTHING. Refusing here is the second
				// half of the guard above: even if a list somehow arrives without the held value in
				// it, the cell declines to answer rather than answering "empty" — which downstream
				// reads as "delete this row". Losing work must not be reachable by accident.
				if (combo->HasFlag(wxCB_READONLY) && combo->GetSelection() == wxNOT_FOUND)
					return false;
				value = combo->GetValue();
				return true;
			}
		return false;
	}

	bool Render(wxRect rect, wxDC* dc, int state) override { RenderText(m_text, 0, rect, dc, state); return true; }
	bool SetValue(const ibVariant& value) override { m_text = value.GetString(); return true; }
	bool GetValue(ibVariant& value) const override { value = m_text; return true; }

	wxSize GetSize() const override
	{
		wxSize size = m_text.IsEmpty() ? GetTextExtent(wxT("Wg")) : GetTextExtent(m_text);
		size.x += wxSystemSettings::GetMetric(wxSYS_VSCROLL_X);
		return size;
	}

private:
	Choices  m_choices;
	Expand   m_expand;
	Freeform m_freeform;
	wxString m_text;
};

inline ibDataViewColumn* ChoiceColumn(const wxString& title, unsigned int col, int width,
                               const std::vector<ibQueryKeyword>& choices)
{
	wxArrayString words;
	for (ibQueryKeyword keyword : choices)
		words.Add(ibQueryKeywordText(keyword));
	return new ibDataViewColumn(title,
		new ibDataViewChoiceRenderer(words, wxDATAVIEW_CELL_EDITABLE),
		col, width, wxAlignment::wxALIGN_LEFT);
}

// EVERY LIST IN THIS WINDOW IS THE SAME CONTROL, made the same way. Six listboxes and two listctrls
// standing beside three dataview grids is what "the studio catches the eye" meant — different row
// heights, different grid lines, and no cell you could edit where it stood.
// ⚠ A DOUBLE-CLICK MUST OPEN THE CELL — and how is the CONTROL's business now, not this window's:
// ibDataViewEditOnActivate (dataviewEditOnActivate.h) is this window's answer, moved beside the grid
// so the LINQ constructor opens its cells the same way (2026-09-15).

inline ibDataViewCtrl* MakeGrid(wxWindow* parent, ibQueryGridModel* model, std::function<void()> onChanged)
{
	ibDataViewCtrl* grid = new ibDataViewCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	model->SetOnChanged(std::move(onChanged));
	grid->AssociateModel(model);
	ibDataViewEditOnActivate(grid);
	return grid;
}

// ⭐ THE SAME GRID, OVER A TREE. The totals' and the groupings' rows are NESTED — a separator, or a
// grouping, is a node and its fields are its children — so they take the tree model instead of
// the flat one. Everything else about it is unchanged: same row lines, same single selection, same
// edit-on-activate.
inline ibDataViewCtrl* MakeTreeGrid(wxWindow* parent, ibQueryNodeTreeModel* model,
	std::function<void()> onChanged)
{
	ibDataViewCtrl* grid = new ibDataViewCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxDV_ROW_LINES | wxDV_SINGLE);
	model->SetOnChanged(std::move(onChanged));
	grid->AssociateModel(model);
	ibDataViewEditOnActivate(grid);
	// ⭐⭐ WHAT A NODE HAS NO ANSWER FOR IS NOT OFFERED. A separator is not keyed by a value, and a grouping is its fields: of a node's row only the
	// NAME is a person's to write. Refusing in the writer comes after they have typed; this cell never opens. (Said by the model as
	// disabled, the heading was drawn grey, as something switched off.)
	grid->Bind(ibEVT_DATAVIEW_ITEM_START_EDITING, [](ibDataViewEvent& event) {
		if (ibQueryNodeTreeModel::AtOf(event.GetItem()).IsNodeHeader() && event.GetColumn() != ibQueryNodeTreeModel::kColAlias)
			event.Veto();
		else
			event.Skip();
	});
	return grid;
}

// THE TREE READ AGAIN, AND EVERY NODE OPEN. A rebuild is a Cleared(), which collapses everything — so every press of an arrow folded the
// node shut, and what had just moved went out of sight (Max, 2026-08-27). Opened unconditionally: a node exists to show what is hung on
// it, and which of a handful were open is a state nobody asked to keep.
inline void RefreshTreeGrid(ibDataViewCtrl* grid, ibQueryNodeTreeModel* model)
{
	if (grid == nullptr || model == nullptr)
		return;
	model->Rebuild();
	for (int node = 0; node < model->GetNodeCount(); ++node)
		grid->Expand(model->ItemFor(ibQueryNodeRow{ node, wxNOT_FOUND }, nullptr));
}

} // namespace queryctor

#endif
