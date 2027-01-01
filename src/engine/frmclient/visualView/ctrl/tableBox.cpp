////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a table of a view
////////////////////////////////////////////////////////////////////////////

#include "tableBox.h"

#include <wx/itemattr.h>   // wxItemAttr — the header's look
#include <wx/renderer.h>   // wxRendererNative::DrawCheckMark — a boolean cell

#include "core/serialize/dataBuilder.h"              // ibDataValue — a column's width, as its property takes it
#include "core/style/style.h"                        // ibStyle — a table's platform background
#include "deskgui/typeconv.h"                        // typeConv::ColourToWxColour
#include "frmclient/backend/appData.h"               // StudioMode — no table's rows are read there
#include "frmclient/mainFrame/settings/keybinder.h"  // ibKeyBinder — a key pressed, written as a Shortcut is
#include "frmclient/visualView/commandBar.h"
#include "frmclient/visualView/visualHostClient.h"   // a studio's host selects and moves by it
#include "frmclient/win/picture.h"
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/dataview/dataview.h"
#include "deskgui/univ/dataview/headerctrlg.h"
#include "deskgui/univ/menu.h"
#include "deskgui/univ/theme.h"          // ibThemeEngine — the table's ground is the theme's
#include "deskgui/univ/colourScheme.h"   // wxTHEME_COLOUR

#include <set>

#include <wx/fdrepdlg.h>   // wxFindDialogEvent — Find, as the doc manager's dialog asks it

namespace {

// A table's own properties, as its node writes them — itself less its columns and its State — with what of the State
// its window takes (UpdateWindow): what laying on again would only lay out and repaint.
ibProtocolNode PropertiesOf(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);
	ibProtocolNode properties = node.Clone();
	properties.Remove(ibProtocol::ibNode::Children);
	properties.Remove(ibProtocol::ibForm::ibState::State);
	properties.SetValue(ibProtocol::ibForm::ibProperty::Enabled, state.GetBool(ibProtocol::ibForm::ibState::Enabled, true))
		.SetValue(ibProtocol::ibForm::ibProperty::Visible, state.GetBool(ibProtocol::ibForm::ibState::Visible, true))
		.SetValue(ibProtocol::ibForm::ibProperty::Tooltip, state.GetString(ibProtocol::ibForm::ibState::Tooltip));
	return properties;
}

} // namespace

// THE TABLE'S DATA VIEW — the desktop's ibTableViewCtrl: the data view, and what a table asks of it beside — the row
// read that a handle names, and a row's state picture as the client was sent it. The data view finds a row by its
// object; the server names it by its handle.
class ibTableViewCtrl : public ibDataViewCtrl {
public:

	ibTableViewCtrl(wxWindow* parent, long style)
		: ibDataViewCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, style) {}

	virtual wxBitmap PictureById(const ibPictureId& picture) const override { return ibProtocolPictureById(picture); }

	// The row read of that handle — none: not among the rows read.
	ibDataViewItem FindRow(long long handle) const
	{
		for (unsigned int row = 0; row < GetRowCount(); ++row) {
			const ibDataViewItem item = GetItemByRow(row);
			if (ibViewTableModel::HandleOf(item) == handle)
				return item;
		}
		return ibDataViewItem();
	}
};

// THE DATA VIEW'S COLUMN OF A TABLE COLUMN — the desktop's ibDataViewColumnObject, of its column control: the arrow
// the data view drops after each read is put back as the column says the server sorts (SyncSortArrowFromModel).
class ibViewTableColumnObject : public ibDataViewColumn {
public:

	ibViewTableColumnObject(const ibValueModelTableBoxColumn& column, ibDataViewRenderer* renderer, ibModelId modelColumn)
		: ibDataViewColumn(wxEmptyString, renderer, modelColumn, ibDVC_DEFAULT_WIDTH,
			wxALIGN_CENTER, wxDATAVIEW_COL_REORDERABLE), m_column(column) {}

	virtual void SyncSortArrowFromModel() override
	{
		if (m_column.GetSort() != 0)
			SetSortOrder(m_column.GetSort() > 0);
	}

private:

	const ibValueModelTableBoxColumn& m_column;
};

//***********************************************************************************
//*                                   tableBox                                      *
//***********************************************************************************

ibValueModelTableBox::ibValueModelTableBox(ibVisualHostClient& host, long long controlId)
	: ibValueWindow(host, controlId), m_alive(std::make_shared<bool>(true))
{
}

ibValueModelTableBox::~ibValueModelTableBox() = default;

