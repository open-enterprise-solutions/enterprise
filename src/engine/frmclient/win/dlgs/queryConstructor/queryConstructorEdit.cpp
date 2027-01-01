////////////////////////////////////////////////////////////////////////////
//	Description : The query constructor - the verbs (add / remove / move / rename / edit)
//	              (queryConstructor.h)
////////////////////////////////////////////////////////////////////////////

#include "queryConstructorInternal.h"
#include "queryTempTableDialog.h"   // a table handed in, described

#include <wx/treectrl.h>      // the area picker's tree — checkboxes, one row per grouping
#include <wx/imaglist.h>      // …and its pictures, taken from the same icons the grids draw
#include <wx/tokenzr.h>       // the cell holds the ticked names comma-separated
#include "win/ctrls/checktree.h"   // ibCheckTree — the same ticked tree "Select data type" uses
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/textCtrl.h"   // ibTextCtrl::GetButtonBitmap — a condition's "…", drawn as a field's Select
#include "deskgui/artProvider.h"          // wxART_SELECT_BUTTON
#include "deskgui/univ/ctrl/choice.h"
#include "deskgui/univ/ctrl/treeCtrl.h"
#include "deskgui/univ/menu.h"
#include "deskgui/univ/messageDialog.h"
#include "deskgui/univ/choiceDialog.h"    // ibMultiChoiceDialog — the fields of a cell, ticked
#include <numeric>   // std::iota — every key of a grouping, by its number

using namespace queryctor;

// ===========================================================================
//  The package strip
// ===========================================================================

// ---------------------------------------------------------------------------
//  Drag and drop — the gesture the three panes are arranged for
// ---------------------------------------------------------------------------
//
// Same-process drags: the payload is a placeholder because the thing being moved is whatever the
// SOURCE control has selected, and both trees are in this window. The shape is listSettings' —
// remember nothing, start a drag, and let the drop target raise the verb that was already there.

void ibDialogQueryConstructor::OnSourceBeginDrag(wxTreeEvent& event)
{
	if (!CanEdit())
		return;

	// ⚠⚠ DO NOT `Allow()` THIS EVENT. Allowing it tells wxTreeCtrl to run ITS OWN drag — the native
	// one, with a drag image — and we then start a second, modal drag of our own inside the same
	// notification. MSW refuses the second `ImageList_BeginDrag`, which surfaces as
	//     dragimag.cpp(282): assert "Assert failure" failed in BeginDrag(): BeginDrag failed
	// from inside wxTreeCtrl::MSWOnNotify. Leaving the event vetoed is exactly right: we are not
	// asking the tree to drag anything, we are running the drag ourselves.
	//
	// (An earlier note here claimed the opposite — that the gesture looked broken without Allow().
	// It looked broken for a different reason, and this is the shape listSettings has always used.)
	m_dragTree = m_sourceTree;   // where a drop should read the dragged thing FROM
	m_sourceTree->SelectItem(event.GetItem());   // a drag acts on what it started on, not on the cursor
	wxTextDataObject payload(wxT("table"));
	wxDropSource drag(payload, m_sourceTree);    // the SOURCE window is the tree, not the dialog
	drag.DoDragDrop(wxDrag_CopyOnly);
}

// ANY field tree, one handler. The tree that raised it is the one the drop verb will read, so
// this needs to know nothing about which tab it is on.
void ibDialogQueryConstructor::OnFieldTreeBeginDrag(wxTreeEvent& event)
{
	if (!CanEdit())
		return;

	// NOT `Allow()`ed — see OnSourceBeginDrag. The tree must not start a drag of its own beside ours.
	ibTreeCtrl* tree = dynamic_cast<ibTreeCtrl*>(event.GetEventObject());
	if (tree == nullptr)
		return;
	m_dragTree = tree;
	tree->SelectItem(event.GetItem());

	wxTextDataObject payload(wxT("field"));
	wxDropSource drag(payload, tree);
	drag.DoDragDrop(wxDrag_CopyOnly);
}

void ibDialogQueryConstructor::OnTableBeginDrag(wxTreeEvent& event)
{
	if (!CanEdit())
		return;

	// NOT `Allow()`ed — see OnSourceBeginDrag.
	//
	// Dragging the TABLE row carries all its fields, dragging a field row carries that one — the
	// same "what you act on decides the scope" rule the move buttons follow, because a drag and a
	// button press are the same verb reached two ways.
	m_dragTree = m_tables;
	m_tables->SelectItem(event.GetItem());
	wxTextDataObject payload(wxT("field"));
	wxDropSource drag(payload, m_tables);
	drag.DoDragDrop(wxDrag_CopyOnly);
}

// THE STRIP IS FOR SWITCHING BETWEEN BRANCHES, so it is not there on the two tabs where switching
// makes no sense: on Unions the branches are what you are CONFIGURING (the strip would be a second,
// worse copy of the list you are looking at), and on Query package you are choosing a statement,
// which is the level above branches. With one branch there is nothing to switch between at all.
void ibDialogQueryConstructor::ShowBranchStrip()
{
	if (m_branchStrip == nullptr || m_notebook == nullptr)
		return;

	const wxString tab = m_notebook->GetPageCount() > 0 && m_notebook->GetSelection() != wxNOT_FOUND
		? m_notebook->GetPageText(m_notebook->GetSelection()) : wxString();

	// A STRIP IS FOR MOVING BETWEEN THINGS, so each hides where its things are being CONFIGURED
	// instead — the branches on Unions, the statements on Query batch — and where there is only one
	// of them to move between.
	// ⚠ AND TOTALS ARE NOT PER BRANCH. They are taken over the WHOLE union — every branch collapsed
	// into one relation — so there is no such thing as "the totals of branch 2", and a strip offering
	// to switch to it says there is. The tab is about the result; the result has no branches.
	// ⭐ …AND NEITHER STRIP BELONGS ON *SELECTION LINKS*. That tab is about the PACKAGE — the links
	// between the results its statements named — so "which statement am I editing" is not a question
	// it has (Max, 2026-08-21, seeing `Query 1` / `Query 2` beside it: they should not be there).
	// The strips offer to switch something the tab does not depend on, which is an offer that can
	// only confuse; the batch tab is hidden for exactly the same reason, one level down.
	const bool packageTab = tab == _("Query batch") || tab == _("Selection links");
	const bool showBranches = m_branchStrip->GetPageCount() > 1
		&& tab != _("Unions / Aliases") && !packageTab && !ibQueryTabIsWholeResult(tab);
	const bool showBatch = m_batchStrip != nullptr && m_batchStrip->GetPageCount() > 1 && !packageTab;

	bool changed = false;
	if (m_branchStrip->IsShown() != showBranches) { m_branchStrip->Show(showBranches); changed = true; }
	if (m_batchStrip != nullptr && m_batchStrip->IsShown() != showBatch) { m_batchStrip->Show(showBatch); changed = true; }
	if (changed)
		Layout();   // not free, and this runs on every refill
}

// A BRANCH IS A QUERY, so picking one on the strip simply changes what the tabs are showing —
// there is no second window and nothing is copied. Row 0 is the statement itself.
void ibDialogQueryConstructor::OnBranchSelected(wxBookCtrlEvent& event)
{
	if (m_filling) { event.Skip(); return; }
	m_unionBranch = event.GetSelection() - 1;
	FillAll();
}

// A BATCH STATEMENT IS A QUERY TOO, so the same gesture at the level above: picking one changes
// which statement the tabs are showing. Switching statements also changes what the CATALOGUE may
// offer (statement 3 can read a temp table statement 2 made, statement 1 cannot), so the source
// tree is rebuilt with it.
void ibDialogQueryConstructor::OnBatchSelected(wxBookCtrlEvent& event)
{
	if (m_filling) { event.Skip(); return; }
	const int selection = event.GetSelection();
	if (selection < 0 || static_cast<size_t>(selection) >= m_package.m_statements.size())
		return;

	m_statement   = static_cast<size_t>(selection);
	m_unionBranch = -1;   // the branches belong to the statement that was left behind
	ShowStatement();
}

// ⚠ ONE FRAME. Another statement brings another catalogue and another tab set (a temporary table has an Index
// and no Order), and each repainted in turn is the flicker a switch showed (Max, 2026-09-28) — the same fix
// ApplyQueryKind carries: WM_SETREDRAW off across the whole update.
void ibDialogQueryConstructor::ShowStatement()
{
	{
		wxWindowUpdateLocker hold(this);
		FillSourceTree();
		FillAll();
	}
	Refresh();
}

void ibDialogQueryConstructor::OnStatementSelected(ibDataViewEvent& event)
{
	if (m_filling || m_statementModel == nullptr) { event.Skip(); return; }
	const long row = SelectedRow(m_statements, m_statementModel.get());
	if (row < 0)
		return;
	m_statement = static_cast<size_t>(row);
	ShowStatement();   // the temp tables a statement may read depend on WHERE it stands
}

void ibDialogQueryConstructor::OnAddStatement(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	ibQueryAstStatement statement;
	statement.m_select = std::make_shared<ibQuerySelect>();
	statement.m_select->m_selectAll = true;
	m_package.m_statements.push_back(statement);
	m_statement = m_package.m_statements.size() - 1;
	ShowStatement();
}

// THE KIND IS THE STATEMENT'S OWN. Changing it changes what this statement IS — and the query
// behind it is kept either way, so a kind chosen by mistake costs nothing to undo.
void ibDialogQueryConstructor::OnQueryKindChanged(wxCommandEvent&)
{
	// ⚠ THE FOCUS GRAB BELONGS TO THE RADIO ONLY. The name box applies itself on KILL_FOCUS, so a
	// version that also pulled focus back would trap the caret in it forever: click away, the box
	// applies, the apply takes the focus back, click away… The two callers are therefore split.
	ApplyQueryKind(true);
}

void ibDialogQueryConstructor::ApplyQueryKind(bool focusName)
{
	if (!CanEdit() || m_filling)
		return;
	if (m_statement >= m_package.m_statements.size())
		return;

	ibQueryAstStatement& statement = m_package.m_statements[m_statement];
	// A LINK is a step with no query to change the kind of — a select given to it would be a second statement in
	// the same place.
	if (statement.IsLink())
		return;
	// ⭐ A LOCK HOLDS ITS QUERY ITSELF — the FROM, JOIN and WHERE it holds by (ibQueryAstLock::m_select) — so while
	// the statement is one, its select is the lock's. Every kind below takes the query from where it is.
	ibQuerySelectPtr& held = statement.IsLock() ? statement.m_lock->m_select : statement.m_select;
	if (!held) {
		held = std::make_shared<ibQuerySelect>();
		held->m_selectAll = true;
	}
	const ibQuerySelectPtr query = held;

	const int kind = m_queryKind->GetSelection();
	wxString name = m_tempName->GetValue().Trim(true).Trim(false);

	// ⚠ A LOCK HAS NO NAME (Max, 2026-12-17: held while its query runs, and by the transaction to its end — nothing lets
	// it go by one). The box still holds the name of the kind the statement WAS: carried into a lock it is put aside.
	if (kind == 4)
		name.clear();
	// Into a lock or out of one, the catalogue changes too: a lock greys what it would be refused on (FillCatalogue).
	const bool lockChanged = statement.IsLock() != (kind == 4);

	// ⚠ THE KIND IS THE NAME, in this AST: a statement MAKES a temp table by having an `INTO`, and
	// DROPS one by having a drop name. So picking a kind with the name box empty wrote nothing, the
	// refill read the kind back off the (unchanged) statement, and the radio snapped to `Select` —
	// which is exactly "the switch does not work".
	//
	// A kind that needs a name therefore PROPOSES one. That is what "the kind asks for the name"
	// means: it asks by putting an answer there, not by refusing to change until one is typed.
	// ⭐ A PROPOSED NAME BELONGS TO THE KIND THAT PROPOSED IT (Max, 2026-08-21: making a NAMED table
	// gave it a temporary table's name). Switching a
	// statement from *temporary table* to *select under a name* left `TempTable1` in the box — the
	// box was not empty, so nothing re-proposed — and the package then showed a RESULT called
	// TempTable1, which says the wrong thing about what it is. A name the AUTHOR typed is theirs and
	// is kept; one this window minted is recognisable by its own pattern and is re-minted.
	const bool windowMintedTemp = name.StartsWith(_("TempTable"));
	if (kind == 1 && name.IsEmpty())
		name = SuggestTempTableName();
	if (kind == 3 && (name.IsEmpty() || windowMintedTemp))
		name = SuggestResultName();
	if (kind == 2 && name.IsEmpty()) {
		// A DROP names a table that already exists — so the proposal is the last one this package
		// made before this statement, not a fresh name nobody created.
		const std::vector<ibQueryConstructorSource> temps =
			ibQueryConstructorModel::GetTempSources(m_package, m_statement);
		if (temps.empty()) {
			ibMessageBox(_("There is no temporary table to drop yet: an earlier statement of this "
			               "package has to make one first."),
				_("Query kind"), wxOK | wxICON_INFORMATION, this);
			FillAll();   // put the radio back on what the statement actually is
			return;
		}
		name = temps.back().Text();
	}
	// A TEMP TABLE'S NAME IS A NAME — the same gate as every other. It goes into the text after
	// INTO / DROP / ONTO, so a space in it is a query nothing can read.
	const wxString what = kind == 3 ? _("result name") : _("temporary table name");
	if (kind != 0 && !name.IsEmpty() && !AcceptName(name, what)) {
		FillAll();   // put the controls back on what the statement actually is
		return;
	}

	// A RESULT NAME IS UNIQUE IN ITS PACKAGE, checked as it is typed. Results are asked for BY NAME
	// — that is the whole reason one has a name — so two the same make one of them unreachable and
	// the package says nothing about it. (The same rule the totals levels follow for the same
	// reason.)
	if (kind == 3) {
		for (size_t i = 0; i < m_package.m_statements.size(); ++i) {
			if (i == m_statement)
				continue;
			const ibQueryAstStatement& other = m_package.m_statements[i];
			if (other.m_select == nullptr || !other.m_select->m_ontoName.IsSameAs(name, false))
				continue;
			ibMessageBox(ibString::Format(
					_("Another query of this package already produces the result '%s'.\n\nResults are "
					  "asked for by name, so two the same would make one of them unreachable."), name),
				_("Query constructor"), wxOK | wxICON_WARNING, this);
			FillAll();
			return;
		}
	}

	// ⭐ A LOCK TAKES THE QUERY IN, every other kind takes it back out — the same select, so what is written in it
	// (its fields too, kept behind the lock unwritten, as a query is behind a DROP) comes back with the kind.
	if (kind == 4 && !statement.IsLock()) {
		statement.m_lock = std::make_shared<ibQueryAstLock>();
		statement.m_lock->m_select = query;
		statement.m_select = nullptr;
	}
	else if (kind != 4 && statement.IsLock()) {
		statement.m_select = query;
		statement.m_lock = nullptr;
	}

	// One name per kind, so every other is cleared first.
	statement.m_dropTemp.clear();
	query->m_intoTemp.clear();
	query->m_ontoName.clear();
	switch (kind) {
	case 1:   // materialise the result under a name
		query->m_intoTemp = name;
		break;
	case 2:   // drop a name made earlier — the query stays behind it, unrendered
		statement.m_dropTemp = name;
		break;
	case 3:   // the result comes back, under a name a reader can ask for
		query->m_ontoName = name;
		break;
	case 4:   // hold what its tables, links and conditions name — while the query runs, and the transaction to its end
		statement.m_lock->m_mode = m_lockShared->GetValue() ? ibQueryLockModeAst::Shared : ibQueryLockModeAst::Exclusive;
		break;
	default:  // a plain select — no name means anything
		break;
	}

	// ⚠ WHAT THE NEW KIND CANNOT CARRY GOES WITH THE CHANGE. A temporary table is read by statements,
	// not shown, so it has no order and no totals; only a temporary table has an index. Left behind,
	// each was a clause the parser refuses — and the tab that could remove it is the one the new kind
	// hides, so the query could not be put right from the window at all.
	ibQuerySelect& select = *query;
	const bool intoTemp = kind == 1;
	const bool hadOrderOrTotals = intoTemp && (!select.m_orderBy.empty() || select.m_hasTotals);
	if (intoTemp) {
		select.m_orderBy.clear();
		ibQueryDropTotals(select);
	}
	else {
		select.m_indexBy.clear();
	}
	if (hadOrderOrTotals)
		ibMessageBox(_("A temporary table is read by the statements after it, not shown: the order and "
		               "the totals of this query were removed with the change."),
			_("Query kind"), wxOK | wxICON_INFORMATION, this);

	// ⚠ ONE FRAME. Everything below repaints something — the tab set gains a tab and loses another,
	// the strips re-lay out, every grid refills — and done unlocked the eye sees each of them in
	// turn, which is what "it flickers" is. WM_SETREDRAW off across the whole update (that is what
	// wxWindowUpdateLocker is on MSW) makes the switch one transition instead of a sequence.
	{
		wxWindowUpdateLocker hold(this);
		if (lockChanged)
			FillSourceTree();
		FillAll();
	}
	Refresh();

	// ⚠ AND FillSourceTree() ONLY INTO OR OUT OF A LOCK. The catalogue lists the temp tables declared BEFORE this
	// statement — changing what THIS statement is cannot change that, so rebuilding the whole left tree on every
	// switch was pure repaint, and the most expensive one in it. It is rebuilt where it genuinely changes: adding,
	// removing or moving a statement, and a lock's greying (lockChanged above).

	// The name is the thing to correct now, so put the caret in it — but only when the RADIO was
	// what changed (see OnQueryKindChanged).
	if (focusName && kind != 0 && kind != 4 && m_tempName != nullptr) {
		m_tempName->SetFocus();
		m_tempName->SetSelection(-1, -1);
	}
}

// ⭐ A NAME MADE OF WHAT THE STATEMENT READS (Max): the main table plus what it joins — `Goods`,
// `Goods_Prices_Balances`. Long, but it SAYS something; "Query2" says only that somebody pressed a
// button twice, and a link written against it reads as noise.
//
// Each source by what the author calls it, as the language can carry it — the gate every typed name goes
// through applies here too, so anything the lexer would refuse is dropped rather than smuggled in. `fallback`
// when they make none, and before one a digit would start.
static wxString ibNameOfSources(const ibQuerySelectPtr& select, const wxString& fallback)
{
	auto leafOf = [](const ibQuerySource& source) -> wxString {
		if (!source.m_alias.IsEmpty())
			return source.m_alias;                       // what the author already calls it
		return source.m_name.empty() ? ibString() : source.m_name.back();
	};

	wxString name;
	if (select != nullptr) {
		name = leafOf(select->m_from);
		for (const ibQueryAstJoin& join : select->m_joins) {
			const wxString part = leafOf(join.m_source);
			if (part.IsEmpty())
				continue;
			name += (name.IsEmpty() ? wxString() : wxString(wxT("_"))) + part;
		}
	}

	wxString cleaned;
	for (const wxUniChar ch : name)
		if (wxIsalnum(ch) || ch == wxT('_'))
			cleaned += ch;
	if (cleaned.IsEmpty() || wxIsdigit(cleaned[0]))
		cleaned = fallback + cleaned;
	// …and a WORD OF THE LANGUAGE is no name either (`Lock` — a lock over nothing yet — `Order`): numbered, as a
	// temporary table's is, so what is proposed passes the gate a typed name passes (AcceptName).
	if (!ibQueryLexer::IsIdentifier(cleaned))
		cleaned += wxT("1");
	return cleaned;
}

// Uniqueness is added at the end, and only if it is needed: two statements over the same tables are
// a legitimate thing to write.
wxString ibDialogQueryConstructor::SuggestResultName() const
{
	const wxString cleaned = ibNameOfSources(Current(), _("Result"));

	auto taken = [this](const wxString& candidate) {
		for (size_t i = 0; i < m_package.m_statements.size(); ++i) {
			if (i == m_statement)
				continue;
			const ibQueryAstStatement& statement = m_package.m_statements[i];
			if (statement.m_select && statement.m_select->m_ontoName.IsSameAs(candidate, false))
				return true;
		}
		return false;
	};
	if (!taken(cleaned))
		return cleaned;
	for (unsigned int n = 2; ; ++n) {
		const wxString candidate = cleaned + wxString::Format(wxT("%u"), n);
		if (!taken(candidate))
			return candidate;
	}
}

// A NAME NOBODY IS USING. The counter runs over the temp tables this package already declares, so
// two statements cannot propose the same one and quietly overwrite each other's table.
wxString ibDialogQueryConstructor::SuggestTempTableName() const
{
	auto taken = [this](const wxString& candidate) {
		for (const ibQueryAstStatement& statement : m_package.m_statements) {
			if (statement.m_dropTemp.IsSameAs(candidate, false))
				return true;
			if (statement.m_select && statement.m_select->m_intoTemp.IsSameAs(candidate, false))
				return true;
		}
		return false;
	};

	for (unsigned int n = 1; ; ++n) {
		const wxString candidate = ibString::Format(_("TempTable%u"), n);
		if (!taken(candidate))
			return candidate;
	}
}

void ibDialogQueryConstructor::OnRemoveStatement(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	if (m_package.m_statements.size() <= 1)
		return;   // a package always has a statement to edit
	// A LINK statement takes its relations with it; every other one leaves the links as they were, but
	// the statements after it move up, so who owns which link is re-said (ibQueryResectionLinks).
	std::vector<int> owners = ibQueryLinkOwners(m_package);
	const int removed = static_cast<int>(m_statement);
	for (size_t i = owners.size(); i-- > 0;) {
		if (owners[i] == removed) {
			m_package.m_links.erase(m_package.m_links.begin() + static_cast<long>(i));
			owners.erase(owners.begin() + static_cast<long>(i));
		}
		else if (owners[i] > removed)
			--owners[i];
	}
	m_package.m_statements.erase(m_package.m_statements.begin() + static_cast<long>(m_statement));
	ibQueryResectionLinks(m_package, std::move(owners));
	if (m_statement >= m_package.m_statements.size())
		m_statement = m_package.m_statements.size() - 1;
	ShowStatement();
}

