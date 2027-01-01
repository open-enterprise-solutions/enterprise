////////////////////////////////////////////////////////////////////////////
//	Description : The query constructor - AST -> tabs (which statement, and what each pane shows)
//	              (queryConstructor.h)
////////////////////////////////////////////////////////////////////////////

#include "queryConstructorInternal.h"
#include "frmclient/win/picture.h"   // ibProtocolPicture — a kind's picture, as the server named it
#include "frmclient/backend/backend_picture.h"   // ibBackendPicture::GetPictureAsIcon — a field's picture made an icon of this tree's
#include "deskgui/univ/ctrl/treeCtrl.h"
#include "deskgui/univ/panel.h"
#include "deskgui/univ/messageDialog.h"

using namespace queryctor;

// ===========================================================================
//  The AST being edited
// ===========================================================================

// THE STATEMENT'S OWN SELECT — the one that owns the union branches and the INTO.
ibQuerySelectPtr ibDialogQueryConstructor::StatementSelect() const
{
	if (m_statement >= m_package.m_statements.size())
		return nullptr;
	// A LOCK's is the one it holds by — its tables, links and conditions are edited on the same tabs a query's are.
	const ibQueryAstStatement& statement = m_package.m_statements[m_statement];
	if (statement.IsLock())
		return statement.m_lock->m_select;
	// A DROP statement has no select — the tabs show nothing, correctly.
	return statement.m_select;
}

// WHAT THE TABS EDIT. Normally the statement itself; when a union BRANCH is selected on the strip
// down the right edge, that branch — because a branch is a query with its own tables, conditions
// and ordering, and the only sane way to edit one is with the same tabs that edit any other query.
ibQuerySelectPtr ibDialogQueryConstructor::Current() const
{
	ibQuerySelectPtr select = StatementSelect();
	if (select == nullptr || m_unionBranch < 0)
		return select;
	return static_cast<size_t>(m_unionBranch) < select->m_unions.size()
		? select->m_unions[static_cast<size_t>(m_unionBranch)]
		: select;
}

std::vector<ibQuerySource*> ibDialogQueryConstructor::CurrentSources() const
{
	std::vector<ibQuerySource*> out;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return out;
	out.push_back(&select->m_from);
	for (ibQueryAstJoin& join : select->m_joins)
		out.push_back(&join.m_source);
	return out;
}

std::vector<ibQueryConstructorField> ibDialogQueryConstructor::AvailableFields() const
{
	std::vector<ibQueryConstructorField> out;
	const std::vector<ibQuerySource*> sources = CurrentSources();
	// ⚠ ALWAYS QUALIFIED — `Catalog1.Code`, never a bare `Code`, even with one table in the query.
	//
	// A bare name is unambiguous only until a SECOND table joins, and at that moment every field
	// written before it becomes ambiguous at once — the engine refuses the query and the author is
	// shown an error about fields they did not touch, for a reason that happened elsewhere. The
	// alias exists to be used; writing the full path from the first field on means adding a table
	// never invalidates what is already there.
	const bool qualify = true;

	for (const ibQuerySource* source : sources) {
		if (source == nullptr)
			continue;
		if (source->m_name.empty() && !source->m_subquery)
			continue;
		// ONE table needs no prefix; several do, and the prefix is what the query writes.
		std::vector<ibQueryConstructorField> fields = qualify
			? m_model.GetQualifiedFields(*source, m_package, m_statement)
			: m_model.GetFields(*source, m_package, m_statement);
		out.insert(out.end(), fields.begin(), fields.end());
	}
	return out;
}

// ⭐⭐ TOTALS ARE TAKEN OVER THE RESULT — `TOTALS COUNT(IsFolder) BY PredefinedName` names its columns, the BY and
// the figure alike. The tab offered them and its cell wrote them, while the expression window behind the cell's
// "..." was handed the tables' qualified fields: it offered `Counterparties.IsFolder` and refused `IsFolder` as
// "not a field of this query" (2026-11-07). One list for the three.
std::vector<ibQueryConstructorField> ibDialogQueryConstructor::TotalsFields() const
{
	std::vector<ibQueryConstructorField> out;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return out;

	// ⭐ AND EACH RESULT FIELD KEEPS WHAT IT IS. Built from a name alone, these rows carried no type and no
	// reference — so the picker had nothing to unfold and drew every one of them as a plain field, including the
	// references. The description is taken from the SOURCE field it stands for, which is the same answer the
	// other tabs show.
	const std::vector<ibQueryConstructorField> available = AvailableFields();
	for (const ibQueryProjection& projection : select->m_projections) {
		if (projection.m_star)
			continue;   // `T.*` names no field of its own here: its fields are the source's
		ibQueryConstructorField field;
		const wxString written = projection.m_expr ? ibRenderQueryExpr(*projection.m_expr) : ibString();
		wxString shown = ibQueryOutputName(projection);
		if (shown.IsEmpty())
			shown = written;
		if (shown.IsEmpty())
			continue;
		// ⭐ THE ALIAS IS BOTH THE LABEL AND THE PATH — a total is taken over the RESULT, and the result calls this
		// field by its alias. With a union that is the ONLY name it has: `Catalog1.Parent` is a path into branch
		// one, which branch two need not carry at all, while the alias is what every branch is lined up under.
		//
		// This row used to carry the SOURCE path, because the engine resolved a TOTALS dimension against the tables
		// and nothing else — a shim in the dialog standing in for a missing resolution. The lowering looks the
		// leading segment up among the output names now (queryLowering.cpp, `throughAlias`), so a dot-walk from an
		// alias — `Parent.Description` — reaches the same column the qualified path did.
		field.m_name         = shown;
		field.m_presentation = shown;

		// A plain column stands for a field of a table, and that field knows its type, its picture and whether it
		// can be walked into. An expression stands for nothing but itself and stays a leaf.
		if (projection.m_expr && projection.m_expr->m_kind == ibQueryAstExprKind::Column)
			for (const ibQueryConstructorField& source : available)
				if (source.m_name.IsSameAs(written, false)) {
					field.m_reference       = source.m_reference;
					field.m_referenceClsid  = source.m_referenceClsid;
					field.m_type            = source.m_type;
					field.m_picture         = source.m_picture;
					break;
				}
		// …and a figure answers with a number - the least and the greatest, with what they are taken of.
		if (projection.m_expr && projection.m_expr->m_kind == ibQueryAstExprKind::Func && ibIsAggregateKeyword(projection.m_expr->m_func)) {
			const ibQueryAstExprPtr& of = projection.m_expr->m_arg;
			if (projection.m_expr->m_func != ibQueryKeyword::Min && projection.m_expr->m_func != ibQueryKeyword::Max)
				field.m_type.SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
			else if (of && of->m_kind == ibQueryAstExprKind::Column)
				field.m_type = m_model.TypeOfPath(*select, of->m_path, m_package, m_statement);
		}
		out.push_back(std::move(field));
	}

	// ⭐ …THEN THE TABLES, BY THE BARE NAME. A total over a field the result does not carry is still allowed: it
	// goes in by NAME, and the lowering resolves it against the sources when no output field claims it (Max,
	// 2026-08-22: a table's path is no word of totals).
	for (const ibQuerySource* source : CurrentSources()) {
		if (source == nullptr || (source->m_name.empty() && !source->m_subquery))
			continue;
		const std::vector<ibQueryConstructorField> fields = m_model.GetFields(*source, m_package, m_statement);
		out.insert(out.end(), fields.begin(), fields.end());
	}
	return out;
}

// ⭐ A CONDITION OVER A FIGURE IS WRITTEN WITH THE FOLD (#873). `SUM(Products.Price) > &Price` is a HAVING — the rule
// (ibQuerySortConditionsByFold) puts it there — and the engine takes in it whatever a WHERE takes. The tab offered the
// tables' fields alone, so the one gesture it has wrote a row filter, and a condition over a figure had to be typed.
std::vector<ibQueryConstructorField> ibDialogQueryConstructor::ConditionFields() const
{
	std::vector<ibQueryConstructorField> out;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return out;

	// A figure is a projection that FOLDS — the engine's question (ibQueryMentionsAggregate), so `SUM(A) + SUM(B)` is
	// one as well as `SUM(A)`, and a window, which folds nothing, is not. It is called what the result calls it; a fold
	// nobody named is shown as it is written.
	for (const ibQueryProjection& projection : select->m_projections) {
		if (projection.m_star || !ibQueryMentionsAggregate(projection.m_expr))
			continue;
		ibQueryConstructorField field;
		field.m_name         = ibRenderQueryExpr(*projection.m_expr);
		field.m_presentation = ibQueryOutputName(projection);
		if (field.m_presentation.IsEmpty())
			field.m_presentation = field.m_name;
		out.push_back(std::move(field));
	}

	const std::vector<ibQueryConstructorField> tables = AvailableFields();
	out.insert(out.end(), tables.begin(), tables.end());
	return out;
}

wxString ibDialogQueryConstructor::ChooseField(const wxString& title)
{
	// A totals level is what this asks for, nothing else does — so the result's names, not the tables' paths
	const std::vector<ibQueryConstructorField> fields = TotalsFields();
	if (fields.empty()) {
		ibMessageBox(_("Choose a table first: the fields come from the tables the query reads."),
			title, wxOK | wxICON_INFORMATION, this);
		return wxEmptyString;
	}

	wxArrayString labels;
	for (const ibQueryConstructorField& field : fields)
		labels.Add(field.m_presentation);

	const int index = ibGetSingleChoiceIndex(_("Field"), title, labels, this);
	return index >= 0 ? fields[static_cast<size_t>(index)].m_name : ibString();
}

// ===========================================================================
//  Fill — AST -> tabs
// ===========================================================================

// EVERY GRID OF THE WINDOW, in one list — what a refill keeps the place of (FillAll) and what OK writes the
// open cell of (FinishCellEditing). A grid added tomorrow joins both by joining this.
std::vector<ibDataViewCtrl*> ibDialogQueryConstructor::Grids() const
{
	return { m_fields, m_links, m_conditions, m_grouping, m_aggregates, m_order,
	         m_indexFields, m_totalsAggregates, m_totalsDimensions, m_unions, m_unionFields,
	         m_selectionLinks };
}

// ⚠ THE CELL STILL OPEN IS WRITTEN BEFORE THE WINDOW ANSWERS. A cell whose editor is a list and a "..."
// in one panel (the link condition, a totals expression) loses the focus from the list, not from the
// panel, when OK is pressed — the grid never hears the edit end and the window closes over it. The
// temporary table's window lost a type that way (2026-09-28).
void ibDialogQueryConstructor::FinishCellEditing()
{
	for (ibDataViewCtrl* grid : Grids())
		if (grid != nullptr)
			grid->FinishEditing();
}