void ibValueModelTableBox::Create(wxWindow* parent, const ibProtocolNode& node)
{
	// The table's frame is the box's, round its command bar too: the bar is the table's, one box with it - framed round
	// the rows alone, the bar stood over them with no line round it (2026-11-13, Max: "the table is all lines").
	m_panel = new ibPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxBORDER_SIMPLE);
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);

	// The chrome: its command bar above it.
	m_commandBar = std::make_unique<ibViewCommandBar>(m_panel, GetVisualHost(), [this](ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args) {
		if (event == ibProtocol::ibEvent::ibKind::Command)
			CallAsAction(event, args);
		else
			Send(event, args);   // its search field's
	});
	sizer->Add(m_commandBar->GetWindow(), 0, wxEXPAND);

	m_dataView = new ibTableViewCtrl(m_panel,
		wxDV_SINGLE | wxDV_HORIZ_RULES | wxDV_VERT_RULES | wxDV_ROW_LINES | wxDV_VARIABLE_LINE_HEIGHT | wxBORDER_NONE);
	m_dataView->SetBackgroundColour(wxTHEME_COLOUR(WINDOW));   // the content's, white in the light look (a fixed white held the dark look's light text)
	// Its least is its command bar and the data view's frame (ibDataViewCtrl::DoGetBestSize) — the rest is the room its
	// holder gives it, and its MinimumSize where the form sets one; none of its own (a size of its own stood here,
	// 150 × 75, 2026-12-04).
	sizer->Add(m_dataView, 1, wxEXPAND);
	m_panel->SetSizer(sizer);

	// The rows — read once the table has its size and its columns (the data view's bootstrap, on the next idle), on
	// its thread; what an answer leaves to the UI comes back here, if this is still here. State's Rows (the first page)
	// is served here once when the reset asks from the top — no wire call.
	std::weak_ptr<bool> alive = m_alive;
	ibViewFetcher wire = MakeFetcher();
	// …none in the studio: its tables have no rows to show, the server reads none there (ibValueModelTableBox::Fetch) —
	// a form tried out in it was refused (404), each of its tables (2026-10-15).
	const bool studio = appData->StudioMode();
	ibViewFetcher fetcher = [this, wire, studio](const ibProtocolNode& request, ibProtocolNode& answer) -> bool {
		// The page State's Rows was read as: from the top, or around the row the server stands on — Anchor, when this side
		// had been given it — with its Count and as many rows ahead (Before), the top saying so (Begin). Taken for a read it
		// holds all of: that Anchor, no larger a Count, no more rows ahead than it has — or the top reached.
		const long long held = m_firstDraw.GetInt(ibProtocol::ibForm::ibTable::Count);
		const long long ahead = m_firstDraw.GetInt(ibProtocol::ibForm::ibTable::Before);
		const long long wanted = request.GetInt(ibProtocol::ibForm::ibTable::Before);
		const bool reset = m_hasFirstDraw
			&& request.GetInt(ibProtocol::ibForm::ibTable::Direction) == static_cast<int>(ibProtocol::ibForm::ibTable::ibDirection::Reset)
			&& request.GetInt(ibProtocol::ibForm::ibTable::Parent) == 0;
		if (reset
			&& request.GetInt(ibProtocol::ibForm::ibTable::Anchor) == m_firstDraw.GetInt(ibProtocol::ibForm::ibTable::Anchor)
			&& (held == 0 || request.GetInt(ibProtocol::ibForm::ibTable::Count) <= held)
			&& (wanted == 0 || m_firstDraw.GetBool(ibProtocol::ibForm::ibTable::Begin)
				|| (m_firstDraw.Has(ibProtocol::ibForm::ibTable::Before) && ahead >= wanted))) {
			answer = std::move(m_firstDraw);
			m_hasFirstDraw = false;
			m_firstDraw = ibProtocolNode();
			return true;
		}
		// …AND ONE THAT IS THE WHOLE LEVEL — Begin and End — answers a read anew around any row of it: the read after a
		// cell's Change names the client's own cursor (its top row), not the row the server stands on. The page is cut out
		// of it as the server would have read it.
		const long long anchor = request.GetInt(ibProtocol::ibForm::ibTable::Anchor);
		if (reset && anchor != 0 && held > 0 && m_firstDraw.GetBool(ibProtocol::ibForm::ibTable::End)
			&& m_firstDraw.GetBool(ibProtocol::ibForm::ibTable::Begin)) {
			const std::vector<ibProtocolNode> rows = m_firstDraw.Children();
			std::size_t at = 0;
			while (at < rows.size() && rows[at].GetId() != anchor)
				++at;
			if (at < rows.size()) {
				const long long count = request.GetInt(ibProtocol::ibForm::ibTable::Count);
				const std::size_t from = at - std::min<std::size_t>(at, static_cast<std::size_t>(std::max(0LL, wanted)));
				const std::size_t to = count > 0 ? std::min(rows.size(), at + static_cast<std::size_t>(count)) : rows.size();
				ibProtocolNode page;
				for (const auto& entry : m_firstDraw.Entries()) {
					if (entry.first != ibProtocol::ibNode::Children && entry.first != ibProtocol::ibForm::ibTable::Before
						&& entry.first != ibProtocol::ibForm::ibTable::Begin && entry.first != ibProtocol::ibForm::ibTable::End
						&& entry.first != ibProtocol::ibForm::ibTable::Anchor && entry.first != ibProtocol::ibForm::ibTable::Count)
						page.SetValue(entry.first, entry.second);
				}
				for (std::size_t idx = from; idx < to; ++idx) {
					ibProtocolNode row = page.AddChild();
					for (const auto& entry : rows[idx].Entries())
						row.SetValue(entry.first, entry.second);
				}
				if (request.Has(ibProtocol::ibForm::ibTable::Before))
					page.SetValue(ibProtocol::ibForm::ibTable::Before, static_cast<long long>(at - from));
				if (from == 0)
					page.SetValue(ibProtocol::ibForm::ibTable::Begin, true);
				if (to == rows.size())
					page.SetValue(ibProtocol::ibForm::ibTable::End, true);
				answer = std::move(page);
				m_hasFirstDraw = false;
				m_firstDraw = ibProtocolNode();
				return true;
			}
		}
		return !studio && wire(request, answer);
	};
	ibViewTableModel* const model = new ibViewTableModel(std::move(fetcher), [this, alive](const ibViewTableModel::ibAnswer& answer) {
		wxTheApp->CallAfter([this, alive, answer]() {
			if (alive.lock())
				OnAnswered(answer);
		});
	});
	m_dataView->AssociateModel(model);
	model->DecRef();   // the data view holds it

	m_dataView->Bind(wxEVT_IDLE, &ibValueModelTableBox::OnIdle, this);
	m_dataView->Bind(ibEVT_DATAVIEW_SELECTION_CHANGED, &ibValueModelTableBox::OnSelectionChanged, this);
	m_dataView->GetMainWindow()->Bind(wxEVT_LEFT_UP, &ibValueModelTableBox::OnCellCursor, this);
	m_dataView->GetMainWindow()->Bind(wxEVT_KEY_UP, &ibValueModelTableBox::OnCellCursor, this);
	m_dataView->GetMainWindow()->Bind(wxEVT_KEY_DOWN, &ibValueModelTableBox::OnKeyDown, this);
	m_dataView->GetMainWindow()->Bind(wxEVT_LEFT_DOWN, &ibValueModelTableBox::OnMainWindowClick, this);
	m_dataView->Bind(ibEVT_DATAVIEW_ITEM_ACTIVATED, &ibValueModelTableBox::OnItemActivated, this);
	m_dataView->Bind(ibEVT_DATAVIEW_ITEM_START_EDITING, &ibValueModelTableBox::OnItemStartEditing, this);
	m_dataView->Bind(ibEVT_DATAVIEW_ITEM_EDITING_STARTED, &ibValueModelTableBox::OnItemEditingStarted, this);
	m_dataView->Bind(ibEVT_DATAVIEW_ITEM_EDITING_DONE, &ibValueModelTableBox::OnItemEditingDone, this);
	// The cell editor's buttons — they travel up from the editor to the table, which knows the cell.
	m_dataView->Bind(wxEVT_CONTROL_BUTTON_SELECT, &ibValueModelTableBox::OnEditorButton, this);
	m_dataView->Bind(wxEVT_CONTROL_BUTTON_OPEN, &ibValueModelTableBox::OnEditorButton, this);
	m_dataView->Bind(wxEVT_CONTROL_BUTTON_CLEAR, &ibValueModelTableBox::OnEditorButton, this);
	m_dataView->Bind(ibEVT_DATAVIEW_COLUMN_HEADER_CLICK, &ibValueModelTableBox::OnColumnClick, this);
	m_dataView->Bind(ibEVT_DATAVIEW_COLUMN_REORDERED, &ibValueModelTableBox::OnColumnReordered, this);
	m_dataView->Bind(ibEVT_DATAVIEW_ITEM_CONTEXT_MENU, &ibValueModelTableBox::OnContextMenu, this);
	m_dataView->GenericGetHeader()->Bind(ibEVT_HEADER_END_RESIZE, &ibValueModelTableBox::OnHeaderEndResize, this);
	// Find — handed to the table's window (GetWindow) by its form's view.
	m_panel->Bind(wxEVT_FIND, &ibValueModelTableBox::OnFind, this);
	m_panel->Bind(wxEVT_FIND_NEXT, &ibValueModelTableBox::OnFind, this);
}