void ibDialogQueryConstructor::OnMoveStatement(int delta)
{
	if (!CanEdit())
		return;

	const long target = static_cast<long>(m_statement) + delta;
	if (target < 0 || target >= static_cast<long>(m_package.m_statements.size()))
		return;
	// ORDER IS SEMANTICS HERE, not presentation: moving a statement changes which temp tables the
	// ones after it can see.
	std::swap(m_package.m_statements[m_statement], m_package.m_statements[static_cast<size_t>(target)]);
	m_statement = static_cast<size_t>(target);
	ShowStatement();
}

// ===========================================================================
//  Tables and fields
// ===========================================================================

// THE SAME VERBS AS THE TOOLBAR, on the thing itself. A rename is reached ON the table, and the
// menu item raises the tree's own label editor — one renaming mechanism, not a dialog beside it.
// ===========================================================================
//  Virtual-table parameters
// ===========================================================================

// THE WINDOW A VIRTUAL TABLE OPENS. One row per declared parameter, in the order the source
// declared them — because that order IS the call: `Balance(<moment>, <condition>)`.
//
// It knows no parameter by name and no table by kind. It asks the source what it takes
// (DescribeParameters), lays out that many rows, and hands each one an editor chosen by the
// parameter's KIND: a value is typed (a scalar settled before the query runs — a parameter, a
// literal, a computation over them), a condition opens the ordinary expression editor over the
// fields THAT SOURCE admits in a condition. Add a parameter to a source tomorrow and a row appears
// here with nothing edited in this file.
class ibDialogVirtualTableParameters : public ibDialog
{
public:
	ibDialogVirtualTableParameters(wxWindow* parent,
	                               const std::vector<ibQuerySourceParameter>& parameters,
	                               const std::vector<ibQueryAstExprPtr>& current,
	                               std::function<std::vector<ibQueryConstructorField>(const wxString&)> fieldsForSlot,
	                               const ibMetaData* metaData, bool readOnly)
		: ibDialog(parent, wxID_ANY, _("Virtual table parameters"), wxDefaultPosition, wxDefaultSize,
		           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
		, m_parameters(parameters), m_fieldsForSlot(std::move(fieldsForSlot))
		, m_metaData(metaData), m_readOnly(readOnly)
	{
		wxBoxSizer* root = new wxBoxSizer(wxVERTICAL);
		wxFlexGridSizer* rows = new wxFlexGridSizer(3, FromDIP(4), FromDIP(6));
		rows->AddGrowableCol(1, 1);
		// ⚠ AND THE CONDITION ROWS GROW WITH THE WINDOW. Without this the dialog stretches and the
		// code pane stays the size it was born, leaving a field one can barely write in above a
		// growing patch of nothing. Collected while the rows are built and declared after, because
		// a row cannot be made growable before it exists.
		std::vector<size_t> growable;

		for (size_t i = 0; i < m_parameters.size(); ++i) {
			const ibQuerySourceParameter& parameter = m_parameters[i];

			rows->Add(new ibStaticText(this, wxID_ANY, parameter.m_name + wxT(":")), 0,
				parameter.m_condition ? wxALIGN_TOP | wxTOP : wxALIGN_CENTER_VERTICAL, FromDIP(4));

			const wxString written =
				i < current.size() && current[i] ? ibRenderQueryExpr(*current[i]) : ibString();

			Row row;
			if (parameter.m_condition) {
				// A CONDITION IS CODE, so it gets the pane every other piece of query text in this
				// window gets: keywords coloured, parameters marked, several lines to write on.
				// `Warehouse = &Store AND Item = &Item` in a one-line plain box reads as a string
				// rather than as language, and nothing tells the author that `&Store` is a value
				// arriving from outside.
				row.m_code = new ibStyledTextCtrl(this, wxID_ANY, wxDefaultPosition,
					wxSize(FromDIP(360), FromDIP(90)));
				ibStyleQueryText(row.m_code);
				// …AND A FIELD, NOT A FILE. A condition here is a few lines at most; a column of line numbers
				// beside it and a horizontal bar under it (drawn as a bare thumb in a short pane) made the
				// three condition boxes look like three different controls. The reference shows a plain
				// multi-line box: no margin, and a long condition wraps instead of scrolling sideways.
				row.m_code->SetMarginWidth(0, 0);
				row.m_code->SetUseHorizontalScrollBar(false);
				row.m_code->SetWrapMode(ibSTC_WRAP_WORD);
				row.m_code->SetText(written);
				ibMarkQueryText(row.m_code);
				row.m_code->SetReadOnly(m_readOnly);
				rows->Add(row.m_code, 1, wxEXPAND);
				growable.push_back(i);
			}
			else if (!parameter.m_choices.empty()) {
				// ⭐⭐ A CLOSED SET IS A LIST, NOT A LINE TO TYPE INTO. The periodicity a turnover rolls
				// up to is one of a dozen words the SOURCE declares; there is nothing to write here
				// that is not in that list, and a free box invited exactly the typo the engine would
				// then refuse. The list comes from `DescribeParameters` — the source's own vocabulary,
				// not a second copy kept in this window.
				//
				// AND THE FIRST ENTRY IS WHAT HAPPENS WHEN NOTHING IS CHOSEN. Left out, the source
				// uses its default; showing it spelled out is the difference between an empty box a
				// person has to know the meaning of and one that says what it will do.
				// ⚠ NOT SET IS SHOWN AS NOTHING. An entry reading "<not set: Period>" is the window
				// narrating its own state back at the author — the box is empty, that IS the message,
				// and the default is the SOURCE's business until somebody overrides it.
				wxArrayString words;
				words.Add(wxEmptyString);
				for (const wxString& choice : parameter.m_choices)
					words.Add(choice);

				// What the call already carries — a quoted word, so it is a value the language can
				// write and the source can read. Unquoted for the list.
				wxString current = written;
				current.Replace(wxT("\""), wxEmptyString);
				current.Trim(true).Trim(false);
				// ⭐ …OR A PARAMETER, WRITTEN BY HAND (Max, 2026-12-22): it is named as the author names it, so the list
				// cannot offer it. An empty box takes any text — `&ByWhat` — and a word picked from the list stands as
				// it is, not to be edited into something the source does not know; the empty entry frees the box again.
				const int word = current.IsEmpty() ? wxNOT_FOUND : words.Index(current, /*bCase*/ false);
				row.m_choice = new ibComboBox(this, wxID_ANY, word == wxNOT_FOUND ? wxString(written) : words[word],
					wxDefaultPosition, wxSize(FromDIP(360), -1), words);
				row.m_choice->Enable(!m_readOnly);
				if (word != wxNOT_FOUND)
					row.m_choice->SetSelection(word);
				const auto picked = [choice = row.m_choice] {
					if (ibTextCtrl* const text = choice->GetTextCtrl())
						text->SetEditable(choice->GetSelection() <= 0);
				};
				picked();
				row.m_choice->Bind(wxEVT_COMBOBOX, [picked](wxCommandEvent& event) {
					event.Skip();
					picked();
				});
				rows->Add(row.m_choice, 1, wxEXPAND);
			}
			else {
				// ⭐ THE SAME EDITOR, ONE LINE HIGH. A moment is one expression, but it is the SAME
				// language as the condition beside it — `&Period`, `BegOfMonth(&Date)` — and it was
				// the only box in this window written in the dialog font, with no colour and no mark
				// on the `&`. Beside a coloured code pane it read as something else entirely: an
				// orphan, a plain string field that had wandered in.
				//
				// One kind of editor, two heights. What differs between a value and a condition is
				// how much room it needs and whether the "..." is offered, not what it IS.
				row.m_code = new ibStyledTextCtrl(this, wxID_ANY, wxDefaultPosition,
					wxSize(FromDIP(360), FromDIP(24)));
				ibStyleQueryText(row.m_code);
				// …AND NO LINE NUMBER ON ONE LINE. The margin earns its room where the engine can
				// point at a line; over a single expression it is a column of "1" and nothing else.
				row.m_code->SetMarginWidth(0, 0);
				row.m_code->SetUseHorizontalScrollBar(false);
				row.m_code->SetText(written);
				ibMarkQueryText(row.m_code);
				row.m_code->SetReadOnly(m_readOnly);
				rows->Add(row.m_code, 1, wxEXPAND);
			}
			m_boxes.push_back(row);

			// ⚠ THE BUTTON BELONGS TO A CONDITION ONLY. A value is one line and typing it is the
			// shortest path; a condition is an expression over fields, and sending somebody to type
			// it blind — when the editor with those very fields exists — is how a window gets a
			// reputation. A value row keeps the column so the boxes line up.
			if (parameter.m_condition && !m_readOnly) {
				// "…" as a field's Select draws it, beside the box rather than in it: the box is a code editor
				ibButton* open = new ibButton(this, wxID_ANY, wxString(),
					wxDefaultPosition, wxSize(FromDIP(28), -1));
				open->SetBitmap(ibTextCtrl::GetButtonBitmap(wxART_SELECT_BUTTON, open));
				open->Bind(wxEVT_BUTTON, [this, row, slot = parameter.m_name](wxCommandEvent&) { EditCondition(row, slot); });
				rows->Add(open, 0);
			}
			else {
				rows->AddSpacer(0);
			}
		}

		for (size_t rowIndex : growable)
			rows->AddGrowableRow(static_cast<int>(rowIndex), 1);

		root->Add(rows, 1, wxEXPAND | wxALL, FromDIP(8));
		root->Add(CreateStdDialogButtonSizer(m_readOnly ? wxCANCEL : (wxOK | wxCANCEL)), 0,
			wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
		SetSizerAndFit(root);
		SetMinSize(GetSize());   // fitted size is the FLOOR: shrinking below it hides the buttons

		// AND THE FIRST BOX A PERSON CAN WRITE IN HAS THE KEYBOARD. Opening a window to fill in the
		// arguments and having to click into the first field first is the same small tax the
		// expression editor used to charge; the answer is the same one.
		Bind(wxEVT_INIT_DIALOG, [this](wxInitDialogEvent& event) {
			event.Skip();
			if (m_readOnly)
				return;
			for (const Row& row : m_boxes) {
				if (row.m_code != nullptr) {
					row.m_code->SetFocus();
					row.m_code->GotoPos(row.m_code->GetLastPosition());
					return;
				}
				if (row.m_choice != nullptr) {
					row.m_choice->SetFocus();
					return;
				}
			}
		});
	}

	// THE ARGUMENTS AS EXPRESSIONS, in declaration order. An empty box means "not given" and travels
	// as a null — the source then reads its own default, exactly as it does for a call written by
	// hand with fewer arguments.
	//
	// ⚠ PARSED BY THE ENGINE, and a refusal is the engine's sentence shown as it is. The window has
	// no opinion about what a valid expression is; there is one parser and it already answers.
	bool TakeArguments(std::vector<ibQueryAstExprPtr>& out, wxString& error) const
	{
		out.clear();
		for (const Row& row : m_boxes) {
			wxString text = row.Text();
			text.Trim(true).Trim(false);
			if (text.IsEmpty()) {
				out.push_back(nullptr);
				continue;
			}
			try {
				ibQueryParser parser;
				out.push_back(parser.ParseExpression(text));
			}
			catch (const ibCoreException& e) {
				error = e.GetErrorDescription();
				return false;
			}
		}
		// ⚠ POSITIONS ARE KEPT, INCLUDING EMPTY ONES IN THE MIDDLE — the source reads its arguments
		// by position, so dropping an empty moment would hand the condition to the moment's slot.
		// Only a tail of nothing goes: `Balance(&Period)` and `Balance(&Period, )` mean the same,
		// and the shorter one is what a person would write.
		while (!out.empty() && !out.back())
			out.pop_back();
		return true;
	}

private:
	// ONE ROW'S EDITOR. Every row is the same control — the query text's own pane — because every
	// row holds the same language; a value gets one line of it and a condition several.
	struct Row
	{
		ibStyledTextCtrl* m_code   = nullptr;
		ibComboBox*       m_choice = nullptr;   // a word of a closed set (the source declared one), or a parameter

		wxString Text() const {
			if (m_choice != nullptr) {
				// EMPTY IS "not set" — the argument is left out and the source uses its default.
				//
				// ⚠ AND THE WORD GOES IN BARE, not quoted. `Turnovers(, , Hour, )` is how this call
				// reads everywhere; a quoted `"Hour"` is a string, and the query text usually lives
				// inside a script string literal, where every quote doubles — so it reached the
				// module as `""Hour""`. A member of a closed set is a NAME, and names are written
				// without quotes.
				return m_choice->GetValue();
			}
			return m_code != nullptr ? m_code->GetText() : wxString();
		}
		void SetText(const wxString& text) const {
			if (m_code != nullptr) { m_code->SetText(text); ibMarkQueryText(m_code); }
		}
	};

	// `slot` is the PARAMETER being edited: the fields a condition may be written with depend on it —
	// an accounting register's account slots admit accounts only, while the general Condition admits
	// the ordinary ones. Asked per slot rather than once for the dialog, which is what made every slot
	// offer the union and none of them the right set.
	void EditCondition(const Row& row, const wxString& slot)
	{
		ibQueryAstExprPtr existing;
		wxString text = row.Text();
		text.Trim(true).Trim(false);
		if (!text.IsEmpty()) {
			try { ibQueryParser parser; existing = parser.ParseExpression(text); }
			catch (const ibCoreException&) { existing = nullptr; }   // unparsable so far: start from the text
		}

		ibDialogQueryExpression dialog(this, _("Condition"), m_fieldsForSlot(slot), existing,
			m_metaData, m_readOnly);
		if (existing == nullptr && !text.IsEmpty())
			dialog.SetText(text);
		if (dialog.ShowModal() == wxID_OK)
			row.SetText(dialog.GetText());
	}

	std::vector<ibQuerySourceParameter>  m_parameters;
	// ASKED PER SLOT, not held as one list: which fields a condition admits is the SOURCE's answer and
	// it differs between slots (see EditCondition).
	std::function<std::vector<ibQueryConstructorField>(const wxString& slot)> m_fieldsForSlot;
	std::vector<Row>                     m_boxes;
	const ibMetaData*                    m_metaData = nullptr;
	bool                                 m_readOnly = false;
};

// THE TABLE THE CURSOR STANDS ON, or null. Reading the selection is three checks that every verb
// over the table pane repeats; naming them once is the difference between a verb and a ritual.
ibQuerySource* ibDialogQueryConstructor::SelectedSource() const
{
	if (m_tables == nullptr)
		return nullptr;
	const wxTreeItemId item = m_tables->GetSelection();
	if (!item.IsOk())
		return nullptr;
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(item));
	if (node == nullptr || node->m_sourceIndex < 0 || !node->m_field.IsEmpty())
		return nullptr;   // a FIELD row is not a table

	const std::vector<ibQuerySource*> sources = CurrentSources();
	return static_cast<size_t>(node->m_sourceIndex) < sources.size()
		? sources[static_cast<size_t>(node->m_sourceIndex)] : nullptr;
}

// THE LAST NAME WRITTEN IN A FIELD — what a parameter compared with it is called when nothing names it better:
// `Owner.Code` -> `Code`, `SUM(Products.Price)` -> `Price`, `COUNT(*)` -> `COUNT`.
static wxString LastNameIn(const wxString& written)
{
	const auto inName = [](const wxUniChar c) { return ibIsAlnum(c.GetValue()) || c == wxT('_'); };
	size_t end = written.length();
	while (end > 0 && !inName(written[end - 1]))
		--end;
	size_t begin = end;
	while (begin > 0 && inName(written[begin - 1]))
		--begin;
	return written.Mid(begin, end - begin);
}

// THE READY CONDITIONS — every field of the query compared to a parameter of its own name, which is
// what a condition is nine times out of ten and what the tab already generates when a field is
// added. Offered as a LIST so the tenth time can be typed or written in the editor instead.
wxArrayString ibDialogQueryConstructor::ConditionChoices() const
{
	wxArrayString out;
	// ⚠ THE EMPTY ENTRY IS THE WAY OUT. An empty condition DELETES the row (the model says so), and
	// with the switch cleared the cell is a closed list — so without a blank in it there was no way
	// to clear a condition at all: the text could not be selected and erased, and the list had
	// nothing that meant "none". Deleting from the toolbar still works; this is the same verb where
	// the hand already is.
	out.Add(wxEmptyString);
	for (const ibQueryConstructorField& field : ConditionFields()) {
		// A FIGURE (no source) by the name the result gives it, or — named by nobody — after the last name in its fold.
		wxString parameter = field.m_name;
		if (!field.m_source.IsEmpty())
			parameter.Replace(wxT("."), wxEmptyString);   // `Catalog1.Code` -> &Catalog1Code
		else
			parameter = field.m_presentation != field.m_name ? wxString(field.m_presentation) : LastNameIn(field.m_name);
		out.Add(field.m_name + wxT(" = &") + parameter);
	}
	return out;
}

// THE "..." — the expression editor over the query's fields, opened on what the cell holds. Same
// door as the links' condition and the virtual table's, so a condition is written one way here.
bool ibDialogQueryConstructor::EditConditionText(wxString& text)
{
	ibQueryAstExprPtr existing;
	wxString written = text;
	written.Trim(true).Trim(false);
	if (!written.IsEmpty()) {
		try { ibQueryParser parser; existing = parser.ParseExpression(written); }
		catch (const ibCoreException&) { existing = nullptr; }
	}

	ibDialogQueryExpression dialog(this, _("Condition"), ConditionFields(), existing,
		m_metaData, !CanEdit());
	if (existing == nullptr && !written.IsEmpty())
		dialog.SetText(written);
	if (dialog.ShowModal() != wxID_OK)
		return false;

	text = dialog.GetText();
	return true;
}

// ADD A LINK BY HAND — the verb this tab did not have. A link used to exist only as a side effect
// of adding a table, so two things were unreachable: joining a table already in the query, and
// writing a SECOND condition between the same pair (which the engine now accepts — an ON is split
// by AND, the first comparison being the key).
//
// The new row joins the last table in the query and starts with NO condition, which in this
// language means "join by the reference between them" — a definition, not a hole. Filling it in is
// the row's own business, and the cell now has both the list and the "..." to do it with.
void ibDialogQueryConstructor::OnAddLink(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// ⚠⚠ THIS VERB ADDS A LINK. IT DOES NOT ADD A TABLE.
	//
	// It used to append a join — and a join IS a table in this AST, so "add link" quietly duplicated
	// the last source under a fresh alias. That is what put a second copy of a table in the query
	// nobody asked for, and it is also what crashed: two bindings over one virtual-table descriptor,
	// whose companion the second resolve destroyed under the first (fixed in queryableFactory.h, but
	// the duplicate had no business existing either).
	//
	// A link is written ON a table the query already reads. So: find one that carries none, and open
	// a row on it. The tables themselves are the Tables tab's business, start to finish.
	if (m_linkModel == nullptr)
		return;

	const size_t target = m_linkModel->FirstUnlinked();
	if (target == static_cast<size_t>(-1)) {
		ibMessageBox(select->m_joins.empty()
			? _("Add a second table first: a link is written between two tables the query reads.")
			: _("Every table of this query already carries a link."),
			GetTitle(), wxOK | wxICON_INFORMATION, this);
		return;
	}

	m_linkModel->BeginLink(target);
	FillAll();
}

// THE TABLES A LINK ROW MAY NAME — the sources the query actually reads, and nothing else. Minus
// the one standing on the other side of the same row: a table linked to itself is not a link.
//
// ⚠ THIS IS THE SHALLOW HALF of the question. Whether two particular tables CAN be joined — a
// virtual table with no explicit condition, a shape the multi-source path does not carry — is the
// ENGINE's knowledge, not the grid's, and today it is only told at execution time ("this
// multi-source shape is a follow-up"). Offering a pair the engine will refuse is exactly the kind
// of promise this window should not make; the honest fix is a door on the lowering that answers
// "can these two be joined", asked here. Until then the list stays truthful about what it knows.
// ⭐⭐ WHAT A TOTALS FIGURE CAN BE COMPUTED OVER — read off the LEVELS of this very query, so the
// window offers exactly what the engine will accept and nothing else. Add a grouping below, and it
// appears here; remove one, and it stops being offered.
//
// A level on a SEPARATOR is offered qualified — `Splitter1.Characteristic` — because two separators
// may carry levels of the same name and the bare one would then be ambiguous. Qualifying is the same
// role a table name plays before a column, and the window spells it so the person never has to.
//
// ⚠ THE EMPTY LINE COMES FIRST, and it is not a placeholder: an empty area IS the ordinary answer,
// the one every totals written before this meant — the figure folds by the ladder and means one
// thing on each heading.
namespace {

// ⭐⭐ PICKING THE AREA — AS A TREE, because a separator is a NODE and what hangs on it has to LOOK
// like it hangs on it (the same rule the totals grid follows since the SPLIT arc). A flat list can
// spell `Splitter1.Characteristic`, but it cannot SHOW that the level lives inside that separator,
// and a person choosing an area is choosing a place in the ladder.
//
// The first row is the empty one, and it is not a placeholder: no area IS the ordinary answer — the
// figure folds by the ladder and means one thing on each heading.
// What a row of that tree IS: the name the area answers to. A separator row carries none — see Take.
class ibScopeTreeItem : public wxTreeItemData
{
public:
	explicit ibScopeTreeItem(wxString name) : m_name(std::move(name)) {}
	wxString m_name;
};

// ONE ROW OF THAT TREE, as the constructor hands it over: what it is CALLED on screen, the name the
// query writes, its picture, and whether it is a separator (a node that cannot itself be picked).
struct ibScopeRow {
	wxString caption;
	wxString name;      // empty on a separator — see ibDialogPickTotalsScope::Take
	wxIcon   icon;
	bool     node = false;
	std::vector<ibScopeRow> children;
};

class ibDialogPickTotalsScope : public ibDialog
{
public:
	ibDialogPickTotalsScope(wxWindow* parent, const std::vector<ibScopeRow>& rows, const wxString& current)
		: ibDialog(parent, wxID_ANY, _("Computed over"), wxDefaultPosition, wxSize(360, 420),
		           wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
	{
		// Several areas ticked, or none — nothing ticked is the way back to the ladder (PickTotalsScope).
		m_tree = new ibCheckTree(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		                        wxTR_HAS_BUTTONS | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxCR_MULTIPLE_CHECK | wxCR_EMPTY_CHECK);
		// ⭐ THE SAME PICTURES AS EVERY OTHER LIST IN THIS WINDOW. A field is drawn by its own icon
		// (IconOfExpr over the level's head), a separator by the grouping picture — so the tree reads
		// as the grids beside it and not as a dialog from somewhere else. One image list, the
		// engine's (ibValue::GetIconGroup), because a second copy is how two windows come to disagree
		// about what a reference looks like.
		// ⭐ TICKED, NOT SELECTED. What is said here is "these are the groupings the figure is computed
		// over" — a statement about SEVERAL rows at once, and a tick says that where a highlight
		// cannot: a selection is where the caret happens to be, a tick is a decision.
		//
		// ⚠ THE TICKS ARE THE CONTROL'S OWN — this is ibCheckTree, the very tree "Select data type"
		// uses (Max, 2026-08-27: "take that control as the picker"). Two windows asking the same KIND
		// of question — tick what applies, in a tree — must not look like two different programs, and
		// sharing the control is the only way they cannot drift apart.
		m_images = new wxImageList(16, 16);
		m_tree->AssignImageList(m_images);

		const wxTreeItemId root = m_tree->AddRoot(wxT("/"));
		for (const ibScopeRow& row : rows)
			Add(root, row, current);
		m_tree->ExpandAll();

		wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);
		sizer->Add(m_tree, 1, wxEXPAND | wxALL, FromDIP(6));
		sizer->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, FromDIP(6));
		SetSizer(sizer);