void ibDialogQueryConstructor::FillAll()
{
	CompleteGrouping();

	// ONE FRAME. Every edit refills every tab — that is what keeps the views from drifting — but
	// without this the user watches nine lists empty and refill one after another, and the window
	// looks like it is thinking rather than answering. Freeze holds the paint until it is all done.
	//
	// The event handler goes quiet with it: filling a list raises selection events, and a handler
	// that runs mid-refill reads half-rebuilt state. (m_filling guards the same thing from the
	// other side — belt and braces, because a control that ignores Freeze still cannot slip past
	// the flag.)
	Freeze();
	SetEvtHandlerEnabled(false);

	// The statement the tabs are on may be gone — a LINK statement goes when its last relation does
	// (ibQueryResectionLinks) — so the choice is kept inside the package before anything reads it.
	if (!m_package.m_statements.empty() && m_statement >= m_package.m_statements.size())
		m_statement = m_package.m_statements.size() - 1;

	// ⚠ NOTHING THAT DOES NOT RESOLVE IS THROWN AWAY HERE ANY MORE.
	//
	// This used to run PruneUnresolved before anything was shown, so a field whose table had been
	// deleted — or a name with a typo in it — simply vanished from the query. Worse, the verdict
	// line under the text is filled AFTERWARDS, by asking the engine about the already-tidied
	// package: it therefore always answered "the engine reads this query", while the work had
	// quietly lost a column. Silence plus a clean bill of health is the one combination that
	// teaches a person to trust a window that is wrong.
	//
	// The rule now: WHAT IS WRITTEN STAYS WRITTEN, and the engine SAYS what is wrong with it —
	// its own words, its own position (AskEngine → CheckNames, inside the metadata scope). A
	// broken query must read as broken.
	//
	// ⭐ AND NOTHING IS REMOVED AT ALL ANY MORE. A table with no link and no field of its own used to
	// be swept away on OK as an unfinished gesture. That reading died with the decision that a
	// PRODUCT is a sentence: `FROM A, B` says "multiply these", and "I added a table and changed my
	// mind" is the SAME AST. The two cannot be told apart, so guessing meant silently changing how
	// many rows a query returns — the one thing this window must never do. Deleting a table the
	// author no longer wants is one click; a result quietly divided by the row count of another
	// table is found a week later, on the numbers.

	// ⭐ EVERY GRID KEEPS ITS PLACE.
	//
	// A refill Resets every model, and a Reset clears the control's selection — so after ANY edit
	// there was no selected row, and the verb that came next had nothing to work on. From outside
	// that is "I cannot delete the condition": the Delete button was fine, the row under it was gone.
	//
	// A virtual list model's item IS its row (id = row + 1), so keeping the item and putting it back
	// is the whole of it — no bookkeeping, no per-grid code. A row that the edit removed is not
	// re-selected: the count is asked first, because selecting a row that no longer exists is how a
	// grid starts answering questions about nothing.
	// ⚠ AND THE SELECTION-LINKS GRID IS ONE OF THEM. It was added a fortnight after this list and did
	// not join it, so it alone lost its row on every edit — which from outside is "it saves every
	// other time" (Max, 2026-08-27, on a filled link row): the click after an edit spends itself
	// re-selecting the row the Reset deselected, and only the one after that edits. A grid missing
	// from here has no symptom of its own; it inherits this one.
	const std::vector<ibDataViewCtrl*> grids = Grids();
	std::vector<ibDataViewItem> kept;
	kept.reserve(grids.size());
	for (ibDataViewCtrl* grid : grids)
		kept.push_back(grid != nullptr ? grid->GetSelection() : ibDataViewItem());

	m_filling = true;
	FillPackage();
	FillTables();
	// AFTER the tables, because what there is to choose from depends on which tables are in.
	FillFieldSources();
	FillLinks();
	FillConditions();
	FillOrder();
	FillIndex();
	FillGrouping();
	FillTotals();
	FillUnions();
	FillAdvanced();
	m_filling = false;
	FillPreview();

	for (size_t i = 0; i < grids.size(); ++i) {
		if (grids[i] == nullptr || !kept[i].IsOk())
			continue;
		const ibDataViewVirtualListModel* model =
			dynamic_cast<const ibDataViewVirtualListModel*>(grids[i]->GetModel());
		if (model == nullptr || model->GetRow(kept[i]) >= model->GetCount())
			continue;   // the row this was standing on is gone — leave nothing selected rather than something else
		grids[i]->Select(kept[i]);
	}

	SetEvtHandlerEnabled(true);
	Thaw();
}

void ibDialogQueryConstructor::FillPackage()
{
	// THE MODEL IS THE FILL — it reads the package on every paint, so telling it how many rows there
	// are IS refreshing the list. Nothing is copied out of the AST into the control.
	m_statementModel->SetRowCount(static_cast<unsigned int>(m_package.m_statements.size()));
	if (m_statement < m_package.m_statements.size())
		m_statements->Select(m_statementModel->GetItem(static_cast<unsigned int>(m_statement)));

	// THE BATCH STRIP — one tab per statement, rebuilt only when the count changed (a notebook
	// re-made on every refill flickers, and its own selection event would come back round as an
	// edit — the same rule the branch strip and the tab set both hold to).
	if (m_batchStrip != nullptr) {
		const size_t statements = m_package.m_statements.size();
		if (m_batchStrip->GetPageCount() != statements) {
			m_batchStrip->DeleteAllPages();
			for (size_t i = 0; i < statements; ++i)
				m_batchStrip->AddPage(new ibPanel(m_batchStrip),
					ibString::Format(_("Query %u"), static_cast<unsigned int>(i + 1)));
		}
		if (m_statement < statements && m_batchStrip->GetSelection() != static_cast<int>(m_statement))
			m_batchStrip->SetSelection(static_cast<int>(m_statement));
	}

	const ibQueryAstStatement* statement = m_statement < m_package.m_statements.size()
		? &m_package.m_statements[m_statement] : nullptr;

	// The KIND, read back off the statement — which is where it lives; the control is a view of it.
	const int kind = statement == nullptr ? 0
		: statement->IsDrop() ? 2
		: statement->IsLock() ? 4
		: (statement->m_select && !statement->m_select->m_intoTemp.IsEmpty()) ? 1
		: (statement->m_select && !statement->m_select->m_ontoName.IsEmpty()) ? 3 : 0;

	if (m_queryKind != nullptr)
		m_queryKind->SetSelection(kind);
	if (m_tempName != nullptr) {
		m_tempName->ChangeValue(statement == nullptr ? ibString()
			: statement->IsDrop() ? statement->m_dropTemp
			: statement->IsLock() || statement->m_select == nullptr ? ibString()
			: (kind == 3 ? statement->m_select->m_ontoName : statement->m_select->m_intoTemp));
		m_tempName->Enable(kind != 0 && kind != 4);   // the name is asked only by the kinds that need one: a lock has none
	}

	SyncNotebookPages();
}

// The tab set follows what the statement IS. A drop has no query, so the query tabs are not there
// — its select is KEPT behind the scenes, so switching the kind back brings the query with it
// rather than a blank.
// HOW MANY SELECTIONS THIS PACKAGE HAS NAMED — the whole package, not only what precedes the
// current statement: the tab is about the package, and a name declared below is still a name the
// author is working with.
size_t ibDialogQueryConstructor::NamedResultCount() const
{
	size_t count = 0;
	for (const ibQueryAstStatement& statement : m_package.m_statements)
		if (statement.m_select && !statement.m_select->m_ontoName.IsEmpty())
			++count;
	return count;
}

void ibDialogQueryConstructor::SyncNotebookPages()
{
	if (m_notebook == nullptr)
		return;

	const ibQueryAstStatement* statement = m_statement < m_package.m_statements.size()
		? &m_package.m_statements[m_statement] : nullptr;
	const bool isDrop = statement != nullptr && statement->IsDrop();
	const bool isLock = statement != nullptr && statement->IsLock();

	// How many tables the query actually reads — the Links tab exists only from the second one.
	// Only a statement that MATERIALISES its result has a table to index.
	const bool makesTempTable = statement != nullptr && !statement->IsDrop()
		&& statement->m_select && !statement->m_select->m_intoTemp.IsEmpty();

	size_t tableCount = 0;
	for (const ibQuerySource* source : CurrentSources())
		if (source != nullptr && (!source->m_name.empty() || source->m_subquery))
			++tableCount;

	// WHICH TABS THIS STATEMENT SHOULD HAVE.
	std::vector<const Page*> wanted;
	for (const Page& page : m_pages) {
		if (page.m_queryPage && isDrop)
			continue;
		if (page.m_refusedByLock && isLock)
			continue;   // a lock selects no fields — nothing to group, order, total or unite
		if (page.m_needsTwoTables && tableCount < 2)
			continue;   // a join is a relation BETWEEN two sources
		if (page.m_needsTempTable && !makesTempTable)
			continue;   // only a table this statement makes can be indexed
		if (page.m_refusedByTempTable && makesTempTable)
			continue;   // a temp table is flat; TOTALS yields a tree, and the parser refuses the pair
		// ⭐ THE LINKS ARE THE PACKAGE'S, like the batch beside them (Max, 2026-08-21: the links are
		// common, exactly as the batch is, and the tab shows once the package has two or more named
		// tables). So the count is the PACKAGE's names, not what the statement you
		// happen to stand in can see: a link relates two named results, and with fewer than two the
		// tab would be a control over nothing.
		//
		// ⚠ And it is the ADDING that counts differently: the READER is the statement you stand in,
		// so it needs ONE other name, not two (see OnSelectionLinkAdd).
		if (page.m_needsNamedResults && NamedResultCount() < 2)
			continue;
		if (page.m_excludeBit != 0 && (m_exclude & page.m_excludeBit) != 0)
			continue;   // the host owns this setting itself - see ibQueryConstructorExclude
		if (page.m_title == _("Query batch") && m_subQuery)
			continue;   // a sub-query is not a package
		wanted.push_back(&page);
	}

	// ⚠⚠ A PAGE THAT IS NOT IN THE NOTEBOOK MUST BE HIDDEN. This is THE `Fielbles and fields` bug,
	// and it was never the font and never the repaint.
	//
	// Every page window is built in the constructor as a CHILD of the notebook. A child that was
	// never added — or that `RemovePage` detached, because RemovePage detaches without hiding —
	// stays a plain visible child sitting at its default position, (0, 0). That is the top-left
	// corner of the notebook, which is exactly where the TAB STRIP is. So the Index page (normally
	// absent: only a statement that makes a temp table can be indexed) was painting its own left
	// label, `Fields`, straight over the first tab's caption, `Tables and fields`. Overlay the two
	// and you get `Fielbles and fields` — letter for letter.
	//
	// Hiding is therefore not tidiness. It is the difference between "this page is not shown" and
	// "this page is drawn on top of the window's chrome".
	for (const Page& page : m_pages) {
		const bool keep = std::find(wanted.begin(), wanted.end(), &page) != wanted.end();
		if (!keep && page.m_window != nullptr)
			page.m_window->Hide();
	}

	// ⭐ A LOCK'S FIRST TAB SAYS WHAT IT IS — the tables it holds (Max, 2026-11-26: "Locked tables"). A tab already in
	// place is captioned again here, before the early-out: the set may stay the same for it.
	const auto captionOf = [isLock](const Page& page) {
		return isLock && !page.m_lockTitle.IsEmpty() ? page.m_lockTitle : page.m_title;
	};
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i)
		for (const Page* page : wanted)
			if (m_notebook->GetPage(i) == page->m_window && m_notebook->GetPageText(i) != captionOf(*page))
				m_notebook->SetPageText(i, captionOf(*page));

	// REBUILD ONLY WHEN THE SET ACTUALLY CHANGED. This runs on every refill — that is, on every
	// edit — and tearing the notebook down each time cost two visible bugs: the selected tab jumped
	// back to wherever the restore landed, and the strip flickered. Comparing first makes the common
	// case do nothing, which is what "the tab set follows the statement" should mean. (The hiding
	// above happens BEFORE this early-out, because a stray page must be hidden on the very first
	// pass — when the notebook already holds exactly the wanted set and nothing else would run.)
	bool same = wanted.size() == m_notebook->GetPageCount();
	for (size_t i = 0; same && i < wanted.size(); ++i)
		same = m_notebook->GetPage(static_cast<size_t>(i)) == wanted[i]->m_window;
	if (same)
		return;

	// ⭐ THE TAB THE AUTHOR CHOSE, not merely the one showing.
	//
	// Switching branches refills, and a branch with one table has no Links tab — so the set changes,
	// the title is not found, and the selection drops to the first page. From outside that is the
	// window jumping about while you flip between Query 1 and Query 2, and switching back does not
	// bring you home either, because by then "the one showing" is the first one.
	//
	// So the LAST DELIBERATE choice is remembered (m_wantedTab, set by the page-changed handler when
	// a person moved it) and restored the moment that tab exists again. What is showing right now is
	// the fallback, for the first pass when nothing has been chosen yet.
	const wxString selected = !m_wantedTab.IsEmpty() ? m_wantedTab
		: (m_notebook->GetPageCount() > 0 ? m_notebook->GetPageText(m_notebook->GetSelection()) : wxString());

	// ⚠ ONLY THE DIFFERENCE. Tearing the whole strip down and building it again is what made the
	// window FLICKER every time the query kind changed — a kind switch adds one tab and removes
	// another, and paying for ten teardowns to do it is visible. The page order is fixed (it is
	// m_pages' order, and `wanted` is a subset in the same order), so pages only ever appear or
	// disappear — never move — which is exactly the case an insert/remove walk handles.
	//
	// ⚠ FIRST WHAT GOES, THEN WHAT COMES. The walk used to only insert and trim the tail, so a page leaving
	// from the MIDDLE (a temporary table's Index, when the next statement has Order and Totals instead) was
	// never taken out: the inserts landed before it and every page after it, the one being looked at
	// included, was taken down and put back — the flicker of switching statements on Query batch
	// (Max, 2026-09-28). Removed first, the pages that stay are never touched.
	{
		wxWindowUpdateLocker hold(m_notebook);

		for (size_t i = m_notebook->GetPageCount(); i-- > 0;) {
			wxWindow* const shown = m_notebook->GetPage(i);
			if (std::none_of(wanted.begin(), wanted.end(), [shown](const Page* page) { return page->m_window == shown; }))
				m_notebook->RemovePage(i);
		}
		size_t at = 0;
		for (const Page* page : wanted) {
			if (at < m_notebook->GetPageCount() && m_notebook->GetPage(at) == page->m_window) {
				++at;
				continue;   // already in place
			}
			page->m_window->Show();
			m_notebook->InsertPage(at, page->m_window, captionOf(*page), false, static_cast<int>(page - m_pages.data()));
			++at;
		}
	}

	// The tab that was showing, if it is still one of them — by TITLE, because the page window a
	// title belongs to is the same object either way. Either of its titles: a lock's first tab is the
	// query's first tab under another caption.
	for (size_t i = 0; i < m_notebook->GetPageCount(); ++i) {
		const auto page = std::find_if(m_pages.begin(), m_pages.end(),
			[this, i](const Page& p) { return p.m_window == m_notebook->GetPage(i); });
		if (page != m_pages.end()
			&& (page->m_title == selected || (!page->m_lockTitle.IsEmpty() && page->m_lockTitle == selected))) {
			m_notebook->SetSelection(i);
			break;
		}
	}
}