void ibValueModelTableBox::Update(const ibProtocolNode& node)
{
	// THE TABLE'S OWN PROPERTIES — laid on only when they are others than laid last. The desktop laid them once per
	// update of its form; here the table is drawn again on every answer that moved its State — the cursor, the rows
	// read anew, an editor opened — and each of them lays the data view out again and repaints it (FreezeTo, the
	// header's height and look, the panel's sizes): the table blinked on every move.
	const ibProtocolNode properties = PropertiesOf(node);
	if (properties != m_properties) {
		m_properties = properties;

		// The desktop's OnUpdated: the header and the footer, their heights in lines, the rows and columns frozen, how
		// the cursor stands.
		m_dataView->ShowHeaderWindow(node.GetBool(ibProtocol::ibForm::ibTable::Header, true));
		m_dataView->SetHeaderHeight(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibTable::HeaderHeight, 1)));
		m_dataView->ShowFooterWindow(node.GetBool(ibProtocol::ibForm::ibTable::Footer, false));
		m_dataView->SetFooterHeight(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibTable::FooterHeight, 1)));
		m_dataView->FreezeTo(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibTable::FreezeRow)),
			static_cast<int>(node.GetInt(ibProtocol::ibForm::ibTable::FreezeCol)));
		m_dataView->SetSelectionMode(node.GetInt(ibProtocol::ibForm::ibTable::RowSelectionMode, ibDataViewSelectRow) == ibDataViewSelectCell
			? ibDataViewSelectCell : ibDataViewSelectRow);

		// The lines between the cells (its HorizontalLines, VerticalLines): the data view draws a rule of a kind while
		// its style has the flag, read on every paint. The header and the footer draw their own separators.
		// …and it takes several rows at a time while its style says so (SelectionMode).
		long style = m_dataView->GetWindowStyleFlag() & ~(wxDV_HORIZ_RULES | wxDV_VERT_RULES | wxDV_MULTIPLE);
		if (static_cast<ibProtocol::ibForm::ibTable::ibSelectionMode>(node.GetInt(ibProtocol::ibForm::ibTable::SelectionMode))
			== ibProtocol::ibForm::ibTable::ibSelectionMode::MultiRow)
			style |= wxDV_MULTIPLE;
		if (node.GetBool(ibProtocol::ibForm::ibTable::HorizontalLines, true))
			style |= wxDV_HORIZ_RULES;
		if (node.GetBool(ibProtocol::ibForm::ibTable::VerticalLines, true))
			style |= wxDV_VERT_RULES;
		if (style != m_dataView->GetWindowStyleFlag()) {
			m_dataView->SetWindowStyleFlag(style);
			m_dataView->Refresh();
		}

		// Its own background, when the form leaves it empty, the content's in the look in force (as the web client's table).
		const wxColour platform = GetPlatformBackground(), themed = wxTHEME_COLOUR(WINDOW);
		UpdateWindow(m_panel, node, platform, themed);

		// The table's look onto the data view itself and its header — the desktop's OnUpdated: the panel around it is
		// the chrome, the font and the colours are the table's.
		ApplyLook(m_dataView, node, platform, themed);
		m_dataView->SetHeaderAttr(wxItemAttr(m_dataView->GetForegroundColour(), m_dataView->GetBackgroundColour(),
			m_dataView->GetFont()));
		// …and its command bar takes the table's look too (the desktop's ApplyLook(part)).
		ApplyLook(m_commandBar->GetWindow(), node, platform, themed);
	}

	UpdateState(node.FindChild(ibProtocol::ibForm::ibState::State), nullptr);
}

void ibValueModelTableBox::Update(const ibProtocolNode& node, const ibProtocolNode& patch)
{
	// Its properties among what changed — laid on as a whole (Update); its State alone — only what of it changed: an
	// answer that moved the cursor neither builds the command bar again nor repaints it.
	if (patch.GetChangeCount() > (patch.Has(ibProtocol::ibForm::ibState::State) ? 1u : 0u)) {
		Update(node);
		return;
	}
	const ibProtocolNode changed = patch.FindChild(ibProtocol::ibForm::ibState::State);
	UpdateState(node.FindChild(ibProtocol::ibForm::ibState::State), &changed);
}