		// A double-click ticks the row — the gesture nearest the mouse does the thing the dialog is for.
		m_tree->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& e) {
			const wxTreeItemId item = e.GetItem();
			if (item.IsOk() && dynamic_cast<ibScopeTreeItem*>(m_tree->GetItemData(item)) != nullptr)
				m_tree->Check(item, !IsTicked(item));
		});
	}

	// ⚠ A SEPARATOR ITSELF IS NOT AN AREA. It does not narrow the rows — it groups the same ones
	// another way — so "the total over a branch" is the total of the node it hangs from. Its row
	// carries no data and therefore cannot be ticked into an answer.
	wxString Ticked() const
	{
		wxString out;
		Collect(m_tree->GetRootItem(), out);
		return out;
	}

private:
	void Collect(const wxTreeItemId& parent, wxString& out) const
	{
		wxTreeItemIdValue cookie;
		for (wxTreeItemId item = m_tree->GetFirstChild(parent, cookie); item.IsOk();
		     item = m_tree->GetNextChild(parent, cookie)) {
			const auto* data = dynamic_cast<ibScopeTreeItem*>(m_tree->GetItemData(item));
			if (data != nullptr && !data->m_name.IsEmpty() && IsTicked(item)) {
				if (!out.IsEmpty()) out += wxT(", ");
				out += data->m_name;
			}
			Collect(item, out);   // …and a separator's own levels, which is where most of them live
		}
	}

	// One row and everything under it. The picture comes from the constructor (IconOfExpr), so the
	// tree draws a field exactly as the grids beside it do.
	void Add(const wxTreeItemId& parent, const ibScopeRow& row, const wxString& current)
	{
		// ⭐ EVERY ROW GETS A PICTURE. The field's own where it resolves, the generic field icon where
		// it does not — a level whose path the model cannot resolve right now (a temp table not yet
		// built, a source being edited) is still a level, and a blank where its neighbours have icons
		// reads as "this one is broken" rather than as "its type is not known this second".
		const wxIcon icon = row.icon.IsOk() ? row.icon : ibValue::GetIconGroup();
		const int image = icon.IsOk() ? m_images->Add(icon) : -1;
		const wxTreeItemId item = m_tree->AppendItem(parent, row.caption, image, image);
		if (!row.node) {
			m_tree->SetItemData(item, new ibScopeTreeItem(row.name));
			// Already named in the cell? Then it comes back ticked — the dialog opens on what IS,
			// not on an empty sheet. A separator gets no state picture at all: it cannot be ticked.
			m_tree->MakeCheckable(item, !row.name.IsEmpty() && IsNamedIn(current, row.name));
		}
		for (const ibScopeRow& child : row.children)
			Add(item, child, current);
	}

	// The cell holds one name or several, comma-separated. Matched whole so `Item` does not tick
	// `ItemGroup` beside it.
	static bool IsNamedIn(const wxString& list, const wxString& name)
	{
		wxStringTokenizer parts(list, wxT(","));
		while (parts.HasMoreTokens()) {
			wxString one = parts.GetNextToken();
			one.Trim(true).Trim(false);
			if (one.IsSameAs(name, false))
				return true;
		}
		return false;
	}

	// State 1 = ticked. A row with no state picture (a separator) reads as not ticked, which is what
	// it is: it cannot be an area at all.
	bool IsTicked(const wxTreeItemId& item) const { return m_tree->GetItemState(item) == ibCheckTree::CHECKED; }

	ibCheckTree* m_tree   = nullptr;
	wxImageList* m_images = nullptr;   // owned by the tree (AssignImageList)
};

} // namespace

// The area, ticked in the tree above. True = the caller's text was replaced.
//
// ⭐ THE ROWS ARE BUILT HERE, where the query and its pictures are known, and handed over ready. The
// dialog then knows nothing about the AST — it shows rows and returns what was ticked, which is all
// a picker is.
// See the declaration: the ticked tree, shared by both windows that ask what a figure is computed
// over. Rows arrive ready — this knows nothing about queries or compositions, which is what lets one
// control serve two tiers.
bool ibPickGroupingScope(wxWindow* parent, const std::vector<wxString>& groupings,
                         const std::vector<wxString>& separators, wxString& inOut)
{
	std::vector<ibScopeRow> rows;
	const auto separatorOf = [&separators](const wxString& name) -> wxString {
		for (const wxString& node : separators)
			if (name.StartsWith(node + wxT(".")))
				return node;
		return wxString();
	};
	for (const wxString& name : groupings) {
		const wxString node = separatorOf(name);
		ibScopeRow row;
		row.name    = name;
		row.caption = node.IsEmpty() ? name : name.Mid(node.length() + 1);
		if (node.IsEmpty()) { rows.push_back(std::move(row)); continue; }

		// …under its separator, which is a NODE: shown, expanded, and not tickable itself.
		ibScopeRow* parentRow = nullptr;
		for (ibScopeRow& had : rows)
			if (had.node && had.caption == node) { parentRow = &had; break; }
		if (parentRow == nullptr) {
			ibScopeRow made;
			made.caption = node;
			made.node    = true;
			parentRow = &rows.emplace_back(std::move(made));
		}
		parentRow->children.push_back(std::move(row));
	}

	ibDialogPickTotalsScope dialog(parent, rows, inOut);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	inOut = dialog.Ticked();   // nothing ticked is the way back to "by the ladder"
	return true;
}

bool ibDialogQueryConstructor::PickTotalsScope(wxString& text)
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return false;

	// The name a level answers to — its alias, else the field's own name. The same rule the lowering
	// resolves `OVER <name>` by, so what is ticked here is what the engine will accept.
	const auto nameOf = [](const ibQueryTotalDim& level) -> wxString {
		if (!level.m_alias.IsEmpty())
			return level.m_alias;
		const ibQueryTotalField* head = level.Head();
		return head != nullptr && head->m_expr != nullptr && !head->m_expr->m_path.empty()
			? head->m_expr->m_path.back() : ibString();
	};

	std::vector<ibScopeRow> rows(1);
	rows.front().caption = rows.front().name = ibQueryKeywordText(ibQueryKeyword::Overall);   // the whole result
	for (const ibQueryTotalDim& level : select->m_totalsBy) {          // the common ladder
		const wxString name = nameOf(level);
		if (name.IsEmpty())
			continue;
		ibScopeRow row;
		row.caption = name;
		row.name    = name;
		row.icon    = level.Head() != nullptr ? IconOfExpr(level.Head()->m_expr) : wxNullIcon;
		rows.push_back(std::move(row));
	}
	for (const ibQueryTotalSplit& node : select->m_totalsSplits) {     // …and each separator, as a node
		ibScopeRow parent;
		parent.caption = node.m_name.IsEmpty() ? ibString(_("<separator>")) : node.m_name;
		parent.node    = true;                                        // a separator is not an area
		for (const ibQueryTotalDim& level : node.m_levels) {
			const wxString name = nameOf(level);
			if (name.IsEmpty())
				continue;
			ibScopeRow row;
			row.caption = name;
			// Qualified by the separator, so two of them may carry a level of the same name and the
			// query still says which is meant. The window spells it; the person never has to.
			row.name    = node.m_name.IsEmpty() ? ibString(name) : node.m_name + wxT(".") + name;
			row.icon    = level.Head() != nullptr ? IconOfExpr(level.Head()->m_expr) : wxNullIcon;
			parent.children.push_back(std::move(row));
		}
		rows.push_back(std::move(parent));
	}

	ibDialogPickTotalsScope dialog(this, rows, text);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	// Nothing ticked is a legitimate answer and the way back: the area returns to the ladder.
	text = dialog.Ticked();
	return true;
}

wxArrayString ibDialogQueryConstructor::TotalsScopeChoices() const
{
	wxArrayString out;
	out.Add(wxEmptyString);   // the ladder — the ordinary case, and the way back to it
	out.Add(ibQueryKeywordText(ibQueryKeyword::Overall));   // …the whole result

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return out;

	// The name a level answers to: its alias when it was given one, else the field's own name — the
	// same rule the lowering resolves `OVER <name>` by, so the two cannot disagree.
	const auto nameOf = [](const ibQueryTotalDim& level) -> wxString {
		if (!level.m_alias.IsEmpty())
			return level.m_alias;
		const ibQueryTotalField* head = level.Head();
		return head != nullptr && head->m_expr != nullptr && !head->m_expr->m_path.empty()
			? head->m_expr->m_path.back() : ibString();
	};

	for (const ibQueryTotalDim& level : select->m_totalsBy) {          // the common ladder
		const wxString name = nameOf(level);
		if (!name.IsEmpty() && out.Index(name) == wxNOT_FOUND)
			out.Add(name);
	}
	for (const ibQueryTotalSplit& node : select->m_totalsSplits) {     // …and each separator's own
		for (const ibQueryTotalDim& level : node.m_levels) {
			const wxString name = nameOf(level);
			if (name.IsEmpty())
				continue;
			out.Add(node.m_name.IsEmpty() ? ibString(name) : node.m_name + wxT(".") + name);
		}
	}
	return out;
}

wxArrayString ibDialogQueryConstructor::LinkTableChoices(bool leftSide) const
{
	wxArrayString out;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr || m_links == nullptr || m_linkModel == nullptr)
		return out;

	// THE ROW IS A LINK; the table it is written on is its join. (A row is no longer a join index —
	// the grid lists links, not tables.)
	const size_t join = m_linkModel->JoinIndexOf(m_linkModel->GetRow(m_links->GetSelection()));
	const wxString other = join < select->m_joins.size()
		? (leftSide ? ibQuerySourceName(select->m_joins[join].m_source)
		            : ibQuerySourceName(select->m_from))
		: ibString();

	for (const ibQuerySource* source : CurrentSources()) {
		if (source == nullptr)
			continue;
		const wxString name = ibQuerySourceName(*source);
		if (name.IsEmpty() || name.IsSameAs(other, false))
			continue;
		out.Add(name);
	}
	return out;
}

// ---------------------------------------------------------------------------------------------
// THE PACKAGE'S LINKS between its NAMED selections — which names may be picked, and what the "…"
// behind a condition opens. The rows themselves live on ibQuerySelectionLinkModel, over the package.
// ---------------------------------------------------------------------------------------------

std::vector<wxString> ibDialogQueryConstructor::NamedResults() const
{
	std::vector<wxString> out;
	// EVERY NAME THE PACKAGE DECLARES, in order. A package link relates two of them and is not itself
	// a statement, so there is no "before" to stop at: a link may relate any two selections the
	// package names, whichever order they were written in.
	for (size_t i = 0; i < m_package.m_statements.size(); ++i) {
		const ibQueryAstStatement& statement = m_package.m_statements[i];
		if (statement.m_select && !statement.m_select->m_ontoName.IsEmpty())
			out.push_back(statement.m_select->m_ontoName);
	}
	return out;
}

wxArrayString ibDialogQueryConstructor::NamedResultChoices(bool leftSide) const
{
	wxArrayString out;
	if (m_selectionLinks == nullptr || m_selectionLinkModel == nullptr)
		return out;

	// WHAT STANDS ON THE OTHER SIDE OF THIS ROW — kept off the list: a selection linked to itself is
	// not a link. Read off the LINK, which is where both sides live now.
	wxString other;
	if (const ibQueryPackageLink* link =
			m_selectionLinkModel->LinkAt(m_selectionLinkModel->GetRow(m_selectionLinks->GetSelection())))
		other = leftSide ? link->m_right : link->m_left;

	for (const wxString& name : NamedResults())
		if (!name.IsSameAs(other, false))
			out.Add(name);
	return out;
}

// ⭐ "ADD LINK" ADDS A ROW, AND NOTHING ELSE. No statement gains a source, no statement is created,
// nothing is materialised — the two cells of the row are what say which selections are related
// (Max, 2026-08-21). A package with fewer than two names has nothing to relate, and says so.
void ibDialogQueryConstructor::OnSelectionLinkAdd(wxCommandEvent&)
{
	if (!CanEdit() || m_selectionLinkModel == nullptr)
		return;

	if (NamedResults().size() < 2) {
		ibMessageBox(_("Name two of the package's selections with ONTO first: a link relates two of them."),
			GetTitle(), wxOK | wxICON_INFORMATION, this);
		return;
	}

	m_selectionLinkModel->AddLink();
	FillAll();
}

void ibDialogQueryConstructor::OnSelectionLinkRemove(wxCommandEvent&)
{
	if (!CanEdit() || m_selectionLinks == nullptr || m_selectionLinkModel == nullptr)
		return;

	// THE LINK GOES AND NOTHING ELSE MOVES — the selections it related are statements of the package
	// and stay exactly where they are.
	m_selectionLinkModel->RemoveLink(m_selectionLinkModel->GetRow(m_selectionLinks->GetSelection()));
	FillAll();
}

// ⭐ THE READY CONDITIONS FOR A PACKAGE LINK — every pair of fields the two SELECTIONS offer.
//
// The same rule the Links tab follows for two tables, asked of two named results instead: their
// fields are the projections of the statements that made them (GetFields resolves a bare name that
// way), crossed, and kept when the two TYPES can meet. Left empty, this cell offered only what the
// author had already typed — a drop-down that pulls nothing in (Max, 2026-08-21).
wxArrayString ibDialogQueryConstructor::SelectionLinkConditionChoices() const
{
	wxArrayString out;
	if (m_selectionLinks == nullptr || m_selectionLinkModel == nullptr)
		return out;

	const ibQueryPackageLink* link =
		m_selectionLinkModel->LinkAt(m_selectionLinkModel->GetRow(m_selectionLinks->GetSelection()));
	if (link == nullptr || link->m_left.IsEmpty() || link->m_right.IsEmpty())
		return out;   // nothing is related yet — there are no pairs to offer

	// NOT SET is a real answer here too: it clears the condition and leaves the row.
	out.Add(wxEmptyString);

	auto fieldsOf = [this](const wxString& name) {
		ibQuerySource source;
		source.m_name.push_back(name);
		source.m_alias = name;
		// Resolved as of the WHOLE package: a link relates two selections, whichever order their
		// statements were written in.
		return m_model.GetFields(source, m_package, m_package.m_statements.size());
	};
	const std::vector<ibQueryConstructorField> leftFields  = fieldsOf(link->m_left);
	const std::vector<ibQueryConstructorField> rightFields = fieldsOf(link->m_right);

	const auto typesMeet = [](const ibTypeDescription& a, const ibTypeDescription& b) {
		if (!a.IsOk() || !b.IsOk())
			return true;   // unknown on either side — do not pretend to know better than the engine
		for (unsigned int i = 0; i < a.GetClsidCount(); ++i)
			if (b.ContainType(a.GetByIdx(i)))
				return true;
		return false;
	};

	// SAME-NAMED PAIRS FIRST — they are right more often than not, and a list is read from the top.
	wxArrayString rest;
	for (const ibQueryConstructorField& l : leftFields)
		for (const ibQueryConstructorField& r : rightFields) {
			if (!typesMeet(l.m_type, r.m_type))
				continue;
			const wxString pair = link->m_left + wxT(".") + l.m_name
			                    + wxT(" = ") + link->m_right + wxT(".") + r.m_name;
			if (l.m_name.IsSameAs(r.m_name, false)) out.Add(pair);
			else                                    rest.Add(pair);
		}
	WX_APPEND_ARRAY(out, rest);
	return out;
}

// THE "…" BEHIND A PACKAGE LINK'S CONDITION — the shared expression editor, opened over the fields
// of the two selections this row names. Their fields are what such a condition may mention, and
// they come from the statements that produced the names (GetFields resolves a bare name that way).
bool ibDialogQueryConstructor::EditSelectionLinkCondition(wxString& text)
{
	std::vector<ibQueryConstructorField> fields;
	if (m_selectionLinks != nullptr && m_selectionLinkModel != nullptr) {
		if (const ibQueryPackageLink* link =
				m_selectionLinkModel->LinkAt(m_selectionLinkModel->GetRow(m_selectionLinks->GetSelection()))) {
			auto add = [&](const wxString& name) {
				if (name.IsEmpty())
					return;
				ibQuerySource source;
				source.m_name.push_back(name);
				source.m_alias = name;   // the condition names a selection by its own name
				const std::vector<ibQueryConstructorField> its =
					m_model.GetQualifiedFields(source, m_package, m_package.m_statements.size());
				fields.insert(fields.end(), its.begin(), its.end());
			};
			add(link->m_left);
			add(link->m_right);
		}
	}

	ibQueryAstExprPtr existing;
	wxString written = text;
	written.Trim(true).Trim(false);
	if (!written.IsEmpty()) {
		try { ibQueryParser parser; existing = parser.ParseExpression(written); }
		catch (const ibCoreException&) { existing = nullptr; }
	}

	ibDialogQueryExpression dialog(this, _("Link condition"), fields, existing, m_metaData, !CanEdit());
	if (existing == nullptr && !written.IsEmpty())
		dialog.SetText(written);
	if (dialog.ShowModal() != wxID_OK)
		return false;

	text = dialog.GetText();
	return true;
}

// THE READY LINKS for the selected join — the shapes worth one click. Left empty on purpose when
// nothing obvious offers itself: a list of guesses is worse than none, and the "..." is right there.
wxArrayString ibDialogQueryConstructor::LinkConditionChoices() const
{
	wxArrayString out;
	// THE LINKS TAB'S OWN GRID — the package's links are edited on their own model and offer no ready
	// pairs at all (their two sides are RESULTS, whose fields belong to statements the row does not
	// read), so this helper is once again about one statement's joins and nothing else.
	ibDataViewCtrl* grid = m_links;
	ibQueryLinkModel* model = m_linkModel.get();
	const ibQuerySelectPtr select = Current();
	const size_t against = m_statement;
	if (select == nullptr || grid == nullptr || model == nullptr)
		return out;

	// The row is asked the way every other verb over this grid asks it — through the model, which is
	// what turns a selected ITEM into an index.
	const size_t row = model->JoinIndexOf(model->GetRow(grid->GetSelection()));
	if (row >= select->m_joins.size())
		return out;

	// NOT SET is the first entry, and it is a real answer — a table can sit in a query with no link
	// on it at all. Picking it clears the condition; it does not remove the table.
	out.Add(wxEmptyString);

	const wxString left  = ibQuerySourceName(select->m_from);
	const wxString right = ibQuerySourceName(select->m_joins[row].m_source);
	if (left.IsEmpty() || right.IsEmpty())
		return out;

	const std::vector<ibQueryConstructorField> leftFields =
		m_model.GetFields(select->m_from, m_package, against);
	const std::vector<ibQueryConstructorField> rightFields =
		m_model.GetFields(select->m_joins[row].m_source, m_package, against);

	// ⭐ EVERY PAIR THAT CAN STAND ON EITHER SIDE OF `=`, AND THE ENGINE DECIDES WHICH THOSE ARE.
	//
	// The list used to hold only pairs with the SAME NAME, which is a guess dressed as a rule: the
	// link people actually write is `Catalog1.Reference = Register.Dimension1`, and no same-name test
	// will ever offer it. So the fields are crossed and the pair is kept when their TYPE DESCRIPTIONS
	// meet — the engine's own answer to "can these two be compared", asked of the type each field
	// carries. A field whose type is unknown is not filtered out: not knowing is not the same as no.
	//
	// SAME-NAMED PAIRS COME FIRST because they are right more often than not, and a drop-down is read
	// from the top.
	const auto typesMeet = [](const ibTypeDescription& a, const ibTypeDescription& b) {
		if (!a.IsOk() || !b.IsOk())
			return true;   // unknown on either side — do not pretend to know better than the engine
		for (unsigned int i = 0; i < a.GetClsidCount(); ++i)
			if (b.ContainType(a.GetByIdx(i)))
				return true;
		return false;
	};

	wxArrayString rest;
	for (const ibQueryConstructorField& l : leftFields)
		for (const ibQueryConstructorField& r : rightFields) {
			if (!typesMeet(l.m_type, r.m_type))
				continue;
			const wxString pair = left + wxT(".") + l.m_name + wxT(" = ") + right + wxT(".") + r.m_name;
			if (l.m_name.IsSameAs(r.m_name, false))
				out.Add(pair);
			else
				rest.Add(pair);
		}
	WX_APPEND_ARRAY(out, rest);
	return out;
}