// EVERY TREE IN THIS WINDOW IS DRESSED THE SAME WAY. Written once because "the catalogue has
// pictures and the chosen tables do not" is exactly the sort of difference that reads as a bug:
// the same table is the same thing on both sides of the window.
//
// A METATYPE'S OWN PICTURE, taken from the type registry — the namespace a source registers under
// IS the metatype's registered name ("Catalog", "Document", "Constant"), so this needs no table of
// its own and a metatype added tomorrow is dressed the day it registers.
ibDialogQueryConstructor::TreeIcons ibDialogQueryConstructor::PrepareIcons(ibTreeCtrl* tree) const
{
	TreeIcons icons;
	if (tree == nullptr)
		return icons;

	// A FRESH LIST WITH THE TREE. The list is indexed by position, and a stale one would put a
	// document's icon on a catalog.
	icons.m_images = new wxImageList(16, 16);
	icons.m_field = icons.m_images->Add(ibValue::GetIconGroup());
	tree->AssignImageList(icons.m_images);
	return icons;
}

// THE PICTURE FOR ONE EXPRESSION, wherever an expression is listed — fields, groupings, order,
// index, totals. A COLUMN wears its own picture (a dimension, a resource, a plain attribute); a
// dot-walk wears the picture of what it ENDS on, because `Producer.Region.Name` is that field seen
// from here; and anything that is not a column — `23 + 3456`, an aggregate call — is not a field at
// all, so it takes the grid's plain one.
//
// One answer, asked by every grid, so a row cannot look like one kind of thing in the tree and
// another kind three inches to the right.
wxIcon ibDialogQueryConstructor::IconOfExpr(const ibQueryAstExprPtr& expr) const
{
	if (!expr || expr->m_kind != ibQueryAstExprKind::Column || expr->m_path.empty())
		return wxNullIcon;

	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return wxNullIcon;

	const ibSourceMetaDataScope resolveAgainst(m_metaData);
	const ibQueryConstructorField field =
		m_model.FieldOfPath(*select, expr->m_path, m_package, m_statement);
	return ibBackendPicture::GetPictureAsIcon(field.m_picture, m_metaData);
}


// EVERY EXPRESSION UNDER ONE, as the engine's own walk reaches it (ibQueryForEachOperand: the arguments
// of a call included, the words of a call left out), plus the keys of a window, which that walk does not
// carry. The rename and the collect below read this one list. They used to spell the children out each
// for itself, both missed the arguments of a call, and renaming a table left `YEAR(Old.Date)` behind.
// A nested query is not walked: its tables are its own.
static void ibQueryVisitExprs(const ibQueryAstExprPtr& expr, const std::function<void(ibQueryAstExpr&)>& visit)
{
	if (!expr)
		return;
	visit(*expr);
	ibQueryForEachOperand(*expr, [&visit](const ibQueryAstExprPtr& child) { ibQueryVisitExprs(child, visit); });
	if (expr->m_over) {
		for (const ibQueryAstExprPtr& key : expr->m_over->m_partitionBy)
			ibQueryVisitExprs(key, visit);
		for (const ibQueryOrderItem& item : expr->m_over->m_orderBy)
			ibQueryVisitExprs(item.m_expr, visit);
	}
}

// THE MIRROR OF THE COLLECT BELOW: rewrite the source a path starts on. Same walk, same rule about
// which paths name a source (a Column's, and only a Column's) — so the two can never disagree about
// what counts as a reference.
static void ibQueryRenameMentioned(const ibQueryAstExprPtr& expr, const wxString& from, const wxString& to)
{
	ibQueryVisitExprs(expr, [&from, &to](ibQueryAstExpr& node) {
		if (node.m_kind == ibQueryAstExprKind::Column && !node.m_path.empty()
		    && node.m_path.front().IsSameAs(from, false))
			node.m_path.front() = to;
	});
}

// RENAMING A TABLE CARRIES ITS REFERENCES. An alias is what the rest of the query calls that table
// by, so changing it without touching the paths written against it turns every one of them into a
// name that resolves to nothing — the author renames one thing and breaks ten, none of which they
// were looking at.
//
// ⚠ THIS SELECT ONLY. An alias is scoped to the query it is declared in: a union branch and a
// nested subquery have their own tables, and a branch that happens to use the same word means its
// own table by it. Descending would rename somebody else's reference to somebody else's table.
void queryctor::ibQueryRenameSourceReferences(ibQuerySelect& select, const wxString& from, const wxString& to)
{
	if (from.IsEmpty() || to.IsEmpty() || from.IsSameAs(to, false))
		return;

	for (ibQueryProjection& projection : select.m_projections)
		ibQueryRenameMentioned(projection.m_expr, from, to);
	ibQueryRenameMentioned(select.m_where,  from, to);
	ibQueryRenameMentioned(select.m_having, from, to);
	for (ibQueryAstExprPtr& key : select.m_groupBy)
		ibQueryRenameMentioned(key, from, to);
	for (ibQueryOrderItem& order : select.m_orderBy)
		ibQueryRenameMentioned(order.m_expr, from, to);
	for (ibQueryAstExprPtr& key : select.m_indexBy)
		ibQueryRenameMentioned(key, from, to);
	for (ibQueryTotalAggregate& aggregate : select.m_totalsAggregates)
		ibQueryRenameMentioned(aggregate.m_expr, from, to);
	// Every level — the hidden node's and every SPLIT node's — and the bounds of a period series.
	const auto renameLevels = [&from, &to](std::vector<ibQueryTotalDim>& levels) {
		for (ibQueryTotalDim& dimension : levels)
			for (ibQueryTotalField& field : dimension.m_fields) {
				ibQueryRenameMentioned(field.m_expr, from, to);
				if (field.m_periods) {
					ibQueryRenameMentioned(field.m_periods->m_from, from, to);
					ibQueryRenameMentioned(field.m_periods->m_to, from, to);
				}
			}
	};
	renameLevels(select.m_totalsBy);
	for (ibQueryTotalSplit& split : select.m_totalsSplits)
		renameLevels(split.m_levels);
	// The JOIN CONDITIONS name both sides — renaming one of them is exactly what this is for.
	for (ibQueryAstJoin& join : select.m_joins)
		ibQueryRenameMentioned(join.m_on, from, to);
}

// ⭐⭐ A TABLE IS GONE, AND SO IS EVERYTHING WRITTEN AGAINST IT.
//
// Removing a table used to leave its fields in the selection, its links in the list and its columns
// in the conditions — on the reasoning that a broken path is simply not RESOLVED and therefore not
// shown. That reasoning had a mechanism under it (a prune on every refill) and the mechanism is
// gone: what does not resolve now STAYS and is spoken about, which is right for a typo and wrong
// here. The result was a query full of `SliceLast.Dimension2` naming a table nobody could see, and a
// red line about an attribute the author had already removed the source of.
//
// So removal cascades EXPLICITLY, from the verb that removed. Only what NAMES the departed table
// goes; everything else is left exactly as written — including things that are broken for their own
// reasons, which remain the engine's to talk about.
//
// EVERY SOURCE THE QUERY NAMES — the first segment of every column path, wherever an expression can
// stand. Only a Column's path names a source: a Cast's path is a TYPE and a Value's is a meta-path,
// so both are walked through (their m_arg) without their own path being read. A subquery's sources
// are its own business and are not collected here.
static void ibQueryCollectMentioned(const ibQueryAstExprPtr& expr, std::set<wxString>& out)
{
	ibQueryVisitExprs(expr, [&out](ibQueryAstExpr& node) {
		if (node.m_kind == ibQueryAstExprKind::Column && !node.m_path.empty())
			out.insert(node.m_path.front().Lower());
	});
}

// Same walk as the rename above, so the two cannot disagree about what counts as a reference.
static bool ibQueryMentions(const ibQueryAstExprPtr& expr, const wxString& source)
{
	std::set<wxString> named;
	ibQueryCollectMentioned(expr, named);
	return named.find(source.Lower()) != named.end();
}

void queryctor::ibQueryDropTotals(ibQuerySelect& select)
{
	select.m_hasTotals = false;
	select.m_totalsAggregates.clear();
	select.m_totalsBy.clear();
	select.m_totalsOverall = false;
	select.m_totalsSplits.clear();
}

wxString queryctor::ibQueryTotalsFieldName(const ibQueryTotalAggregate& figure)
{
	if (!figure.m_alias.IsEmpty() || !figure.m_expr)
		return figure.m_alias;
	// The name the engine gives a call it is not told one for — its argument's own (the lowering's wantedName).
	const ibQueryAstExpr& call = *figure.m_expr;
	if (call.m_kind == ibQueryAstExprKind::Func && call.m_arg && call.m_arg->m_kind == ibQueryAstExprKind::Column
	    && !call.m_arg->m_path.empty())
		return call.m_arg->m_path.back();
	return wxString();
}

void queryctor::ibQuerySetTotalsExpression(ibQueryTotalAggregate& figure, const wxString& text)
{
	const wxString field = ibQueryTotalsFieldName(figure);
	const ibQueryTotalAggregate read = ibQueryParser().ParseTotalsFigure(text);
	// A level typed with the figure is what it is computed over; typed without one, it keeps the one of its own cell.
	bool named = !read.m_scope.IsEmpty();
	ibQueryForEachCall(read.m_expr, [&named](const ibQueryAstExprPtr& call) { named = named || !call->m_scope.IsEmpty(); });
	if (named)
		figure.m_scope = read.m_scope;
	figure.m_expr = read.m_expr;
	if (figure.m_alias.IsEmpty() && figure.m_expr && figure.m_expr->m_kind != ibQueryAstExprKind::Func)
		figure.m_alias = field;
}

void queryctor::ibQueryNameTotalsFigure(ibQuerySelect& select, size_t index)
{
	std::vector<ibQueryTotalAggregate>& figures = select.m_totalsAggregates;
	const auto isTaken = [&](const wxString& name) {
		for (size_t other = 0; other < figures.size(); ++other)
			if (other != index && ibQueryTotalsFieldName(figures[other]).IsSameAs(name, false))
				return true;
		return false;
	};
	const wxString field = ibQueryTotalsFieldName(figures[index]);
	if (field.IsEmpty() || !isTaken(field))
		return;
	wxString name;
	for (int number = 1; name.IsEmpty() || isTaken(name); ++number)
		name = wxString::Format(wxT("%s%d"), field, number);
	figures[index].m_alias = name;
}