void ibValueModelTableBox::UpdateState(const ibProtocolNode& state, const ibProtocolNode* changed)
{
	// ⭐ "ALL OF IT" IS NO NODE: an ibProtocolNode() is a node with no entries, and as `changed` it named nothing — a
	// table built anew had no command bar, no context menu, no current row.
	const bool whole = changed == nullptr;

	if (whole || changed->Has(ibProtocol::ibForm::ibCommandBar::CommandBar))
		m_commandBar->Update(state.FindChild(ibProtocol::ibForm::ibCommandBar::CommandBar));
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::ContextMenu)) {
		// A copy — the frame changes under a handle into it with the next answer.
		const ibProtocolNode contextMenu = state.FindChild(ibProtocol::ibForm::ibTable::ContextMenu);
		m_contextMenu = contextMenu.IsNode() ? contextMenu.Clone() : ibProtocolNode();
	}

	// ⚠ THE FIRST PAGE IS A READ OF THE ARRANGEMENT IT CAME WITH — its Version, its view mode. One held from an earlier
	// frame (the read it rode for went around another row and did not take it) is dropped when either moves, before the
	// mode below schedules its read: kept, it answered the next view mode's read — the tree's top level with its groups
	// served to a List, and the group open before opened in it (Max, 2026-12-03: "set the list, and the system glitched").
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::Version) || changed->Has(ibProtocol::ibForm::ibTable::ViewMode)) {
		m_hasFirstDraw = false;
		m_firstDraw = ibProtocolNode();
	}

	// How the rows are shown — the State's: the person switches it.
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::ViewMode))
		m_dataView->SetViewMode(static_cast<ibDataViewViewMode>(state.GetInt(ibProtocol::ibForm::ibTable::ViewMode,
			static_cast<int>(ibProtocol::ibForm::ibTable::ibViewMode::Hierarchical))));

	// The first page may already ride in this State's frame (Rows). Else the data view fetches, as before.
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::Rows)) {
		if (state.Has(ibProtocol::ibForm::ibTable::Rows)) {
			m_firstDraw = state.FindChild(ibProtocol::ibForm::ibTable::Rows).Clone();
			m_hasFirstDraw = true;
		}
	}

	// The level the server left — the top, said once (a list's setting replaced: its groups were the old arrangement's).
	// Every crumb goes up at once, and the level is read from the top — from the page above, when it is that read.
	//
	// ⚠ A WORD SAID IS IN THE FRAME THAT SAYS IT, not in what the frame changed: the State is read anew for every frame
	// (ibVisualHost::RefreshControl), so the word is there only when said — and said in two frames running it is no change,
	// the patch carries none. A grouping line deleted twice, the client entered the group of its row in between: the
	// second «leave it» was the first one's twin, the client stayed in a folder the server had forgotten, and every read
	// under it was refused (Max, 2026-12-01: "The folder is no longer in the list."). The row named below the same.
	if (state.Has(ibProtocol::ibForm::ibTable::Parent))
		m_dataView->SetTopParent(ibDataViewItem());

	// The rows read anew when the server has — the first time, the data view reads them by itself (or from Rows above).
	bool readAnew = false;
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::Version)) {
		const long long version = state.GetInt(ibProtocol::ibForm::ibTable::Version);
		readAnew = m_version != -1 && version != m_version;
		if (readAnew)
			m_dataView->SchedulePagedRefresh();
		m_version = version;
	}

	// THE ROWS WRITTEN AGAIN IN PLACE (Changed): each read into the one held and drawn — none of the others read, the scroll,
	// the cursor and an open editor where they are. The patch names those that differ; what they are is the State's.
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::Changed)) {
		const ibProtocolNode written = state.FindChild(ibProtocol::ibForm::ibTable::Changed);
		std::set<long long> differ;
		for (const ibProtocolNode& row : (whole ? written : changed->FindChild(ibProtocol::ibForm::ibTable::Changed)).Children())
			differ.insert(row.GetId());
		for (const ibProtocolNode& row : written.Children()) {
			const ibDataViewItem item = differ.contains(row.GetId()) ? m_dataView->FindRow(row.GetId()) : ibDataViewItem();
			if (!item.IsOk())
				continue;   // as it was, or not held here: read as it is come to
			ibViewTableModel::ReadRow(item, row);
			m_dataView->GetModel()->ItemChanged(item);
		}
	}

	// The row the server moved the cursor to — it says none back that the client told it.
	//
	// ⭐ ONE NAMED WITH THE ROWS READ ANEW IS THE ONE THAT READ STANDS ON — never the row shown, which is the old rows'
	// (another arrangement put it in another folder): it is stamped for the read (SetPagedRestoreSelection), which asks
	// the folders it lies in and opens or enters them, whatever the view. One road for every row the server names with
	// a new set — selected in the old rows, a row it named that the client had already was left behind as the read
	// went to the top (Max, 2026-12-01: "converge them").
	if (state.Has(ibProtocol::ibForm::ibTable::CurrentRow)) {
		const long long currentRow = state.GetInt(ibProtocol::ibForm::ibTable::CurrentRow);
		if (currentRow != 0 && readAnew) {
			m_currentRow = currentRow;
			m_selectPending = false;
			ibJournalInfo(wxT("table"), wxT("current row %lld, the read anew stands on it"), currentRow);
			ibViewTableRow* const stub = new ibViewTableRow(currentRow, ibDataViewItem());
			m_dataView->SetPagedRestoreSelection(ibDataViewItem(stub));
			stub->DecRef();   // the item holds it
		}
		else if (currentRow != 0)
			SelectRow(currentRow);
	}
	// …and the column — the cell Find found; it too is said only when the server moved it.
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::CurrentColumn)) {
		const long long currentColumn = state.GetInt(ibProtocol::ibForm::ibTable::CurrentColumn);
		for (unsigned int idx = 0; currentColumn != 0 && idx < m_dataView->GetColumnCount(); ++idx) {
			ibDataViewColumn* const column = m_dataView->GetColumn(idx);
			if (column->GetModelColumn() == currentColumn) {
				m_currentColumn = currentColumn;
				m_dataView->SetCurrentColumn(column);
				break;
			}
		}
	}

	// A row activated: the server opens a cell's editor (an editable row) — the answer that says so opens it here.
	if (whole || changed->Has(ibProtocol::ibForm::ibTable::Edit)) {
		const ibProtocolNode edit = state.FindChild(ibProtocol::ibForm::ibTable::Edit);
		if (m_awaitEdit && edit.IsNode()) {
			m_awaitEdit = false;
			m_openRow = edit.GetInt(ibProtocol::ibForm::ibTable::Row);
			m_openColumn = edit.GetInt(ibProtocol::ibForm::ibTable::Column);
			OpenEditor();
		}
	}
}

wxWindow* ibValueModelTableBox::GetWindow() const
{
	return m_panel;
}

ibDataViewColumnGroup* ibValueModelTableBox::GetColumnHolder() const
{
	return m_dataView->GetRootColumnGroup();
}

wxColour ibValueModelTableBox::GetPlatformBackground() const
{
	return typeConv::ColourToWxColour(std::get<ibColour>(ibStyle::Platform().Get(ibStyleItem::FieldBackground, ibStyleLook::Light)));
}

void ibValueModelTableBox::SelectRow(long long handle)
{
	m_currentRow = handle;

	// NOT WHILE A READ IS OUT: a selection then sends the data view to read again (its restore channel drops the read
	// out and arms a new one) — and that read's answer names the current row again, for ever. It waits for the read to
	// land (OnIdle).
	const bool waited = m_selectPending;
	m_selectPending = m_dataView->IsFetchInFlight();
	ibJournalInfo(wxT("table"), wxT("current row %lld%s, the cursor on %lld"), handle,
		m_selectPending ? wxT(" once the read lands") : wxT(""), ibViewTableModel::HandleOf(m_dataView->GetCurrentItem()));
	if (m_selectPending)
		return;

	if (ibViewTableModel::HandleOf(m_dataView->GetCurrentItem()) == handle)
		return;

	// The row itself — the one read. One not read yet (a choice form opened on a value) is the row the next read stands
	// on: the data view reads around it and above it, and the read's answer names it current again.
	const ibDataViewItem row = m_dataView->FindRow(handle);
	m_selecting = true;
	if (row.IsOk()) {
		m_dataView->UnselectAll();   // the row the server put it on, and no other beside it
		m_dataView->Select(row);
		m_dataView->EnsureVisible(row);
	}
	else {
		ibViewTableRow* const stub = new ibViewTableRow(handle, ibDataViewItem());
		m_dataView->SetPagedRestoreSelection(ibDataViewItem(stub));
		stub->DecRef();   // the item holds it
		// ⚠ …AND ONE THAT WAITED FOR A READ IS READ FOR ITSELF: that read was asked around the cursor the client had, not
		// around this row, and no other is coming to stand on it. Left to the next one, a list regrouped from a table of
		// its setting stood on a row in a closed group (Max, 2026-12-01: "change the grouping from outside and the
		// current row is lost").
		if (waited)
			m_dataView->SchedulePagedRefresh();
	}
	m_selecting = false;
}

void ibValueModelTableBox::OpenEditor()
{
	// Not before its row is here: a line just made (Add) comes with the rows read anew - opened once they land (OnIdle).
	const ibDataViewItem row = m_dataView->FindRow(m_openRow);
	if (m_openRow == 0 || !row.IsOk() || m_dataView->IsFetchInFlight())
		return;
	m_openRow = 0;
	if (m_editRow != 0)
		return;   // a cell is being edited already
	for (unsigned int idx = 0; idx < m_dataView->GetColumnCount(); ++idx) {
		ibDataViewColumn* const column = m_dataView->GetColumn(idx);
		if (column->GetModelColumn() == m_openColumn) {
			m_dataView->SetCurrentColumn(column);
			m_dataView->EditItem(row, column);
			return;
		}
	}
}