// THE "..." — the ordinary expression editor, over BOTH tables' fields, because a link is a sentence
// about two tables and writing one with only half the vocabulary is the reason people gave up on
// this cell and went to the text.
bool ibDialogQueryConstructor::EditLinkCondition(wxString& text)
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return false;

	ibQueryAstExprPtr existing;
	wxString written = text;
	written.Trim(true).Trim(false);
	if (!written.IsEmpty()) {
		try { ibQueryParser parser; existing = parser.ParseExpression(written); }
		catch (const ibCoreException&) { existing = nullptr; }
	}

	ibDialogQueryExpression dialog(this, _("Link condition"), AvailableFields(), existing,
		m_metaData, !CanEdit());
	if (existing == nullptr && !written.IsEmpty())
		dialog.SetText(written);
	if (dialog.ShowModal() != wxID_OK)
		return false;

	text = dialog.GetText();
	return true;
}

void ibDialogQueryConstructor::OnTableParameters(wxCommandEvent&)
{
	ibQuerySource* source = SelectedSource();
	if (source == nullptr)
		return;

	const std::vector<ibQuerySourceParameter> parameters = m_model.GetSourceParameters(*source);
	if (parameters.empty())
		return;   // an ordinary table takes none — the menu item is not offered for one

	ibDialogVirtualTableParameters dialog(this, parameters, source->m_args,
		[this, source](const wxString& slot) { return m_model.GetConditionFields(*source, slot); },
		m_metaData, !CanEdit());

	if (dialog.ShowModal() != wxID_OK)
		return;

	std::vector<ibQueryAstExprPtr> arguments;
	wxString error;
	if (!dialog.TakeArguments(arguments, error)) {
		ibMessageBox(error, _("Query"), wxOK | wxICON_ERROR, this);
		return;
	}

	source->m_args = std::move(arguments);

	// ⭐ AND THE FIELDS THAT NO LONGER EXIST GO WITH THE CHANGE. New arguments can NARROW a virtual
	// table (a turnover read whole has no period column, and no recorder), and the fields written
	// against the old shape would otherwise stay in the query naming columns their own source does
	// not have. Following through on the author's own act — not tidying up after them.
	if (const ibQuerySelectPtr select = Current()) {
		std::set<wxString> available;
		for (const ibQueryConstructorField& field : m_model.GetFields(*source, m_package, m_statement))
			available.insert(field.m_name);
		queryctor::ibQueryDropMissingFields(*select, ibQuerySourceName(*source), available);
	}

	FillAll();   // the text rebuilds itself — the renderer has always written the argument list
}

void ibDialogQueryConstructor::OnTableContextMenu(wxTreeEvent& event)
{
	if (!CanEdit())
		return;

	const wxTreeItemId item = event.GetItem();
	if (item.IsOk())
		m_tables->SelectItem(item);

	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(item));
	const bool isTable = node != nullptr && node->m_sourceIndex >= 0 && node->m_field.IsEmpty();

	// A virtual table declares its parameters and an ordinary one none — the item stands on every table, as
	// the others do, and is live where there is something to set.
	const ibQuerySource* source = isTable ? SelectedSource() : nullptr;
	const bool hasParameters = source != nullptr && !m_model.GetSourceParameters(*source).empty();
	// Only a table read from the catalogue can be put in another one's place: a nested table is a query.
	const bool replaceable = source != nullptr && !source->m_subquery;

	enum { kAdd = wxID_HIGHEST + 1, kRemove, kRename, kReplace, kParameters };
	ibMenu menu;
	// EACH WITH ITS PICTURE, the one its verb wears on the toolbars.
	auto verb = [this, &menu](int id, const wxString& label, const wxString& art, const wxString& client, bool enabled) {
		wxMenuItem* entry = menu.Append(id, label);   // the menu makes its own item (ibMenuItem)
		entry->SetBitmap(wxArtProvider::GetBitmapBundle(art, client, wxSize(16, 16)));   // normal DPI, no FromDIP
		entry->Enable(enabled);
	};
	verb(kAdd,        _("Add"),                             wxART_ADD,      wxART_FRONTEND, true);
	verb(kRemove,     _("Delete") + wxT("\tAlt+Shift+Del"), wxART_DELETE,   wxART_FRONTEND, isTable);
	menu.AppendSeparator();
	verb(kRename,     _("Rename table..."),                 wxART_EDIT,     wxART_FRONTEND, isTable);
	verb(kReplace,    _("Replace table..."),                wxART_REPLACE_TABLE, wxART_FRONTEND, replaceable);
	verb(kParameters, _("Virtual table parameters..."),     wxART_PROPERTY, wxART_SERVICE,  hasParameters);

	menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
		wxCommandEvent unused;
		switch (e.GetId()) {
		case kAdd:        OnAddPickedTable(unused);  break;
		case kRemove:     OnRemoveTable(unused);     break;
		case kRename:     OnRenameTable(unused);     break;
		case kReplace:    OnReplaceTable(unused);    break;
		case kParameters: OnTableParameters(unused); break;
		default: break;
		}
	});
	m_tables->PopupMenu(&menu);   // on the tree: an ib menu shows over an ib window, the dialog is native
}

// THE RENAME WINDOW — the table's name in a box, OK or Cancel. What happens to the name is RenameTable's.
void ibDialogQueryConstructor::OnRenameTable(wxCommandEvent&)
{
	ibQuerySource* source = CanEdit() ? SelectedSource() : nullptr;
	if (source == nullptr)
		return;
	ibTextEntryDialog dialog(this, _("Name:"), _("Change table name"), ibQuerySourceName(*source));
	if (dialog.ShowModal() != wxID_OK)
		return;
	RenameTable(*source, dialog.GetValue());
	FillAll();
}

void ibDialogQueryConstructor::RenameTable(ibQuerySource& source, wxString alias)
{
	alias.Trim(true).Trim(false);

	// TYPED BACK TO THE TABLE'S OWN NAME MEANS "no alias". The label shows `Catalog.Products (p)`
	// when there is one, so a person clearing it types the plain name — and an alias equal to the
	// table's own last segment is what having none already renders as.
	const wxString ownName = !source.m_name.empty() ? source.m_name.back() : ibString();
	if (alias.IsSameAs(ownName, false))
		alias.clear();   // typed back to the table's own name = no alias

	// THE LANGUAGE DECIDES WHAT A NAME CAN BE. A rename with a space in it used to go straight into
	// the text and come back as a lexical error the author had no way to connect to what they typed.
	if (!alias.IsEmpty() && !AcceptName(alias, _("table name")))
		return;

	// A NAME ALREADY TAKEN IS NUMBERED, the way a duplicate output column is — not refused. The
	// author asked for a name; giving them `Products1` keeps the query valid and says what happened,
	// while a refusal leaves them holding a rename that did nothing.
	const ibQuerySelectPtr select = Current();
	if (!alias.IsEmpty() && select != nullptr)
		alias = ibQueryUniqueSourceAlias(*select, alias, &source);

	// EVERY PATH WRITTEN AGAINST THIS TABLE FOLLOWS IT. The name is taken BEFORE the change and the
	// new one after, because "the name of a source" is the alias when there is one and the table's
	// own last segment when there is not — clearing an alias is a rename too, in the other
	// direction, and the references have to come back with it.
	const wxString oldName = ibQuerySourceName(source);
	source.m_alias = alias;
	if (select != nullptr)
		ibQueryRenameSourceReferences(*select, oldName, ibQuerySourceName(source));
}

// THE CATALOGUE, AS THE LEFT PANE SHOWS IT — the same tree, kinds and pictures (FillCatalogue), stopping at
// the table. A table row chosen (OK, a double-click) is the answer; a kind is a heading, not a table.
bool ibDialogQueryConstructor::PickTable(const wxString& title, std::vector<ibString>& path)
{
	ibDialog dialog(this, wxID_ANY, title, wxDefaultPosition, FromDIP(wxSize(360, 480)),
		wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
	wxBoxSizer* sizer = new wxBoxSizer(wxVERTICAL);
	ibTreeCtrl* tree = new ibTreeCtrl(&dialog, wxID_ANY, wxDefaultPosition, wxDefaultSize,
		wxTR_HAS_BUTTONS | wxTR_SINGLE | wxTR_HIDE_ROOT | wxTR_LINES_AT_ROOT | wxTR_NO_LINES | wxTR_TWIST_BUTTONS);
	FillCatalogue(tree, /*withFields*/ false);
	sizer->Add(tree, 1, wxEXPAND | wxALL, FromDIP(6));
	ibStdDialogButtonSizer* buttons = dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL);
	sizer->Add(buttons, 0, wxALIGN_RIGHT | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(6));
	dialog.SetSizer(sizer);

	auto tableAt = [tree](const wxTreeItemId& item) -> const ibQueryTreeNode* {
		const ibQueryTreeNode* node = item.IsOk() ? dynamic_cast<ibQueryTreeNode*>(tree->GetItemData(item)) : nullptr;
		return node != nullptr && !node->m_path.empty() && node->m_field.IsEmpty() ? node : nullptr;
	};
	wxWindow* ok = dialog.FindWindow(wxID_OK);
	if (ok != nullptr)
		ok->Enable(false);
	tree->Bind(wxEVT_TREE_SEL_CHANGED, [ok, tableAt](wxTreeEvent& event) {
		if (ok != nullptr)
			ok->Enable(tableAt(event.GetItem()) != nullptr);
	});
	tree->Bind(wxEVT_TREE_ITEM_ACTIVATED, [&dialog, tableAt](wxTreeEvent& event) {
		if (tableAt(event.GetItem()) != nullptr)
			dialog.EndModal(wxID_OK);
		else
			event.Skip();   // a kind opens and closes, as it does in the pane
	});

	if (dialog.ShowModal() != wxID_OK)
		return false;
	const ibQueryTreeNode* chosen = tableAt(tree->GetSelection());
	if (chosen == nullptr)
		return false;
	path = chosen->m_path;
	return true;
}

void ibDialogQueryConstructor::OnAddPickedTable(wxCommandEvent&)
{
	if (!CanEdit() || Current() == nullptr)
		return;
	std::vector<ibString> path;
	if (!PickTable(_("Add table"), path))
		return;
	AddTableSources({ path });
	FillAll();
}

// ANOTHER TABLE IN ITS PLACE — under the name the query already calls it by, so every field written against
// it stays written; what the new table does not have goes, as it goes when a virtual table narrows.
void ibDialogQueryConstructor::OnReplaceTable(wxCommandEvent&)
{
	ibQuerySource* source = CanEdit() ? SelectedSource() : nullptr;
	if (source == nullptr || source->m_subquery)
		return;
	std::vector<ibString> path;
	if (!PickTable(_("Replace table"), path) || path == source->m_name)
		return;

	const wxString name = ibQuerySourceName(*source);
	source->m_name = path;
	source->m_args.clear();       // the arguments were the old table's
	source->m_parameter = false;  // a table chosen from the catalogue is not handed in
	source->m_alias = name;       // the name stays what it was, whatever the new table is called

	if (const ibQuerySelectPtr select = Current()) {
		std::set<wxString> available;
		for (const ibQueryConstructorField& field : m_model.GetFields(*source, m_package, m_statement))
			available.insert(field.m_name);
		ibQueryDropMissingFields(*select, name, available);
	}
	FillAll();
}

// A TABLE WITH NO ROWS YET — one handed in (`&Goods`), or a temporary table no statement before this one makes,
// which the temporary tables manager brings. Such a table's fields are said by the query reading it, so it is
// the one the description window opens on.
bool ibDialogQueryConstructor::IsDescribedTable(const ibQuerySource& source) const
{
	if (source.m_subquery || source.m_name.size() != 1)
		return false;
	if (source.m_parameter)
		return true;
	for (const ibQueryConstructorSource& temp : ibQueryConstructorModel::GetTempSources(m_package, m_statement))
		if (!temp.m_path.empty() && temp.m_path.front().IsSameAs(source.m_name.front(), false))
			return false;   // made earlier in the package: its fields are that statement's
	return true;
}

// ⭐ A TABLE OF THIS QUERY, DESCRIBED (queryTempTableDialog.h) — standing on one, the window edits it; elsewhere it
// adds one: the FROM when the query reads nothing yet, else one more table beside the others. It never adds a
// statement: the package's statements are the author's to add, and one made behind their back read as a union
// and as their query renamed (Max, 2026-09-28).
void ibDialogQueryConstructor::OnDescribeTempTable(wxCommandEvent&)
{
	const ibQuerySelectPtr select = CanEdit() ? Current() : nullptr;
	if (select == nullptr)
		return;

	// THE TABLE UNDER THE CURSOR — a field row included: standing on `Field1` of a described table means that
	// table, and reading it as "no table" opened an empty window over a new one (Max, 2026-09-28).
	const std::vector<ibQuerySource*> sources = CurrentSources();
	ibQuerySource* source = nullptr;
	if (m_tables != nullptr && m_tables->GetSelection().IsOk()) {
		const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(m_tables->GetSelection()));
		if (node != nullptr && node->m_sourceIndex >= 0 && static_cast<size_t>(node->m_sourceIndex) < sources.size())
			source = sources[static_cast<size_t>(node->m_sourceIndex)];
	}
	if (source != nullptr && !IsDescribedTable(*source))
		source = nullptr;   // a catalog or a nested query is not described here: a new table is added

	std::vector<ibDialogQueryTempTable::Field> fields;
	wxString name;
	if (source != nullptr) {
		name   = ibDialogQueryTempTable::NameOf(*source);
		fields = ibDialogQueryTempTable::Read(*select, *source, m_model);
	}
	else {
		// A NAME NEITHER THE PACKAGE NOR THIS QUERY USES — a proposal the check below would refuse is no proposal.
		auto taken = [this, &sources](const wxString& candidate) {
			for (const ibQueryAstStatement& statement : m_package.m_statements)
				if (statement.m_dropTemp.IsSameAs(candidate, false)
				    || (statement.m_select && statement.m_select->m_intoTemp.IsSameAs(candidate, false)))
					return true;
			return std::any_of(sources.begin(), sources.end(), [&candidate](const ibQuerySource* s) {
				return s != nullptr && ibQuerySourceName(*s).IsSameAs(candidate, false);
			});
		};
		for (unsigned int n = 1; name.IsEmpty() || taken(name); ++n)
			name = ibString::Format(_("TempTable%u"), n);
	}

	ibDialogQueryTempTable dialog(this, name, fields, m_model, m_metaData, !CanEdit());
	if (dialog.ShowModal() != wxID_OK)
		return;

	// ONE NAME, ONE TABLE of this query — a second table of the name makes every field of it ambiguous.
	const wxString chosen = dialog.GetTableName();
	const wxString table = chosen.StartsWith(wxT("&")) ? chosen.Mid(1) : chosen;
	for (const ibQuerySource* other : CurrentSources())
		if (other != source && other != nullptr && ibQuerySourceName(*other).IsSameAs(table, false)) {
			ibMessageBox(ibString::Format(_("This query already has a table called '%s'."), table),
				_("Temporary table"), wxOK | wxICON_WARNING, this);
			return;
		}

	if (source == nullptr) {
		if (select->m_from.m_name.empty() && !select->m_from.m_subquery)
			source = &select->m_from;
		else {
			ibQueryAstJoin join;
			join.m_kind = ibQueryJoinKindAst::Inner;   // no link yet — see the note in AddTableSources
			source = &select->m_joins.emplace_back(join).m_source;
		}
	}
	ibDialogQueryTempTable::Write(*select, *source, m_model, chosen, dialog.GetFields());
	FillAll();
}

// ONLY A TABLE ROW HAS AN ALIAS. A field's name is the metadata's; renaming it here would promise
// something the query cannot do.
void ibDialogQueryConstructor::OnTableAliasEditBegin(wxTreeEvent& event)
{
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(event.GetItem()));
	if (!CanEdit() || node == nullptr || node->m_sourceIndex < 0 || !node->m_field.IsEmpty())
		event.Veto();
}

void ibDialogQueryConstructor::OnTableAliasEditEnd(wxTreeEvent& event)
{
	if (event.IsEditCancelled())
		return;

	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(event.GetItem()));
	const std::vector<ibQuerySource*> sources = CurrentSources();
	if (node == nullptr || node->m_sourceIndex < 0
	    || static_cast<size_t>(node->m_sourceIndex) >= sources.size()) {
		event.Veto();
		return;
	}

	RenameTable(*sources[static_cast<size_t>(node->m_sourceIndex)], event.GetLabel());
	// The label is rebuilt from the AST by the refill — letting the tree keep the typed text would
	// leave `p` where `Catalog.Products (p)` belongs.
	event.Veto();
	FillAll();
}

void ibDialogQueryConstructor::OnAddTable(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	const wxTreeItemId item = m_sourceTree->GetSelection();
	if (!item.IsOk())
		return;

	// THE THING YOU ACT ON DECIDES THE SCOPE. Standing on a table moves that table; standing on the
	// KIND above it moves every table under it.
	//
	// ⚠ AND A FIELD IS A FIELD. A field row carries the path of the table it came out of (it has to —
	// that is how a dragged field knows which table to read), and taking that path as "the thing
	// pointed at" made the move arrow ADD A SECOND COPY of a table already in the query, the moment
	// somebody selected a field and pressed it. Two copies of one table make every unqualified field
	// ambiguous at once, which is how one press emptied a whole field list. Standing on a field means
	// the field — the same answer the drag gives, because it is the same gesture.
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_sourceTree->GetItemData(item));
	if (node != nullptr && !node->m_field.IsEmpty()) {
		AddCatalogueFieldToSelect();
		return;
	}

	AddTableSources(node != nullptr && !node->m_path.empty() ? std::vector<std::vector<ibString>>{ node->m_path } : TablesUnder(item));
	FillAll();
}

// EVERY TABLE OF THE KIND STOOD ON — or of the kind the table, or its field, stood on is of. What the query reads already it goes on reading once.
void ibDialogQueryConstructor::AddAllTables()
{
	const ibQuerySelectPtr select = Current();
	if (!CanEdit() || select == nullptr)
		return;
	wxTreeItemId kind = m_sourceTree->GetSelection();
	while (kind.IsOk() && m_sourceTree->GetItemData(kind) != nullptr)   // a kind is a heading, and carries nothing
		kind = m_sourceTree->GetItemParent(kind);
	std::vector<std::vector<ibString>> paths = kind.IsOk() ? TablesUnder(kind) : std::vector<std::vector<ibString>>();
	if (paths.empty()) {
		ShowEngineError(_("Stand on a kind of tables, or on a table of it: all of that kind are added"));
		return;
	}
	const std::vector<ibQuerySource*> read = CurrentSources();
	std::erase_if(paths, [&read](const std::vector<ibString>& path) {
		return std::any_of(read.begin(), read.end(), [&path](const ibQuerySource* source) { return source->m_name == path; }); });
	AddTableSources(paths);
	FillAll();
}

// The tables right under a heading of the tree of what there is to read.
std::vector<std::vector<ibString>> ibDialogQueryConstructor::TablesUnder(const wxTreeItemId& heading) const
{
	std::vector<std::vector<ibString>> paths;
	wxTreeItemIdValue cookie;
	for (wxTreeItemId child = m_sourceTree->GetFirstChild(heading, cookie); child.IsOk();
	     child = m_sourceTree->GetNextChild(heading, cookie)) {
		const ibQueryTreeNode* leaf = dynamic_cast<ibQueryTreeNode*>(m_sourceTree->GetItemData(child));
		if (leaf != nullptr && !leaf->m_path.empty())
			paths.push_back(leaf->m_path);
	}
	return paths;
}

// THE ONE PLACE THAT KNOWS HOW A TABLE JOINS THE QUERY — and it is a plain function, not a command
// handler.
//
// ⚠ It used to be the handler, and a second verb reached it by synthesising a wxCommandEvent and
// calling OnAddTable. That worked exactly until OnAddTable grew a case that called BACK into the
// verb ("standing on a field means the field") — mutual recursion with no bottom, which arrives as a
// stack overflow rather than as anything readable. A handler reads the window and decides WHAT;
// this does it. Two verbs can share the second half; neither can call the other's first half.
void ibDialogQueryConstructor::AddTableSources(const std::vector<std::vector<ibString>>& paths)
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	for (const std::vector<ibString>& path : paths) {
		ibQuerySource source;
		source.m_name = path;
		// A TABLE IS NAMED AS IT IS ADDED: `FROM Catalog.Nomenclature AS Nomenclature`. The dotted
		// path says where it came from; the alias is what the rest of the query calls it, and every
		// qualified field is written against it. Generating it means the text reads the way it will
		// be read, and a second copy of the same table is numbered instead of clashing.
		// ⚠ A VIRTUAL TABLE CARRIES THE NAME OF WHAT IT IS A VIEW OF. The last segment alone gave
		// `Turnovers`, `SliceLast`, `Balance` — and with two registers in one query, two tables both
		// called `Turnovers`, so neither the reader nor the numbering could say WHOSE. The kind is
		// dropped (it is the catalogue's business, not the query's) and the object's own name is kept:
		// `AccumulationRegister1Turnovers`, `InformationRegister1SliceLast`.
		//
		// A plain table is untouched — `Catalog.Catalog1` is two segments and its name IS the last one.
		wxString name = path.empty() ? ibString() : path.back();
		if (path.size() >= 3)
			name = path[path.size() - 2] + path.back();
		source.m_alias = ibQueryUniqueSourceAlias(*select, name, nullptr);

		// The FIRST table is the FROM; every one after it is a join with NO CONDITION — because a table
		// just added has no link, and no link is a complete state: the tables are multiplied, and what
		// narrows them is a condition. A link is written on the Links tab, by hand, and nothing here
		// writes one on the author's behalf.
		if (select->m_from.m_name.empty() && !select->m_from.m_subquery) {
			select->m_from = source;
		}
		else {
			ibQueryAstJoin join;
			join.m_source = source;
			join.m_kind = ibQueryJoinKindAst::Inner;
			select->m_joins.push_back(join);
		}
	}
}