// ⭐⭐ EVERY BRANCH SELECTS THE SAME FIELDS — the dialog makes that true rather than complaining.
//
// A union lines its branches up BY NAME, so a field one branch has and another lacks is not a
// mistake to report: it is a field the second branch has nothing to put under. The answer written
// by hand is always the same — select an empty value there — and it is the answer nobody enjoys
// typing across five branches and twelve fields.
//
// So the fields are collected across ALL branches (the first branch's order first, then whatever a
// later one adds, appended in the order it appears — which is why a field that exists only in the
// second part shows up at the bottom and takes ITS name), and any branch missing one gains an empty
// projection under that name. What a branch already had keeps its place and its expression: padding
// only ever ADDS.
//
// The engine refuses a ragged union with a clear message (queryLowering, LowerUnion). This is what
// makes that message something an author sees only when they wrote the query by hand.
void queryctor::ibQueryPadUnionBranches(const ibQuerySelectPtr& select)
{
	if (select->m_unions.empty())
		return;

	// Every branch, the query itself first.
	std::vector<ibQuerySelectPtr> branches;
	branches.push_back(select);
	for (const ibQuerySelectPtr& u : select->m_unions)
		if (u) branches.push_back(u);

	// A branch that selects * has no field list to line up — padding it would invent columns for a
	// shape only the source knows. Left exactly as written.
	for (const ibQuerySelectPtr& b : branches)
		for (const ibQueryProjection& p : b->m_projections)
			if (p.m_star)
				return;

	// The output names, in the order a reader meets them.
	std::vector<wxString> names;
	const auto known = [&names](const wxString& name) {
		for (const wxString& n : names)
			if (n.IsSameAs(name, false)) return true;
		return false;
	};
	for (const ibQuerySelectPtr& b : branches)
		for (const ibQueryProjection& p : b->m_projections) {
			const wxString name = ibQueryOutputName(p);
			if (!name.IsEmpty() && !known(name))
				names.push_back(name);
		}

	// ⭐ THE SAME FIELDS IN THE SAME ORDER — each branch's list is REBUILT against the names above,
	// not merely topped up. Appending would leave the second branch selecting its own field first
	// and the borrowed ones after, so two branches of one union would read in two different orders:
	// legible to nobody, and for a plain SQL union (which lines up by POSITION) the difference
	// between a result and a mess.
	//
	// What a branch already had keeps its expression — only its PLACE is decided here. What it
	// lacked becomes an EMPTY value: not a zero and not a blank string (those are values somebody
	// could mistake for data), but the query saying this branch has nothing here.
	for (const ibQuerySelectPtr& b : branches) {
		std::vector<ibQueryProjection> ordered;
		ordered.reserve(names.size());

		for (const wxString& name : names) {
			bool found = false;
			for (const ibQueryProjection& p : b->m_projections)
				if (ibQueryOutputName(p).IsSameAs(name, false)) {
					ibQueryProjection kept = p;
					kept.m_alias = name;   // the union lines up by this word, so it is written out
					ordered.push_back(std::move(kept));
					found = true;
					break;
				}
			if (found)
				continue;

			ibQueryProjection filler;
			filler.m_expr = std::make_shared<ibQueryAstExpr>();
			filler.m_expr->m_kind = ibQueryAstExprKind::Literal;
			filler.m_alias = name;
			ordered.push_back(std::move(filler));
		}

		// A projection nobody could name (no alias, no derivable one) keeps its place at the end
		// rather than being dropped: this function lines fields up, it does not remove any.
		for (const ibQueryProjection& p : b->m_projections)
			if (ibQueryOutputName(p).IsEmpty())
				ordered.push_back(p);

		b->m_projections = std::move(ordered);
	}
}

// ⭐⭐ CHANGING A TABLE'S PARAMETERS CHANGES WHICH COLUMNS IT HAS, and the fields that no longer
// exist go with the change.
//
// This is the same act as deleting a table, one level down: the AUTHOR did it, explicitly, and the
// consequence is theirs. Leaving the fields behind is what produced the worst answer the engine can
// give — a query naming a column its own source does not have. (It now REFUSES that rather than
// passing over it; this is the half that means nobody has to see the refusal for a field they
// removed themselves.)
//
// ⚠ ONLY the fields OF THAT SOURCE, and only the ones it no longer offers. A name it still has, a
// name belonging to another table, an expression nobody can resolve — untouched. Removal here is
// narrow on purpose: the constructor does not clean up after the author, it follows through on what
// the author just did.
void queryctor::ibQueryDropMissingFields(ibQuerySelect& select, const wxString& source,
                                         const std::set<wxString>& available)
{
	if (source.IsEmpty())
		return;

	// Does this expression name a field of `source` that is gone? Walks the whole tree, because a
	// vanished field can sit anywhere an expression can — inside a CASE, under an aggregate.
	std::function<bool(const ibQueryAstExprPtr&)> lost = [&](const ibQueryAstExprPtr& expr) -> bool {
		if (!expr)
			return false;

		if (expr->m_kind == ibQueryAstExprKind::Column && expr->m_path.size() >= 2
		    && expr->m_path[0].IsSameAs(source, false)) {
			// The field as the source names it — the first segment past the table. A dot-walk
			// (`Recorder.Date`) hangs off that same field, so it goes with it.
			const wxString field = expr->m_path[1];
			bool has = false;
			for (const wxString& name : available)
				if (name.IsSameAs(field, false)) { has = true; break; }
			if (!has)
				return true;
		}

		if (lost(expr->m_lhs) || lost(expr->m_rhs) || lost(expr->m_arg)
		    || lost(expr->m_low) || lost(expr->m_high) || lost(expr->m_else))
			return true;
		for (const ibQueryAstExprPtr& item : expr->m_list)
			if (lost(item))
				return true;
		for (const auto& branch : expr->m_cases)
			if (lost(branch.first) || lost(branch.second))
				return true;
		return false;
	};

	std::erase_if(select.m_projections,
		[&](const ibQueryProjection& p) { return lost(p.m_expr); });

	const auto dropTerms = [&](ibQueryAstExprPtr& clause) {
		std::vector<ibQueryAstExprPtr> terms;
		ibQueryFlattenAnd(clause, terms);
		std::erase_if(terms, lost);
		clause = ibQueryFoldAnd(terms);
	};
	dropTerms(select.m_where);
	dropTerms(select.m_having);

	const auto dropExprs = [&](std::vector<ibQueryAstExprPtr>& list) {
		std::erase_if(list, lost);
	};
	dropExprs(select.m_groupBy);
	dropExprs(select.m_indexBy);
	// A RESOURCE IS AN EXPRESSION PLUS ITS NAME, so it is dropped by asking the expression — the
	// name has nothing to say about whether the field it totals still exists.
	std::erase_if(select.m_totalsAggregates,
		[&](const ibQueryTotalAggregate& r) { return lost(r.m_expr); });

	std::erase_if(select.m_orderBy,
		[&](const ibQueryOrderItem& o) { return lost(o.m_expr); });
	// A LEVEL LOSES THE FIELDS THAT DIED WITH THE TABLE, and only an empty level goes itself — the
	// author's other grouping field is not collateral.
	for (ibQueryTotalDim& dimension : select.m_totalsBy)
		std::erase_if(dimension.m_fields,
			[&](const ibQueryTotalField& f) { return lost(f.m_expr); });
	std::erase_if(select.m_totalsBy,
		[](const ibQueryTotalDim& d) { return d.m_fields.empty(); });

	for (ibQueryAstJoin& join : select.m_joins)
		if (lost(join.m_on)) {
			join.m_on = nullptr;
			join.m_kind = ibQueryJoinKindAst::Inner;
		}
}

void queryctor::ibQueryDropSourceReferences(ibQuerySelect& select, const wxString& source)
{
	if (source.IsEmpty())
		return;

	const auto mentions = [&source](const ibQueryAstExprPtr& expr) { return ibQueryMentions(expr, source); };

	std::erase_if(select.m_projections,
		[&](const ibQueryProjection& p) { return mentions(p.m_expr); });
	if (select.m_projections.empty())
		select.m_selectAll = true;   // a query that selects nothing reads everything, as it did at birth

	// THE CONDITIONS ARE A LIST, and only the terms that named the table go — the rest of the AND
	// chain is somebody's work and has nothing to do with this removal.
	const auto dropTerms = [&](ibQueryAstExprPtr& clause) {
		std::vector<ibQueryAstExprPtr> terms;
		ibQueryFlattenAnd(clause, terms);
		std::erase_if(terms, mentions);
		clause = ibQueryFoldAnd(terms);
	};
	dropTerms(select.m_where);
	dropTerms(select.m_having);

	const auto dropExprs = [&](std::vector<ibQueryAstExprPtr>& list) {
		std::erase_if(list, mentions);
	};
	dropExprs(select.m_groupBy);
	dropExprs(select.m_indexBy);
	std::erase_if(select.m_totalsAggregates,
		[&](const ibQueryTotalAggregate& r) { return mentions(r.m_expr); });

	std::erase_if(select.m_orderBy,
		[&](const ibQueryOrderItem& o) { return mentions(o.m_expr); });
	// The levels go field by field, and a level left with none goes — on the hidden node and on every
	// SPLIT node alike.
	const auto dropLevels = [&](std::vector<ibQueryTotalDim>& levels) {
		for (ibQueryTotalDim& dimension : levels)
			std::erase_if(dimension.m_fields,
				[&](const ibQueryTotalField& f) { return mentions(f.m_expr); });
		std::erase_if(levels,
			[](const ibQueryTotalDim& d) { return d.m_fields.empty(); });
	};
	dropLevels(select.m_totalsBy);
	bool anyLevel = !select.m_totalsBy.empty();
	for (ibQueryTotalSplit& split : select.m_totalsSplits) {
		dropLevels(split.m_levels);
		anyLevel = anyLevel || !split.m_levels.empty();
	}
	// Totals are counted PER LEVEL — with none left and no OVERALL they have nothing to be counted on,
	// and `TOTALS …` with no BY is refused on the way back. The same rule the Totals tab keeps when
	// its last level is removed.
	if (select.m_hasTotals && !anyLevel && !select.m_totalsOverall)
		ibQueryDropTotals(select);

	// AND THE LINKS THAT NAMED IT. The join ENTRY of the departed table is erased by the verb (it IS
	// the table); what is cleared here is a link written on ANOTHER table that mentioned this one —
	// a sentence about two tables, one of which is no longer in the query.
	for (ibQueryAstJoin& join : select.m_joins)
		if (mentions(join.m_on)) {
			join.m_on = nullptr;
			join.m_kind = ibQueryJoinKindAst::Inner;   // the kind belongs to the link
		}
}

// ⛔ THE SWEEP THAT USED TO STAND HERE IS GONE, and the reason is a decision rather than a cleanup.
//
// It removed, on OK, a table with no link and no field of its own — reading that as "the author
// added it and never got round to using it". Then the PRODUCT became a sentence in this language:
// `FROM A, B` is how you say "multiply these", written with the comma that has always meant it.
//
// And "I meant a product" and "I changed my mind" are the SAME AST. Nothing in the text tells them
// apart, so the sweep was guessing — and guessing wrong meant silently changing HOW MANY ROWS the
// query returns, which is the one edit no window may make behind an author's back. (The sweep knew
// this rule: it exempted a table named by a neighbouring `ON` for exactly that reason, and then
// broke it for the case that had no `ON` at all.)
//
// A table nobody wants is one click to delete. A result quietly multiplied — or quietly not — is
// found a week later, on the numbers.

// THE PICTURE FOR ONE FIELD. The column already answered what it looks like
// (ibBackendQueryColumn::GetColumnPicture — an attribute by default, a dimension / a resource when
// the metaobject says so), so this only has to put that picture in THIS tree's list and remember
// where. Nothing here knows a metatype name, and nothing switches over a kind: a new kind of
// column arrives dressed on the day it answers with its own picture, with this file untouched.
int ibDialogQueryConstructor::FieldIcon(TreeIcons& icons, const ibQueryConstructorField& field) const
{
	if (icons.m_images == nullptr || field.m_picture.IsEmptyPicture())
		return icons.m_field;

	for (const std::pair<ibPictureDescription, int>& known : icons.m_byPicture)
		if (known.first == field.m_picture)
			return known.second;

	const wxIcon icon = ibBackendPicture::GetPictureAsIcon(field.m_picture, m_metaData);
	if (!icon.IsOk())
		return icons.m_field;
	const int index = icons.m_images->Add(icon);
	icons.m_byPicture.emplace_back(field.m_picture, index);
	return index;
}