bool ibValueModelTableBox::EditCurrentRow(const ibDataViewItem& item)
{
	// The current column when its cell may be entered, else the first that may — the desktop's EditCurrentRow.
	const ibDataViewColumn* editColumn = nullptr;
	const ibDataViewColumn* const current = m_dataView->GetCurrentColumn();
	if (current != nullptr && ibViewTableModel::CanEnterCell(item, current->GetModelColumn()))
		editColumn = current;
	else
		for (unsigned int idx = 0; idx < m_dataView->GetColumnCount(); ++idx) {
			const ibDataViewColumn* const column = m_dataView->GetColumn(idx);
			if (column != nullptr && ibViewTableModel::CanEnterCell(item, column->GetModelColumn())) {
				editColumn = column;
				break;
			}
		}

	if (editColumn == nullptr)
		return false;

	m_dataView->EditItem(item, editColumn);
	return true;
}

void ibValueModelTableBox::CallAsAction(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args)
{
	// As the row's activation (OnItemActivated): the editor opens here when the row has a cell that may be edited — its
	// Input tells the server the cell; otherwise the server decides — a list's row opens its object's form, a line it made
	// (Add, Copy) is to be typed into, and an editor it opens comes in the answer (State's Edit), awaited from before the
	// command goes.
	if ((args.GetInt(ibProtocol::ibEvent::Id) & eStartEditingFlag) == 0 || !EditCurrentRow(m_dataView->GetCurrentItem()))
		m_awaitEdit = true;
	Send(event, args);
}

void ibValueModelTableBox::SendCell(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args)
{
	SendCell(event, m_editRow, m_editColumn, args);
}

void ibValueModelTableBox::SendCell(ibProtocol::ibEvent::ibKind event, long long row, long long column,
	const ibProtocolNode& args)
{
	ibProtocolNode cell = args.IsNode() ? args.Clone() : ibProtocolNode();
	cell.SetValue(ibProtocol::ibForm::ibTable::Row, row).SetValue(ibProtocol::ibForm::ibTable::Column, column);
	Send(event, cell);
}

void ibValueModelTableBox::OnAnswered(const ibViewTableModel::ibAnswer& answer)
{
	if (answer.currentRow != 0)
		SelectRow(answer.currentRow);
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

void ibValueModelTableBox::OnIdle(wxIdleEvent& event)
{
	event.Skip();
	if (m_selectPending && !m_dataView->IsFetchInFlight())
		SelectRow(m_currentRow);
	if (m_openRow != 0)
		OpenEditor();
}

void ibValueModelTableBox::OnSelectionChanged(ibDataViewEvent& event)
{
	event.Skip();
	if (m_selecting)
		return;

	// Told once the click is done with: the data view says the selection changed BEFORE it puts the column clicked
	// (its mouse handler), and the column is what a command by the current column reads on the server.
	m_dataView->CallAfter([this, alive = m_alive]() {
		if (*alive)
			SendCursor();
	});
}

void ibValueModelTableBox::OnCellCursor(wxEvent& event)
{
	event.Skip();

	// A click or a key among the rows — the cursor may have gone across its row to another column, which the data
	// view says nothing of: told once the data view is done with it.
	m_dataView->CallAfter([this, alive = m_alive]() {
		if (*alive)
			SendCursor();
	});
}

void ibValueModelTableBox::SendCursor()
{
	SendCursor(m_dataView->GetCurrentItem(), m_dataView->GetCurrentColumn());
}

std::vector<long long> ibValueModelTableBox::GetSelectedRows() const
{
	std::vector<long long> rows;
	if (!m_dataView->HasFlag(wxDV_MULTIPLE))
		return rows;
	ibDataViewItemArray items;
	m_dataView->GetSelections(items);
	for (const ibDataViewItem& item : items)
		if (const long long handle = ibViewTableModel::HandleOf(item); handle != 0)
			rows.push_back(handle);
	if (rows.size() == 1 && rows.front() == ibViewTableModel::HandleOf(m_dataView->GetCurrentItem()))
		rows.clear();
	return rows;
}

void ibValueModelTableBox::SendCursor(const ibDataViewItem& item, const ibDataViewColumn* column)
{
	if (m_selecting)
		return;

	const long long handle = ibViewTableModel::HandleOf(item);
	const long long columnId = column != nullptr ? column->GetModelColumn() : 0;
	std::vector<long long> selected = GetSelectedRows();
	if (handle == 0 || (handle == m_currentRow && columnId == m_currentColumn && selected == m_selectedRows))
		return;
	ibJournalInfo(wxT("table"), wxT("the cursor moved to %lld, column %lld, the current row %lld, %u row(s) picked out"), handle,
		columnId, m_currentRow, static_cast<unsigned>(selected.size()));

	// The person went on: an activation's editor is not opened behind them.
	if (handle != m_currentRow) {
		m_awaitEdit = false;
		m_openRow = 0;
	}
	m_currentRow = handle;
	m_currentColumn = columnId;
	m_selectedRows = std::move(selected);

	// The column too, where the cursor stands on a cell — a column's model column is its id.
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Row, handle);
	if (columnId != 0)
		args.SetValue(ibProtocol::ibEvent::Column, columnId);
	for (const long long row : m_selectedRows)
		args.AddItem(ibProtocol::ibEvent::Rows, row);
	Send(ibProtocol::ibEvent::ibKind::Row, args);
}

void ibValueModelTableBox::OnItemActivated(ibDataViewEvent& event)
{
	const long long handle = ibViewTableModel::HandleOf(event.GetItem());
	if (handle == 0) {
		event.Skip();
		return;
	}

	// THE CELL FIRST — the one clicked, else the one the cursor stands on (Enter).
	const ibDataViewColumn* const column = event.GetDataViewColumn() != nullptr
		? event.GetDataViewColumn() : m_dataView->GetCurrentColumn();
	if (column != nullptr) {
		m_currentRow = handle;
		m_currentColumn = column->GetModelColumn();
	}

	// The desktop's ActivateRow: an editable cell opens here, at once, as F2 opens it (EditCurrentRow) — and its Input
	// says the row and the column (OnItemEditingStarted), so no Row goes before it. Otherwise the server opens its
	// editor in the column it has current, and a move across one row was never said (Row is sent when the row changes).
	// The server opens it too while the form answers the activation first (its Selection — subscribed to Open): the
	// handler may leave the row as it is, and an editor opened here would already stand (#883).
	// A cell picked that takes no editor opens none, not the row's first that does (the server's ActivateRow).
	const bool shut = column != nullptr && m_dataView->HasCurrentCell()
		&& !ibViewTableModel::CanEnterCell(event.GetItem(), column->GetModelColumn());
	if (IsSubscribed(ibProtocol::ibEvent::ibKind::Open) || shut || !EditCurrentRow(event.GetItem())) {
		if (column != nullptr) {
			ibProtocolNode cell;
			cell.SetValue(ibProtocol::ibForm::ibTable::Row, handle).SetValue(ibProtocol::ibForm::ibTable::Column, m_currentColumn);
			Send(ibProtocol::ibEvent::ibKind::Row, cell);
		}
		m_awaitEdit = true;
	}

	// What else activating it is the server decides — the row's object opened, a choice made — and it raises the row's
	// activation for the form.
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Row, handle);
	Send(ibProtocol::ibEvent::ibKind::Open, args);
}