void ibDialogQueryConstructor::OnAddNestedTable(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// A nested table is a query of its own sitting where a table would — so it is authored in
	// THIS window, one level down. That is the whole re-entrancy requirement, and it is met by
	// opening the same class over the inner select.
	ibQuerySelectPtr inner = std::make_shared<ibQuerySelect>();
	inner->m_selectAll = true;
	// WHAT THIS OPENING LEAVES OUT TRAVELS DOWN, like the application beside it. A host that folds
	// elsewhere excludes Totals; a nested select opened from inside it is part of the SAME query, so
	// letting the tab back in there is the same leak by a longer road — and a TOTALS written in the
	// nested one survives into the text the host was told could not carry any.
	//
	// ⭐ AND A NESTED SELECT HAS NEITHER OF ITS OWN, whatever the host allowed (Max): totals are how a
	// RESULT is presented and a nested query is not a result; an order inside a derived table is not
	// promised by SQL and is not read by anything. Offering the two tabs there offers what cannot
	// work — and an ORDER BY written in one is what kept the whole read in memory, because the
	// subquery then refused to collapse into its parent (queryRewrite, rule 2).
	if (!ibShowQueryConstructorFor(this, inner, m_metaData, m_readOnly,
	                               m_exclude | ibQueryExclude_Totals | ibQueryExclude_Order))
		return;

	ibQuerySource source;
	source.m_subquery = inner;
	// A NESTED TABLE MUST BE NAMED, and it cannot borrow a name from anywhere: a real table is
	// called after its path, a nested one has no path at all. Without a name it renders as
	// `FROM (SELECT …)` with nothing to qualify its columns with, which breaks the moment a second
	// table joins it — and the field lists beside it had nothing to prefix either.
	//
	// ⚠ THE BASE STAYS ASCII AND UNTRANSLATED. This is not a label, it goes into the QUERY TEXT as
	// an identifier, and a localized one would be a name the lexer may not read.
	// ALWAYS NUMBERED, from 1 — `NestedQuery1`, `NestedQuery2`. A bare `NestedQuery` beside a
	// `NestedQuery1` reads as two different kinds of thing; numbering the first one costs nothing
	// and makes the series obvious the moment a second appears.
	for (unsigned int n = 1; ; ++n) {
		const wxString candidate = wxString::Format(wxT("NestedQuery%u"), n);
		if (ibQueryUniqueSourceAlias(*select, candidate, nullptr).IsSameAs(candidate, false)) {
			source.m_alias = candidate;
			break;
		}
	}

	if (select->m_from.m_name.empty() && !select->m_from.m_subquery) {
		select->m_from = source;
	}
	else {
		ibQueryAstJoin join;
		join.m_source = source;
		join.m_kind = ibQueryJoinKindAst::Inner;
		select->m_joins.push_back(join);   // no link yet — see the note in AddTablesToQuery
	}
	FillAll();
}

void ibDialogQueryConstructor::OnEditNestedTable(wxCommandEvent&)
{
	const wxTreeItemId item = m_tables->GetSelection();
	if (!item.IsOk())
		return;
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(item));
	if (node == nullptr || node->m_sourceIndex < 0)
		return;

	const std::vector<ibQuerySource*> sources = CurrentSources();
	if (static_cast<size_t>(node->m_sourceIndex) >= sources.size())
		return;
	ibQuerySource* source = sources[static_cast<size_t>(node->m_sourceIndex)];
	// A TABLE WITH NO ROWS YET is edited too — in its own window, its fields and their types.
	if (source != nullptr && IsDescribedTable(*source)) {
		wxCommandEvent unused;
		OnDescribeTempTable(unused);
		return;
	}
	if (source == nullptr || !source->m_subquery) {
		ibMessageBox(_("This table is not a nested one: only a nested table has a query to edit."),
			_("Edit nested table"), wxOK | wxICON_INFORMATION, this);
		return;
	}

	ibQuerySelectPtr inner = source->m_subquery;
	// A nested source carries no totals and no order of its own — see the note at the other opening.
	if (ibShowQueryConstructorFor(this, inner, m_metaData, m_readOnly,
	                              m_exclude | ibQueryExclude_Totals | ibQueryExclude_Order)) {
		source->m_subquery = inner;
		FillAll();
	}
}

void ibDialogQueryConstructor::OnRemoveTable(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	const wxTreeItemId item = m_tables->GetSelection();
	if (!item.IsOk())
		return;
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(item));
	if (node == nullptr || node->m_sourceIndex < 0)
		return;

	RemoveTable(*select, static_cast<size_t>(node->m_sourceIndex));
	FillAll();
}

void ibDialogQueryConstructor::RemoveAllTables()
{
	RemoveAll([this](ibQuerySelect& select) {
		for (size_t source = select.m_joins.size() + 1; source-- > 0; )
			RemoveTable(select, source);
	});
}

// `source` - 0 the FROM, 1 and on the joins, as CurrentSources numbers them.
void ibDialogQueryConstructor::RemoveTable(ibQuerySelect& select, size_t source)
{
	if (source > select.m_joins.size())
		return;
	// THE NAME IT WAS KNOWN BY, read BEFORE it is erased — everything written against this table is
	// written against that name.
	const wxString departing = ibQuerySourceName(source == 0 ? select.m_from : select.m_joins[source - 1].m_source);

	if (source == 0 && select.m_joins.empty())
		select.m_from = ibQuerySource();
	else {
		// Removing the FROM promotes the first join into its place — a query with joins but no
		// primary source is not a query, and silently keeping one would produce text nothing reads.
		const size_t join = source == 0 ? 0 : source - 1;
		if (source == 0)
			select.m_from = select.m_joins.front().m_source;
		select.m_joins.erase(select.m_joins.begin() + static_cast<std::ptrdiff_t>(join));
		if (m_linkModel != nullptr)
			m_linkModel->ForgetJoin(join);   // …and every mark after it moves up
	}

	// ⭐ AND EVERYTHING WRITTEN AGAINST IT GOES WITH IT — its fields, the conditions that named it,
	// the links that mentioned it.
	//
	// ⚠ THIS USED TO BE LEFT TO RESOLUTION, and the note here said so: a broken path is simply not
	// resolved, so it is neither shown nor written. That was true while a prune ran on every refill.
	// It does not run any more — what fails to resolve now STAYS and the engine speaks about it,
	// which is right for a renamed attribute and wrong for a table the author has just deleted. The
	// query was left naming a source that is not in it, and the verdict line complained about an
	// attribute whose table the author had removed on purpose.
	//
	// The two rules are different and both are wanted: REMOVAL cascades (it was asked for), and
	// anything that breaks for its own reasons is reported, not tidied away.
	ibQueryDropSourceReferences(select, departing);
}



// STRAIGHT FROM THE CATALOGUE TO THE SELECT LIST. Dragging a field out of the left-hand tree onto
// the Fields pane means "select this" — and if the query does not read that table yet, reading it
// is part of what was meant. Making the author drop the table first and the field second is the
// window asking them to do its bookkeeping; the two steps are one gesture.
//
// The same shape covers a DOT-WALKED field (`Reference.Description`): the node carries the whole
// path, the table it belongs to is the one at the top of that branch, and nothing else changes.
bool ibDialogQueryConstructor::AddCatalogueFieldToSelect()
{
	if (!CanEdit() || m_sourceTree == nullptr)
		return false;

	const ibQuerySelectPtr select = Current();
	const wxTreeItemId item = m_sourceTree->GetSelection();
	if (select == nullptr || !item.IsOk())
		return false;

	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_sourceTree->GetItemData(item));
	if (node == nullptr || node->m_path.empty())
		return false;   // a metaclass group ("Catalog") — there is no one table to read

	// WHAT YOU ACT ON DECIDES THE SCOPE — and only the TABLE row is a container. A field moves as a
	// field, reference or not: everything behind a reference is right there, unfolded, to be taken
	// one at a time, and taking five columns when one was pointed at is the window deciding on the
	// author's behalf.
	std::vector<wxString> fields;
	if (node->m_field.IsEmpty()) {
		ibQuerySource asSource;
		asSource.m_name = node->m_path;
		for (const ibQueryConstructorField& field : m_model.GetFields(asSource, m_package, m_statement))
			fields.push_back(field.m_name);
	}
	else {
		fields.push_back(node->m_field);
	}
	if (fields.empty())
		return false;

	// IS THE TABLE ALREADY IN? Compared by the path a query names it by, which is the only identity
	// a source has here — two entries for one table would make every field of it ambiguous.
	bool present = false;
	for (const ibQuerySource* source : CurrentSources())
		if (source != nullptr && source->m_name == node->m_path)
			present = true;

	if (!present)
		AddTableSources({ node->m_path });   // the one place that knows how a table joins the query

	// ⚠ ALWAYS QUALIFIED, and by the source's OWN NAME — the alias it was given when it joined the
	// query, not the last segment of its catalogue path. Two copies of one table are `Catalog1` and
	// `Catalog1_1`; the path's last segment is `Catalog1` for both, so writing that would name the
	// wrong one. (This site was the last of three still qualifying only when a second table was
	// already there — which is exactly the case that breaks: every field written while there was
	// one table becomes ambiguous the moment the second arrives.)
	wxString prefix;
	for (const ibQuerySource* source : CurrentSources()) {
		if (source == nullptr || source->m_name != node->m_path)
			continue;
		prefix = ibQuerySourceName(*source);
		break;
	}
	if (!prefix.IsEmpty())
		prefix += wxT(".");

	for (const wxString& field : fields) {
		const wxString path = prefix + field;

		ibQueryProjection projection;
		projection.m_expr = ibQueryColumnFromPath(path);

		select->m_selectAll = false;
		ibQueryEnsureUniqueName(*select, projection);
		select->m_projections.push_back(projection);
	}
	FillAll();
	return true;
}

void ibDialogQueryConstructor::OnAddField(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	const wxTreeItemId item = m_tables->GetSelection();
	if (!item.IsOk())
		return;
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(item));
	if (node == nullptr || node->m_sourceIndex < 0)
		return;

	// SAME RULE AS THE TABLES: what you stand on decides the scope. A field row moves that field;
	// a REFERENCE row moves everything behind it, as dot-walk paths; the TABLE row above them moves
	// every field it has.
	std::vector<wxString> fields;
	if (!node->m_field.IsEmpty()) {
		fields.push_back(node->m_field);   // a field moves as a field, reference or not
	}
	else {
		wxTreeItemIdValue cookie;
		for (wxTreeItemId child = m_tables->GetFirstChild(item, cookie); child.IsOk();
		     child = m_tables->GetNextChild(item, cookie)) {
			const ibQueryTreeNode* leaf = dynamic_cast<ibQueryTreeNode*>(m_tables->GetItemData(child));
			if (leaf != nullptr && !leaf->m_field.IsEmpty())
				fields.push_back(leaf->m_field);
		}
	}
	if (fields.empty())
		return;

	const std::vector<ibQuerySource*> sources = CurrentSources();
	wxString prefix;
	if (static_cast<size_t>(node->m_sourceIndex) < sources.size())   // ALWAYS qualified
		prefix = ibQuerySourceName(*sources[static_cast<size_t>(node->m_sourceIndex)]);

	for (const wxString& field : fields) {
		const wxString path = prefix.IsEmpty() ? field : prefix + wxT(".") + field;

		ibQueryProjection projection;
		projection.m_expr = ibQueryColumnFromPath(path);

		// Naming a field turns SELECT * into a select list — the star and an explicit list are two
		// answers to the same question and the AST keeps only one.
		select->m_selectAll = false;
		ibQueryEnsureUniqueName(*select, projection);
		select->m_projections.push_back(projection);
	}
	FillAll();
}

// A SELECT LIST TAKES EXPRESSIONS, not only columns — `1`, `Price * Qty`, a CASE. The AST has
// always allowed it (a projection holds an expression); this is the gesture that was missing, and
// it opens the one expression editor like everything else.
void ibDialogQueryConstructor::OnAddFieldExpression(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	ibDialogQueryExpression dialog(this, _("Field expression"), AvailableFields(), nullptr,
		m_metaData, m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return;

	ibQueryProjection projection;
	projection.m_expr = dialog.GetExpression();
	if (!projection.m_expr)
		return;

	select->m_selectAll = false;
	ibQueryEnsureUniqueName(*select, projection);
	select->m_projections.push_back(projection);
	FillAll();
}

// A FIELD THAT GOES OUT OF THE QUERY TAKES ITS ORDER ALONG: `ORDER BY LotDate` names it by its alias, and names nothing without it.
static void EraseProjections(ibQuerySelect& select, const std::function<bool(const ibQueryProjection&)>& gone)
{
	for (size_t at = select.m_projections.size(); at-- > 0; ) {
		if (!gone(select.m_projections[at]))
			continue;
		const ibString alias = select.m_projections[at].m_alias;
		select.m_projections.erase(select.m_projections.begin() + static_cast<std::ptrdiff_t>(at));
		if (!alias.IsEmpty())
			std::erase_if(select.m_orderBy, [&alias](const ibQueryOrderItem& item) {
				return item.m_expr && item.m_expr->m_kind == ibQueryAstExprKind::Column && item.m_expr->m_path.size() == 1
					&& item.m_expr->m_path.front().IsSameAs(alias, false); });
	}
	if (select.m_projections.empty())
		select.m_selectAll = true;   // a query with no named fields reads every one of them
}

void ibDialogQueryConstructor::OnRemoveField(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_fields, m_fieldModel.get());
	if (index < 0 || static_cast<size_t>(index) >= select->m_projections.size())
		return;
	// A field that is not shown any more groups nothing: the groups are those of the fields that are left.
	if (const ibQueryAstExprPtr& gone = select->m_projections[index].m_expr; gone != nullptr)
		ibQueryEraseGroupKeys(*select, [field = ibRenderQueryExpr(*gone)](const ibQueryAstExprPtr& key) { return ibRenderQueryExpr(*key).IsSameAs(field, false); });
	EraseProjections(*select, [chosen = &select->m_projections[index]](const ibQueryProjection& p) { return &p == chosen; });
	FillAll();
}

void ibDialogQueryConstructor::RemoveAllFields()
{
	RemoveAll([](ibQuerySelect& select) {
		select.m_groupBy.clear();
		select.m_groupingSets.clear();
		EraseProjections(select, [](const ibQueryProjection&) { return true; });
	});
}

void ibDialogQueryConstructor::OnMoveField(int delta)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_fields, m_fieldModel.get());
	const long target = index + delta;
	if (index < 0 || target < 0 || static_cast<size_t>(index) >= select->m_projections.size()
	    || static_cast<size_t>(target) >= select->m_projections.size())
		return;
	std::swap(select->m_projections[index], select->m_projections[target]);
	FillAll();
	m_fields->Select(m_fieldModel->GetItem(static_cast<unsigned int>(target)));
}

// EDIT THE FIELD STANDING HERE — the arbitrary-expression editor, over the projection's own
// expression. A projection IS an expression (a column is the simplest one), so this is not a
// separate feature from "write an expression": it is the same window, opened on what is there.
void ibDialogQueryConstructor::OnEditFieldExpression(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_fields, m_fieldModel.get());
	if (index < 0 || static_cast<size_t>(index) >= select->m_projections.size())
		return;

	ibQueryProjection& projection = select->m_projections[index];
	ibDialogQueryExpression dialog(this, _("Field expression"), AvailableFields(), projection.m_expr,
		m_metaData, m_readOnly);
	// ⭐ A FIELD HAS A ROLE — the "Role..." button beside the expression (Max, 2026-09-29), written into the
	// query as `ROLE <word>` by the constructor, never typed into the expression. Not where the host keeps
	// roles itself (ibQueryExclude_Roles — a composition's Fields page).
	const bool offersRole = (m_exclude & ibQueryExclude_Roles) == 0;
	if (offersRole)
		dialog.OfferRole(projection.m_roleSaid, projection.m_role, projection.m_periodRank);
	if (dialog.ShowModal() != wxID_OK)
		return;

	const ibQueryAstExprPtr expression = dialog.GetExpression();
	if (!expression)
		return;   // an empty expression is not a field — the old one stays
	projection.m_expr = expression;
	if (offersRole) {
		projection.m_roleSaid   = dialog.RoleSaid();
		projection.m_role       = dialog.Role();
		projection.m_periodRank = dialog.PeriodRank();
	}
	select->m_selectAll = false;
	// AND IT GETS A NAME. Editing a column into an expression takes its natural name away, and a
	// field with no name is one nothing else can refer to — the same reason an ADDED field is
	// named. This path was the one that did not do it.
	ibQueryEnsureUniqueName(*select, projection);
	FillAll();
	m_fields->Select(m_fieldModel->GetItem(static_cast<unsigned int>(index)));
}

// (An output field's NAME is typed on the Unions / Aliases tab and nowhere else — the handler that
// asked for it in a little dialog is gone rather than left unreachable. A link, likewise, EXISTS
// because a table was added; the "add link" signpost was a message box no button opened.)

// ===========================================================================
//  Links
// ===========================================================================

// ONE EDITOR, reached from either view — the grid's row and the diagram's line are the same join,
// and the condition is written in THE expression editor, the one every other expression uses.
//
// The KIND is not asked here any more: it is the two checkboxes in the grid, edited in place.
void ibDialogQueryConstructor::EditJoinAt(size_t index)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr || index >= select->m_joins.size())
		return;

	ibQueryAstJoin& join = select->m_joins[index];
	ibDialogQueryExpression dialog(this, _("Link condition"), AvailableFields(), join.m_on,
		m_metaData, m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return;

	// AN EMPTY CONDITION IS NOT `ON TRUE`. It means "join by the reference between the tables", and
	// the editor hands back a null expression for empty text — which is exactly that.
	join.m_on = dialog.GetExpression();
	FillAll();
}

void ibDialogQueryConstructor::OnEditLink(wxCommandEvent&)
{
	if (m_linkModel == nullptr || m_links == nullptr)
		return;
	// A ROW IS NOT A JOIN: the grid lists only the joins that carry a link, so its row numbers skip the
	// ones that do not — and a row taken for an index edited the wrong join. The model says which one.
	const size_t join = m_linkModel->JoinIndexOf(m_linkModel->GetRow(m_links->GetSelection()));
	if (join == static_cast<size_t>(-1))
		return;
	EditJoinAt(join);
}

void ibDialogQueryConstructor::OnCopyLink(wxCommandEvent&)
{
	if (!CanEdit() || m_linkModel == nullptr || m_links == nullptr)
		return;

	// The model does the copying — it is the one that knows which table has no link yet. What it
	// cannot do is TELL somebody, so the two ways this can come to nothing are answered here.
	if (m_linkModel->CopyLink(m_linkModel->GetRow(m_links->GetSelection()))) {
		FillAll();
		return;
	}
	ibMessageBox(_("Select a link to copy. It lands on the first table that has none: "
	               "if every table already carries one, there is nowhere to put it."),
		GetTitle(), wxOK | wxICON_INFORMATION, this);
}

void ibDialogQueryConstructor::OnRemoveLink(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr || m_linkModel == nullptr || m_links == nullptr)
		return;
	// ⭐ A LINK IS A CONDITION, NOT THE TABLE. Deleting it takes the ROW away and leaves the table in
	// the query — two tables with no link between them is an ordinary thing to write. This verb used
	// to erase the join ENTRY, which took the table with it, so removing a link the author had merely
	// got wrong silently removed a table they had chosen, and every field of it along with it.
	m_linkModel->RemoveLink(m_linkModel->GetRow(m_links->GetSelection()));
	FillAll();
}

// ===========================================================================
//  Grouping
// ===========================================================================

// A field of a grouping, as the query keeps it: one key, whichever of the groupings read it. None - not a field's row, or no longer there.
ibQueryAstExprPtr ibDialogQueryConstructor::GroupingKeyAt(const ibQueryNodeRow& at) const
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr || !at.IsLevel())
		return nullptr;
	size_t key = static_cast<size_t>(at.m_level);
	if (!select->m_groupingSets.empty()) {
		if (static_cast<size_t>(at.m_node) >= select->m_groupingSets.size() || key >= select->m_groupingSets[at.m_node].size())
			return nullptr;
		key = select->m_groupingSets[at.m_node][key];
	}
	return key < select->m_groupBy.size() ? select->m_groupBy[key] : nullptr;
}

ibQueryNodeRow ibDialogQueryConstructor::SelectedGroupingAt() const
{
	const ibDataViewItem item = m_grouping != nullptr ? m_grouping->GetSelection() : ibDataViewItem();
	return item.IsOk() ? ibQueryNodeTreeModel::AtOf(item) : ibQueryNodeRow();
}

void ibDialogQueryConstructor::OnAddGrouping(wxCommandEvent&)
{
	AddGroupingFieldsTo(SelectedGroupingAt().m_node);
}