// The plain-field picture in a tree's own list. Index 0 BY CONSTRUCTION — PrepareIcons adds it
// first to a fresh list — which is what lets a lazily-expanded node draw the same icon as the rows
// that were there from the start, without rebuilding the list and restyling every row.
static int FieldIconOf(ibTreeCtrl* tree)
{
	return tree != nullptr && tree->GetImageList() != nullptr ? 0 : wxNOT_FOUND;
}

// SEVEN TREES, ONE HANDLER. Every field tree in this window unfolds a reference the same way, and
// which tree raised the event is read off the event itself — so a pane added tomorrow gets the walk
// by binding this, with nothing added here.
void ibDialogQueryConstructor::OnFieldTreeExpanding(wxTreeEvent& event)
{
	event.Skip();

	ibTreeCtrl* tree = dynamic_cast<ibTreeCtrl*>(event.GetEventObject());
	if (tree == m_sourceTree && FillCatalogueFields(event.GetItem()))
		return;
	ibQueryExpandFieldNode(tree, event.GetItem(), m_model, FieldIconOf(tree));
}

// ⚠ THIN: A CATALOGUE TABLE'S FIELDS, asked when it is opened (see FillCatalogue). The node carries
// BOTH: its own field path and the TABLE it came out of — dragging a field out of the catalogue means
// "read this table and select this field", so the row has to know which table that is, at every level
// of the unfold. False: not a catalogue table still waiting for its fields.
bool ibDialogQueryConstructor::FillCatalogueFields(const wxTreeItemId& item)
{
	ibQueryTreeNode* node = ibQueryNodeOf(m_sourceTree, item);
	if (node == nullptr || node->m_expanded || node->m_temp || node->m_path.empty() || !node->m_field.IsEmpty()
		|| node->m_sourceIndex != -1)
		return false;
	node->m_expanded = true;

	wxWindowUpdateLocker hold(m_sourceTree);
	m_sourceTree->DeleteChildren(item);   // the placeholder that made the [+] appear
	// THE TREE'S OWN LIST, kept: a fresh one (PrepareIcons) would take the kinds' pictures off the rows drawn.
	TreeIcons icons;
	icons.m_images = m_sourceTree->GetImageList();
	icons.m_field  = FieldIconOf(m_sourceTree);
	ibQuerySource asSource;
	asSource.m_name = node->m_path;
	const std::vector<ibString> path = node->m_path;
	for (const ibQueryConstructorField& field : m_model.GetFields(asSource, m_package, m_statement))
		ibQueryAddFieldNode(m_sourceTree, item, field, FieldIcon(icons, field), -1, wxEmptyString, path);
	return true;
}

// A NESTED QUERY and a TEMP TABLE have no metatype, so there is no registered class icon for them
// to borrow. They are not "no kind" though: they are two particular kinds of source, each with its
// own picture, and these sentinels name them so ONE function answers "which icon does this row get"
// for all three cases. A row with no picture beside rows that have one is what makes a tree read as
// half-finished.
//
// ⚠ They start with '@', which no metatype name can, so they cannot collide with a real kind in the
// same cache.
static const wxChar* const kKindNestedQuery = wxT("@nested");
static const wxChar* const kKindTempTable   = wxT("@temp");
// …and the heading the platform's kinds stand under (FillCatalogue) — no source, a folder, as `Data.Platform` in LINQ.
static const wxChar* const kKindPlatform    = wxT("@platform");

int ibDialogQueryConstructor::KindIcon(TreeIcons& icons, const wxString& kind) const
{
	if (icons.m_images == nullptr || kind.IsEmpty())
		return wxNOT_FOUND;

	const auto cached = icons.m_byKind.find(kind);
	if (cached != icons.m_byKind.end())
		return cached->second;

	int index = wxNOT_FOUND;

	// THE TWO SOURCES WITH NO METATYPE come from the art provider; everything else wears the icon
	// its metaobject registered, which is why a metatype added tomorrow is dressed the day it
	// registers and nothing here is edited.
	if (kind == kKindNestedQuery || kind == kKindTempTable || kind == kKindPlatform) {
		const wxBitmap picture = kind == kKindPlatform
			? wxArtProvider::GetBitmap(wxART_COMMON_FOLDER, wxART_METATREE, FromDIP(wxSize(16, 16)))
			: wxArtProvider::GetBitmap(kind == kKindNestedQuery ? wxART_NESTED_QUERY : wxART_TEMP_TABLE,
				wxART_FRONTEND, FromDIP(wxSize(16, 16)));
		if (picture.IsOk())
			index = icons.m_images->Add(picture);
	}
	else {
		// The kind's registration is the server's (the desktop's GetAvailableCtor(kind)->GetClassIcon): the Sources
		// answer carries each kind's picture on the kind's row, drawn as the LINQ constructor draws its kinds.
		const wxString picture = m_model.KindPicture(kind);
		if (!picture.IsEmpty()) {
			const wxBitmap bitmap = ibProtocolPicture(picture);
			if (bitmap.IsOk()) {
				wxIcon icon;
				icon.CopyFromBitmap(bitmap);
				if (icon.IsOk())
					index = icons.m_images->Add(icon);
			}
		}
	}

	icons.m_byKind[kind] = index;
	return index;
}

// The metatype a chosen source belongs to — its first path segment.
//
// A NESTED QUERY and a TEMP TABLE have no metatype at all, so there is no registered class icon for
// them to borrow. They are not "no kind" though: they are two particular kinds of source, and each
// has its own picture. The sentinels below name them so ONE function answers "which icon does this
// row get" for all three cases — a row with no picture beside rows that have one is what makes a
// tree read as half-finished.
//
static wxString KindOfSource(const ibQuerySource& source)
{
	if (source.m_subquery)
		return kKindNestedQuery;
	if (source.m_name.size() == 1)
		return kKindTempTable;   // a bare name is what a temp table is
	return source.m_name.size() > 1 ? source.m_name[0] : ibString();
}

void ibDialogQueryConstructor::FillSourceTree()
{
	FillCatalogue(m_sourceTree, /*withFields*/ true);
}

void ibDialogQueryConstructor::FillCatalogue(ibTreeCtrl* tree, bool withFields)
{
	// The catalogue is the biggest list in the window and the one rebuilt most often (it changes
	// whenever a statement is added, moved or re-kinded). Rebuilding it visibly is most of the
	// flicker there is.
	wxWindowUpdateLocker hold(tree);
	tree->DeleteAllItems();
	TreeIcons icons = PrepareIcons(tree);

	const wxTreeItemId root = tree->AddRoot(wxEmptyString);

	// THE CATALOGUE IS A WALK. The top level is whatever kinds the factory actually holds, so a
	// metatype registered tomorrow appears here with nothing edited in this file.
	// In the order the sources come — the application's as its application is read, then the platform's (the provider's,
	// ibMetaQueryableFactory::GetDescriptors). A kind the PLATFORM declares (the registration journal) stands under a
	// heading of its own, Platform: what `Data.Platform` is in LINQ. A heading, not a segment — the query still writes
	// `Journal.Events`. Created on demand, as the temporary tables' below.
	wxTreeItemId platform;
	std::map<wxString, wxTreeItemId> groups;
	// ⭐ A LOCK GREYS WHAT IT WOULD BE REFUSED ON — a table whose provider holds no lock of it (the server's answer,
	// ibQueryConstructorSource::m_lockable), and the package's temporary tables, which no other session reads. Greyed,
	// not hidden: the tree stays the one a person knows.
	const bool lock = m_statement < m_package.m_statements.size() && m_package.m_statements[m_statement].IsLock();
	const wxColour refused = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
	for (const ibQueryConstructorSource& source : m_model.GetSources()) {
		if (source.m_path.empty())
			continue;
		const wxString kind = source.m_path[0];
		auto it = groups.find(kind);
		if (it == groups.end()) {
			if (source.m_platform && !platform.IsOk()) {
				const int platformIcon = KindIcon(icons, kKindPlatform);
				platform = tree->AppendItem(root, _("Platform"), platformIcon, platformIcon);
			}
			const int icon = KindIcon(icons, kind);
			it = groups.emplace(kind, tree->AppendItem(source.m_platform ? platform : root, kind, icon, icon)).first;
		}

		wxString leaf;
		for (size_t i = 1; i < source.m_path.size(); ++i)
			leaf += (i > 1 ? wxT(".") : wxT("")) + source.m_path[i];
		// The TABLE carries its metatype's icon too — that is what tells a catalog from a document
		// at a glance, which is the whole reason a picture is here.
		const int icon = KindIcon(icons, kind);
		const wxTreeItemId table = tree->AppendItem(root == it->second ? root : it->second,
			leaf, icon, icon, new ibQueryTreeNode(source.m_path, false));
		if (lock && !source.m_lockable)
			tree->SetItemTextColour(table, refused);
		if (!withFields)
			continue;

		// AND ITS FIELDS, so a field can be dragged straight from the catalogue into the query —
		// which is what "you can drag any field you can see" means.
		//
		// ⚠ THIN: FILLED WHEN THE TABLE IS OPENED, not here. The desktop fills every table now because
		// its model answers from the descriptor; here a table's fields are the server's answer (request
		// Fields), and filling them all made opening the window one call per table in the
		// application. The placeholder gives the [+]; OnFieldTreeExpanding asks once (the model
		// keeps the answer) — FillCatalogueFields.
		tree->AppendItem(table, wxT("..."));
	}

	// AND THE PACKAGE'S OWN TEMP TABLES, at the bottom beside the metaobject sources — because a
	// created temp table IS a source from the next statement's point of view, and a package is only
	// readable when step 3 can see what step 2 left. The tree is fed from two places: the factory
	// (permanent) and the package being edited (temporary).
	const std::vector<ibQueryConstructorSource> temps =
		ibQueryConstructorModel::GetTempSources(m_package, m_statement);
	if (!temps.empty()) {
		// A TEMP TABLE HAS A PICTURE TOO — asked for the same way every other row asks, so this loop
		// does not know where the picture came from.
		const int tempIcon = KindIcon(icons, kKindTempTable);

		// ⭐⭐ ONLY TEMPORARY TABLES ARE OFFERED HERE. A NAMED RESULT (`ONTO`) is not a source you put
		// into a query — it is a selection the package NAMES, and the only place it appears is the
		// Selection links tab, where two of them are related (Max, 2026-08-21: "I should not see it
		// in the second query; I see it only when I set the links, and nothing else gets in").
		//
		// The difference is what each one IS. A temp table holds rows the package put away, and
		// reading it is an ordinary read. A named selection is another statement's RESULT: what
		// relates it to anything is a LINK, and the final query is run through those links — no
		// source is added to anybody's FROM by hand.
		//
		// Created on demand: a heading over nothing is worse than no heading.
		wxTreeItemId tables;
		auto groupFor = [&]() {
			if (!tables.IsOk())
				tables = tree->AppendItem(root, _("Temporary tables"), tempIcon, tempIcon);
			return tables;
		};

		for (const ibQueryConstructorSource& temp : temps) {
			if (temp.m_namedResult)
				continue;   // a selection, not a table — see above
			const wxTreeItemId table = tree->AppendItem(groupFor(), temp.m_presentation,
				tempIcon, tempIcon, new ibQueryTreeNode(temp.m_path, true));
			if (lock)
				tree->SetItemTextColour(table, refused);
			if (!withFields)
				continue;

			// AND ITS FIELDS, exactly as a permanent table gets them above. A temp table was the
			// one source in this tree that stood as a childless leaf, so it could be added to the
			// query but nothing could be selected FROM it and no field could be dragged out of it —
			// which reads as "temp tables do not work". The model already answers the question:
			// GetFields resolves a temp NAME to the projection of the statement that creates it.
			ibQuerySource asSource;
			asSource.m_name = temp.m_path;
			for (const ibQueryConstructorField& field : m_model.GetFields(asSource, m_package, m_statement))
				ibQueryAddFieldNode(tree, table, field, FieldIcon(icons, field), -1, wxEmptyString, temp.m_path);
		}
		if (tables.IsOk()) tree->Expand(tables);
	}
}