void ibValueModelTableBox::OnItemStartEditing(ibDataViewEvent& event)
{
	// Only a cell the server lets be entered.
	const ibDataViewColumn* const column = event.GetDataViewColumn();
	if (column == nullptr || !ibViewTableModel::CanEnterCell(event.GetItem(), column->GetModelColumn()))
		event.Veto();
}

void ibValueModelTableBox::OnItemEditingStarted(ibDataViewEvent& event)
{
	const ibDataViewColumn* const column = event.GetDataViewColumn();
	m_editRow = ibViewTableModel::HandleOf(event.GetItem());
	m_editColumn = column != nullptr ? column->GetModelColumn() : 0;
	m_awaitEdit = false;

	// The typing started: the server takes the cell (its Edit) — the object is modified, nothing is committed. A cell only
	// read starts none.
	if (ibViewTableModel::IsCellEditable(event.GetItem(), m_editColumn))
		SendCell(ibProtocol::ibEvent::ibKind::Input, ibProtocolNode());
}

void ibValueModelTableBox::OnItemEditingDone(ibDataViewEvent& event)
{
	// What was typed, committed — a boolean's box, as a flag's is toggled (Toggle {Checked}) — or nothing: left as it was
	// opened, one of what the text may be picked, or cancelled (ibViewCellRendererInput).
	if (m_editRow != 0 && !event.IsEditCancelled()) {
		ibProtocolNode args;
		if (event.GetValue().GetType() == ibValueTypes::TYPE_BOOLEAN) {
			args.SetValue(ibProtocol::ibEvent::Checked, event.GetValue().GetBoolean());
			SendCell(ibProtocol::ibEvent::ibKind::Toggle, args);
		}
		else {
			args.SetValue(ibProtocol::ibEvent::Text, event.GetValue().GetString());
			SendCell(ibProtocol::ibEvent::ibKind::Change, args);
		}
	}
	m_editRow = 0;
	m_editColumn = 0;
}

void ibValueModelTableBox::OnEditorButton(wxCommandEvent& event)
{
	if (m_editRow == 0) {
		event.Skip();
		return;
	}
	const wxEventType type = event.GetEventType();

	// What the press writes into the cell comes back into its editor with the answer (the column's EditText) — a clear
	// the script refused leaves the text as it was.
	SendCell(type == wxEVT_CONTROL_BUTTON_SELECT ? ibProtocol::ibEvent::ibKind::Select
		: type == wxEVT_CONTROL_BUTTON_OPEN ? ibProtocol::ibEvent::ibKind::Open : ibProtocol::ibEvent::ibKind::Clear, ibProtocolNode());
}

void ibValueModelTableBox::OnColumnClick(ibDataViewEvent& event)
{
	// The sort is the server's: asked of it, the arrow and the rows come back with its answer. Not passed on — the
	// data view would turn its arrow by itself.
	const ibDataViewColumn* const column = event.GetDataViewColumn();
	if (column == nullptr)
		return;

	// The studio's: the column selected in its editor (the desktop's) — there are no rows to sort.
	if (GetVisualHost().IsStudioHost()) {
		GetVisualHost().SelectControl(GetVisualHost().GetValueForm()->FindControlById(column->GetModelColumn()));
		return;
	}
	if (!column->IsSortable())
		return;

	// The rows come back in another order: the read after it starts at the top, not at the row that was the top
	// (the data view's own header click does the same).
	m_dataView->SetPagedSkipRestoreCapture();

	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Column, static_cast<long long>(column->GetModelColumn()));
	Send(ibProtocol::ibEvent::ibKind::Sort, args);
}

void ibValueModelTableBox::OnColumnReordered(ibDataViewEvent& event)
{
	event.Skip();

	// The desktop's OnColumnReordered: the column moved in the form's tree to where the header put it — the group it now
	// stands in (the table's own root group: the table), at its place there.
	const ibDataViewColumn* const column = event.GetDataViewColumn();
	ibDataViewColumnGroup* const holderGroup = column != nullptr ? column->GetParent() : nullptr;
	if (holderGroup == nullptr)
		return;

	// Under the table, the control of a column (its model column is its id) and the group that holds it — none: the table.
	ibValueFrame* columnObject = nullptr;
	ibValueFrame* holder = this;
	std::function<void(ibValueFrame*)> find = [&](ibValueFrame* control) {
		for (unsigned int idx = 0; idx < control->GetChildCount(); idx++) {
			ibValueFrame* const child = control->GetChild(idx);
			if (child->GetControlId() == column->GetModelColumn())
				columnObject = child;
			else if (child->GetColumnHolder() == holderGroup)
				holder = child;
			find(child);
		}
	};
	find(this);
	if (columnObject == nullptr)
		return;

	const int at = holderGroup->GetMemberPosition(column);

	// ONE PATH for both cases — a move inside the same holder and a move into another one differ only in which parent it
	// is taken off. Here so the form's editor, opened next, finds it where it stands.
	ibValuePtr<ibValueFrame> keep(columnObject);
	if (ibValueFrame* oldHolder = columnObject->GetParent())
		oldHolder->RemoveChild(columnObject);

	const unsigned int pos = at != wxNOT_FOUND ? wxMin((unsigned int)at, holder->GetChildCount()) : holder->GetChildCount();
	columnObject->SetParent(holder);
	holder->AddChild(pos, columnObject);

	// …and in the form: the studio's, its editor's command (the desktop's RefreshEditor over its tree so moved); the
	// runtime's is the server's — the same move there (OnColumnMoved).
	if (GetVisualHost().IsStudioHost()) {
		GetVisualHost().MovePosition(columnObject, holder, pos);
		return;
	}
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Column, columnObject->GetControlId())
		.SetValue(ibProtocol::ibEvent::Holder, holder != this ? holder->GetControlId() : 0)
		.SetValue(ibProtocol::ibEvent::Position, static_cast<long long>(at));
	Send(ibProtocol::ibEvent::ibKind::Move, args);
}