// The fields that stand under a figure of `e`, one computed over a window as well.
static void CollectSummed(const ibQueryAstExprPtr& e, bool underFigure, std::vector<wxString>& summed)
{
	if (!e)
		return;
	if (underFigure && e->m_kind == ibQueryAstExprKind::Column)
		summed.push_back(ibRenderQueryExpr(*e));
	const bool isFigure = e->m_kind == ibQueryAstExprKind::Func && ibIsAggregateKeyword(e->m_func);
	ibQueryForEachOperand(*e, [&](const ibQueryAstExprPtr& child) { CollectSummed(child, underFigure || isFigure, summed); });
}

static bool IsAmong(const std::vector<wxString>& names, const wxString& name)
{
	return std::any_of(names.begin(), names.end(), [&name](const wxString& one) { return one.IsSameAs(name, false); });
}

// The numbers of `fields` no figure is taken of yet.
static std::vector<wxString> NumbersLeftOf(const std::vector<ibQueryConstructorField>& fields, const std::vector<wxString>& summed)
{
	std::vector<wxString> numbers;
	for (const ibQueryConstructorField& field : fields)
		if (field.m_type.ContainType(ibValueTypes::TYPE_NUMBER) && !IsAmong(summed, field.m_name))
			numbers.push_back(field.m_name);
	return numbers;
}

void ibDialogQueryConstructor::AddGroupingFieldsTo(int node)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	// THE SCOPE RULE: a field is itself, a reference is everything behind it, a table is all of it.
	const std::vector<wxString> fields = SelectedFieldsOf(m_groupingSource);
	if (fields.empty())
		return;

	// ⚠ A FIELD THAT STANDS UNDER A FIGURE IS NOT A GROUP KEY: of a whole table carried over, what is left of it goes in (Max, 2027-01-01). A
	// figure computed over a window counts as well - once the query groups, it is the group's figure that the window is of (CompleteGrouping),
	// and the field would stand in both lists.
	std::vector<wxString> summed;
	for (const ibQueryProjection& projection : select->m_projections)
		CollectSummed(projection.m_expr, false, summed);

	// INTO THE GROUPING NAMED, where there are several; the first, which has the details, when none is.
	std::vector<size_t>* set = nullptr;
	if (!select->m_groupingSets.empty())
		set = &select->m_groupingSets[node >= 0 && static_cast<size_t>(node) < select->m_groupingSets.size() ? static_cast<size_t>(node) : 0];
	for (const wxString& field : fields) {
		if (IsAmong(summed, field))
			continue;
		const auto known = std::find_if(select->m_groupBy.begin(), select->m_groupBy.end(),
			[&field](const ibQueryAstExprPtr& key) { return ibRenderQueryExpr(*key).IsSameAs(field, false); });
		const size_t key = static_cast<size_t>(known - select->m_groupBy.begin());
		if (known == select->m_groupBy.end())
			select->m_groupBy.push_back(ibQueryColumnFromPath(field));
		if (set != nullptr && std::find(set->begin(), set->end(), key) == set->end())
			set->push_back(key);
	}

	// …and the rest of the selected fields come with it (CompleteGrouping).
	FillAll();
}

// A field carried from one grouping into another.
void ibDialogQueryConstructor::MoveGroupingFieldTo(const ibQueryNodeRow& from, const ibQueryNodeRow& onto)
{
	const ibQuerySelectPtr select = Current();
	if (!CanEdit() || !GroupingKeyAt(from) || onto.OnHiddenNode() || onto.m_node == from.m_node
		|| static_cast<size_t>(onto.m_node) >= select->m_groupingSets.size())
		return;
	std::vector<size_t>& source = select->m_groupingSets[from.m_node], & target = select->m_groupingSets[onto.m_node];
	const size_t key = source[from.m_level];
	source.erase(source.begin() + from.m_level);
	if (std::find(target.begin(), target.end(), key) == target.end())
		target.push_back(key);
	FillAll();
}

// WHAT IS CHOSEN GOES: a grouping whole, or a field out of one. A field no grouping has any more goes out of the query.
void ibDialogQueryConstructor::OnRemoveGrouping(wxCommandEvent&)
{
	const ibQuerySelectPtr select = Current();
	const ibQueryNodeRow at = SelectedGroupingAt();
	if (!CanEdit() || select == nullptr || at.OnHiddenNode())
		return;
	std::vector<std::vector<size_t>>& sets = select->m_groupingSets;
	if (sets.empty() && at.IsNodeHeader()) {
		RemoveAllGroupings();   // the only one
		return;
	}
	ibQueryAstExprPtr chosen;
	if (sets.empty())
		chosen = GroupingKeyAt(at);
	else if (static_cast<size_t>(at.m_node) >= sets.size())
		return;
	else if (at.IsNodeHeader())
		sets.erase(sets.begin() + at.m_node);
	else if (static_cast<size_t>(at.m_level) < sets[at.m_node].size())
		sets[at.m_node].erase(sets[at.m_node].begin() + at.m_level);

	const auto isGone = [&](const ibQueryAstExprPtr& key) {
		if (sets.empty())
			return key == chosen;
		const size_t index = static_cast<size_t>(std::find(select->m_groupBy.begin(), select->m_groupBy.end(), key) - select->m_groupBy.begin());
		return std::none_of(sets.begin(), sets.end(), [index](const std::vector<size_t>& set) { return std::find(set.begin(), set.end(), index) != set.end(); });
	};
	std::vector<ibQueryAstExprPtr> gone;
	std::copy_if(select->m_groupBy.begin(), select->m_groupBy.end(), std::back_inserter(gone), isGone);
	ibQueryEraseGroupKeys(*select, [&gone](const ibQueryAstExprPtr& key) { return std::find(gone.begin(), gone.end(), key) != gone.end(); });
	if (sets.size() == 1)
		sets.clear();   // one is no several: the query groups by its fields

	// A QUERY THAT STILL GROUPS HAS NO PLACE FOR THE FIELD BY ITSELF, so the field goes with its key; the last key of a query that folds
	// nothing takes the grouping away, and every field stays.
	if (!select->m_groupBy.empty() || ibQueryFoldsRows(*select))
		for (const ibQueryAstExprPtr& key : gone) {
			const wxString field = ibRenderQueryExpr(*key);
			EraseProjections(*select, [&field](const ibQueryProjection& p) {
				return p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column && wxString(ibRenderQueryExpr(*p.m_expr)).IsSameAs(field, false); });
		}
	FillAll();
}

// A window over groups is computed of the GROUP'S figure, and the figure is the same function of the same field.
static void ComputeOfTheGroups(ibQueryAstExpr& call)
{
	const std::shared_ptr<ibQueryAstExpr> figure = std::make_shared<ibQueryAstExpr>(call);
	figure->m_over.reset();
	if (call.m_func == ibQueryKeyword::Count)
		call.m_func = ibQueryKeyword::Sum;   // the counts of the groups are added up, not counted
	call.m_arg = figure;
	call.m_star = call.m_distinctArg = false;
}

static bool IsOfTheGroups(const ibQueryAstExpr& call)
{
	return call.m_over && call.m_arg && call.m_arg->m_kind == ibQueryAstExprKind::Func && !call.m_arg->m_over;
}

// …and, the query grouping no more, of its rows: the same function of the same field, over the same window.
static void ComputeOfTheRows(ibQueryAstExpr& call)
{
	const std::shared_ptr<ibQueryAstWindow> window = call.m_over;
	if (IsOfTheGroups(call)) {
		call = ibQueryAstExpr(*call.m_arg);
		call.m_over = window;
	}
	if (window)
		for (ibQueryOrderItem& by : window->m_orderBy)
			if (by.m_expr && by.m_expr->m_kind == ibQueryAstExprKind::Func && !by.m_expr->m_over && by.m_expr->m_arg)
				by.m_expr = by.m_expr->m_arg;
}

// ⭐ WHAT A GROUPING STILL LACKS IS THE ENGINE'S ANSWER, not this window's: `ibQueryLowering::UngroupedProjections` is the same call
// CheckNames reads as a refusal. One door, two readings — the check says "this is wrong and here is the field", this says
// "then here is the field to add" (Max, 2027-01-01: "they can work themselves out by the fields that are left").
void ibDialogQueryConstructor::CompleteGrouping()
{
	const ibQuerySelectPtr select = Current();
	if (!CanEdit() || select == nullptr || select->m_selectAll || (select->m_groupBy.empty() && !ibQueryFoldsRows(*select)))
		return;
	const ibSourceMetaDataScope resolveAgainst(m_metaData);
	// …ALL BUT WHAT STANDS BESIDE A FIGURE IN ONE EXPRESSION: of `SUM(Amount) / Price` only the author knows whether the price is grouped by
	// or folded as well, and the check says so (Max, 2027-01-01: "it is a category of its own, and no business of the constructor").
	const auto readsFree = [](const ibQueryAstExprPtr& e, const ibString& field) {
		std::vector<ibQueryAstExprPtr> folded, free;
		ibQueryCollectFoldedAndFree(e, false, folded, free);
		return std::any_of(free.begin(), free.end(), [&field](const ibQueryAstExprPtr& column) { return ibRenderQueryExpr(*column).IsSameAs(field, false); });
	};
	const auto isCall = [](const ibQueryAstExprPtr& e) { return e && e->m_kind == ibQueryAstExprKind::Func; };
	std::vector<ibQueryAstExprPtr> mixed, windows;   // a figure inside an expression; a window standing by itself
	for (const ibQueryProjection& p : select->m_projections) {
		if (isCall(p.m_expr) && p.m_expr->m_over)
			windows.push_back(p.m_expr);
		else if (!isCall(p.m_expr) && ibQueryMentionsAggregate(p.m_expr))
			mixed.push_back(p.m_expr);
	}
	for (const ibQueryAstExprPtr& missing : m_model.UngroupedProjections(m_package, m_statement, m_unionBranch)) {
		const ibString written = ibRenderQueryExpr(*missing);
		const auto isWritten = [&written](const ibQueryAstExprPtr& e) { return e && ibRenderQueryExpr(*e).IsSameAs(written, false); };
		if (std::any_of(select->m_groupBy.begin(), select->m_groupBy.end(), isWritten))
			continue;   // …named twice, by two fields made of it
		// Chosen by itself as well, it is a group whatever else reads it.
		if (std::none_of(select->m_projections.begin(), select->m_projections.end(), [&](const ibQueryProjection& p) { return isWritten(p.m_expr); })) {
			// ⭐ WHAT A WINDOW WAS COMPUTED OF BECOMES THE GROUP'S FIGURE once the query groups: beside a sum added to it, the share of a row is
			// the share of a group. Made a key, the amount itself cut the groups.
			bool isOfAWindow = false;
			for (const ibQueryAstExprPtr& call : windows) {
				if (call->m_arg && readsFree(call->m_arg, written)) {
					ComputeOfTheGroups(*call);
					isOfAWindow = true;
				}
				for (ibQueryOrderItem& key : call->m_over->m_orderBy)
					if (readsFree(key.m_expr, written))
						if (const ibQueryAstExprPtr figure = SeededAggregateFor(*select, ibRenderQueryExpr(*key.m_expr))) {
							key.m_expr = figure;
							isOfAWindow = true;
						}
			}
			if (isOfAWindow || std::any_of(mixed.begin(), mixed.end(), [&](const ibQueryAstExprPtr& e) { return readsFree(e, written); }))
				continue;
		}
		if (!select->m_groupingSets.empty())
			select->m_groupingSets.front().push_back(select->m_groupBy.size());   // the fullest one is where the details are
		select->m_groupBy.push_back(missing);
	}
}

// Every row stays, its fields with it, and a window over the groups is one over the rows.
void ibDialogQueryConstructor::RemoveAllGroupings()
{
	RemoveAll([](ibQuerySelect& select) {
		select.m_groupBy.clear();
		select.m_groupingSets.clear();
		for (const ibQueryProjection& p : select.m_projections)
			if (p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Func)
				ComputeOfTheRows(*p.m_expr);
	});
	if (const ibQuerySelectPtr select = Current(); select != nullptr && !select->m_groupBy.empty())
		ShowEngineError(_("The figures below are folded, so the fields beside them are grouped by: take the figures away first"));
}

void ibDialogQueryConstructor::RemoveAllAggregates()
{
	RemoveAll([this](ibQuerySelect& select) {
		std::vector<const ibQueryProjection*> figures;
		for (const size_t row : AggregateRows())
			figures.push_back(&select.m_projections[row]);
		EraseProjections(select, [&figures](const ibQueryProjection& p) { return std::find(figures.begin(), figures.end(), &p) != figures.end(); });
	});
}

// ONE MORE GROUPING OF THE SAME ROWS — a field less than the last one: the details, then the subtotal, then the total. That is the
// ladder asked for nine times in ten; its fields are put in and taken out with the mouse.
void ibDialogQueryConstructor::OnAddGroupingSet(wxCommandEvent&)
{
	const ibQuerySelectPtr select = Current();
	if (!CanEdit() || select == nullptr)
		return;
	// THE FIRST IS BY THE FIELDS THE QUERY SELECTS; what is to be summed of them is carried down to the figures.
	if (select->m_groupBy.empty()) {
		for (const ibQueryProjection& p : select->m_projections)
			if (p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column)
				select->m_groupBy.push_back(ibQueryColumnCopy(*p.m_expr));
		if (select->m_groupBy.empty())
			ShowEngineError(_("Choose the fields to group by first: a grouping is made of them"));
		else
			FillAll();
		return;
	}
	if (select->m_groupingSets.empty()) {
		std::vector<size_t> every(select->m_groupBy.size());
		std::iota(every.begin(), every.end(), size_t(0));
		select->m_groupingSets.push_back(std::move(every));
	}
	std::vector<size_t> next = select->m_groupingSets.back();
	if (!next.empty())
		next.pop_back();
	select->m_groupingSets.push_back(std::move(next));
	FillAll();
	// …AND THE CARET GOES ON IT: the next field chosen is hung where a person has just asked for it.
	m_grouping->Select(m_groupingModel->ItemFor(ibQueryNodeRow{ static_cast<int>(select->m_groupingSets.size()) - 1, wxNOT_FOUND }, nullptr));
}

// ⭐⭐ A FIGURE IS GIVEN A WINDOW, OR LOSES IT, AND THE GROUPINGS STAY AS THEY STAND (Max, 2027-01-01: "I set what it is computed over, and my
// groupings are reset"). Where the query groups, its rows are the groups, and what is computed over them is the figure itself -
// `SUM(SUM(Amount)) OVER OVERALL`, beside other figures or alone; where it does not, the window is of its rows. Without one it is the figure
// it was.
void ibDialogQueryConstructor::SetWindow(ibQuerySelect& select, size_t projection, const std::shared_ptr<ibQueryAstWindow>& window)
{
	ibQueryAstExpr& call = *select.m_projections[projection].m_expr;
	if (window && !call.m_over) {
		ibQuerySelect others = select;
		others.m_projections.erase(others.m_projections.begin() + static_cast<std::ptrdiff_t>(projection));
		if (!select.m_groupBy.empty() || ibQueryFoldsRows(others))
			ComputeOfTheGroups(call);
	}
	else if (!window && IsOfTheGroups(call)) {
		call = ibQueryAstExpr(*call.m_arg);
		return;
	}
	call.m_over = window;
}

wxArrayString ibDialogQueryConstructor::WindowFieldChoices() const
{
	wxArrayString fields;
	fields.Add(wxEmptyString);   // a figure of the group
	fields.Add(ibQueryKeywordText(ibQueryKeyword::Overall));
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return fields;
	// Of a query that groups, its rows are the groups, and they have the fields it is grouped by.
	if (!select->m_groupBy.empty()) {
		for (const ibQueryAstExprPtr& key : select->m_groupBy)
			fields.Add(ibRenderQueryExpr(*key));
		return fields;
	}
	for (const ibQueryProjection& p : select->m_projections)
		if (!p.m_star && p.m_expr && p.m_expr->m_kind == ibQueryAstExprKind::Column)
			fields.Add(ibRenderQueryExpr(*p.m_expr));
	return fields;
}

wxArrayString ibDialogQueryConstructor::WindowOrderChoices() const
{
	wxArrayString fields = WindowFieldChoices();
	fields.RemoveAt(1);   // everything at once is no order
	if (const ibQuerySelectPtr select = Current())
	{
		const auto add = [&fields](const ibQueryAstExprPtr& e) {
			if (e && fields.Index(ibRenderQueryExpr(*e), false) == wxNOT_FOUND)
				fields.Add(ibRenderQueryExpr(*e));
		};
		for (const ibQueryProjection& p : select->m_projections) {
			if (!IsAggregateProjection(p))
				continue;
			if (!p.m_expr->m_over)
				add(p.m_expr);
			add(p.m_expr->m_arg);   // …and the field it is of, which is the row's own once nothing is folded (SetWindow)
			if (p.m_expr->m_over)
				for (const ibQueryOrderItem& key : p.m_expr->m_over->m_orderBy)
					add(key.m_expr);   // what it goes by now, so it can be turned the other way
		}
	}
	const size_t count = fields.size();
	for (size_t at = 1; at < count; ++at)
		fields.Add(fields[at] + wxT(" ") + wxString(ibQueryKeywordText(ibQueryKeyword::Desc)));
	return fields;
}

bool ibDialogQueryConstructor::PickFields(const wxArrayString& offered, wxString& text)
{
	ibMultiChoiceDialog dialog(this, _("Fields"), _("Query constructor"), offered);
	wxArrayInt ticked;
	for (const wxString& field : ibSplitLevelFields(text))
		if (const int at = offered.Index(field, false); at != wxNOT_FOUND)
			ticked.Add(at);
	dialog.SetSelections(ticked);
	if (dialog.ShowModal() != wxID_OK)
		return false;
	std::vector<wxString> fields;
	for (const int at : dialog.GetSelections())
		fields.push_back(offered[at]);
	text = ibJoinLevelFields(fields);
	return true;
}

void ibDialogQueryConstructor::OnAddAggregate(wxCommandEvent&)
{
	AddAggregatesOf(SelectedFieldsOf(m_groupingSource));
}

void ibDialogQueryConstructor::AddAllAggregates()
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	std::vector<wxString> summed;
	for (const ibQueryProjection& projection : select->m_projections)
		CollectSummed(projection.m_expr, false, summed);
	AddAggregatesOf(NumbersLeftOf(AvailableFields(), summed));
}

void ibDialogQueryConstructor::AddAggregatesOf(const std::vector<wxString>& fields)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// ⭐ THE CHEAP GESTURE STAYS CHEAP — the same rule the conditions already follow. Moving a field
	// into the aggregates means "fold this", and the fold is CHOSEN from what the field's type can be
	// folded by, not written in a modal. The window that opened here made the ordinary act — sum this
	// column — cost a dialog, an expression to read, and an OK, for a call the grid can offer whole.
	//
	// The Function cell beside the row is where it is changed afterwards, out of the very same list
	// (the engine's ibQueryAggregatesFor), so nothing is decided here that cannot be undecided in one click.
	if (fields.empty())
		return;

	const ibSourceMetaDataScope resolveAgainst(m_metaData);
	bool added = false;
	for (const wxString& field : fields) {
		const ibQueryAstExprPtr call = SeededAggregateFor(*select, field);
		if (!call)
			continue;
		select->m_selectAll = false;
		// What is folded is not grouped by: it goes out of every grouping that had it.
		ibQueryEraseGroupKeys(*select, [&field](const ibQueryAstExprPtr& key) { return wxString(ibRenderQueryExpr(*key)).IsSameAs(field, false); });

		// ⭐⭐ FOLDING A FIELD ALREADY SELECTED CHANGES THAT FIELD — it does not add a second column
		// beside it (Max, 2026-08-27). "Sum this" is a statement about the column that is there, the
		// way a grouping is: the result still has one `Attribute1`, now folded. Adding a column
		// instead produced a stranger next to it — named `Field1`, since the engine names an
		// aggregate after its argument and that name was taken — and the query then complained about
		// an attribute nobody wrote.
		//
		// ⚠ EXCEPT WHERE THE FIELD IS NOT PLAINLY ITSELF. A projection that is already an expression
		// — a mix of folded and plain, an arithmetic of several fields — has no single column to
		// fold, so there is nothing to convert and the aggregate is added as its own.
		ibQueryProjection* existing = nullptr;
		for (ibQueryProjection& p : select->m_projections) {
			if (p.m_star || !p.m_expr || p.m_expr->m_kind != ibQueryAstExprKind::Column)
				continue;
			if (ibRenderQueryExpr(*p.m_expr).IsSameAs(field, false)) { existing = &p; break; }
		}
		if (existing != nullptr) {
			existing->m_expr = call;   // the same column, now folded — its alias and place stay
			added = true;
			continue;
		}

		ibQueryProjection projection;
		projection.m_expr = call;
		ibQueryEnsureUniqueName(*select, projection);
		select->m_projections.push_back(projection);
		added = true;
	}
	if (added)
		FillAll();
}