void ibDialogQueryConstructor::FillTables()
{
	// ⭐ A LOCK SELECTS NOTHING — it holds what it reads (Max, 2026-11-26), so beside its tables there is no fields
	// pane: the splitter keeps the tables alone, and gives the fields back to any other kind.
	if (wxWindow* const fieldsPane = m_fields != nullptr ? m_fields->GetParent() : nullptr) {
		ibSplitterWindow* const split = dynamic_cast<ibSplitterWindow*>(fieldsPane->GetParent());
		const bool lock = m_statement < m_package.m_statements.size() && m_package.m_statements[m_statement].IsLock();
		if (split != nullptr && lock && split->IsSplit())
			split->Unsplit(fieldsPane);
		else if (split != nullptr && !lock && !split->IsSplit()) {
			fieldsPane->Show();
			split->SplitVertically(split->GetWindow1(), fieldsPane, FromDIP(300));
		}
	}

	m_tables->DeleteAllItems();
	TreeIcons icons = PrepareIcons(m_tables);
	const wxTreeItemId root = m_tables->AddRoot(wxEmptyString);

	const ibQuerySelectPtr select = Current();
	if (m_fieldModel != nullptr)
		m_fieldModel->SetRowCount(0);
	if (select == nullptr)
		return;

	const std::vector<ibQuerySource*> sources = CurrentSources();
	for (size_t i = 0; i < sources.size(); ++i) {
		const ibQuerySource& source = *sources[i];
		if (source.m_name.empty() && !source.m_subquery)
			continue;   // the FROM slot of a query that has no table yet

		const int tableIcon = KindIcon(icons, KindOfSource(source));
		const wxTreeItemId node = m_tables->AppendItem(root, ibQuerySourceLabel(source), tableIcon, tableIcon,
			new ibQueryTreeNode(static_cast<int>(i), wxEmptyString));

		// ASK THE SOURCE. A real table answers through its descriptor, a nested one through its
		// projections, a temp one through the statement that made it — and this loop does not know
		// which of the three it is talking to.
		for (const ibQueryConstructorField& field : m_model.GetFields(source, m_package, m_statement))
			ibQueryAddFieldNode(m_tables, node, field, FieldIcon(icons, field), static_cast<int>(i), wxEmptyString);
		m_tables->Expand(node);
	}

	// The field grid reads the projections itself — a row count is the whole refresh.
	if (m_fieldModel != nullptr)
		m_fieldModel->SetRowCount(static_cast<unsigned int>(select->m_projections.size()));
}

void ibDialogQueryConstructor::FillLinks()
{
	const ibQuerySelectPtr select = Current();

	// The names each source is known by, in the order the constructor indexes them — the grid and
	// the diagram are handed the SAME list, so a table cannot be called one thing in one and
	// another in the other.
	std::vector<wxString> tableNames;
	if (select != nullptr) {
		for (const ibQuerySource* source : CurrentSources()) {
			if (source == nullptr)
				continue;
			if (source->m_name.empty() && !source->m_subquery) {
				tableNames.push_back(wxString());
				continue;
			}
			tableNames.push_back(ibQuerySourceLabel(*source));
		}
	}
	if (m_linkModel != nullptr)
		m_linkModel->SetContent(select, tableNames);

	// ⭐ THE SELECTION-LINKS GRID IS THE PACKAGE'S — literally: it is bound to the package, not to any
	// statement, so it does not change under the person when they click another statement on the
	// batch tab (which is also why that tab shows no statement strip).
	if (m_selectionLinkModel != nullptr)
		m_selectionLinkModel->SetContent(&m_package);
}

// ONE ANSWER, SHOWN FOUR TIMES. Grouping, Conditions, Order and Index all ask "which fields does
// this query have", so all four show the same tree: the chosen tables, each expanding into its
// fields. A flat list of qualified names was the first shape and it hid the thing a person is
// actually looking for — which table a field belongs to.

// (`SeededAggregate` stood here — a fixed `SUM(Field)` for the modal that opened when a field was
//  moved into the aggregates. Both callers now ASK the engine which folds the field's type takes and
//  add the row without a window: SeededAggregateFor, in queryConstructorEdit.cpp.)

// ⭐ THE STAR, WRITTEN OUT. Every select of the package — and every union branch of each — that says
// `*` and lists nothing gets one projection per field its tables offer.
//
// The fields are asked of the same model everything else asks, so a nested table answers with its
// own projections and a virtual table with what its arguments make of it. Qualified, because a bare
// name breaks the moment a second table joins.
//
// ⚠ ONLY WHERE THERE IS A TABLE TO ASK. `SELECT 1` has no source and its star means nothing to
// expand; leaving it alone is what keeps such a query openable.
void ibDialogQueryConstructor::ExpandStars()
{
	const ibSourceMetaDataScope resolveAgainst(m_metaData);

	// ⚠ EACH STATEMENT ASKS AS ITSELF. A temporary table is visible only to the statements after the one
	// that makes it, and the fields were asked as the statement the tabs happened to be on (the first,
	// when the window opens) — so a later statement's `*` over a temporary table found no fields and
	// stayed a star.
	const std::function<void(ibQuerySelect&, size_t)> expand = [&](ibQuerySelect& select, size_t statement) {
		for (const ibQuerySelectPtr& branch : select.m_unions)
			if (branch)
				expand(*branch, statement);

		if (!select.m_selectAll || !select.m_projections.empty())
			return;

		std::vector<const ibQuerySource*> sources{ &select.m_from };
		for (const ibQueryAstJoin& join : select.m_joins)
			sources.push_back(&join.m_source);

		std::vector<ibQueryProjection> listed;
		for (const ibQuerySource* source : sources) {
			if (source == nullptr || (source->m_name.empty() && !source->m_subquery))
				continue;
			for (const ibQueryConstructorField& field :
			         m_model.GetQualifiedFields(*source, m_package, statement)) {
				ibQueryProjection projection;
				try {
					ibQueryParser parser;
					projection.m_expr = parser.ParseExpression(field.m_name);
				}
				// ⚠ A FIELD THAT CANNOT BE WRITTEN KEEPS THE STAR. Skipped, it would have left the query
				// selecting one column fewer than the `*` it replaced — silently, on opening the window.
				catch (const ibCoreException&) { return; }
				if (!projection.m_expr)
					return;
				listed.push_back(std::move(projection));
			}
		}
		if (listed.empty())
			return;
		select.m_projections = std::move(listed);
		select.m_selectAll = false;   // it lists them now; the star has been spent
	};

	for (size_t s = 0; s < m_package.m_statements.size(); ++s)
		if (m_package.m_statements[s].m_select)
			expand(*m_package.m_statements[s].m_select, s);
}

void ibDialogQueryConstructor::FillFieldSources()
{
	for (ibTreeCtrl* tree : { m_groupingSource, m_conditionSource, m_orderSource, m_indexSource,
	                          m_totalsSource }) {
		if (tree == nullptr)
			continue;

		wxWindowUpdateLocker hold(tree);
		tree->DeleteAllItems();
		TreeIcons icons = PrepareIcons(tree);
		const wxTreeItemId root = tree->AddRoot(wxEmptyString);

		// ⭐⭐ TOTALS ARE TAKEN OVER THE RESULT, so the Totals tab offers the RESULT'S fields — the
		// aliases, the very table the Unions tab shows.
		//
		// Every other tab here narrows or arranges the rows as they are READ, so it asks about the
		// source tables. Totals happen after all of that, over one relation: with a union, over every
		// branch at once. Showing source fields there was wrong twice over — it offered columns of
		// table 2 that the result does not carry under that name, and it hid the output field that IS
		// what a total is counted by.
		// ⚠ THE RESULT'S FIELDS STAND FIRST AND FLAT — no heading over them. They are what a total is
		// taken by, so they are the answer to this tab's question, and putting them inside a folder
		// made them one option among others instead of the obvious one.
		//
		// The tables go BELOW, under "All fields" — because they are still reachable (a total may be
		// taken over something the result does not carry under its own name), just not the first
		// thing offered.
		wxTreeItemId tablesUnder = root;
		if (tree == m_totalsSource) {
			const ibQuerySelectPtr select = Current();
			// The result's own fields — those of no table (TotalsFields); the tables follow below, a
			// heading each, as on the other tabs.
			for (const ibQueryConstructorField& field : TotalsFields())
				if (field.m_source.IsEmpty())
					ibQueryAddFieldNode(tree, root, field, FieldIcon(icons, field), 0, wxEmptyString);
			const int allIcon = (select != nullptr) ? KindIcon(icons, KindOfSource(select->m_from)) : -1;
			tablesUnder = tree->AppendItem(root, _("All fields"), allIcon, allIcon,
				new ibQueryTreeNode(0, wxEmptyString));
		}
		// ⭐ …AND A CONDITION MAY BE OVER THE RESULT'S FIGURES (ConditionFields): first and flat, as the Totals tab's
		// fields are, and the tables below them as on every other tab — a row filter is still the everyday condition.
		if (tree == m_conditionSource)
			for (const ibQueryConstructorField& field : ConditionFields())
				if (field.m_source.IsEmpty())
					ibQueryAddFieldNode(tree, root, field, FieldIcon(icons, field), 0, wxEmptyString);

		const std::vector<ibQuerySource*> sources = CurrentSources();
		// A bare name breaks the moment a table joins — everywhere the query text names a SOURCE.
		//
		// ⭐ EXCEPT IN TOTALS, which name the RESULT. `COUNT(Document1.Attribute2)` is a path into a
		// table written where the result's own vocabulary belongs (Max, 2026-08-22: "you can't do
		// that in totals") — and under a union it names a branch, which the result does not have.
		// A total over a field the result does not carry is still allowed: it goes in by NAME, and
		// the lowering resolves it against the sources when no output field claims it. Ambiguity
		// between two joined tables is then said out loud by the resolver instead of being papered
		// over here with a path nobody asked for.
		const bool qualify = (tree != m_totalsSource);
		for (size_t i = 0; i < sources.size(); ++i) {
			const ibQuerySource& source = *sources[i];
			if (source.m_name.empty() && !source.m_subquery)
				continue;

			// THE GROUP HEADER IS THE TABLE, by the name the query calls it — `Catalog1`, not
			// `Catalog.Catalog1 (Catalog1)`. It is a heading over its own fields, and the path it
			// came from is the catalogue's business, one tab away.
			// ⚠ UNDER `tablesUnder`, NOT UNDER THE ROOT. On the Totals tab that is the "All fields"
			// node — I created it and then went on appending the tables beside it, so the node stood
			// empty while the tables sat at the top level next to the result fields. Everywhere else
			// `tablesUnder` IS the root, and nothing changes.
			const int tableIcon = KindIcon(icons, KindOfSource(source));
			const wxTreeItemId table = tree->AppendItem(tablesUnder, ibQuerySourceLabel(source), tableIcon, tableIcon,
				new ibQueryTreeNode(static_cast<int>(i), wxEmptyString));
			// The name a CONDITION writes: qualified when more than one table is in play, because
			// that is what the query text must carry to be unambiguous.
			const std::vector<ibQueryConstructorField> fields = qualify
				? m_model.GetQualifiedFields(source, m_package, m_statement)
				: m_model.GetFields(source, m_package, m_statement);
			for (const ibQueryConstructorField& field : fields)
				ibQueryAddFieldNode(tree, table, field, FieldIcon(icons, field), static_cast<int>(i), wxEmptyString);
			// Expanded on the tabs where the tables ARE the answer; folded under "All fields", where
			// they are the second place to look and opening all of them buries the result's own list.
			if (tablesUnder == root)
				tree->Expand(table);
		}
	}
}

// The technical name behind the selected node of one of those trees, or empty when the selection
// is a table row rather than a field.
wxString ibDialogQueryConstructor::SelectedFieldOf(ibTreeCtrl* tree) const
{
	if (tree == nullptr)
		return wxEmptyString;
	const wxTreeItemId item = tree->GetSelection();
	if (!item.IsOk())
		return wxEmptyString;
	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(tree->GetItemData(item));
	return node != nullptr ? node->m_field : wxString();
}