void ibValueModelTableBox::OnContextMenu(ibDataViewEvent& event)
{
	// The desktop's OnContextMenu: the table's standard commands, as the server offers them (State's ContextMenu) — a
	// group's under its submenu, a command's key beside its caption, a greyed one greyed. Find says the cell the menu is
	// opened on — where the cursor stands is the client's to know now: the server was told it last at the last call.
	const std::vector<ibProtocolNode> entries = m_contextMenu.Children();
	if (entries.empty())
		return;

	const ibDataViewItem item = event.GetItem().IsOk() ? event.GetItem() : m_dataView->GetCurrentItem();
	const ibDataViewColumn* const column = event.GetDataViewColumn() != nullptr ? event.GetDataViewColumn()
		: m_dataView->GetCurrentColumn();
	wxString cell;
	if (item.IsOk() && column != nullptr) {
		ibVariant value;
		m_dataView->GetModel()->GetValue(value, item, column->GetModelColumn());
		cell = column->GetTitle() + wxT(" - ") + value.GetString().ToWxString();
	}

	ibMenu menu;
	std::vector<long long> ids;
	ibViewCommandBar::AppendEntries(menu, entries, cell, ids);
	const int chosen = m_dataView->GetPopupMenuSelectionFromUser(menu, event.GetPosition());
	if (chosen == wxID_NONE)
		return;
	const std::size_t idx = static_cast<std::size_t>(chosen - ibViewCommandBar::kFirstEntryId);
	if (idx >= ids.size())
		return;

	// The cell it was opened on first — the one the command reads, as an activation says it (OnItemActivated).
	SendCursor(item, column);
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Id, ids[idx]);
	CallAsAction(ibProtocol::ibEvent::ibKind::Action, args);
}

void ibValueModelTableBox::OnKeyDown(wxKeyEvent& event)
{
	long long id = 0;
	const wxString shortcut = ibKeyBinder::GetKeyBindingAsText(ibKeyBinder::GetEventAsKeyBinding(event));
	if (!ibViewCommandBar::FindShortcut(m_contextMenu.Children(), shortcut, id)) {
		event.Skip();
		return;
	}
	SendCursor();
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Id, id);
	CallAsAction(ibProtocol::ibEvent::ibKind::Action, args);
}

void ibValueModelTableBox::OnHeaderEndResize(ibHeaderGenericCtrlEvent& event)
{
	event.Skip();

	// The width the column asks for, not the one it shows stretched (the desktop's OnHeaderResizing) — read once the
	// drag is done with it.
	ibDataViewColumn* const column = m_dataView->GetColumn(static_cast<unsigned int>(event.GetColumn()));
	if (column == nullptr)
		return;
	m_dataView->CallAfter([this, column]() {
		// ⭐ EACH COLUMN OF A STACK IS TOLD: they stand in one width, the widest any of them asks for - told the one dragged
		// alone, a stack made narrower was as wide as before when its form was opened again (2026-12-28).
		m_dataView->ForEachWidthPeer(column, [this](ibDataViewColumn* peer) {
			// The studio's: the width the column's property in the form (the desktop's SetWidthColumn).
			if (GetVisualHost().IsStudioHost()) {
				if (ibValueFrame* const control = GetVisualHost().GetValueForm()->FindControlById(peer->GetModelColumn()))
					ibPropertyGate::SetValue(control, control->GetProperty(ibProtocol::ibForm::ibTable::Width),
						ibDataValue::UInt(static_cast<std::uint64_t>(peer->WXGetSpecifiedWidth())));
				return;
			}
			ibProtocolNode args;
			args.SetValue(ibProtocol::ibEvent::Column, static_cast<long long>(peer->GetModelColumn()))
				.SetValue(ibProtocol::ibEvent::Width, peer->WXGetSpecifiedWidth());
			Send(ibProtocol::ibEvent::ibKind::Resize, args);
		});
		// …and there the column dragged is selected (SelectControl).
		if (GetVisualHost().IsStudioHost())
			if (ibValueFrame* const control = GetVisualHost().GetValueForm()->FindControlById(column->GetModelColumn()))
				GetVisualHost().SelectControl(control);
	});
}

void ibValueModelTableBox::OnMainWindowClick(wxMouseEvent& event)
{
	// The studio's: a click on the rows selects the table, its column selected or not (the desktop's) — the
	// application's click leaves the selection on a column, a table's part.
	if (GetVisualHost().IsStudioHost())
		GetVisualHost().SelectControl(this);
	event.Skip();
}

void ibValueModelTableBox::OnFind(wxFindDialogEvent& event)
{
	SendCursor();
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Text, ibString(event.GetFindString()));
	args.SetValue(ibProtocol::ibEvent::Down, (event.GetFlags() & wxFR_DOWN) != 0);
	args.SetValue(ibProtocol::ibEvent::MatchCase, (event.GetFlags() & wxFR_MATCHCASE) != 0);
	args.SetValue(ibProtocol::ibEvent::WholeWord, (event.GetFlags() & wxFR_WHOLEWORD) != 0);
	Send(ibProtocol::ibEvent::ibKind::Find, args);
}

//***********************************************************************************
//*                                    Column                                       *
//***********************************************************************************

bool ibViewCellRenderer::SetValue(const ibVariant& value)
{
	m_flag.reset();
	m_text.clear();
	if (value.GetType() == ibValueTypes::TYPE_BOOLEAN)
		m_flag = value.GetBoolean();
	else if (value.GetType() != ibValueTypes::TYPE_EMPTY)
		m_text = value.GetString();
	return true;
}

bool ibViewCellRenderer::Render(wxRect rect, wxDC* dc, int state)
{
	if (m_flag.has_value()) {
		if (*m_flag) {
			wxWindow* const view = GetView();
			const wxSize mark = wxRendererNative::Get().GetCheckMarkSize(view);
			const wxRect at(rect.x, rect.y + (rect.height - mark.y) / 2, mark.x, mark.y);
			wxRendererNative::Get().DrawCheckMark(view, *dc, at);
		}
		return true;
	}
	RenderText(m_text, 0, rect, dc, state);
	return true;
}

wxSize ibViewCellRenderer::GetSize() const
{
	if (m_flag.has_value())
		return wxRendererNative::Get().GetCheckMarkSize(GetView());
	return GetTextExtent(m_text);
}

void ibValueModelTableBoxColumn::Create(wxWindow* /*parent*/, const ibProtocolNode& node)
{
	// Built bare, as on the desktop, its cells drawn as its view is — a new view builds it anew (BuiltWith) — and hung on
	// the group it is in; what it shows is its State's (Update).
	ibDataViewRenderer* renderer = nullptr;
	switch (static_cast<ibProtocol::ibForm::ibProperty::ibColumnView>(node.GetInt(ibProtocol::ibForm::ibProperty::View))) {
	case ibProtocol::ibForm::ibProperty::ibColumnView::Flag:  renderer = new ibViewCellRendererFlag(*this); break;
	case ibProtocol::ibForm::ibProperty::ibColumnView::Label: renderer = new ibViewCellRenderer(*this); break;
	default:                                                 renderer = m_input = new ibViewCellRendererInput(*this); break;
	}
	m_column = new ibViewTableColumnObject(*this, renderer, node.GetInt(ibProtocol::ibForm::ControlId));
	if (ibDataViewColumnGroup* const holder = GetParent() != nullptr ? GetParent()->GetColumnHolder() : nullptr)
		holder->AppendColumn(m_column);
}