// ⭐ THE FOLD THIS FIELD CAN TAKE, asked of the ENGINE. `ibQueryAggregatesFor(type)` is the same list the
// Function cell drops down and the same one CheckNames refuses by, so a seeded row can never be a
// row the query rejects: a string opens as COUNT because there is no sum of strings, a number opens
// as SUM because that is what a number is folded by nine times in ten.
//
// Returns null when the field cannot be folded at all (nothing offered) or does not parse — the
// caller skips it rather than inventing a call.
ibQueryAstExprPtr ibDialogQueryConstructor::SeededAggregateFor(const ibQuerySelect& select,
                                                               const wxString& field)
{
	if (field.IsEmpty())
		return nullptr;

	ibQueryAstExprPtr argument;
	try {
		ibQueryParser parser;
		argument = parser.ParseExpression(field);
	}
	catch (const ibCoreException&) {
		return nullptr;   // a name this window wrote that the engine will not read — say nothing
	}
	if (!argument)
		return nullptr;

	ibTypeDescription type;   // unknown by default — and unknown offers everything
	if (argument->m_kind == ibQueryAstExprKind::Column)
		type = m_model.TypeOfPath(select, argument->m_path, m_package, m_statement);

	const std::vector<ibQueryKeyword> offered = ibQueryAggregatesFor(type);
	if (offered.empty())
		return nullptr;
	// SUM when the type has one, otherwise whatever the engine offers first (COUNT, for the types
	// that cannot be added up). The list is the engine's order, so "first" is its preference.
	ibQueryKeyword chosen = offered.front();
	for (ibQueryKeyword keyword : offered)
		if (keyword == ibQueryKeyword::Sum) { chosen = keyword; break; }

	try {
		ibQueryParser parser;
		return parser.ParseExpression(ibQueryKeywordText(chosen) + wxT("(") + field + wxT(")"));
	}
	catch (const ibCoreException& error) {
		ShowEngineError(error.GetErrorDescription());
		return nullptr;
	}
}

void ibDialogQueryConstructor::OnRemoveAggregate(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_aggregates, m_aggregateModel.get());
	// The grid shows a SUBSET of the projections, so the row is mapped back through the one place
	// that decides which those are — deleting by grid index would delete somebody else's field.
	const std::vector<size_t> rows = AggregateRows();
	if (index < 0 || static_cast<size_t>(index) >= rows.size())
		return;

	EraseProjections(*select, [chosen = &select->m_projections[rows[index]]](const ibQueryProjection& p) { return &p == chosen; });
	FillAll();
}

// ===========================================================================
//  Conditions
// ===========================================================================

// THE CHEAP GESTURE STAYS CHEAP. Dragging a field into the conditions, or pressing `>`, or
// double-clicking it, all mean the same thing — "filter on this" — and none of them should cost a
// modal window. The row lands as `Field = &Field`: a comparison against a PARAMETER, which is what
// a condition on a field almost always is, and which PARSES, so it goes through the engine like
// everything else rather than being a half-written string the grid has to tolerate.
//
// The value is then typed over in the cell, or the whole row opened in the expression editor.
void ibDialogQueryConstructor::AddConditionsForSelectedFields()
{
	if (!CanEdit() || m_conditionModel == nullptr)
		return;

	const std::vector<wxString> fields = SelectedFieldsOf(m_conditionSource);
	if (fields.empty())
		return;

	std::vector<ibQueryAstExprPtr> rows = m_conditionModel->Rows();
	const std::vector<ibQueryConstructorField> offered = ConditionFields();
	for (const wxString& field : fields) {
		// The parameter is named after the field's LAST name: `Owner.Code` compares against `&Code`, which is the name a
		// caller would think to set — and a FIGURE after the name the result gives it, `SUM(Products.Price) AS Total`
		// against `&Total` (a HAVING, by the rule SetRows applies).
		wxString parameter = LastNameIn(field);
		for (const ibQueryConstructorField& figure : offered)
			if (figure.m_source.IsEmpty() && figure.m_name == field) {
				if (figure.m_presentation != figure.m_name)
					parameter = figure.m_presentation;
				break;
			}
		const wxString text = field + wxT(" = &") + parameter;
		try {
			ibQueryParser parser;
			if (ibQueryAstExprPtr condition = parser.ParseExpression(text))
				rows.push_back(condition);
		}
		catch (const ibCoreException& error) {
			ShowEngineError(error.GetErrorDescription());
			return;
		}
	}
	m_conditionModel->SetRows(rows);
}

// ONE EDITOR FOR A CONDITION, and the field list beside it is the head start the old "simple mode"
// was actually for: the editor opens with `Field ` already written.
void ibDialogQueryConstructor::OnAddCondition(wxCommandEvent&)
{
	if (!CanEdit() || m_conditionModel == nullptr)
		return;

	ibQueryAstExprPtr seeded;
	const wxString field = SelectedFieldOf(m_conditionSource);

	ibDialogQueryExpression dialog(this, _("Condition"), ConditionFields(), seeded, m_metaData, m_readOnly);
	if (!field.IsEmpty())
		dialog.SetText(field + wxT(" = "));
	if (dialog.ShowModal() != wxID_OK)
		return;

	ibQueryAstExprPtr condition = dialog.GetExpression();
	if (!condition)
		return;   // an empty condition is not a condition — nothing to add

	std::vector<ibQueryAstExprPtr> rows = m_conditionModel->Rows();
	rows.push_back(condition);
	m_conditionModel->SetRows(rows);
}

void ibDialogQueryConstructor::OnEditCondition(wxCommandEvent&)
{
	if (!CanEdit() || m_conditionModel == nullptr || m_conditions == nullptr)
		return;

	const unsigned int row = m_conditionModel->GetRow(m_conditions->GetSelection());
	std::vector<ibQueryAstExprPtr> rows = m_conditionModel->Rows();
	if (row >= rows.size())
		return;

	ibDialogQueryExpression dialog(this, _("Condition"), ConditionFields(), rows[row],
		m_metaData, m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return;

	ibQueryAstExprPtr edited = dialog.GetExpression();
	if (!edited) {
		// EMPTIED IS DELETED. A condition with no text is not a condition, and leaving the old one
		// standing would mean the editor said OK and nothing happened.
		m_conditionModel->RemoveRow(row);
		return;
	}
	rows[row] = edited;
	m_conditionModel->SetRows(rows);
}

void ibDialogQueryConstructor::OnRemoveCondition(wxCommandEvent&)
{
	if (!CanEdit() || m_conditionModel == nullptr || m_conditions == nullptr)
		return;

	m_conditionModel->RemoveRow(m_conditionModel->GetRow(m_conditions->GetSelection()));
}
// ===========================================================================
//  Order
// ===========================================================================

void ibDialogQueryConstructor::OnAddOrder(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const std::vector<wxString> fields = SelectedFieldsOf(m_orderSource);
	if (fields.empty())
		return;

	for (const wxString& field : fields) {
		ibQueryOrderItem item;
		item.m_expr = ibQueryColumnFromPath(field);
		select->m_orderBy.push_back(item);
	}
	FillAll();
}

void ibDialogQueryConstructor::OnRemoveOrder(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_order, m_orderModel.get());
	if (index < 0 || static_cast<size_t>(index) >= select->m_orderBy.size())
		return;
	select->m_orderBy.erase(select->m_orderBy.begin() + index);
	FillAll();
}

void ibDialogQueryConstructor::OnToggleOrderDirection(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_order, m_orderModel.get());
	if (index < 0 || static_cast<size_t>(index) >= select->m_orderBy.size())
		return;
	select->m_orderBy[index].m_ascending = !select->m_orderBy[index].m_ascending;
	FillAll();
	m_order->Select(m_orderModel->GetItem(static_cast<unsigned int>(index)));
}

void ibDialogQueryConstructor::OnMoveOrder(int delta)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_order, m_orderModel.get());
	const long target = index + delta;
	if (index < 0 || target < 0 || static_cast<size_t>(index) >= select->m_orderBy.size()
	    || static_cast<size_t>(target) >= select->m_orderBy.size())
		return;
	std::swap(select->m_orderBy[index], select->m_orderBy[target]);
	FillAll();
	m_order->Select(m_orderModel->GetItem(static_cast<unsigned int>(target)));
}

// ===========================================================================
//  Totals
// ===========================================================================

void ibDialogQueryConstructor::OnAddTotalsAggregate(wxCommandEvent&)
{
	AddTotalsAggregatesOf(SelectedFieldsOf(m_totalsSource));
}

// The numbers of the RESULT: a total is taken over it, and the tables below are for the one field it does not carry.
void ibDialogQueryConstructor::AddAllTotalsAggregates()
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	std::vector<ibQueryConstructorField> fields = TotalsFields();
	std::erase_if(fields, [](const ibQueryConstructorField& field) { return !field.m_source.IsEmpty(); });
	std::vector<wxString> summed;
	for (const ibQueryTotalAggregate& aggregate : select->m_totalsAggregates)
		CollectSummed(aggregate.m_expr, false, summed);
	AddTotalsAggregatesOf(NumbersLeftOf(fields, summed));
}

void ibDialogQueryConstructor::AddTotalsAggregatesOf(const std::vector<wxString>& fields)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// ⚠ A TOTAL IS A TOTAL *PER LEVEL*, so there has to be a level. `TOTALS SUM(x)` with no `BY` is
	// not a shorter form — the language has no such clause, and the engine refuses it outright.
	// Letting a measure be added first produced a query that was broken the moment it appeared, and
	// the complaint pointed at a line the author had not written yet. Say what is missing instead,
	// and say it before anything is built.
	//
	// ⚠⚠ AND `OVERALL` IS A LEVEL. It is the level above every dimension, so a query with the box
	// ticked and no dimensions is complete — one row over everything. This guard was written when
	// there was no such thing and kept refusing after there was: the tick said "there is a level"
	// and the window answered "add a level", which is the window arguing with itself. The rule did
	// not change; what counts as a level did.
	if (select->m_totalsBy.empty() && !select->m_totalsOverall) {
		ibMessageBox(_("Add a grouping level first, or tick Grand totals: totals are counted PER "
		               "LEVEL, so there has to be one."),
			GetTitle(), wxOK | wxICON_INFORMATION, this);
		return;
	}

	// CHOSEN, NOT WRITTEN — the same rule as the grouping aggregates, from THIS tab's own tree. The
	// row lands as the fold its field's type takes, and the Expression cell beside it (list, text,
	// "...") is where it is changed. A modal for `SUM(Qty)` is a modal for the thing people do most.
	if (fields.empty())
		return;

	const ibSourceMetaDataScope resolveAgainst(m_metaData);
	bool added = false;
	for (const wxString& field : fields) {
		ibQueryAstExprPtr aggregate = SeededAggregateFor(*select, field);
		if (!aggregate)
			continue;
		select->m_hasTotals = true;
		select->m_totalsAggregates.push_back(ibQueryTotalAggregate{ aggregate, wxString() });
		ibQueryNameTotalsFigure(*select, select->m_totalsAggregates.size() - 1);
		added = true;
	}
	if (added)
		FillAll();
}

// EDIT THIS TOTALS LINE — the same arbitrary-expression editor, opened over the aggregate that is
// standing here rather than over a blank.
void ibDialogQueryConstructor::OnEditTotalsAggregate(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	const long index = SelectedRow(m_totalsAggregates, m_totalsAggregateModel.get());
	if (select == nullptr || index < 0 || static_cast<size_t>(index) >= select->m_totalsAggregates.size())
		return;

	ibDialogQueryExpression dialog(this, _("Totals"), TotalsFields(),
		select->m_totalsAggregates[index].m_expr, m_metaData, m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return;

	const wxString edited = dialog.GetText();
	if (edited.IsEmpty()) {
		// EMPTIED IS DELETED — a totals line with no expression is not a line.
		select->m_totalsAggregates.erase(select->m_totalsAggregates.begin() + index);
		if (select->m_totalsAggregates.empty() && select->m_totalsBy.empty())
			select->m_hasTotals = false;
	}
	else {
		// THE EXPRESSION CHANGES, THE NAME STAYS — the editor edits a figure, not what it is called.
		try {
			ibQuerySetTotalsExpression(select->m_totalsAggregates[index], edited);
			ibQueryNameTotalsFigure(*select, static_cast<size_t>(index));
		}
		catch (const ibCoreException& error) {
			ShowEngineError(error.GetErrorDescription());
		}
	}
	FillAll();
}

void ibDialogQueryConstructor::OnRemoveTotalsAggregate(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	const long index = SelectedRow(m_totalsAggregates, m_totalsAggregateModel.get());
	if (select == nullptr || index < 0 || static_cast<size_t>(index) >= select->m_totalsAggregates.size())
		return;

	select->m_totalsAggregates.erase(select->m_totalsAggregates.begin() + index);
	if (select->m_totalsAggregates.empty() && select->m_totalsBy.empty())
		select->m_hasTotals = false;
	FillAll();
}

void ibDialogQueryConstructor::OnAddTotalsDimension(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	// THE TREE BESIDE IT, like every other tab — and only if nothing is picked there does it fall
	// back to asking. Dragging a field onto the grid lands here too.
	std::vector<wxString> fields = SelectedFieldsOf(m_totalsSource);
	if (fields.empty()) {
		const wxString asked = ChooseField(_("Grouping level"));
		if (asked.IsEmpty())
			return;
		fields.push_back(asked);
	}

	// EACH PICKED FIELD IS A LEVEL OF ITS OWN, which is what picking several in the tree has always
	// meant here. Grouping two fields INTO one level is said in the level's cell, by writing them as
	// a list — the toolbar adds levels, the cell composes one.
	// ⭐⭐ ADDED FIELDS GO TO THE TOP — the common ladder — whatever happens to be selected.
	//
	// Putting them on the selected node was the obvious reading and the wrong one: a separator is
	// selected for all sorts of reasons (it was just added, it was renamed, something under it was
	// being looked at), and a field quietly landing inside it is the window deciding for the person.
	// Hanging a grouping on a separator is a DELIBERATE act, and the way to say it is to drop the
	// field ON that separator — pointing at it is the whole of the intent (Max, 2026-08-27).
	AddTotalsFieldsTo(wxNOT_FOUND);
}

// ⭐⭐ IS THIS FIELD ALREADY REACHABLE ON THIS PATH? A level is reached by descending through the
// levels ABOVE it — the common ladder first, then the node's own — so the same field twice on one
// path splits nothing: every heading below would hold the single value it already stands under, one
// child per parent, which reads as a broken report rather than as a setting.
//
// ⚠ ACROSS NODES IT IS NOT A DUPLICATE. Two separators may each group by Item and roll their own
// totals — that is the whole reason a second one gets added — so only the common ladder and THIS
// node are consulted.
bool ibDialogQueryConstructor::TotalsFieldAlreadyThere(int node, const wxString& name,
	const ibQueryTotalDim* except) const
{
	const ibQuerySelectPtr select = Current();
	if (select == nullptr || name.IsEmpty())
		return false;

	const auto holdsIt = [&name, except](const std::vector<ibQueryTotalDim>& levels) {
		for (const ibQueryTotalDim& level : levels)
			if (&level != except && ibQueryDimensionName(level).IsSameAs(name, false))
				return true;
		return false;
	};

	if (holdsIt(select->m_totalsBy))
		return true;
	if (node != wxNOT_FOUND && static_cast<size_t>(node) < select->m_totalsSplits.size())
		return holdsIt(select->m_totalsSplits[node].m_levels);
	return false;
}

void ibDialogQueryConstructor::AddTotalsFieldsTo(int node)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	std::vector<wxString> fields = SelectedFieldsOf(m_totalsSource);
	if (fields.empty()) {
		const wxString asked = ChooseField(_("Grouping level"));
		if (asked.IsEmpty())
			return;
		fields.push_back(asked);
	}

	std::vector<ibQueryTotalDim>* levels = LevelsOfNode(select, node);
	if (levels == nullptr)
		return;

	for (const wxString& field : fields) {
		ibQueryTotalDim dimension;
		ibQueryTotalField dimField;
		dimField.m_expr = ibQueryColumnFromPath(field);
		dimension.m_fields.push_back(std::move(dimField));
		// ⚠ NOT TWICE ON ONE PATH — silently, because a person dropping a field they already have
		// asked for nothing new, and a dialog saying so on every drop is noise. (Between two nodes it
		// is not a duplicate at all and lands normally.)
		if (TotalsFieldAlreadyThere(node, ibQueryDimensionName(dimension)))
			continue;
		levels->push_back(std::move(dimension));
	}
	select->m_hasTotals = true;
	FillAll();
}

// ⭐⭐ A LEVEL CARRIED WITH THE MOUSE — dropped on a separator it joins it, dropped on an ordinary
// row it joins THAT row's node, dropped on nothing it goes back to the common ladder.
//
// The node comes from what the pointer was over, never from the selection: a drop knows where it
// landed, and asking the caret answers with wherever it happened to be standing.
void ibDialogQueryConstructor::MoveTotalsLevelTo(const ibQueryNodeRow& from, const ibQueryNodeRow& onto)
{
	if (!CanEdit() || !from.IsLevel())
		return;
	const ibQuerySelectPtr select = Current();
	std::vector<ibQueryTotalDim>* source = LevelsOfNode(select, from.m_node);
	if (select == nullptr || source == nullptr || static_cast<size_t>(from.m_level) >= source->size())
		return;

	// The TARGET node — a separator's own row means the separator itself; any other row means the
	// node that row hangs on; nothing under the pointer means the common ladder.
	const int node = onto.m_level == wxNOT_FOUND && onto.m_node == wxNOT_FOUND ? wxNOT_FOUND : onto.m_node;
	if (node == from.m_node)
		return;   // dropped where it already is

	std::vector<ibQueryTotalDim>* into = LevelsOfNode(select, node);
	if (into == nullptr)
		return;

	// ⚠ ASKED BEFORE THE MOVE, and about the level ITSELF (`except`), so a level is never found to
	// duplicate itself on the way out of its own node.
	const wxString name = ibQueryDimensionName((*source)[from.m_level]);
	if (TotalsFieldAlreadyThere(node, name, &(*source)[from.m_level]))
		return;

	ibQueryTotalDim moved = std::move((*source)[from.m_level]);
	source->erase(source->begin() + from.m_level);
	into->push_back(std::move(moved));

	// …and a field that came up into the common ladder leaves the nodes — same rule as the arrows.
	if (node == wxNOT_FOUND) {
		for (ibQueryTotalSplit& split : select->m_totalsSplits)
			for (size_t level = split.m_levels.size(); level-- > 0; )
				if (ibQueryDimensionName(split.m_levels[level]).IsSameAs(name, false))
					split.m_levels.erase(split.m_levels.begin() + level);
	}

	FillAll();
	if (m_totalsDimensions != nullptr && m_totalsDimensionModel != nullptr)
		m_totalsDimensions->Select(m_totalsDimensionModel->ItemFor(
			ibQueryNodeRow{ node, static_cast<int>(into->size()) - 1 }, nullptr));
}

// ⭐⭐ ADD A SEPARATOR — a visible node of the totals.
//
// The hidden node has always been there (its levels are `m_totalsBy`); this adds one beside it, and
// groupings are then hung on it exactly the same way. Added EMPTY on purpose: a person adds the node
// first and fills it after, which is why an empty node is a legitimate state and simply writes
// nothing into the query text until something is on it.
//
// It is NAMED AT BIRTH — `Splitter1`, `Splitter2` — because a node is addressed by name (a report's
// walk asks for it, a script asks for it), and something added with no name would have to be named
// before it could be used for anything. The name lands in the ALIAS cell, where it is renamed.
void ibDialogQueryConstructor::OnAddTotalsSplit(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// The first free `SplitterN` — counted past whatever is already there, including names a person
	// typed, so adding never produces a duplicate that would then be refused on rename.
	wxString name;
	for (int at = static_cast<int>(select->m_totalsSplits.size()) + 1; ; ++at) {
		name = wxString::Format(wxT("Splitter%d"), at);
		bool taken = false;
		for (const ibQueryTotalSplit& node : select->m_totalsSplits)
			if (node.m_name.IsSameAs(name, false)) { taken = true; break; }
		if (!taken)
			break;
	}

	ibQueryTotalSplit node;
	node.m_name = name;
	select->m_totalsSplits.push_back(std::move(node));
	select->m_hasTotals = true;
	FillAll();

	// …AND THE CARET GOES ON IT, so the next field added lands where a person just asked for it
	// rather than back on the hidden node. Addressed by COORDINATE, which the tree hands back the
	// same row for however it happens to be laid out.
	if (m_totalsDimensions != nullptr && m_totalsDimensionModel != nullptr) {
		const int added = static_cast<int>(select->m_totalsSplits.size()) - 1;
		m_totalsDimensions->Select(m_totalsDimensionModel->ItemFor(ibQueryNodeRow{ added, wxNOT_FOUND }, nullptr));
	}
}

void ibDialogQueryConstructor::OnRemoveTotalsLine(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	// THE DIMENSION LINE. The aggregates have a delete of their own now that they have a grid of
	// their own — one verb reaching into whichever pane happened to have a selection was how a
	// delete on one side removed a line from the other.
	const ibQueryNodeRow at = SelectedTotalsAt();
	if (at.m_node == wxNOT_FOUND && at.m_level == wxNOT_FOUND)
		return;   // nothing picked — the hidden node itself is not a row

	// ⭐ DELETING A SEPARATOR TAKES ITS GROUP WITH IT (Max, 2026-08-27). The levels hung on it belong
	// to it — there is nowhere for them to go, and quietly moving them onto the hidden node would
	// change the report into a different one without anybody asking for it.
	if (at.IsNodeHeader()) {
		if (static_cast<size_t>(at.m_node) < select->m_totalsSplits.size())
			select->m_totalsSplits.erase(select->m_totalsSplits.begin() + at.m_node);
	}
	else {
		std::vector<ibQueryTotalDim>* levels = LevelsOfNode(select, at.m_node);
		if (levels == nullptr || static_cast<size_t>(at.m_level) >= levels->size())
			return;
		levels->erase(levels->begin() + at.m_level);
	}

	DropTotalsIfLevelless(*select);
	FillAll();
}