// THE SCOPE RULE, in one place. Grouping, Order, Index and Totals all act on a field tree, and all
// four mean the same thing by a selection — so the question "which fields did they point at" is
// answered here rather than four times.
std::vector<wxString> ibDialogQueryConstructor::SelectedFieldsOf(ibTreeCtrl* tree) const
{
	std::vector<wxString> fields;
	if (tree == nullptr)
		return fields;
	const wxTreeItemId item = tree->GetSelection();
	if (!item.IsOk())
		return fields;

	const ibQueryTreeNode* node = dynamic_cast<ibQueryTreeNode*>(tree->GetItemData(item));
	if (node == nullptr)
		return fields;

	// ⚠ A FIELD MOVES AS A FIELD — including a reference one. Unfolding a reference and taking
	// everything behind it in one go was tried and it is too wide an answer: a reference IS a
	// field (it is selectable, orderable, groupable on its own), so acting on it has to mean it,
	// and taking five columns when one was pointed at is the window deciding on the author's
	// behalf. Everything behind it is right there, unfolded, to be taken one at a time.
	//
	// Only the TABLE row is a container, and that is the one place where "all of these" is a thing
	// you can genuinely point at.
	if (!node->m_field.IsEmpty()) {
		fields.push_back(node->m_field);
		return fields;
	}

	// A TABLE row: every field under it (its direct children — not the whole reference graph).
	wxTreeItemIdValue cookie;
	for (wxTreeItemId child = tree->GetFirstChild(item, cookie); child.IsOk();
	     child = tree->GetNextChild(item, cookie)) {
		const ibQueryTreeNode* leaf = dynamic_cast<ibQueryTreeNode*>(tree->GetItemData(child));
		if (leaf != nullptr && !leaf->m_field.IsEmpty())
			fields.push_back(leaf->m_field);
	}
	return fields;
}

// EVERYTHING AT ONCE (Max, 2027-01-01: "I have a dozen of them, and click them off one by one"). Each table's own row is pointed at in turn,
// and what is under it added as it is when a person points at it.
void ibDialogQueryConstructor::AddAll(ibTreeCtrl* tree, const std::function<void()>& add)
{
	for (size_t table = 0; ; ++table) {
		wxTreeItemIdValue cookie;   // found anew each time: what was added fills the tree again
		wxTreeItemId item = tree->GetFirstChild(tree->GetRootItem(), cookie);
		for (size_t at = 0; at < table && item.IsOk(); ++at)
			item = tree->GetNextChild(tree->GetRootItem(), cookie);
		if (!item.IsOk())
			return;
		tree->SelectItem(item);
		add();
	}
}

void ibDialogQueryConstructor::RemoveAll(const std::function<void(ibQuerySelect& select)>& clear)
{
	const ibQuerySelectPtr select = Current();
	if (!CanEdit() || select == nullptr)
		return;
	clear(*select);
	FillAll();
}

// WHICH projections the aggregate pane is about. One place decides it — the grid's model, its
// verbs and its selection all index through here, so they cannot disagree about which projection
// a row stands for.
std::vector<size_t> ibDialogQueryConstructor::AggregateRows() const
{
	std::vector<size_t> rows;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return rows;
	for (size_t i = 0; i < select->m_projections.size(); ++i)
		if (IsAggregateProjection(select->m_projections[i]))
			rows.push_back(i);
	return rows;
}

long ibDialogQueryConstructor::SelectedRow(ibDataViewCtrl* grid, ibQueryGridModel* model) const
{
	if (grid == nullptr || model == nullptr)
		return -1;
	const ibDataViewItem item = grid->GetSelection();
	return item.IsOk() ? static_cast<long>(model->GetRow(item)) : -1;
}

void ibDialogQueryConstructor::FillGrouping()
{
	// THE MODELS ARE THE FILL. Each reads the select on every paint, so a refresh is a row count —
	// there is no second copy of the AST inside a control to fall out of step with it.
	const ibQuerySelectPtr select = Current();
	RefreshTreeGrid(m_grouping, m_groupingModel.get());
	if (m_aggregateModel != nullptr)
		m_aggregateModel->SetRowCount(static_cast<unsigned int>(AggregateRows().size()));
}

void ibDialogQueryConstructor::FillConditions()
{
	// THE MODEL IS THE FILL. With a dataview there is no row-by-row loop to keep in step with the
	// AST — the model reads the AND chain out of the select on every paint, so pointing it at the
	// select IS refreshing the grid.
	if (m_conditionModel != nullptr)
		m_conditionModel->SetContent(Current());
}
void ibDialogQueryConstructor::FillIndex()
{
	if (m_indexModel == nullptr)
		return;
	const ibQuerySelectPtr select = Current();
	m_indexModel->SetRowCount(select == nullptr ? 0u : static_cast<unsigned int>(select->m_indexBy.size()));
}

void ibDialogQueryConstructor::OnAddIndexField(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;

	const std::vector<wxString> fields = SelectedFieldsOf(m_indexSource);
	if (fields.empty())
		return;

	for (const wxString& field : fields) {
		// The LAST segment: an index is over a column of the temp table, and the temp table's
		// columns are the projection's output names, not the paths they were read from.
		select->m_indexBy.push_back(ibQueryColumnFromPath(field.AfterLast(wxT('.'))));
	}
	FillAll();
}

void ibDialogQueryConstructor::OnRemoveIndexField(wxCommandEvent&)
{
	if (!CanEdit())
		return;
	const ibQuerySelectPtr select = Current();
	if (select == nullptr)
		return;
	const long index = SelectedRow(m_indexFields, m_indexModel.get());
	if (index < 0 || static_cast<size_t>(index) >= select->m_indexBy.size())
		return;
	select->m_indexBy.erase(select->m_indexBy.begin() + index);
	FillAll();
}

void ibDialogQueryConstructor::FillOrder()
{
	if (m_orderModel == nullptr)
		return;
	const ibQuerySelectPtr select = Current();
	m_orderModel->SetRowCount(select == nullptr ? 0u : static_cast<unsigned int>(select->m_orderBy.size()));
}

void ibDialogQueryConstructor::FillTotals()
{
	const ibQuerySelectPtr select = Current();
	if (m_totalsAggregateModel != nullptr)
		m_totalsAggregateModel->SetRowCount(select == nullptr ? 0u
			: static_cast<unsigned int>(select->m_totalsAggregates.size()));
	// THE GRID SHOWS EVERY NODE, one flat list: the hidden node's levels first, then each separator's
	// THE TREE RE-READS THE LADDER. A separator is a node and its groupings are its children, so the
	// model asks the dialog how many of each there are (SetNodeCount / SetLevelsOf) rather than being
	// handed a row count — nothing here has to know how the tree will lay them out.
	RefreshTreeGrid(m_totalsDimensions, m_totalsDimensionModel.get());
	// THE BOX SAYS WHAT THE QUERY SAYS — including when the query arrived as TEXT. A query typed
	// with `BY OVERALL` has to show its box ticked, or the tab is describing a different query.
	if (m_grandTotals != nullptr) {
		m_grandTotals->SetValue(select != nullptr && select->m_totalsOverall);
		m_grandTotals->Enable(!m_readOnly && select != nullptr);
	}
	FillTotalsPeriods();
}

// ⭐ THE PERIODICITY PANEL SHOWS THE SELECTED LEVEL, and shows it whole — the unit and both bounds,
// written back exactly as far as the query wrote them. A panel that showed less than the field says
// would lose the rest the first time somebody touched it, which is the mistake the CELL above it
// already made once (see its reader: it used to render the expression alone).
void ibDialogQueryConstructor::FillTotalsPeriods()
{
	if (m_byPeriods == nullptr || m_periodUnit == nullptr
	    || m_periodFrom == nullptr || m_periodTo == nullptr)
		return;

	const ibQuerySelectPtr select = Current();
	// THE LEVEL THE CARET IS ON, whichever node it hangs on — a separator's levels have periodicity
	// exactly as the hidden node's do. A separator itself has none: it is not keyed by a value.
	const ibQueryNodeRow at = SelectedTotalsAt();
	const std::vector<ibQueryTotalDim>* levels =
		const_cast<ibDialogQueryConstructor*>(this)->LevelsOfNode(select, at.m_node);
	const ibQueryTotalDim* dim = select != nullptr && at.IsLevel() && levels != nullptr
	                             && static_cast<size_t>(at.m_level) < levels->size()
		? &(*levels)[static_cast<size_t>(at.m_level)] : nullptr;

	// A LEVEL OF SEVERAL FIELDS HAS NO SCALE — the same refusal the cell makes, made here by simply
	// not offering the switch. And a level keyed by something that is not a date has no calendar.
	const bool applies = dim != nullptr && dim->IsSingleField() && LevelIsDated(*dim);
	const ibQueryTotalField* head = dim != nullptr ? dim->Head() : nullptr;
	const ibQueryTotalPeriods* periods = head != nullptr ? head->m_periods.get() : nullptr;

	// ⭐⭐ TAKEN AWAY, NOT DIMMED (Max). Where a level is not a date there is no such setting at all,
	// and a row of grey controls says the opposite — "this is yours and you have it switched off".
	// A DATE level is an ordinary grouping like any other; the strip is only what lets a person make
	// it a periodic one.
	if (m_periodPane != nullptr && m_periodPane->IsShown() != applies) {
		m_periodPane->Show(applies);
		// The strip takes room, so the pane around it has to be laid out again — otherwise the grid
		// keeps the gap where the row used to be.
		//
		// ⚠ AND REPAINTED, not merely re-laid-out. A control that appears where another one was
		// drawn inherits whatever pixels were left there: the two bound labels came up reading
		// "Grand totals" — the checkbox that had been sitting at those coordinates a moment earlier
		// (Max, 2026-08-25, screenshot). Layout moves windows; only a refresh makes the area behind
		// them the pane's own again.
		if (wxWindow* holder = m_periodPane->GetParent()) {
			holder->Layout();
			holder->Refresh();
			holder->Update();
		}
		if (applies)
			m_periodPane->Layout();   // …and the strip arranges its own row once it has a size
	}

	m_byPeriods->Enable(!m_readOnly && applies);
	m_byPeriods->SetValue(periods != nullptr);

	// The unit: what the field says, or Month for a level about to be given one — the period a report
	// is asked for more often than any other, so the common case is one click.
	int unitAt = -1;
	const std::vector<std::pair<ibTotalsPeriod, ibString>>& units = ibPeriodUnits();
	for (size_t i = 0; i < units.size(); ++i) {
		const bool match = periods != nullptr
			? units[i].second.IsSameAs(periods->m_unit, false)
			: units[i].first == ibTotalsPeriod::Month;
		if (match) { unitAt = static_cast<int>(i); break; }
	}
	m_periodUnit->SetSelection(unitAt);

	// ChangeValue, not SetValue: filling the panel is not somebody typing in it, and the difference
	// is exactly the edit event the commit rule below depends on.
	m_periodFrom->ChangeValue(periods != nullptr && periods->m_from
		? ibRenderQueryExpr(*periods->m_from) : ibString());
	m_periodTo->ChangeValue(periods != nullptr && periods->m_to
		? ibRenderQueryExpr(*periods->m_to) : ibString());
	// …and what stands in them now came from the level, so there is nothing of a person's in there
	// to commit. (A pending edit is committed by the focus leaving the field, which happens before a
	// click reaches the grid — so switching levels mid-typing lands on the level being left.)
	m_periodBoundsEdited = false;

	// The unit and the bounds only mean anything once the switch is on — off, they are what the
	// level WOULD be read by, and offering them would suggest the level already is. (The bounds are
	// PARAMETERS more often than dates — `&PeriodStart` — and both are optional: left empty, the
	// range is the data's own first and last period.)
	const bool live = !m_readOnly && applies && periods != nullptr;
	m_periodUnit->Enable(live);
	m_periodFrom->Enable(live);
	m_periodTo->Enable(live);
}