// A column may stand in a group, and groups nest: the table is the first holder up the tree that is one.
ibValueModelTableBox* ibValueModelTableBoxColumn::GetOwner() const
{
	for (ibValueFrame* holder = GetParent(); holder != nullptr; holder = holder->GetParent()) {
		if (ibValueModelTableBox* const table = dynamic_cast<ibValueModelTableBox*>(holder))
			return table;
	}
	return nullptr;
}

void ibValueModelTableBoxColumn::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	// The desktop's column OnUpdated. The header and the footer — the captions, the pictures, or both, as its
	// representation says (the server resolves Auto, and sends no picture for a text one).
	const bool picture = state.GetInt(ibProtocol::ibForm::ibState::Representation) == static_cast<int>(ibProtocol::ibForm::ibState::ibRepresentation::Picture);
	m_column->SetTitle(picture ? ibString() : state.GetString(ibProtocol::ibForm::ibState::Caption));
	m_column->SetBitmap(ibProtocolPicture(state, ibProtocol::ibForm::ibTable::HeaderPicture));
	m_column->SetFooterTitle(picture ? ibString() : state.GetString(ibProtocol::ibForm::ibTable::FooterText));
	m_column->SetFooterBitmap(ibProtocolPicture(state, ibProtocol::ibForm::ibTable::FooterPicture));

	// Its width set, in pixels; else the characters its type needs, in the table's font — a "0" each, and the cell's
	// padding on either side (deskgui's PADDING_RIGHTLEFT, as its own best width adds it).
	const int width = static_cast<int>(node.GetInt(ibProtocol::ibForm::ibTable::Width));
	if (width > 0)
		m_column->SetWidth(width);
	else if (const ibDataViewCtrl* owner = m_column->GetOwner())
		m_column->SetWidth(static_cast<int>(state.GetInt(ibProtocol::ibForm::ibTable::Chars)) * owner->GetTextExtent(wxT("0")).x
			+ 2 * owner->FromDIP(3));
	m_column->SetAlignment(static_cast<wxAlignment>(node.GetInt(ibProtocol::ibForm::ibTable::HeaderAlign, wxALIGN_LEFT)));
	m_column->SetFooterAlignment(static_cast<wxAlignment>(node.GetInt(ibProtocol::ibForm::ibTable::FooterAlign, wxALIGN_LEFT)));

	// Its title's colour in the header (its HeaderColour), in the engine's text of a colour; none - the header's.
	ibColour titleColour;
	m_column->SetTitleColour(titleColour.FromString(node.GetString(ibProtocol::ibForm::ibTable::HeaderColour))
		? typeConv::ColourToWxColour(titleColour) : wxColour());

	m_column->SetHidden(!state.GetBool(ibProtocol::ibForm::ibState::Visible, true));
	m_column->SetSortable(state.GetBool(ibProtocol::ibForm::ibTable::Sortable));
	m_column->SetResizeable(node.GetBool(ibProtocol::ibForm::ibTable::Resizable, true));
	m_column->SetReorderable(node.GetBool(ibProtocol::ibForm::ibTable::Reorderable, true));

	// How its cells are typed into is its node's; the server says whether the column may be written.
	m_passwordMode = node.GetBool(ibProtocol::ibForm::ibProperty::PasswordMode);
	m_multilineMode = node.GetBool(ibProtocol::ibForm::ibProperty::MultilineMode);
	m_mask = ibInputMask::Parse(state.GetString(ibProtocol::ibForm::ibTable::Mask));
	m_textEditMode = node.GetBool(ibProtocol::ibForm::ibProperty::TexteditMode, true);
	m_selectButton = node.GetBool(ibProtocol::ibForm::ibProperty::ButtonSelect, true);
	m_openButton = node.GetBool(ibProtocol::ibForm::ibProperty::ButtonOpen);
	m_clearButton = node.GetBool(ibProtocol::ibForm::ibProperty::ButtonClear, true);
	m_readOnly = state.GetBool(ibProtocol::ibForm::ibTable::ReadOnly);

	// A value the server wrote into the cell — a choice, a clear — goes into its open editor, as the desktop's column wrote
	// it there: the text the edit's end sends back is the new value's, not the one the editor opened with — laid into the
	// mask where there is one.
	if (state.Has(ibProtocol::ibForm::ibTable::EditText)) {
		if (ibTextCtrl* const editor = wxDynamicCast(m_column->GetRenderer()->GetEditorCtrl(), ibTextCtrl)) {
			const ibString text = state.GetString(ibProtocol::ibForm::ibTable::EditText);
			editor->ChangeValue((m_mask.IsEmpty() ? text : m_mask.Apply(text)).ToWxString());
			editor->SetInsertionPointEnd();
		}
	}

	if (m_input != nullptr)
		m_input->Update(state);

	// The sort the server keeps, shown by the arrow; a click asks it for another.
	m_sort = state.GetInt(ibProtocol::ibForm::ibTable::Sort);
	if (m_sort != 0)
		m_column->SetSortOrder(m_sort > 0);
	else if (m_column->IsSortKey())
		m_column->UnsetAsSortKey();
}

//***********************************************************************************
//*                                 Column group                                    *
//***********************************************************************************

void ibValueModelTableBoxColumnGroup::Create(wxWindow* /*parent*/, const ibProtocolNode& /*node*/)
{
	// Hung on its holder exactly as a column is: a group inside a group, otherwise the table's root group.
	if (ibDataViewColumnGroup* const holder = GetParent() != nullptr ? GetParent()->GetColumnHolder() : nullptr)
		m_group = holder->AppendColumnGroup(wxEmptyString);
}

void ibValueModelTableBoxColumnGroup::Update(const ibProtocolNode& node)
{
	if (m_group == nullptr)
		return;

	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);
	m_group->SetTitle(state.GetString(ibProtocol::ibForm::ibState::Caption));
	m_group->SetKind(static_cast<ibColumnGroupKind>(node.GetInt(ibProtocol::ibForm::ibTable::Grouping, ibColumnGroupVertical)));
	m_group->SetTitleShown(node.GetBool(ibProtocol::ibForm::ibTable::ShowTitle));
	m_group->SetAlignment(static_cast<wxAlignment>(node.GetInt(ibProtocol::ibForm::ibTable::HeaderAlign, wxALIGN_CENTER)));
	m_group->SetHidden(!state.GetBool(ibProtocol::ibForm::ibState::Visible, true));

	// The geometry the group decides is the data view's to work out again — asked of the group.
	if (ibDataViewCtrl* const dataView = m_group->GetOwner())
		dataView->InvalidateColumnLayout();
}

CONTROL_REGISTER(ibValueModelTableBox, ibProtocol::ibForm::ibType::Table)
CONTROL_REGISTER(ibValueModelTableBoxColumn, ibProtocol::ibForm::ibType::TableColumn)
CONTROL_REGISTER(ibValueModelTableBoxColumnGroup, ibProtocol::ibForm::ibType::ColumnLayout)