// ⚠ A MEASURE WITHOUT A LEVEL IS NOT A MEASURE. `TOTALS SUM(x)` with no `BY` is a clause the
// language does not have — the engine refuses it outright — so the last level leaving takes the
// whole clause with it, measures and all.
//
// The guard used to fire only when BOTH lists were empty, which left exactly the broken state: the
// last level removed, the measures still there, and a query that would not parse from that moment
// on, complaining about a line the author had not touched.
//
// Losing the measures is a real consequence, so it is SAID rather than done quietly — the author is
// the one who decides whether that was what they meant.
void ibDialogQueryConstructor::DropTotalsIfLevelless(ibQuerySelect& select)
{
	// THE OVERALL LEVEL COUNTS. Removing the last dimension while Grand totals is ticked leaves a
	// query that still has a level to count on, so the measures stay — the mirror of the guard on
	// adding one, and it has to read the same way or removing a dimension would silently throw away
	// totals the query can perfectly well produce.
	// ⚠ A SEPARATOR'S LEVELS COUNT TOO. They are levels of the query like any other — hung on a
	// visible node instead of the hidden one — so a report whose groupings all live under separators
	// has plenty to count its measures on, and dropping the totals there would throw away a perfectly
	// good query.
	for (const ibQueryTotalSplit& node : select.m_totalsSplits)
		if (!node.m_levels.empty())
			return;

	if (!select.m_totalsBy.empty() || select.m_totalsOverall)
		return;

	if (!select.m_totalsAggregates.empty()) {
		ibMessageBox(_("The last grouping level is gone, so the totals go with it: they are counted "
		               "PER LEVEL, and there is no level left to count them on."),
			GetTitle(), wxOK | wxICON_INFORMATION, this);
		select.m_totalsAggregates.clear();
	}
	select.m_hasTotals = false;
}

// THE LEVELS APPLY IN ORDER, so their order is a setting — and one moved with the same up/down
// pair the ordering tab uses, because it is the same gesture over the same kind of list.
void ibDialogQueryConstructor::OnMoveTotalsDimension(int delta)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	const ibQueryNodeRow at = SelectedTotalsAt();
	if (select == nullptr)
		return;

	// ⭐⭐ A SEPARATOR MOVES TOO — with its whole group, because the group IS the separator's. The
	// order of the nodes is the order the report prints them in, so arranging them is arranging the
	// report (Max, 2026-08-27). Moving the node moves everything hung on it; nothing is re-parented.
	if (at.IsNodeHeader()) {
		const int from = at.m_node;
		const int to   = from + delta;
		if (from < 0 || to < 0 || static_cast<size_t>(from) >= select->m_totalsSplits.size()
		    || static_cast<size_t>(to) >= select->m_totalsSplits.size())
			return;
		std::swap(select->m_totalsSplits[from], select->m_totalsSplits[to]);
		FillAll();
		if (m_totalsDimensions != nullptr && m_totalsDimensionModel != nullptr)
			m_totalsDimensions->Select(m_totalsDimensionModel->ItemFor(ibQueryNodeRow{ to, wxNOT_FOUND }, nullptr));
		return;
	}

	if (!at.IsLevel())
		return;

	std::vector<ibQueryTotalDim>* levels = LevelsOfNode(select, at.m_node);
	if (levels == nullptr || static_cast<size_t>(at.m_level) >= levels->size())
		return;

	// ⭐⭐ THE ARROWS ONLY REORDER — inside the node the level already belongs to.
	//
	// 🛑 THEY USED TO CARRY IT ACROSS: past the end of one node into the start of the next. That is
	// two different acts under one button — "put this before that" and "this belongs to a different
	// cut now" — and the second one belongs to the MOUSE, where a person says which node they mean by
	// pointing at it (Max, 2026-08-27: the arrows do not move things between nodes, they change the
	// position of what is already there). At the edge they now simply do nothing, which is what an
	// order-changing button should do when there is nowhere left to go.
	const size_t level = static_cast<size_t>(at.m_level);

	// WHERE IT ENDED UP — filled by whichever branch below did the moving, so the caret can follow it
	// afterwards without anybody re-deriving it from row arithmetic.
	ibQueryNodeRow landed = at;

	if (delta < 0 && level > 0) {
		std::swap((*levels)[level], (*levels)[level - 1]);
		landed.m_level = at.m_level - 1;
	}
	else if (delta > 0 && level + 1 < levels->size()) {
		std::swap((*levels)[level], (*levels)[level + 1]);
		landed.m_level = at.m_level + 1;
	}
	else {
		// ⚠ AT THE EDGE OF ITS OWN LIST — nothing happens, and that is the honest answer rather than a
		// missing feature. The separators CONTINUE the common ladder, so they always stand below it:
		// a common level cannot be pushed under a node, because below a node there is no "common"
		// left, only what is inside each branch (Max, 2026-08-27: the splits come after the
		// dimensions — the common ones on top, the splits underneath, and only splits move among
		// splits). Moving a level INTO a node is the mouse's job, where the node is named by pointing
		// at it.
		return;
	}

	// (Nothing changes NODE here any more — the arrows reorder within one, so the "a field that came
	//  up into the common ladder leaves the nodes" rule lives where a level actually changes node:
	//  MoveTotalsLevelTo, which is what the mouse calls.)

	FillAll();

	// ⭐ THE CARET FOLLOWS WHAT MOVED, by COORDINATE. Inside a node it is the neighbouring level; a
	// move across nodes lands at the end of the one above or at the start of the one below — worked
	// out from where it went rather than from a row number, which a tree does not keep still.
	if (m_totalsDimensions != nullptr && m_totalsDimensionModel != nullptr)
		m_totalsDimensions->Select(m_totalsDimensionModel->ItemFor(landed, nullptr));
}


// EDIT THE DIMENSION — the same expression editor. A level is an expression like any other; the
// kind and the name beside it are typed in their own cells.
// ⭐⭐ ONLY A DATE HAS PERIODS — and "has" is CONTAINS (Max): a field whose type merely INCLUDES a
// date among its kinds can be read by periods, because the rows that carry a date are the ones a
// calendar scale is about. Asked of the field's own type, which the model already carries; a list of
// field names kept here would be a second answer to a question the metadata already answers.
//
// Unknown type = allowed, the same line the join-suggestion code takes: do not pretend to know
// better than the engine, which refuses in its own words if it comes to that.
bool ibDialogQueryConstructor::LevelIsDated(const ibQueryTotalDim& dim) const
{
	const ibQueryTotalField* head = dim.Head();
	if (head == nullptr || !head->m_expr)
		return false;
	// A computed level (`YEAR(Date) * 100 + …`) is not asked: its type is the engine's to work out,
	// and a panel that guessed would offer periodicity where the engine may refuse it.
	if (head->m_expr->m_kind != ibQueryAstExprKind::Column || head->m_expr->m_path.empty())
		return false;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return false;

	const ibSourceMetaDataScope resolveAgainst(m_metaData);
	const ibQueryConstructorField field =
		m_model.FieldOfPath(*select, head->m_expr->m_path, m_package, m_statement);
	return !field.m_type.IsOk() || field.m_type.ContainType(g_valueDateCLSID);
}

// THE PANEL WRITES THE LEVEL THE WAY A PERSON WOULD HAVE TYPED IT: the field is composed as TEXT and
// read back by ibQueryParser::ParseTotalsField — the same pair the cell above edits by. Reaching into
// `m_periods` directly would be a second road into one field, and the two would drift the first time
// the language grew a word.
void ibDialogQueryConstructor::ApplyTotalsPeriods()
{
	if (!CanEdit() || m_byPeriods == nullptr || m_periodUnit == nullptr
	    || m_periodFrom == nullptr || m_periodTo == nullptr)
		return;

	const ibQuerySelectPtr select = Current();
	// THE LEVEL THE CARET IS ON — whichever node it hangs on. A periodicity is a property of a
	// FIELD, so it applies to a level of a separator exactly as it does to one of the hidden node.
	const ibQueryNodeRow at = SelectedTotalsAt();
	std::vector<ibQueryTotalDim>* levels = LevelsOfNode(select, at.m_node);
	if (select == nullptr || !at.IsLevel() || levels == nullptr
	    || static_cast<size_t>(at.m_level) >= levels->size())
		return;

	ibQueryTotalDim& dim = (*levels)[static_cast<size_t>(at.m_level)];
	const ibQueryTotalField* head = dim.Head();
	if (!dim.IsSingleField() || head == nullptr || !head->m_expr)
		return;

	const bool wanted = m_byPeriods->GetValue();
	// Switched off over a level that never had a periodicity: there is nothing to remove, and
	// rewriting the field to say the same thing would be a change nobody made. (WHETHER anything was
	// typed in the bounds is answered where the typing happens — see m_periodBoundsEdited.)
	if (!wanted && head->m_periods == nullptr)
		return;

	wxString text = ibRenderQueryExpr(*head->m_expr);
	if (wanted) {
		// ⚠ NO UNFOLD BESIDE A PERIODICITY. A hierarchy walks a parent chain and a period walks a
		// calendar; the engine refuses the pair, so the panel does not write one — turning periods ON
		// is what drops it, and turning them off restores what the level had.
		const int unitAt = m_periodUnit->GetSelection();
		const wxString unit = unitAt >= 0 && static_cast<size_t>(unitAt) < ibPeriodUnits().size()
			? ibPeriodUnits()[static_cast<size_t>(unitAt)].second
			: ibPeriodUnitWord(ibTotalsPeriod::Month);

		wxString from = m_periodFrom->GetValue(); from.Trim(true).Trim(false);
		wxString to   = m_periodTo->GetValue();   to.Trim(true).Trim(false);

		text += wxT(" ") + ibQueryKeywordText(ibQueryKeyword::Periods) + wxT("(") + unit;
		// A bound left out is "from the data", so it is written as ABSENT rather than as a guess —
		// and an upper bound with no lower one keeps the comma that holds its place, exactly as the
		// renderer writes it.
		if (!from.IsEmpty())     text += wxT(", ") + from;
		else if (!to.IsEmpty())  text += wxT(", ");
		if (!to.IsEmpty())       text += wxT(", ") + to;
		text += wxT(")");
	}
	else if (head->m_unfold == ibQueryDimUnfold::Hierarchy
	      || head->m_unfold == ibQueryDimUnfold::HierarchyOnly) {
		text += wxT(" ") + ibQueryKeywordText(head->m_unfold == ibQueryDimUnfold::Hierarchy
			? ibQueryKeyword::Hierarchy : ibQueryKeyword::HierarchyOnly);
	}

	try {
		ibQueryParser parser;
		ibQueryTotalField parsed = parser.ParseTotalsField(text);
		dim.m_fields.clear();
		dim.m_fields.push_back(std::move(parsed));
		// A LEVEL WITH A PERIODICITY IS A TOTALS QUERY, exactly as a level is — the same rule the
		// grand-totals box follows, so ticking the box is enough to have asked for one.
		select->m_hasTotals = true;
	}
	catch (const ibCoreException& error) {
		// The engine's own words, and then the panel goes back to what the level actually says — a
		// refused edit must not leave the window describing a query that does not exist.
		ShowEngineError(error.GetErrorDescription());
		FillTotalsPeriods();
		return;
	}
	FillAll();

	// ⚠ AND THE CARET GOES BACK ON THE LEVEL. FillAll refills every model, and a virtual model's
	// refill is a Reset — which clears the selection. The panel belongs to the SELECTED level, so
	// without this the first click into it would be the last one that worked: the box would tick,
	// the level would lose its selection, and everything below would go grey.
	if (m_totalsDimensions != nullptr && m_totalsDimensionModel != nullptr)
		m_totalsDimensions->Select(m_totalsDimensionModel->ItemFor(at, nullptr));
	FillTotalsPeriods();
}

void ibDialogQueryConstructor::OnEditTotalsDimension(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	const ibQueryNodeRow at = SelectedTotalsAt();
	std::vector<ibQueryTotalDim>* levels = LevelsOfNode(select, at.m_node);
	if (select == nullptr || !at.IsLevel() || levels == nullptr
	    || static_cast<size_t>(at.m_level) >= levels->size())
		return;   // a separator has no expression to edit — what it holds is a name

	// THE EXPRESSION EDITOR EDITS ONE EXPRESSION, so it opens on the level's HEAD field. A level of
	// several fields is composed in its cell, where they are written as a list; here the head is
	// what the editor was raised for.
	ibQueryTotalField* head = (*levels)[static_cast<size_t>(at.m_level)].Head();
	ibDialogQueryExpression dialog(this, _("Grouping level"), TotalsFields(),
		head != nullptr ? head->m_expr : ibQueryAstExprPtr(), m_metaData, m_readOnly);
	if (dialog.ShowModal() != wxID_OK)
		return;

	ibQueryAstExprPtr edited = dialog.GetExpression();
	if (!edited) {
		// AN EMPTIED EXPRESSION REMOVES THE LEVEL — from whichever node it hung on.
		levels->erase(levels->begin() + at.m_level);
		DropTotalsIfLevelless(*select);
	}
	else if (ibQueryTotalField* editedHead = (*levels)[static_cast<size_t>(at.m_level)].Head()) {
		editedHead->m_expr = edited;
	}
	FillAll();
}

// (The unfold used to be CYCLED by a button — press it three times to get back where you were.
// It is a registered enumeration, so its cell is a CHOICE over the three words the language has;
// the cycling handler is gone rather than left as a second way to set the same thing.)

// ===========================================================================
//  Unions
// ===========================================================================

void ibDialogQueryConstructor::OnAddUnionBranch(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	// ⚠ THE STATEMENT OWNS THE BRANCHES, not the branch the tabs are on. Asked of Current(), a second
	// "Add" — made while the first new branch was still selected — hung a union INSIDE that branch.
	const ibQuerySelectPtr select = StatementSelect();
	if (select == nullptr)
		return;

	// ⭐ A BRANCH IS A TAB, NOT A SECOND WINDOW. It used to open a nested constructor and add the
	// branch only if that window was accepted — so "add a branch" meant "fill a whole query now, in
	// a dialog on top of a dialog", and cancelling it left nothing behind. A branch is part of THIS
	// query: it appears beside the others and is edited where every other query is edited.
	//
	// Empty rather than `SELECT *`: a star has no field list to line up, and lining fields up is the
	// entire reason a union has a tab of its own.
	ibQuerySelectPtr branch = std::make_shared<ibQuerySelect>();
	select->m_unions.push_back(branch);

	// And the tabs land on it — adding something and being left looking at what you had is the
	// gesture nobody reads as "it worked".
	m_unionBranch = static_cast<int>(select->m_unions.size()) - 1;
	FillAll();
}

void ibDialogQueryConstructor::OnEditUnionBranch(wxCommandEvent&)
{
	const ibQuerySelectPtr select = StatementSelect();   // the rows of the grid are the statement's branches
	if (select == nullptr)
		return;
	const long row = (m_unionModel != nullptr && m_unions != nullptr)
		? static_cast<long>(m_unionModel->GetRow(m_unions->GetSelection())) : -1;
	if (row <= 0)
		return;   // row 0 is this query — it is edited on the tabs, not in a second window

	const size_t index = static_cast<size_t>(row) - 1;
	if (index >= select->m_unions.size())
		return;

	ibQuerySelectPtr branch = select->m_unions[index];
	// A UNION BRANCH is the same case: the order and the totals belong to the whole union, stated
	// once on the statement that owns it, never on a branch inside it.
	if (ibShowQueryConstructorFor(this, branch, m_metaData, m_readOnly,
	                              m_exclude | ibQueryExclude_Totals | ibQueryExclude_Order)) {
		select->m_unions[index] = branch;
		FillAll();
	}
}

void ibDialogQueryConstructor::OnRemoveUnionBranch(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = StatementSelect();   // the rows of the grid are the statement's branches
	if (select == nullptr)
		return;
	const long row = (m_unionModel != nullptr && m_unions != nullptr)
		? static_cast<long>(m_unionModel->GetRow(m_unions->GetSelection())) : -1;
	if (row <= 0)
		return;
	const size_t index = static_cast<size_t>(row) - 1;
	if (index >= select->m_unions.size())
		return;
	select->m_unions.erase(select->m_unions.begin() + static_cast<long>(index));
	// The tabs stay on what they were showing: back on the statement if that branch is gone, one
	// place up if a branch before it went.
	if (m_unionBranch == static_cast<int>(index))
		m_unionBranch = -1;
	else if (m_unionBranch > static_cast<int>(index))
		--m_unionBranch;
	FillAll();
}

// A NEW BRANCH IS USUALLY THE LAST ONE, ALTERED — same tables, one condition different. Starting
// from a copy is the gesture that makes a union of five near-identical selects bearable; starting
// from a blank makes it five times the same typing.
void ibDialogQueryConstructor::OnCopyUnionBranch(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = StatementSelect();
	if (select == nullptr)
		return;
	const long row = (m_unionModel != nullptr && m_unions != nullptr)
		? static_cast<long>(m_unionModel->GetRow(m_unions->GetSelection())) : -1;
	if (row < 0)
		return;

	// Row 0 is THIS query, and copying it is the ordinary case: "another branch like the one I have
	// already written". A DEEP clone, through the engine's own cloner — a shallow copy would share
	// expression nodes between two branches and edit both at once.
	const ibQuerySelectPtr source = row == 0
		? select
		: (static_cast<size_t>(row) - 1 < select->m_unions.size() ? select->m_unions[row - 1] : nullptr);
	if (source == nullptr)
		return;

	ibQuerySelectPtr copy = ibQueryRewrite::Clone(*source);
	if (!copy)
		return;
	copy->m_unions.clear();     // a branch has no branches of its own
	copy->m_intoTemp.clear();   // and it materialises nothing: that belongs to the statement
	copy->m_ontoName.clear();   // nor does a branch name a result — the statement's result is one
	copy->m_indexBy.clear();

	// ⚠ AND NEITHER THE ORDERING NOR THE TOTALS COME WITH IT. They read as part of the select they
	// are written on, but they belong to the WHOLE union: the text carries one trailing `ORDER BY`
	// after the last branch, and one `TOTALS`. A branch that kept its own rendered them a second time
	// in the middle of the union, and the engine stopped at the first of them —
	//     Query syntax error at line 56: unexpected text after the query
	// — over a query the author had done nothing to but press Copy.
	copy->m_orderBy.clear();
	ibQueryDropTotals(*copy);
	select->m_unions.push_back(copy);
	FillAll();
}

// THE FIRST BRANCH DECIDES THE RESULT'S SHAPE, so moving one into first place is a real edit and
// not a re-ordering of a list. Row 0 is this query's own core; exchanging it with a branch swaps
// the two queries and leaves the branch LIST where it is, because the list belongs to the
// statement rather than to whichever core is currently first.
void ibDialogQueryConstructor::OnMoveUnionBranch(int delta)
{
	if (!CanEdit())
		return;

	const ibQuerySelectPtr select = StatementSelect();
	if (select == nullptr || m_unionModel == nullptr || m_unions == nullptr)
		return;
	const long row = static_cast<long>(m_unionModel->GetRow(m_unions->GetSelection()));
	const long target = row + delta;
	const long count = static_cast<long>(select->m_unions.size()) + 1;
	if (row < 0 || target < 0 || row >= count || target >= count)
		return;

	if (row > 0 && target > 0) {
		std::swap(select->m_unions[row - 1], select->m_unions[target - 1]);
	}
	else {
		// One of the two IS the statement's own core. Exchange everything except the branch list —
		// and except the "keep duplicates" flag, which describes the JOIN AT A POSITION rather than
		// the query, so it stays with the position.
		const size_t index = static_cast<size_t>(row > 0 ? row : target) - 1;
		ibQuerySelect& branch = *select->m_unions[index];

		std::vector<ibQuerySelectPtr> branches;
		branches.swap(select->m_unions);          // the list belongs to the STATEMENT, not to a core
		const bool keepAll = branch.m_unionAll;
		std::swap(*select, branch);
		select->m_unions.swap(branches);
		branch.m_unionAll = keepAll;
		select->m_unionAll = false;               // the first branch is attached by nothing
	}

	m_unionBranch = static_cast<int>(target) - 1;
	FillAll();
}

// THE MAP'S ROWS ARE THE OUTPUT FIELDS — the first branch's projections, which is what a union
// returns. So deleting a row deletes that projection, and the other branches simply stop being
// lined up against a field that no longer exists.
void ibDialogQueryConstructor::OnRemoveUnionField(wxCommandEvent&)
{
	if (!CanEdit() || m_unionFieldModel == nullptr || m_unionFields == nullptr)
		return;

	const ibQuerySelectPtr select = StatementSelect();
	const long row = static_cast<long>(m_unionFieldModel->GetRow(m_unionFields->GetSelection()));
	if (select == nullptr || row < 0 || static_cast<size_t>(row) >= select->m_projections.size())
		return;

	select->m_projections.erase(select->m_projections.begin() + row);
	if (select->m_projections.empty())
		select->m_selectAll = true;   // a query with no named fields reads every one of them
	FillAll();
}

void ibDialogQueryConstructor::OnMoveUnionField(int delta)
{
	if (!CanEdit() || m_unionFieldModel == nullptr || m_unionFields == nullptr)
		return;

	const ibQuerySelectPtr select = StatementSelect();
	const long row = static_cast<long>(m_unionFieldModel->GetRow(m_unionFields->GetSelection()));
	const long target = row + delta;
	if (select == nullptr || row < 0 || target < 0
	    || static_cast<size_t>(row) >= select->m_projections.size()
	    || static_cast<size_t>(target) >= select->m_projections.size())
		return;

	std::swap(select->m_projections[row], select->m_projections[target]);
	FillAll();
	m_unionFields->Select(m_unionFieldModel->GetItem(static_cast<unsigned int>(target)));
}


// ===========================================================================
//  Advanced
// ===========================================================================

void ibDialogQueryConstructor::OnAdvancedChanged(wxCommandEvent&)
{
	if (!CanEdit())
		return;

	if (m_filling)
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	select->m_distinct  = m_distinct->GetValue();
	select->m_allowed   = m_allowed->GetValue();
	select->m_top       = m_useTop->GetValue() ? m_topCount->GetValue() : 0;

	m_topCount->Enable(m_useTop->GetValue());

	FillPackage();
	FillPreview();
}