void ibDialogQueryConstructor::FillUnions()
{
	// THE BRANCH LIST BELONGS TO THE STATEMENT, not to the branch being edited — otherwise
	// selecting branch 2 would show branch 2's own (empty) union list and the strip would vanish
	// under the person using it.
	const ibQuerySelectPtr select = StatementSelect();

	// The TABS down the right edge: one per branch, the first being this query. Rebuilt only when the
	// count changed — a notebook re-made on every refill flickers, and its own selection event would
	// come back round as an edit (the lesson SyncNotebookPages already carries).
	if (m_branchStrip != nullptr) {
		const size_t branches = select != nullptr ? select->m_unions.size() + 1 : 0;
		if (m_branchStrip->GetPageCount() != branches) {
			m_branchStrip->DeleteAllPages();
			for (size_t i = 0; i < branches; ++i)
				m_branchStrip->AddPage(new ibPanel(m_branchStrip),
					ibString::Format(_("Query %u"), static_cast<unsigned int>(i + 1)));
		}
		const int wanted = m_unionBranch + 1;
		if (wanted >= 0 && static_cast<size_t>(wanted) < m_branchStrip->GetPageCount()
		    && m_branchStrip->GetSelection() != wanted)
			m_branchStrip->SetSelection(wanted);
		ShowBranchStrip();
	}

	if (m_unionModel != nullptr)
		m_unionModel->SetContent(select);
	if (m_unionFieldModel == nullptr || m_unionFields == nullptr)
		return;

	m_unionFieldModel->SetContent(select);

	// ONE COLUMN PER BRANCH, rebuilt only when the count changed. The map's shape follows the
	// query; rebuilding it on every refill would flicker for nothing (the same lesson the tab set
	// taught — see SyncNotebookPages).
	const unsigned int wanted = 1 + m_unionFieldModel->BranchCount();   // the name column + a branch each
	if (m_unions != nullptr && m_unionFields->GetColumnCount() != wanted) {
		// Let go by the tree, the columns are ours to free (ibDataViewColumnGroup::ClearColumns) — and the grid
		// forgets every pointer it kept to them as it lets go (WXColumnTreeChanged). Kept while a cell of theirs
		// is being edited: its editor still belongs to one of them.
		std::vector<ibDataViewColumn*> old;
		for (unsigned int i = 0; i < m_unionFields->GetColumnCount(); ++i)
			old.push_back(m_unionFields->GetColumn(i));
		const bool editing = std::any_of(old.begin(), old.end(), [](const ibDataViewColumn* column) {
			return column != nullptr && column->GetRenderer() != nullptr && column->GetRenderer()->GetEditorCtrl() != nullptr;
		});
		if (editing)
			old.clear();
		m_unionFields->GetRootColumnGroup()->ClearColumns();
		for (ibDataViewColumn* column : old)
			delete column;
		// CALLED WHAT IT IS. The header said "Field name", so a person looking for the aliases saw a
		// column of names identical to the branch columns and concluded there were none. It is the
		// ALIAS — the output field's name — and it is typed into.
		// ⚠ ICON-TEXT, AND STILL EDITABLE. The model hands this cell a picture with its text (these
		// rows are the output FIELDS), and a plain text renderer cannot read that value — it drew an
		// EMPTY cell for every row whose field resolved to an icon, which is the worst possible way
		// to fail: the ones that stayed visible were exactly the ones nothing was found for.
		// Editable because this is the one place an output field is named.
		m_unionFields->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(_("Alias"),
			new ibDataViewIconTextRenderer(ibDataViewIconTextRenderer::GetDefaultType(),
				wxDATAVIEW_CELL_EDITABLE),
			kUnionColName, FromDIP(220), wxAlignment::wxALIGN_LEFT));
		// ⭐ EACH BRANCH CELL IS A CHOICE OF THAT BRANCH'S OWN FIELDS. A union is lined up BY HAND —
		// two branches over different tables rarely spell the same field the same way, and reading
		// the line-up off by name is right often enough to be misleading. The empty entry is an
		// answer too: this branch supplies nothing here, and the column is NULL for its rows.
		for (unsigned int branch = 0; branch < m_unionFieldModel->BranchCount(); ++branch)
			m_unionFields->GetRootColumnGroup()->AppendColumn(new ibDataViewColumn(
				ibString::Format(_("Query %u"), branch + 1),
				new ibRowChoiceRenderer([this, branch]() -> wxArrayString {
					wxArrayString words;
					words.Add(wxEmptyString);   // supplies nothing -> NULL
					const wxArrayString fields = m_unionFieldModel->FieldsOfBranch(branch);
					WX_APPEND_ARRAY(words, fields);
					return words;
				}, m_readOnly ? wxDATAVIEW_CELL_INERT : wxDATAVIEW_CELL_EDITABLE),
				kUnionColName + 1 + branch, FromDIP(220), wxAlignment::wxALIGN_LEFT));
	}
}
void ibDialogQueryConstructor::FillAdvanced()
{
	const ibQuerySelectPtr select = Current();
	const bool has = select != nullptr;

	// A SELECT PICKS ITS RECORDS by the three words; a LOCK picks none and holds them, SHARED or not; a DROP does
	// neither. Each word is live for the kind it belongs to and greyed for the others.
	const ibQueryAstStatement* statement = m_statement < m_package.m_statements.size()
		? &m_package.m_statements[m_statement] : nullptr;
	const bool selects = statement == nullptr
		|| !(statement->IsDrop() || statement->IsLock());
	const bool locks = statement != nullptr && statement->IsLock();

	m_distinct ->SetValue(has && select->m_distinct);
	m_allowed  ->SetValue(has && select->m_allowed);
	m_useTop   ->SetValue(has && select->m_top > 0);
	m_topCount ->SetValue(has && select->m_top > 0 ? static_cast<int>(select->m_top) : 10);
	m_useTop   ->Enable(selects);
	m_topCount ->Enable(selects && has && select->m_top > 0);
	m_distinct ->Enable(selects);
	m_allowed  ->Enable(selects);
	if (m_lockShared != nullptr) {
		m_lockShared->SetValue(locks && statement->m_lock->m_mode == ibQueryLockModeAst::Shared);
		m_lockShared->Enable(locks);
	}
}

void ibDialogQueryConstructor::FillPreview()
{
	if (m_preview == nullptr)
		return;
	const bool wasFilling = m_filling;
	m_filling = true;
	m_preview->SetText(ibRenderQueryPackage(m_package));
	ibMarkQueryText(m_preview);   // the marks go with the text they marked
	m_filling = wasFilling;
	ShowEngineVerdict();
}

// ONE GATE FOR EVERY NAME THE USER TYPES. The language decides what a name can be — asked of the
// LEXER, whose definition of an identifier is the only one that matters. `Reference f 3` is not one,
// and the constructor used to accept it, write it into the text and then show its own engine's
// lexical error back: a window arguing with itself about text it produced.
bool ibDialogQueryConstructor::AcceptName(const wxString& name, const wxString& what)
{
	if (ibQueryLexer::IsIdentifier(name))
		return true;

	// ⚠ TOLD, NOT MENTIONED. A refused name used to leave a sentence on the verdict line at the
	// bottom of the window while the cell quietly kept its old text — and a person watching the
	// cell has no reason to look at the far edge of the dialog. The rejection has to arrive where
	// the eyes already are, and only then does the old value come back.
	ibMessageBox(ibString::Format(
			_("'%s' cannot be a %s.\n\nA name is one word: letters, digits and underscores, "
			  "with no spaces or punctuation."), name, what),
		_("Query constructor"), wxOK | wxICON_WARNING, this);
	return false;
}

// ⭐⭐ ONE VERDICT, FOR THE LINE AND FOR THE BUTTON.
//
// "Is this query sound" has TWO sources, and the line under the tabs shows both: what the ENGINE says
// about the query, and the one thing only the WINDOW knows — a link the author started and left
// empty. The engine cannot see that one: two tables with no link is a complete query (they are
// multiplied), so "no link" and "a link I have not finished" are the same AST, and the difference
// lives in this window's own state.
//
// It was asked in two places with two different definitions: the line showed both, OK consulted only
// the engine. So a query glowing red closed without a word — which is the shape that teaches people
// the red line is decoration. Asked once here, both places get the same answer by construction.
bool ibDialogQueryConstructor::Verdict(wxString& message) const
{
	const wxString unfinished = m_linkModel != nullptr ? m_linkModel->UnfinishedLink() : wxString();
	if (!unfinished.IsEmpty()) {
		// ⚠ ASCII ONLY IN A STRING LITERAL. The sources carry no BOM, so MSVC reads them in the
		// system codepage: an em dash typed here reaches the screen as three mojibake characters,
		// its UTF-8 bytes read one at a time. Dashes belong in comments, where nobody renders them.
		message = ibString::Format(
			_("the link on '%s' has no condition: write one, or delete the link. Two tables with no "
			  "link between them are simply multiplied."), unfinished);
		return false;
	}
	return AskEngine(message);
}

bool ibDialogQueryConstructor::AskEngine(wxString& message) const
{
	message.clear();
	try {
		ibQueryParser parser;
		const ibQueryPackage read = parser.ParsePackage(ibRenderQueryPackage(m_package));

		// ⚠ PARSING IS NOT THE WHOLE QUESTION. In this language names are resolved against metadata
		// at EXECUTION, so the parser cannot tell `Code` from `DataVersionPredefinedName` — both are
		// legal identifiers. A verdict line that said "the engine reads this query" after parsing
		// alone was true about the grammar and false about the query, which is the worst shape a
		// reassurance can have.
		//
		// So the names are resolved too, by the SAME resolver the execution uses, and its words come
		// back verbatim. It stays silent where it cannot verify (a temp table outside its package, a
		// nested query's own tables) rather than inventing an error.
		//
		// ⚠ INSIDE THE METADATA SCOPE, or it verifies nothing. Sources register on the APPLICATION'S own
		// factory, and the resolver reads that application from ibSourceMetaDataScope — without the scope
		// it knocks on the global factory, fails to find the metaclass at all, and the check falls
		// silent by its own "never a false error" rule. Which is exactly how it managed to pass a
		// query naming a field nothing has. The application was handed to this dialog for precisely this.
		const ibSourceMetaDataScope resolveAgainst(m_metaData);
		m_model.CheckNames(read);
		return true;
	}
	catch (const ibCoreException& e) {
		message = e.GetErrorDescription();   // VERBATIM. The core said it; the dialog only carries it.
		return false;
	}
}

void ibDialogQueryConstructor::ShowEngineVerdict()
{
	if (m_status == nullptr)
		return;

	wxString message;
	const bool valid = Verdict(message);
	m_status->SetForegroundColour(valid
		? wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)
		: wxColour(0xC0, 0x30, 0x30));
	m_status->SetLabelText(valid ? wxString(_("The query engine reads this query.")) : message);
	m_status->Refresh();
}


// ⭐⭐ WHAT THE CARET IS ON, asked of the TREE. A separator is a node and its groupings are its
// children, so the answer is a coordinate — which node, and which level of it — rather than a row
// number that would change meaning the moment a node above collapses or expands.
ibQueryNodeRow ibDialogQueryConstructor::SelectedTotalsAt() const
{
	if (m_totalsDimensions == nullptr)
		return ibQueryNodeRow();
	const ibDataViewItem item = m_totalsDimensions->GetSelection();
	if (!item.IsOk())
		return ibQueryNodeRow();
	return ibQueryNodeTreeModel::AtOf(item);
}

// WHERE A NEW GROUPING GOES — the node the caret is on, or the hidden node when nothing is picked.
// This is what makes a separator usable with a mouse: click it (or anything under it) and the next
// field you add lands there.
int ibDialogQueryConstructor::SelectedTotalsNode() const
{
	return SelectedTotalsAt().m_node;
}

// THE LEVELS OF ONE NODE — the hidden node's live on the select itself, a separator's on the
// separator. One accessor, so nothing below has to branch on which kind of node it is holding.
std::vector<ibQueryTotalDim>* ibDialogQueryConstructor::LevelsOfNode(const ibQuerySelectPtr& select, int node) const
{
	if (select == nullptr)
		return nullptr;
	if (node == wxNOT_FOUND)
		return &select->m_totalsBy;
	if (node < 0 || static_cast<size_t>(node) >= select->m_totalsSplits.size())
		return nullptr;
	return &select->m_totalsSplits[static_cast<size_t>(node)].m_levels;
}
