////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : grid window
////////////////////////////////////////////////////////////////////////////

#include "gridEditor.h"

#include "deskgui/univ/ctrl/activityIndicator.h"   // the "composing..." spinner — see ShowComposeState
#include "deskgui/univ/ctrl/staticText.h"

#include "frmclient/docView/docView.h"
#include "deskgui/univ/menu.h"

#include <wx/wupdlock.h>   // wxWindowUpdateLocker — the Freeze/Thaw pair taken as a guard
#include <wx/fdrepdlg.h>   // wxFindDialogEvent, wxFR_* — Find, as the doc manager's dialog asks it
#include "deskgui/univ/messageDialog.h"   // ibMessageBox — Find's "not found"

enum
{
	wxID_ROW_HEIGHT = wxID_HIGHEST + 1,
	wxID_COL_WIDTH,
	wxID_FIT_COL_WIDTH,

	wxID_HIDE_CELL,
	wxID_SHOW_CELL,
	wxID_INSERT_PICTURE
};

wxBEGIN_EVENT_TABLE(ibGridEditor, ibGrid)
EVT_GRID_CELL_LEFT_DCLICK(ibGridEditor::OnMouseLeftDown)
EVT_GRID_CELL_RIGHT_CLICK(ibGridEditor::OnMouseRightDown)
EVT_GRID_LABEL_RIGHT_CLICK(ibGridEditor::OnMouseRightDown)
EVT_KEY_DOWN(ibGridEditor::OnKeyDown)
EVT_GRID_ROW_MODIFIED(ibGridEditor::OnGridRowSize)
EVT_GRID_COL_MODIFIED(ibGridEditor::OnGridColSize)
EVT_GRID_TABLE_MODIFIED(ibGridEditor::OnGridTableModified)
EVT_GRID_TABLE_ATTR_MODIFIED(ibGridEditor::OnGridTableAttrModified)
EVT_GRID_ROW_BRAKE_ADD(ibGridEditor::OnGridRowBrake)
EVT_GRID_ROW_BRAKE_SET(ibGridEditor::OnGridRowBrake)
EVT_GRID_ROW_BRAKE_DELETE(ibGridEditor::OnGridRowBrake)
EVT_GRID_COL_BRAKE_ADD(ibGridEditor::OnGridColBrake)
EVT_GRID_COL_BRAKE_SET(ibGridEditor::OnGridColBrake)
EVT_GRID_COL_BRAKE_DELETE(ibGridEditor::OnGridColBrake)
EVT_GRID_ROW_AREA_CREATE(ibGridEditor::OnGridRowArea)
EVT_GRID_ROW_AREA_DELETE(ibGridEditor::OnGridRowArea)
EVT_GRID_ROW_AREA_SIZE(ibGridEditor::OnGridRowArea)
EVT_GRID_ROW_AREA_NAME(ibGridEditor::OnGridRowArea)
EVT_GRID_COL_AREA_CREATE(ibGridEditor::OnGridColArea)
EVT_GRID_COL_AREA_DELETE(ibGridEditor::OnGridColArea)
EVT_GRID_COL_AREA_SIZE(ibGridEditor::OnGridColArea)
EVT_GRID_COL_AREA_NAME(ibGridEditor::OnGridColArea)
EVT_GRID_ROW_FREEZE(ibGridEditor::OnGridRowFreeze)
EVT_GRID_COL_FREEZE(ibGridEditor::OnGridColFreeze)
EVT_SCROLLWIN(ibGridEditor::OnScroll)
EVT_SIZE(ibGridEditor::OnSize)
EVT_MENU(wxID_COPY, ibGridEditor::OnCopy)
EVT_MENU(wxID_PASTE, ibGridEditor::OnPaste)
EVT_MENU(wxID_DELETE, ibGridEditor::OnDelete)
EVT_MENU(wxID_INSERT_PICTURE, ibGridEditor::OnInsertPicture)
EVT_FIND(wxID_ANY, ibGridEditor::OnFind)
EVT_FIND_NEXT(wxID_ANY, ibGridEditor::OnFind)
EVT_MENU(wxID_ROW_HEIGHT, ibGridEditor::OnRowHeight)
EVT_MENU(wxID_COL_WIDTH, ibGridEditor::OnColWidth)
EVT_MENU(wxID_FIT_COL_WIDTH, ibGridEditor::OnFitColWidth)
EVT_MENU(wxID_HIDE_CELL, ibGridEditor::OnHideCell)
EVT_MENU(wxID_SHOW_CELL, ibGridEditor::OnShowCell)
EVT_MENU(wxID_PROPERTIES, ibGridEditor::OnProperties)
EVT_GRID_ZOOM(ibGridEditor::OnGridZoom)
wxEND_EVENT_TABLE()

////////////////////////////////////////////////////////////////////

#include "frmclient/mainFrame/objinspect/objinspect.h"

void ibGridEditor::ActivateEditor()
{
	if (m_enableProperty)
		objectInspector->SelectObject(m_propertySpreadsheet, true);
}

// ctor and Create() create the grid window, as with the other controls
ibGridEditor::ibGridEditor() : ibGrid(),
m_document(nullptr), m_propertySpreadsheet(nullptr), m_spreadsheetObject(nullptr), m_enableProperty(true)
{
}

ibGridEditor::ibGridEditor(ibMetaDocument* document,
	wxWindow* parent,
	wxWindowID id, const wxPoint& pos,
	const wxSize& size) : ibGrid(parent, id, pos, size, wxWANTS_CHARS | wxBORDER_NONE),   // framed by what holds it - a box, round its command bar too (ibValueGridBox)
	m_document(document), m_propertySpreadsheet(nullptr), m_spreadsheetObject(nullptr), m_enableProperty(true)
{
	m_rowLabelWidth = s_rowLabelWidth;
	m_colLabelHeight = s_colLabelHeight;
	m_defaultColWidth = s_defaultColWidth;
	m_defaultRowHeight = s_defaultRowHeight;

	// 🛑⭐⭐ A DOCUMENT'S SIZES ARE DATA, NOT A GESTURE — so the grid's minimum does not apply to
	// them. `SetColSize` SILENTLY RETURNS below GetColMinimalAcceptableWidth (15 px, from the
	// widget's own defaults), which is right for a person dragging an edge — nobody means to make a
	// column two pixels wide with the mouse — and wrong for a layout that says two pixels because
	// it means them.
	//
	// ⭐ MEASURED on an imported invoice (2026-09-02): the blank is drawn on a FINE GRID, columns of
	// two to four characters, and five of them landed under the threshold. Each was dropped in
	// silence and kept the default 70 px, so the page came out 1232 px wide where the workbook says
	// 943 — a third too wide, with no error anywhere. Half-columns are ordinary in a printed form
	// (Max: *"a legitimate situation - the grid itself is what blocks it"*).
	//
	// Zero stays special: it is how a hidden row or column is expressed, here and in xlsx alike.
	ibGrid::SetColMinimalAcceptableWidth(1);
	ibGrid::SetRowMinimalAcceptableHeight(1);

	// Grid
	ibGrid::EnableEditing(true);
	ibGrid::EnableGridLines(true);
	ibGrid::EnableDragGridSize(false);
	ibGrid::SetScrollRate(15, 15);
	ibGrid::SetMargins(0, 0);

	// Create property
	m_propertySpreadsheet = new ibPropertyGridEditorSpreadsheet(this);

	// Cell Defaults
	ibGrid::SetDefaultCellAlignment(wxAlignment::wxALIGN_LEFT, wxAlignment::wxALIGN_BOTTOM);
	ibGrid::SetTable(new ibGridEditorTable(this), true);

	ibGrid::SetLabelFont(typeConv::FontToWxFont(ibDefaultSpreadsheetFont()));
	ibGrid::SetDefaultCellFont(typeConv::FontToWxFont(ibDefaultSpreadsheetFont()));
	ibGrid::SetDefaultCellBackgroundColour(typeConv::ColourToWxColour(ibDefaultSpreadsheetBackgroundColour()));
	ibGrid::SetDefaultCellTextColour(typeConv::ColourToWxColour(ibDefaultSpreadsheetTextColour()));

	ibGrid::SetDefaultEditor(new ibGridEditorCellTextEditor);

	wxAcceleratorEntry entries[5];
	entries[0].Set(wxACCEL_CTRL, (int)'A', wxID_SELECTALL);
	entries[1].Set(wxACCEL_CTRL, (int)'C', wxID_COPY);
	entries[2].Set(wxACCEL_CTRL, (int)'V', wxID_PASTE);

	entries[3].Set(wxACCEL_NORMAL, WXK_DELETE, wxID_DELETE);
	entries[4].Set(wxACCEL_NORMAL, WXK_NUMPAD_DELETE, wxID_DELETE);

	wxAcceleratorTable accel(5, entries);
	SetAcceleratorTable(accel);
}

ibGridEditor::~ibGridEditor()
{
	//delete property
	wxDELETE(m_propertySpreadsheet);
}

#include "gridPrintout.h"

ibGridEditorPrintout* ibGridEditor::CreatePrintout() const
{
	return new ibGridEditorPrintout(m_spreadsheetObject, wxGP_SHOW_NONE, m_document ? m_document->GetTitle() : wxString(_("Spreadsheet document")));
}

#pragma region commands

void ibGridEditor::AddArea()
{
	if (!ibGrid::IsEditable())
		return;

	ibGrid::CreateArea();
	ibGrid::ForceRefresh();
}

void ibGridEditor::DeleteArea()
{
	if (!ibGrid::IsEditable())
		return;

	ibGrid::DeleteArea();
	ibGrid::ForceRefresh();
}

void ibGridEditor::EnableGridHeader(bool enable)
{
	ibGrid::EnableGridArea(enable);
	ibGrid::SetRowLabelSize(enable ? WXGRID_DEFAULT_ROW_LABEL_WIDTH - 42 : 0);
	ibGrid::SetColLabelSize(enable ? WXGRID_MIN_COL_WIDTH : 0);
}

void ibGridEditor::MergeCells()
{
	if (!ibGrid::IsEditable())
		return;

	const ibGridBlockCoords& cellRange = GetSelectedCellRange();
	ibGrid::SetCellSize(cellRange.GetTopRow(), cellRange.GetLeftCol(),
		cellRange.GetBottomRow() - cellRange.GetTopRow() + 1, cellRange.GetRightCol() - cellRange.GetLeftCol() + 1);

	ibGrid::ForceRefresh();
}

// ⭐ WHERE THE CONTENT ENDS — asked before the endless sheet trims itself, so it can
// take back the rows it grew and nothing else. See the header for what it cost not to
// ask: a workbook opened from disk was cut down to the visible window the first time
// somebody scrolled back up.
//
// ⭐ THE DOCUMENT ANSWERS IT, not a walk. Trimming happens on every scroll EVENT — three
// per wheel notch — and a walk over twenty thousand rows three times a notch is a visible
// stall. The cells are the document's (ibGridEditorTable), and its description keeps where
// they end as it makes them.
int ibGridEditor::GetLastContentRow() const
{
	return m_spreadsheetObject != nullptr ? m_spreadsheetObject->GetSpreadsheetDesc().GetNumberRows() - 1 : -1;
}

int ibGridEditor::GetLastContentCol() const
{
	return m_spreadsheetObject != nullptr ? m_spreadsheetObject->GetSpreadsheetDesc().GetNumberCols() - 1 : -1;
}

void ibGridEditor::DockTable()
{
	if (!ibGrid::IsEditable())
		return;

	const ibGridBlockCoords& cellRange = GetSelectedCellRange();
	ibGridEditor::FreezeTo(cellRange.GetBottomRow(), cellRange.GetRightCol());

	ibGrid::ForceRefresh();
}

// See the header. Built on first use and kept: a spinner that is created and destroyed per compose
// flickers, and the second compose is the common case.
void ibGridEditor::ShowComposeState(ibProtocol::ibForm::ibSpreadsheet::ibComposeState state)
{
	if (m_composeState == nullptr) {
		if (state == ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composed)
			return;   // nothing built, nothing to hide

		// the theme's ground, the panel's and the spinner's alike - the system's set here, and wx's spinner erasing in its
		// own, stood a grey square on the sheet (2026-11-11)
		wxWindow* const panel = new ibPanel(this, wxID_ANY);

		wxBoxSizer* const sizer = new wxBoxSizer(wxHORIZONTAL);
		m_composeSpinner = new ibActivityIndicator(panel);
		sizer->Add(m_composeSpinner, 0, wxALL | wxALIGN_CENTER_VERTICAL, FromDIP(6));
		m_composeText = new ibStaticText(panel, wxID_ANY, wxEmptyString);
		sizer->Add(m_composeText, 0, wxALL | wxALIGN_CENTER_VERTICAL, FromDIP(6));
		panel->SetSizer(sizer);

		m_composeState = panel;
	}

	if (state == ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composed) {
		m_composeSpinner->Stop();
		m_composeState->Hide();
		return;
	}

	// WHICH OF THE TWO — the spinner turns while the report fills; an outdated sheet waits for the person.
	const bool composing = state == ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing;
	if (composing)
		m_composeSpinner->Start();
	else
		m_composeSpinner->Stop();
	m_composeSpinner->Show(composing);
	m_composeText->SetLabel(composing
		? _("Composing...")
		: _("The settings have changed. Press Compose to build the report."));
	m_composeState->GetSizer()->Fit(m_composeState);

	// Centred over the sheet — it belongs to the thing that is filling, and it must not cover the
	// toolbar the person still uses while it fills.
	const wxSize client = GetClientSize();
	const wxSize own    = m_composeState->GetSize();
	m_composeState->Move((client.x - own.x) / 2, (client.y - own.y) / 3);
	m_composeState->Show();
	m_composeState->Raise();
	m_composeState->Update();
}

#pragma endregion

#include "frmclient/backend/metaCollection/metaTemplateObject.h"

void ibGridEditor::GetCellDetailsParameter(int row, int col, wxString& s) const
{
	if (m_spreadsheetObject != nullptr) {
		ibString detailsParameter;
		m_spreadsheetObject->GetCellDetailsParameter(row, col, detailsParameter);
		s = detailsParameter;
	}
}

void ibGridEditor::SetCellDetailsParameter(int row, int col, const wxString& s)
{
	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			spreadsheetDescription.SetCellDetailsParameter(row, col, s);
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) 
		m_spreadsheetObject->SetCellDetailsParameter(row, col, s);

	// set new brake pos
	SetRowBrake(row);
	SetColBrake(col);
}

void ibGridEditor::SetCellDetailsParameter(const ibGridBlockCoords& coords, const wxString& s, bool sendUndoCommand)
{
	for (int row = coords.GetTopRow(); row <= coords.GetBottomRow(); row++)
	{
		for (int col = coords.GetLeftCol(); col <= coords.GetRightCol(); col++)
		{
			SetCellDetailsParameter(row, col, s);
		}
	}

	// set new brake pos
	SetRowBrake(coords.GetBottomRow());
	SetColBrake(coords.GetRightCol());
}

#pragma region events

#include "deskgui/artProvider.h"

void ibGridEditor::OnMouseLeftDown(ibGridEvent& event)
{
	// A CELL BOUND TO A VALUE OPENS IT — asked of the sheet, opened by the runtime. Which window a
	// value has is the value's own business, so there is nothing here to decide.
	if (m_spreadsheetObject != nullptr && !IsEditable()) {
		ibString bound;
		m_spreadsheetObject->GetCellDetailsParameter(event.GetRow(), event.GetCol(), bound);
		ibVariant held;
		if (!bound.IsEmpty() && m_spreadsheetObject->GetParameter(bound, held))
			ibValue(held).ShowValue();
	}

	event.Skip();
}

void ibGridEditor::OnMouseRightDown(ibGridEvent& event)
{
	if (event.GetRow() == wxNOT_FOUND &&
		event.GetCol() == wxNOT_FOUND) {
	}
	else if (event.GetRow() == wxNOT_FOUND) {
		ibGrid::SetCurrentCell(0, event.GetCol()); bool foundedCol = false;
		for (auto block : ibGrid::GetSelectedBlocks()) {
			if (block.GetLeftCol() <= event.GetCol() && block.GetTopRow() == 0
				&& block.GetRightCol() >= event.GetCol() && block.GetBottomRow() == m_numRows - 1) {
				foundedCol = true; break;
			}
		}
		if (!foundedCol) {
			ibGrid::SelectBlock(0, event.GetCol(), m_numRows - 1, event.GetCol());
		}
	}
	else if (event.GetCol() == wxNOT_FOUND) {
		ibGrid::SetCurrentCell(event.GetRow(), 0); bool foundedRow = false;
		for (auto block : ibGrid::GetSelectedBlocks()) {
			if (block.GetLeftCol() == 0 && block.GetTopRow() <= event.GetRow() &&
				block.GetRightCol() == m_numCols - 1 && block.GetBottomRow() >= event.GetRow()) {
				foundedRow = true; break;
			}
		}
		if (!foundedRow) {
			ibGrid::SelectBlock(event.GetRow(), 0, event.GetRow(), m_numCols - 1);
		}
	}
	else {
		ibGrid::SetCurrentCell(event.GetRow(), event.GetCol());
	}

	if (m_enableProperty) {

		wxMenuItem* item = nullptr; ibMenu menuPopup;
		item = menuPopup.Append(wxID_COPY, _("Copy"));
		item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_COPY, wxART_MENU));
		item = menuPopup.Append(wxID_PASTE, _("Paste"));
		item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_PASTE, wxART_MENU));

		if (!ibGrid::CanEnableCellControl())
			menuPopup.Enable(wxID_PASTE, false);

		item = menuPopup.Append(wxID_DELETE, _("Delete"));
		item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_DELETE, wxART_MENU));

		if (event.GetRow() != wxNOT_FOUND && event.GetCol() != wxNOT_FOUND) {
			menuPopup.AppendSeparator();
			menuPopup.Append(wxID_INSERT_PICTURE, _("Insert picture..."));
		}

		if (event.GetRow() == wxNOT_FOUND &&
			event.GetCol() != wxNOT_FOUND) {
			menuPopup.AppendSeparator();
			item = menuPopup.Append(wxID_HIDE_CELL, _("Hide"));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_MINUS, wxART_MENU));
			item = menuPopup.Append(wxID_SHOW_CELL, _("Display"));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_PLUS, wxART_MENU));
			item = menuPopup.Append(wxID_COL_WIDTH, _("Column width..."));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_FULL_SCREEN, wxART_MENU));
			item = menuPopup.Append(wxID_FIT_COL_WIDTH, _("Fit width to content"));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_FULL_SCREEN, wxART_MENU));
		}
		else if (event.GetRow() != wxNOT_FOUND &&
			event.GetCol() == wxNOT_FOUND) {
			menuPopup.AppendSeparator();
			item = menuPopup.Append(wxID_HIDE_CELL, _("Hide"));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_MINUS, wxART_MENU));
			item = menuPopup.Append(wxID_SHOW_CELL, _("Display"));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_PLUS, wxART_MENU));
			item = menuPopup.Append(wxID_ROW_HEIGHT, _("Row height..."));
			item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_FULL_SCREEN, wxART_MENU));
		}

		menuPopup.AppendSeparator();
		item = menuPopup.Append(wxID_PROPERTIES, _("Properties"));
		item->SetBitmap(wxArtProvider::GetBitmapBundle(wxART_PROPERTY, wxART_SERVICE));

		// event.GetPosition() is in the coords of whichever sub-window (label,
		// area, gridWin) fired the right-click, but PopupMenu expects coords
		// relative to ibGrid itself — the two differ by the label/area offsets,
		// which is why the menu could pop up in the wrong place. Passing no
		// position makes wx pop it at the real mouse cursor.
		if (ibGrid::PopupMenu(&menuPopup)) {
			event.Skip();
		}
	}
}

#include "deskgui/univ/grid/gridextprivate.h"

// This seems to be required for wxMotif/wxGTK otherwise the mouse
// cursor must be in the cell edit control to get key events
//
void ibGridEditor::OnKeyDown(wxKeyEvent& event)
{
	const int code = event.GetKeyCode();

	if (code == WXK_DOWN || code == WXK_UP || code == WXK_LEFT || code == WXK_RIGHT ||
		code == WXK_NUMPAD_DOWN || code == WXK_NUMPAD_UP || code == WXK_NUMPAD_LEFT || code == WXK_NUMPAD_RIGHT) {

		int ux, uy,
			sx, sy;

		ibGrid::GetScrollPixelsPerUnit(&ux, &uy);
		ibGrid::GetViewStart(&sx, &sy);

		sx *= ux; sy *= uy;

		int w, h;
		m_gridWin->GetClientSize(&w, &h);

		const int x0 = ibGrid::XToCol(sx, true);
		const int y0 = ibGrid::YToRow(sy, true);

		const int x1 = ibGrid::XToCol(sx + w, true);
		const int y1 = ibGrid::YToRow(sy + h, true);

		const short scroll = (code == WXK_UP || code == WXK_LEFT) ? -1 : 1;

		if (scroll > 0 && code == WXK_DOWN) {
			if (y1 >= ibGrid::GetNumberRows() - ibGrid::GetNumberFrozenRows() - 1) {
				ibGrid::AppendRows();
				ibGrid::SetScrollPos(wxOrientation::wxVERTICAL, (sy + uy) / uy);
			}
		}
		else if (scroll > 0 && code == WXK_RIGHT) {
			if (x1 >= ibGrid::GetNumberCols() - ibGrid::GetNumberFrozenCols() - 1) {
				ibGrid::AppendCols();
				ibGrid::SetScrollPos(wxOrientation::wxHORIZONTAL, (sx + ux) / ux);
			}
		}
		else if (scroll < 0 && code == WXK_UP) {
			// …and the same floor when the trim comes from the keyboard: what the view
			// grew may be taken back, what the document brought may not.
			if (y0 > wxMax(GetMaxRowBrake(), GetLastContentRow()) && y0 != 0)
				ibGrid::DeleteRows(ibGrid::GetNumberRows() - 1);
		}
		else if (scroll < 0 && code == WXK_LEFT) {
			if (x0 > wxMax(GetMaxColBrake(), GetLastContentCol()) && x0 != 0)
				ibGrid::DeleteCols(ibGrid::GetNumberCols() - 1);
		}
	}

	event.Skip();
}

void ibGridEditor::OnGridRowSize(ibGridSizeEvent& event)
{
	// A row the editor has just fitted to its text keeps no height of its own — see m_quietSizing.
	if (m_quietSizing) {
		event.Skip();
		return;
	}

	const int row = event.GetRowOrCol();
	const int height = GetRowSize(row);

	// ⭐ A HEIGHT EQUAL TO THE WORKED-OUT ONE IS NO HEIGHT AT ALL. Dragging a row back to the size it would
	// take by itself — and UNDOING a drag, which is the same road — gives the row its automatic height back
	// instead of freezing that number; otherwise a row could be made automatic again only through the
	// dialog, and an undone drag left the row fixed at what it had always shown (Max, 2026-09-22).
	bool own = true;
	if (m_spreadsheetObject != nullptr) {

		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		spreadsheetDescription.ResetRowSize(row);

		wxClientDC dc(GetGridWindow());
		own = height != ibSpreadsheetRowHeight(*m_spreadsheetObject, row, dc, m_spreadsheetObject->GetLangCode());

		if (own)
			spreadsheetDescription.SetRowSize(row, height);
	}

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			if (own)
				spreadsheetDescription.SetRowSize(row, height);
			else
				spreadsheetDescription.ResetRowSize(row);
		}

		m_document->Modify(true);
	}

	event.Skip();
}

void ibGridEditor::OnGridColSize(ibGridSizeEvent& event)
{
	// A column put back to the default width keeps no width of its own — see m_quietSizing.
	if (m_quietSizing) {
		event.Skip();
		return;
	}

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			spreadsheetDescription.SetColSize(event.GetRowOrCol(), GetColSize(event.GetRowOrCol()));
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		spreadsheetDescription.SetColSize(event.GetRowOrCol(), GetColSize(event.GetRowOrCol()));
	}

	// A wrapped caption in this column takes more lines, or fewer, at the new width.
	RequestAutoRowHeights(0, ibGrid::GetNumberRows() - 1);

	event.Skip();
}

void ibGridEditor::OnGridRowBrake(ibGridSizeEvent& event)
{
	// The print edge a fitted row moves (ibGrid::DoSetRowSize) is nobody's choice either — see m_quietSizing. A sheet
	// whose text reached past its last break was marked changed by its own first showing and sent to the server,
	// whose answer drew it a second time (2026-11-11, Max: "the first time I activate a spreadsheet document, it
	// flickers")
	if (m_quietSizing) {
		event.Skip();
		return;
	}

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_ADD)
				spreadsheetDescription.AddRowBrake(event.GetRowOrCol());
			else if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_SET)
				spreadsheetDescription.SetRowBrake(event.GetRowOrCol());
			else if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_DELETE)
				spreadsheetDescription.DeleteRowBrake(event.GetRowOrCol());
		}

		m_document->Modify(true);
	}

	// A break the document told the grid comes back here too, and is written again: a break is there or not
	// (AddRowBrake), so that is the same list.
	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_ADD)
			spreadsheetDescription.AddRowBrake(event.GetRowOrCol());
		else if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_SET)
			spreadsheetDescription.SetRowBrake(event.GetRowOrCol());
		else if (event.GetEventType() == ibEVT_GRID_ROW_BRAKE_DELETE)
			spreadsheetDescription.DeleteRowBrake(event.GetRowOrCol());
	}

	event.Skip();
}

void ibGridEditor::OnGridColBrake(ibGridSizeEvent& event)
{
	// …as a row's (OnGridRowBrake)
	if (m_quietSizing) {
		event.Skip();
		return;
	}

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_ADD)
				spreadsheetDescription.AddColBrake(event.GetRowOrCol());
			else if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_SET)
				spreadsheetDescription.SetColBrake(event.GetRowOrCol());
			else if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_DELETE)
				spreadsheetDescription.DeleteColBrake(event.GetRowOrCol());
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_ADD)
			spreadsheetDescription.AddColBrake(event.GetRowOrCol());
		else if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_SET)
			spreadsheetDescription.SetColBrake(event.GetRowOrCol());
		else if (event.GetEventType() == ibEVT_GRID_COL_BRAKE_DELETE)
			spreadsheetDescription.DeleteColBrake(event.GetRowOrCol());
	}

	event.Skip();
}

void ibGridEditor::OnGridRowArea(ibGridAreaEvent& event)
{
	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			if (event.GetEventType() == ibEVT_GRID_ROW_AREA_CREATE)
				spreadsheetDescription.AddRowArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
			else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_DELETE)
				spreadsheetDescription.DeleteRowArea(event.GetAreaLabel());
			else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_SIZE)
				spreadsheetDescription.SetRowSizeArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
			else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_NAME)
				spreadsheetDescription.SetRowNameArea(event.GetRowOrColPos(), event.GetAreaLabel());
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		if (event.GetEventType() == ibEVT_GRID_ROW_AREA_CREATE)
			spreadsheetDescription.AddRowArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
		else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_DELETE)
			spreadsheetDescription.DeleteRowArea(event.GetAreaLabel());
		else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_SIZE)
			spreadsheetDescription.SetRowSizeArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
		else if (event.GetEventType() == ibEVT_GRID_ROW_AREA_NAME)
			spreadsheetDescription.SetRowNameArea(event.GetRowOrColPos(), event.GetAreaLabel());
	}

	event.Skip();
}

void ibGridEditor::OnGridColArea(ibGridAreaEvent& event)
{
	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			if (event.GetEventType() == ibEVT_GRID_COL_AREA_CREATE)
				spreadsheetDescription.AddColArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
			else if (event.GetEventType() == ibEVT_GRID_COL_AREA_DELETE)
				spreadsheetDescription.DeleteColArea(event.GetAreaLabel());
			else if (event.GetEventType() == ibEVT_GRID_COL_AREA_SIZE)
				spreadsheetDescription.SetColSizeArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
			else if (event.GetEventType() == ibEVT_GRID_COL_AREA_NAME)
				spreadsheetDescription.SetColNameArea(event.GetRowOrColPos(), event.GetAreaLabel());
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		if (event.GetEventType() == ibEVT_GRID_COL_AREA_CREATE)
			spreadsheetDescription.AddColArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
		else if (event.GetEventType() == ibEVT_GRID_COL_AREA_DELETE)
			spreadsheetDescription.DeleteColArea(event.GetAreaLabel());
		else if (event.GetEventType() == ibEVT_GRID_COL_AREA_SIZE)
			spreadsheetDescription.SetColSizeArea(event.GetAreaLabel(), event.GetAreaStart(), event.GetAreaEnd());
		else if (event.GetEventType() == ibEVT_GRID_COL_AREA_NAME)
			spreadsheetDescription.SetColNameArea(event.GetRowOrColPos(), event.GetAreaLabel());
	}

	event.Skip();
}

void ibGridEditor::OnGridRowFreeze(ibGridSizeEvent& event)
{
	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			spreadsheetDescription.SetRowFreeze(event.GetRowOrCol());
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		spreadsheetDescription.SetRowFreeze(event.GetRowOrCol());
	}

	event.Skip();
}

void ibGridEditor::OnGridColFreeze(ibGridSizeEvent& event)
{
	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			spreadsheetDescription.SetColFreeze(event.GetRowOrCol());
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {
		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();
		spreadsheetDescription.SetColFreeze(event.GetRowOrCol());
	}

	event.Skip();
}

void ibGridEditor::OnGridTableModified(ibGridEvent& event)
{
	ibSpreadsheetFillType type = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;

	if (m_table->CanGetValueAs(event.GetRow(), event.GetCol(), s_strTypeTextOrString))
		type = ibSpreadsheetFillType::ibSpreadsheetFillType_StrText;
	else if (m_table->CanGetValueAs(event.GetRow(), event.GetCol(), s_strTypeTemplate))
		type = ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate;
	else if (m_table->CanGetValueAs(event.GetRow(), event.GetCol(), s_strTypeParameter))
		type = ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter;

	wxSharedPtr<wxString> value;

	if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrText) {
		value = static_cast<wxString*>(
			m_table->GetValueAsCustom(event.GetRow(), event.GetCol(), s_strTypeTextOrString));
	}
	else if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrTemplate) {
		value = static_cast<wxString*>(
			m_table->GetValueAsCustom(event.GetRow(), event.GetCol(), s_strTypeTemplate));
	}
	else if (type == ibSpreadsheetFillType::ibSpreadsheetFillType_StrParameter) {
		value = static_cast<wxString*>(
			m_table->GetValueAsCustom(event.GetRow(), event.GetCol(), s_strTypeParameter));
	}

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {
			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();
			spreadsheetDescription.SetCellFillType(event.GetRow(), event.GetCol(), type);
			spreadsheetDescription.SetCellValue(event.GetRow(), event.GetCol(), *value);
		}

		m_document->Modify(true);
	}

	// (The document has it already: the table wrote it there — ibGridEditorTable::SetValue.)

	// The text changed, and with it the height it needs (a row without a height of its own follows it).
	RequestAutoRowHeights(event.GetRow(), event.GetRow());

	event.Skip();
}

void ibGridEditor::OnGridTableAttrModified(ibGridEvent& event)
{
	// ⚠ THE LOOK KEPT FOR THE CELL ASKED LAST IS DROPPED FIRST. It is made for the cell (ibGridEditorAttrProvider), not
	// held, so the change the grid has just made to what it holds of the cell is not in it — read below, it would hand
	// the document the look from before the change (the setter asks for the old one to undo to just before).
	RefreshAttr(event.GetRow(), event.GetCol());

	int horiz, vert;
	GetCellAlignment(event.GetRow(), event.GetCol(), &horiz, &vert);

	int num_rows, num_cols;
	GetCellSize(event.GetRow(), event.GetCol(), &num_rows, &num_cols);

	if (m_document != nullptr) {

		ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>();

		if (creator != nullptr) {

			ibSpreadsheetDescription& spreadsheetDescription = creator->GetSpreadsheetDesc();

			spreadsheetDescription.SetCellBackgroundColour(event.GetRow(), event.GetCol(), typeConv::WxColourToColour(GetCellBackgroundColour(event.GetRow(), event.GetCol())));
			spreadsheetDescription.SetCellTextColour(event.GetRow(), event.GetCol(), typeConv::WxColourToColour(GetCellTextColour(event.GetRow(), event.GetCol())));
			spreadsheetDescription.SetCellTextOrient(event.GetRow(), event.GetCol(), GetCellTextOrient(event.GetRow(), event.GetCol()));
			spreadsheetDescription.SetCellFont(event.GetRow(), event.GetCol(), typeConv::WxFontToFont(GetCellFont(event.GetRow(), event.GetCol())));
			spreadsheetDescription.SetCellAlignment(event.GetRow(), event.GetCol(), horiz, vert);

			//border 
			const ibGridCellBorder& borderLeft = GetCellBorderLeft(event.GetRow(), event.GetCol());
			spreadsheetDescription.SetCellBorderLeft(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderLeft.m_style), typeConv::WxColourToColour(borderLeft.m_colour), borderLeft.m_width });
			const ibGridCellBorder& borderRight = GetCellBorderRight(event.GetRow(), event.GetCol());
			spreadsheetDescription.SetCellBorderRight(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderRight.m_style), typeConv::WxColourToColour(borderRight.m_colour), borderRight.m_width });
			const ibGridCellBorder& borderTop = GetCellBorderTop(event.GetRow(), event.GetCol());
			spreadsheetDescription.SetCellBorderTop(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderTop.m_style), typeConv::WxColourToColour(borderTop.m_colour), borderTop.m_width });
			const ibGridCellBorder& borderBottom = GetCellBorderBottom(event.GetRow(), event.GetCol());
			spreadsheetDescription.SetCellBorderBottom(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderBottom.m_style), typeConv::WxColourToColour(borderBottom.m_colour), borderBottom.m_width });

			//size 
			spreadsheetDescription.SetCellSize(event.GetRow(), event.GetCol(), num_rows, num_cols);

			//cell — through the one translation (gridEditor.h): the ternary here stored Wrap as Clip
			ibGridFitMode fitMode =
				GetCellFitMode(event.GetRow(), event.GetCol());

			spreadsheetDescription.SetCellFitMode(event.GetRow(), event.GetCol(), ibFromGridFitMode(fitMode));
			spreadsheetDescription.SetCellReadOnly(event.GetRow(), event.GetCol(), IsCellReadOnly(event.GetRow(), event.GetCol()));
		}

		m_document->Modify(true);
	}

	if (m_spreadsheetObject != nullptr) {

		ibSpreadsheetDescription& spreadsheetDescription = m_spreadsheetObject->GetSpreadsheetDesc();

		spreadsheetDescription.SetCellBackgroundColour(event.GetRow(), event.GetCol(), typeConv::WxColourToColour(GetCellBackgroundColour(event.GetRow(), event.GetCol())));
		spreadsheetDescription.SetCellTextColour(event.GetRow(), event.GetCol(), typeConv::WxColourToColour(GetCellTextColour(event.GetRow(), event.GetCol())));
		spreadsheetDescription.SetCellTextOrient(event.GetRow(), event.GetCol(), GetCellTextOrient(event.GetRow(), event.GetCol()));
		spreadsheetDescription.SetCellFont(event.GetRow(), event.GetCol(), typeConv::WxFontToFont(GetCellFont(event.GetRow(), event.GetCol())));
		spreadsheetDescription.SetCellAlignment(event.GetRow(), event.GetCol(), horiz, vert);

		//border 
		const ibGridCellBorder& borderLeft = GetCellBorderLeft(event.GetRow(), event.GetCol());
		spreadsheetDescription.SetCellBorderLeft(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderLeft.m_style), typeConv::WxColourToColour(borderLeft.m_colour), borderLeft.m_width });
		const ibGridCellBorder& borderRight = GetCellBorderRight(event.GetRow(), event.GetCol());
		spreadsheetDescription.SetCellBorderRight(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderRight.m_style), typeConv::WxColourToColour(borderRight.m_colour), borderRight.m_width });
		const ibGridCellBorder& borderTop = GetCellBorderTop(event.GetRow(), event.GetCol());
		spreadsheetDescription.SetCellBorderTop(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderTop.m_style), typeConv::WxColourToColour(borderTop.m_colour), borderTop.m_width });
		const ibGridCellBorder& borderBottom = GetCellBorderBottom(event.GetRow(), event.GetCol());
		spreadsheetDescription.SetCellBorderBottom(event.GetRow(), event.GetCol(), { static_cast<ibSpreadsheetPenStyle>(borderBottom.m_style), typeConv::WxColourToColour(borderBottom.m_colour), borderBottom.m_width });

		//size 
		spreadsheetDescription.SetCellSize(event.GetRow(), event.GetCol(), num_rows, num_cols);

		//cell — through the one translation (gridEditor.h): the ternary here stored Wrap as Clip
		ibGridFitMode fitMode =
			GetCellFitMode(event.GetRow(), event.GetCol());

		spreadsheetDescription.SetCellFitMode(event.GetRow(), event.GetCol(), ibFromGridFitMode(fitMode));
		spreadsheetDescription.SetCellReadOnly(event.GetRow(), event.GetCol(), IsCellReadOnly(event.GetRow(), event.GetCol()));
	}

	// A font, a placement, an alignment, a merge — each changes the height the row's text needs.
	RequestAutoRowHeights(event.GetRow(), event.GetRow() + wxMax(num_rows, 1) - 1);

	event.Skip();
}

void ibGridEditor::OnScroll(wxScrollWinEvent& event)
{
	int ux, uy,
		sx, sy;

	ibGrid::GetScrollPixelsPerUnit(&ux, &uy);
	ibGrid::GetViewStart(&sx, &sy);

	sx *= ux; sy *= uy;

	int w, h;
	m_gridWin->GetClientSize(&w, &h);

	// WHERE THE SCROLLED PART SHOWS THE SHEET: below the frozen rows and right of the frozen columns
	// (GetGridWindowOffset, as the labels paint it). The view start alone is the scroll, not the sheet:
	// a report freezing its title over a tall row is taller than its count of rows, and the bottom
	// never reached the last row there (Max, 2026-11-10: "the endless scroll does not work").
	const wxPoint offset = ibGrid::GetGridWindowOffset(m_gridWin);
	const int left = sx + offset.x, top = sy + offset.y;

	int scroll = 0, page_scroll_x = 0, page_scroll_y = 0;

	if (event.GetEventType() == wxEVT_SCROLLWIN_THUMBTRACK ||
		event.GetEventType() == wxEVT_SCROLLWIN_THUMBRELEASE) {
		// Scale the thumb delta to pixels so forward/backward drag both
		// trigger the append/delete path and the thumb stays glued to the
		// content as it grows.
		const int position = ibGrid::GetScrollPos(event.GetOrientation());
		const int delta = event.GetPosition() - position;
		const int unit = (event.GetOrientation() == wxOrientation::wxVERTICAL) ? uy : ux;
		scroll = delta * unit;
	}
	else if (event.GetEventType() == wxEVT_SCROLLWIN_TOP ||
		event.GetEventType() == wxEVT_SCROLLWIN_LINEUP)
	{
		if (event.GetOrientation() == wxOrientation::wxVERTICAL)
			scroll = -uy;
		else if (event.GetOrientation() == wxOrientation::wxHORIZONTAL)
			scroll = -ux;
	}
	else if (event.GetEventType() == wxEVT_SCROLLWIN_PAGEUP)
	{
		if (event.GetOrientation() == wxOrientation::wxVERTICAL) {
			page_scroll_y = -ibGrid::GetScrollPageSize(event.GetOrientation()) * uy;
			scroll = page_scroll_y;
		}
		else if (event.GetOrientation() == wxOrientation::wxHORIZONTAL) {
			page_scroll_x = -ibGrid::GetScrollPageSize(event.GetOrientation()) * ux;
			scroll = page_scroll_x;
		}

		scroll = page_scroll_y;
	}
	else if (event.GetEventType() == wxEVT_SCROLLWIN_BOTTOM ||
		event.GetEventType() == wxEVT_SCROLLWIN_LINEDOWN)
	{
		if (event.GetOrientation() == wxOrientation::wxVERTICAL)
			scroll = uy;
		else if (event.GetOrientation() == wxOrientation::wxHORIZONTAL)
			scroll = ux;
	}
	else if (event.GetEventType() == wxEVT_SCROLLWIN_PAGEDOWN)
	{
		if (event.GetOrientation() == wxOrientation::wxVERTICAL) {
			page_scroll_y = ibGrid::GetScrollPageSize(event.GetOrientation()) * uy;
			scroll = page_scroll_y;
		}
		else if (event.GetOrientation() == wxOrientation::wxHORIZONTAL) {
			page_scroll_x = ibGrid::GetScrollPageSize(event.GetOrientation()) * ux;
			scroll = page_scroll_x;
		}
	}

	const int x0 = ibGrid::XToCol(left, true);
	const int y0 = ibGrid::YToRow(top, true);

	const int x1 = ibGrid::XToCol(left + w, true);
	const int y1 = ibGrid::YToRow(top + h, true);

	if (scroll > 0 && event.GetOrientation() == wxOrientation::wxVERTICAL) {
		if (y1 >= ibGrid::GetNumberRows() - 1) {
			// append enough rows to fit the requested scroll target — single
			// AppendRows() per scroll produced visible "jerks" when the user
			// page-scrolled or dragged the thumb.
			const int targetBottom = top + scroll + h;
			int rowsToAdd = 1;
			const int rowStep = wxMax(1, ibCalcGridScale(m_defaultRowHeight, GetGridZoom()));
			const int curBottom = ibGrid::GetRowBottom(ibGrid::GetNumberRows() - 1, GetGridZoom());
			if (targetBottom > curBottom)
				rowsToAdd = wxMax(1, (targetBottom - curBottom + rowStep - 1) / rowStep);
			ibGrid::AppendRows(rowsToAdd);
			ibGrid::SetScrollPos(wxOrientation::wxVERTICAL, (sy + scroll) / uy);
		}
	}
	else if (scroll > 0 && event.GetOrientation() == wxOrientation::wxHORIZONTAL) {
		if (x1 >= ibGrid::GetNumberCols() - 1) {
			const int targetRight = left + scroll + w;
			int colsToAdd = 1;
			const int colStep = wxMax(1, ibCalcGridScale(m_defaultColWidth, GetGridZoom()));
			const int curRight = ibGrid::GetColRight(ibGrid::GetNumberCols() - 1, GetGridZoom());
			if (targetRight > curRight)
				colsToAdd = wxMax(1, (targetRight - curRight + colStep - 1) / colStep);
			ibGrid::AppendCols(colsToAdd);
			ibGrid::SetScrollPos(wxOrientation::wxHORIZONTAL, (sx + scroll) / ux);
		}
	}
	// ⭐⭐ TRIMMED IN ONE CALL, NOT ONE ROW AT A TIME — the same lesson the append side
	//    (…and never below the content — see GetLastContentRow.)
	// above already learned ("a single AppendRows() per scroll produced visible jerks"),
	// and the delete side had kept the loop.
	//
	// 🛑 WHAT THE LOOP COST. Every DeleteRows() is a table message: the grid redimensions,
	// rebuilds its whole cell-attribute map (the map is keyed by coordinates, so a shift
	// re-keys every entry into a fresh copy) and recomputes the scrollbars. That is
	// per-sheet work paid per ROW — open a file with tens of thousands of rows, scroll up
	// once, and the trim runs it thirty thousand times over (Max, 2026-08-26: the profiler
	// caught it inside UpdateAttrRowsOrCols and AdjustScrollbars, reached from here).
	else if (scroll < 0 && event.GetOrientation() == wxOrientation::wxVERTICAL) {
		// NEVER ABOVE WHAT IS FILLED IN — the page break is a floor for the printed
		// layout, the content is a floor for the DATA, and a file that brought its own
		// rows has no breaks at all.
		const int floor = wxMax(GetMaxRowBrake(), GetLastContentRow());
		const int y = wxMax(ibGrid::YToRow(top + h + scroll, true) + 1, floor + 1);
		if (y0 > floor && y0 != 0) {
			const int extraRows = ibGrid::GetNumberRows() - y;
			if (extraRows > 0)
				ibGrid::DeleteRows(y, extraRows);
			ibGrid::SetScrollPos(wxOrientation::wxVERTICAL, (sy + scroll) / uy);
		}
	}
	else if (scroll < 0 && event.GetOrientation() == wxOrientation::wxHORIZONTAL) {
		const int floor = wxMax(GetMaxColBrake(), GetLastContentCol());
		const int x = wxMax(ibGrid::XToCol(left + w + scroll, true), floor + 1);
		if (x0 > floor && x0 != 0) {
			const int extraCols = ibGrid::GetNumberCols() - x;
			if (extraCols > 0)
				ibGrid::DeleteCols(x, extraCols);
			ibGrid::SetScrollPos(wxOrientation::wxHORIZONTAL, (sx + scroll) / ux);
		}
	}

	event.Skip();
}

void ibGridEditor::OnSize(wxSizeEvent& event)
{
	int ux, uy,
		sx, sy;

	ibGrid::GetScrollPixelsPerUnit(&ux, &uy);
	ibGrid::GetViewStart(&sx, &sy);

	sx *= ux; sy *= uy;

	// event.m_size is the whole ibGrid, feeding that straight into XToCol/YToRow
	// lands past the last column/row and triggers spurious AppendCols/Rows
	// ("infinite" scroll). Subtract the chrome width/height from the event size
	// so we get the real gridWin-visible area — works even on the very first
	// OnSize before CalcWindowSizes has run (can't rely on m_gridWin's client
	// size then: it's still zero). The chrome is the grid's one sum (GetGridOrigin).
	const wxPoint chrome = ibGrid::GetGridOrigin();
	const int w = wxMax(0, event.m_size.x - chrome.x);
	const int h = wxMax(0, event.m_size.y - chrome.y);

	FillVisibleArea(w, h);

	// …and the plate over it kept in its middle, as ShowComposeState put it: put up while the form was built, it stood
	// where the sheet's middle was before the form was laid out (2026-12-03).
	if (m_composeState != nullptr && m_composeState->IsShown()) {
		const wxSize client = GetClientSize();
		const wxSize own    = m_composeState->GetSize();
		m_composeState->Move((client.x - own.x) / 2, (client.y - own.y) / 3);
	}
	event.Skip();
}

// See the header: the sheet's frame — what it shows is as big as the room it is given.
wxSize ibGridEditor::DoGetBestSize() const
{
	const wxPoint chrome = ibGrid::GetGridOrigin();
	return wxSize(chrome.x + GetScrollbarSize(wxVERTICAL), chrome.y + GetScrollbarSize(wxHORIZONTAL)) + GetWindowBorderSize();
}

// See the header: grow the table until it covers the visible area, so the sheet looks like a sheet
// wherever the window ends. Sizes are the gridWin-visible ones; passing -1 measures them here (the
// caller that rebuilt a document has no size event to take them from).
void ibGridEditor::FillVisibleArea(int width, int height)
{
	int ux, uy, sx, sy;
	ibGrid::GetScrollPixelsPerUnit(&ux, &uy);
	ibGrid::GetViewStart(&sx, &sy);
	sx *= ux; sy *= uy;

	int w = width;
	int h = height;
	if (w < 0 || h < 0) {
		const wxSize client = ibGrid::GetClientSize();
		const wxPoint chrome = ibGrid::GetGridOrigin();
		w = wxMax(0, client.x - chrome.x);
		h = wxMax(0, client.y - chrome.y);
	}
	if (w <= 0 || h <= 0)
		return;

	int x0 = ibGrid::XToCol(sx);
	int y0 = ibGrid::YToRow(sy);
	int x1 = ibGrid::XToCol(sx + w);
	int y1 = ibGrid::YToRow(sy + h);

	if (m_table != nullptr && x0 == wxNOT_FOUND) {
		const int col = w / ibCalcGridScale(m_defaultColWidth, GetGridZoom());
		if ((col + 1) > m_table->GetColsCount())
			m_table->AppendCols(col + 1);
	}
	else if (m_table != nullptr && x1 == wxNOT_FOUND) {
		int col_size = 0;
		for (int col = x0; col < m_table->GetColsCount(); col++)
			col_size += ibGrid::GetColWidth(col, GetGridZoom());
		if (w > col_size) {
			const int col = ((w - col_size) / ibCalcGridScale(m_defaultColWidth, GetGridZoom()));
			m_table->AppendCols(col + 1);
		}
	}

	if (m_table != nullptr && y0 == wxNOT_FOUND) {
		const int row = h / ibCalcGridScale(m_defaultRowHeight, GetGridZoom());
		if ((row + 1) > m_table->GetRowsCount())
			m_table->AppendRows(row + 1);
	}
	else if (m_table != nullptr && y1 == wxNOT_FOUND) {
		int row_size = 0;
		for (int row = y0; row < m_table->GetRowsCount(); row++)
			row_size += ibGrid::GetRowHeight(row, GetGridZoom());
		if (h > row_size) {
			const int row = ((h - row_size) / ibCalcGridScale(m_defaultRowHeight, GetGridZoom()));
			m_table->AppendRows(row + 1);
		}
	}
}

void ibGridEditor::OnGridZoom(ibGridEvent& event)
{
	int ux, uy,
		sx, sy;

	ibGrid::GetScrollPixelsPerUnit(&ux, &uy);
	ibGrid::GetViewStart(&sx, &sy);

	sx *= ux; sy *= uy;

	int w, h;
	ibGrid::GetSize(&w, &h);

	int x0 = ibGrid::XToCol(sx);
	int y0 = ibGrid::YToRow(sy);
	int x1 = ibGrid::XToCol(sx + w);
	int y1 = ibGrid::YToRow(sy + h);

	if (m_table != nullptr && x0 == wxNOT_FOUND) {
		const int col = w / ibCalcGridScale(m_defaultColWidth, GetGridZoom());
		if ((col + 1) > m_table->GetColsCount())
			m_table->AppendCols(col + 1);
	}
	else if (m_table != nullptr && x1 == wxNOT_FOUND) {
		int col_size = 0;
		for (int col = x0; col < m_table->GetColsCount(); col++)
			col_size += ibGrid::GetColWidth(col, GetGridZoom());
		if (w > col_size) {
			const int col = ((w - col_size) / ibCalcGridScale(m_defaultColWidth, GetGridZoom()));
			m_table->AppendCols(col + 1);
		}
	}

	if (m_table != nullptr && y0 == wxNOT_FOUND) {
		const int row = h / ibCalcGridScale(m_defaultRowHeight, GetGridZoom());
		if ((row + 1) > m_table->GetRowsCount())
			m_table->AppendRows(row + 1);
	}
	else if (m_table != nullptr && y1 == wxNOT_FOUND) {
		int row_size = 0;
		for (int row = y0; row < m_table->GetRowsCount(); row++)
			row_size += ibGrid::GetRowHeight(row, GetGridZoom());
		if (h > row_size) {
			const int row = ((h - row_size) / ibCalcGridScale(m_defaultRowHeight, GetGridZoom()));
			m_table->AppendRows(row + 1);
		}
	}

	event.Skip();
}

#pragma endregion

#pragma region context_menu
void ibGridEditor::OnCopy(wxCommandEvent& event)
{
	Copy();
}

void ibGridEditor::OnPaste(wxCommandEvent& event)
{
	Paste();
}

void ibGridEditor::OnFind(wxFindDialogEvent& event)
{
	FindText(event.GetFindString(), event.GetFlags());
}

void ibGridEditor::FindText(const wxString& findString, int wxflags)
{
	// As the dialog asks: down or back up, the case as written or aside, a whole word or any part of a cell.
	const bool down = (wxflags & wxFR_DOWN) != 0, matchCase = (wxflags & wxFR_MATCHCASE) != 0,
		wholeWord = (wxflags & wxFR_WHOLEWORD) != 0;
	const wxString looked = matchCase ? findString : findString.Lower();
	if (looked.IsEmpty())
		return;
	const auto holds = [&](const wxString& cell) {
		const wxString text = matchCase ? cell : cell.Lower();
		const auto inWord = [&](size_t at) { return at < text.length() && (wxIsalnum(text[at]) || text[at] == wxT('_')); };
		for (size_t at = text.find(looked); at != wxString::npos; at = text.find(looked, at + 1)) {
			if (!wholeWord || ((at == 0 || !inWord(at - 1)) && !inWord(at + looked.length())))
				return true;
		}
		return false;
	};

	// Row by row from the cell after the cursor's (before it, up), on past the sheet's end from its other end — the cursor's
	// own cell last; from the first cell when there is no cursor, down (the last, up).
	const int cols = GetNumberCols();
	const int cells = GetNumberRows() * cols;
	const int row = GetGridCursorRow(), col = GetGridCursorCol();
	const int from = row < 0 || col < 0 ? (down ? cells - 1 : 0) : row * cols + col;
	for (int step = 1; step <= cells; step++) {
		const int at = ((from + (down ? step : -step)) % cells + cells) % cells;
		if (holds(GetCellValue(at / cols, at % cols))) {
			GoToCell(at / cols, at % cols);
			return;
		}
	}
	ibMessageBox(ibString::Format(_("\"%s\" not found!"), findString.c_str()), _("Not Found!"), wxICON_ERROR, this);
}

void ibGridEditor::OnDelete(wxCommandEvent& event)
{
	DeleteSelectedPictures();
	for (auto cell : ibGrid::GetSelectedBlocks()) {
		for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
			for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {

				SetAttr(row, col, nullptr);
				SetCellValue(row, col, wxEmptyString);
			}
		}

		DeleteArea();

		if (cell.GetLeftCol() <= GetMaxColBrake() && cell.GetRightCol() >= GetMaxColBrake() && cell.GetLeftCol() > 0) {
			for (int col = cell.GetRightCol(); col >= cell.GetLeftCol(); col--) {
				ibGrid::SetColSize(col, WXGRID_DEFAULT_ROW_LABEL_WIDTH - 12);
			}
			m_colBrakeAt.Last() = cell.GetLeftCol() - 1;
		}

		if (cell.GetTopRow() <= GetMaxRowBrake() && cell.GetBottomRow() >= GetMaxRowBrake() && cell.GetTopRow() > 0) {
			for (int row = cell.GetBottomRow(); row >= cell.GetTopRow(); row--) {
				ibGrid::SetRowSize(row, WXGRID_MIN_ROW_HEIGHT);
			}
			m_rowBrakeAt.Last() = cell.GetTopRow() - 1;
		}

		if (!cell.GetLeftCol() &&
			!cell.GetTopRow()) {
			for (int col = cell.GetRightCol(); col >= 0; col--)
				ibGrid::SetColSize(col, WXGRID_DEFAULT_ROW_LABEL_WIDTH - 12);
			for (int row = cell.GetBottomRow(); row >= 0; row--)
				ibGrid::SetRowSize(row, WXGRID_MIN_ROW_HEIGHT);
			m_colBrakeAt.clear(); m_rowBrakeAt.clear();
		}
	}
}

#include "frmclient/win/dlgs/rowHeight.h"

void ibGridEditor::OnRowHeight(wxCommandEvent& event)
{
	std::shared_ptr <ibDialogRowHeight> rowHeight(new ibDialogRowHeight(this));
	const int result = rowHeight->ShowModal();
	if (result == wxID_OK) {

		// The window stands still while the rows are set: each one moves everything below it, and the
		// repaints in between are the flicker.
		wxWindowUpdateLocker freeze(this);
		ibGrid::BeginBatch();

		// A height typed here reaches the document the way a drag does — through the size event
		// (OnGridRowSize). Only GIVING one UP has to be said here, because there is no event for it.
		ibValueMetaObjectTemplateBase* creator = m_document != nullptr ?
			m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>() : nullptr;

		for (auto cell : ibGrid::GetSelectedBlocks()) {
			if (rowHeight->IsAutoHeight()) {
				for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {
					if (creator != nullptr)
						creator->GetSpreadsheetDesc().ResetRowSize(row);
					if (m_spreadsheetObject != nullptr)
						m_spreadsheetObject->GetSpreadsheetDesc().ResetRowSize(row);
				}
				// …and the rows follow their text again, from this height on.
				RequestAutoRowHeights(cell.GetTopRow(), cell.GetBottomRow());

				if (m_document != nullptr)
					m_document->Modify(true);
			}
			else {
				for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++)
					ibGrid::SetRowSize(row, rowHeight->GetHeight());
			}
		}

		ibGrid::EndBatch();
	}
}

#include "frmclient/win/dlgs/colHeight.h"

void ibGridEditor::OnColWidth(wxCommandEvent& event)
{
	std::shared_ptr<ibDialogColWidth> colWidth(new ibDialogColWidth(this));
	const int result = colWidth->ShowModal();
	if (result == wxID_OK) {

		// Held still while the columns are set — see OnRowHeight.
		wxWindowUpdateLocker freeze(this);
		ibGrid::BeginBatch();

		// As with a row's height: a width typed here reaches the document through the size event
		// (OnGridColSize), and only GIVING one UP has to be said here.
		ibValueMetaObjectTemplateBase* creator = m_document != nullptr ?
			m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>() : nullptr;

		for (auto cell : ibGrid::GetSelectedBlocks()) {
			if (colWidth->IsDefaultWidth()) {
				m_quietSizing = true;
				for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
					ibGrid::SetColSize(col, s_defaultColWidth);
					if (creator != nullptr)
						creator->GetSpreadsheetDesc().ResetColSize(col);
					if (m_spreadsheetObject != nullptr)
						m_spreadsheetObject->GetSpreadsheetDesc().ResetColSize(col);
				}
				m_quietSizing = false;

				if (m_document != nullptr)
					m_document->Modify(true);
			}
			else {
				for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++)
					ibGrid::SetColSize(col, colWidth->GetWidth());
			}
		}

		// A wrapped caption takes more lines, or fewer, at the new width — the same as after a drag.
		RequestAutoRowHeights(0, ibGrid::GetNumberRows() - 1);

		ibGrid::EndBatch();
	}
}

// ⭐ FITTING A COLUMN TO WHAT IS WRITTEN IN IT IS AN ACT, NOT A RULE (Max, 2026-09-22). A row follows its
// text because it has no choice — text that does not fit its height is lost — while a column has the cell's
// placement to answer with, so its width is worked out only when somebody asks for it, and is then WRITTEN
// DOWN as a width of the column's own (through the size event, as a drag is).
void ibGridEditor::OnFitColWidth(wxCommandEvent& event)
{
	if (m_spreadsheetObject == nullptr)
		return;

	wxClientDC dc(GetGridWindow());
	const wxString langCode = m_spreadsheetObject->GetLangCode();

	wxWindowUpdateLocker freeze(this);   // …and no repaint between the columns — see OnRowHeight
	ibGrid::BeginBatch();
	for (auto cell : ibGrid::GetSelectedBlocks()) {
		for (int col = cell.GetLeftCol(); col <= wxMin(cell.GetRightCol(), ibGrid::GetNumberCols() - 1); col++)
			ibGrid::SetColSize(col, ibSpreadsheetColWidth(*m_spreadsheetObject, col, dc, langCode));
	}
	ibGrid::EndBatch();

	RequestAutoRowHeights(0, ibGrid::GetNumberRows() - 1);
}

void ibGridEditor::OnHideCell(wxCommandEvent& event)
{
	for (auto cell : ibGrid::GetSelectedBlocks()) {
		if (cell.GetLeftCol() > 0 &&
			cell.GetTopRow() == 0) {
			for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
				ibGrid::SetColSize(col, 0);
			}
		}
		else if (cell.GetTopRow() > 0 &&
			cell.GetLeftCol() == 0) {
			for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {
				ibGrid::SetRowSize(row, 0);
			}
		}
		else if (cell.GetLeftCol() == 0 &&
			cell.GetTopRow() == 0) {
			if (cell.GetBottomRow() == m_numRows - 1) {
				for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
						ibGrid::SetColSize(col, 0);
				}
			}
			else if (cell.GetRightCol() == m_numCols - 1) {
				for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {
					ibGrid::SetRowSize(row, 0);
				}
			}
		}
	}
}

void ibGridEditor::OnShowCell(wxCommandEvent& event)
{
	for (auto cell : ibGrid::GetSelectedBlocks()) {
		if (cell.GetLeftCol() > 0 &&
			cell.GetTopRow() == 0) {
			bool hiddenCol = false;
			for (int col = 0; col < cell.GetLeftCol(); col++) {
				int size = ibGrid::GetColSize(col);
				hiddenCol = size == 0;
			}
			for (int col = hiddenCol ? 0 : cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
				ibGrid::SetColSize(col, wxNOT_FOUND);
			}
		}
		else if (cell.GetTopRow() > 0 &&
			cell.GetLeftCol() == 0) {
			bool hiddenRow = false;
			for (int row = 0; row < cell.GetTopRow(); row++) {
				int size = ibGrid::GetRowSize(row);
				hiddenRow = size == 0;
			}
			for (int row = hiddenRow ? 0 : cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {
				ibGrid::SetRowSize(row, wxNOT_FOUND);
			}
		}
		else if (cell.GetLeftCol() == 0 &&
			cell.GetTopRow() == 0) {
			if (cell.GetBottomRow() == m_numRows - 1) {
				for (int col = cell.GetLeftCol(); col <= cell.GetRightCol(); col++) {
					ibGrid::SetColSize(col, wxNOT_FOUND);
				}
			}
			else if (cell.GetRightCol() == m_numCols - 1) {
				for (int row = cell.GetTopRow(); row <= cell.GetBottomRow(); row++) {
					ibGrid::SetRowSize(row, wxNOT_FOUND);
				}
			}
		}
	}
}

void ibGridEditor::OnProperties(wxCommandEvent& event)
{
	m_propertySpreadsheet->ShowInspector();
}

// ---------- outline grouping (called from ibSpreadsheetEditView menu) ----

namespace {
int NextRowLevelIn(const std::vector<ibGridCellGroup>& groups, int first, int last)
{
	int mx = 0;
	for (const auto& g : groups)
		if (g.m_start >= first && g.m_end <= last) mx = wxMax(mx, g.m_level);
	return mx + 1;
}
} // namespace

void ibGridEditor::GroupSelectedRows()
{
	for (const auto& cell : ibGrid::GetSelectedBlocks()) {
		const int first = cell.GetTopRow();
		const int last  = cell.GetBottomRow();
		if (first < 0 || last < first) continue;
		AddRowGroup(first, last, NextRowLevelIn(m_rowGroupAt, first, last), false);
	}
	CalcDimensions();
	if (m_rowOutlineWin) m_rowOutlineWin->Refresh();
}

void ibGridEditor::UngroupSelectedRows()
{
	for (const auto& cell : ibGrid::GetSelectedBlocks()) {
		const int first = cell.GetTopRow();
		const int last  = cell.GetBottomRow();
		int best = -1, bestLvl = 0;
		for (size_t i = 0; i < m_rowGroupAt.size(); ++i) {
			const auto& g = m_rowGroupAt[i];
			if (g.m_start >= first && g.m_end <= last && g.m_level > bestLvl) {
				best = (int)i; bestLvl = g.m_level;
			}
		}
		if (best >= 0) DeleteRowGroup(best);
	}
	CalcDimensions();
	if (m_rowOutlineWin) m_rowOutlineWin->Refresh();
}

void ibGridEditor::GroupSelectedCols()
{
	for (const auto& cell : ibGrid::GetSelectedBlocks()) {
		const int first = cell.GetLeftCol();
		const int last  = cell.GetRightCol();
		if (first < 0 || last < first) continue;
		AddColGroup(first, last, NextRowLevelIn(m_colGroupAt, first, last), false);
	}
	CalcDimensions();
	if (m_colOutlineWin) m_colOutlineWin->Refresh();
}

void ibGridEditor::UngroupSelectedCols()
{
	for (const auto& cell : ibGrid::GetSelectedBlocks()) {
		const int first = cell.GetLeftCol();
		const int last  = cell.GetRightCol();
		int best = -1, bestLvl = 0;
		for (size_t i = 0; i < m_colGroupAt.size(); ++i) {
			const auto& g = m_colGroupAt[i];
			if (g.m_start >= first && g.m_end <= last && g.m_level > bestLvl) {
				best = (int)i; bestLvl = g.m_level;
			}
		}
		if (best >= 0) DeleteColGroup(best);
	}
	CalcDimensions();
	if (m_colOutlineWin) m_colOutlineWin->Refresh();
}

#pragma endregion
#pragma region pictures

#include "frmclient/win/picture.h"   // ibProtocolImage — a PNG's bytes as the window's image

#include <wx/filedlg.h>
#include <wx/ffile.h>

void ibGridEditor::OnInsertPicture(wxCommandEvent& event)
{
	InsertPicture();
}

// The picture's place in the grid's own (unscrolled) pixels at its zoom: its corners, each a line's start and its offset —
// a row or a column past the grid's last measured on from it at the default size.
wxRect ibGridEditor::PicturePlace(const ibSpreadsheetPictureDescription& picture) const
{
	const ibGridEditor& grid = *this;
	const int numRows = m_numRows, numCols = m_numCols, defaultRow = GetDefaultRowSize(), defaultCol = GetDefaultColSize();
	const float zoom = grid.GetGridZoom();
	const auto left = [&](int col) {
		if (col < numCols || numCols == 0)
			return col < numCols ? grid.GetColLeft(col, zoom) : col * ibCalcGridScale(defaultCol, zoom);
		return grid.GetColRight(numCols - 1, zoom) + (col - numCols) * ibCalcGridScale(defaultCol, zoom);
	};
	const auto top = [&](int row) {
		if (row < numRows || numRows == 0)
			return row < numRows ? grid.GetRowTop(row, zoom) : row * ibCalcGridScale(defaultRow, zoom);
		return grid.GetRowBottom(numRows - 1, zoom) + (row - numRows) * ibCalcGridScale(defaultRow, zoom);
	};
	const int x = left(picture.m_from.m_col) + ibCalcGridScale(picture.m_from.m_colOffset, zoom);
	const int y = top(picture.m_from.m_row) + ibCalcGridScale(picture.m_from.m_rowOffset, zoom);
	const int right = left(picture.m_to.m_col) + ibCalcGridScale(picture.m_to.m_colOffset, zoom);
	const int bottom = top(picture.m_to.m_row) + ibCalcGridScale(picture.m_to.m_rowOffset, zoom);
	return wxRect(x, y, std::max(0, right - x), std::max(0, bottom - y));
}

void ibGridEditor::DrawOverCells(wxDC& dc, ibGridWindow* gridWindow)
{
	if (m_spreadsheetObject == nullptr)
		return;
	const ibSpreadsheetDescription& desc = m_spreadsheetObject->GetSpreadsheetDesc();
	for (int idx = 0; idx < desc.GetPictureCount(); idx++) {
		const ibSpreadsheetPictureDescription& picture = *desc.GetPictureByIdx(idx);
		const wxRect place = PicturePlace(picture);
		ibRect drawn;
		if (!picture.GetDrawRect(ibSize(place.width, place.height), drawn) || drawn.m_width <= 0 || drawn.m_height <= 0)
			continue;
		const auto key = std::make_tuple(picture.m_picture.GetData().GetData(), drawn.m_width, drawn.m_height);
		auto known = m_pictureBitmaps.find(key);
		if (known == m_pictureBitmaps.end()) {
			// a drawing drawn at the size it takes, a PNG read and scaled to it
			const unsigned char* bytes = static_cast<const unsigned char*>(picture.m_picture.GetData().GetData());
			ibPicture png = picture.m_picture;
			if (picture.m_picture.GetData().GetDataLen() > 0 && bytes[0] == '<')
				png = ibPicture::FromSvg(ibString::FromUTF8(reinterpret_cast<const char*>(bytes), picture.m_picture.GetData().GetDataLen()),
					ibSize(drawn.m_width, drawn.m_height));
			wxImage image = ibProtocolImage(png.GetData());
			if (image.IsOk() && (image.GetWidth() != drawn.m_width || image.GetHeight() != drawn.m_height))
				image.Rescale(drawn.m_width, drawn.m_height, wxIMAGE_QUALITY_HIGH);
			known = m_pictureBitmaps.emplace(key, image.IsOk() ? wxBitmap(image) : wxBitmap()).first;
		}
		if (!known->second.IsOk())
			continue;
		wxDCClipper clip(dc, place);
		dc.DrawBitmap(known->second, place.x + drawn.m_x, place.y + drawn.m_y, true);
	}
}

void ibGridEditor::InsertPicture()
{
	if (m_spreadsheetObject == nullptr || !IsEditable())
		return;
	wxFileDialog dialog(this, _("Insert picture"), wxEmptyString, wxEmptyString,
		_("Pictures (*.png;*.svg)|*.png;*.svg"), wxFD_OPEN | wxFD_FILE_MUST_EXIST);
	if (dialog.ShowModal() != wxID_OK)
		return;
	wxFFile file(dialog.GetPath(), wxT("rb"));
	ibMemoryBuffer bytes;
	if (file.IsOpened()) {
		std::vector<char> read(static_cast<size_t>(std::max<wxFileOffset>(0, file.Length())));
		if (!read.empty() && file.Read(read.data(), read.size()) == read.size())
			bytes.AppendData(read.data(), read.size());
	}
	const ibPicture picture(bytes);
	if (picture.GetSize().m_width <= 0 || picture.GetSize().m_height <= 0) {
		ibMessageBox(wxString::Format(_("The file '%s' is neither a PNG nor an SVG picture."), dialog.GetPath()),
			_("Insert picture"), wxOK | wxICON_WARNING, this);
		return;
	}

	// Over the selected block — the current cell when nothing is selected — filling it with its sides kept.
	int top = GetGridCursorRow(), left = GetGridCursorCol(), bottom = top, right = left;
	const ibGridBlocks blocks = GetSelectedBlocks();
	for (const ibGridBlockCoords& block : blocks) {
		top = block.GetTopRow(), left = block.GetLeftCol(), bottom = block.GetBottomRow(), right = block.GetRightCol();
		break;
	}
	ibSpreadsheetPictureDescription placed;
	placed.m_picture = picture;
	placed.m_size = ibPictureSize_Proportional;
	placed.m_from.m_row = top, placed.m_from.m_col = left;
	placed.m_to.m_row = bottom + 1, placed.m_to.m_col = right + 1;

	if (m_document != nullptr) {
		if (ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>())
			creator->GetSpreadsheetDesc().AddPicture(placed);
		m_document->Modify(true);
	}
	m_spreadsheetObject->AddPicture(placed);
}

void ibGridEditor::DeleteSelectedPictures()
{
	if (m_spreadsheetObject == nullptr || !IsEditable())
		return;
	const ibGridBlocks blocks = GetSelectedBlocks();
	const auto selected = [&](const ibSpreadsheetPictureDescription& picture) {
		for (const ibGridBlockCoords& block : blocks)
			if (block.Contains(ibGridCellCoords(picture.m_from.m_row, picture.m_from.m_col)))
				return true;
		return false;
	};
	const ibSpreadsheetDescription& desc = m_spreadsheetObject->GetSpreadsheetDesc();
	for (int idx = desc.GetPictureCount() - 1; idx >= 0; idx--) {
		if (!selected(*desc.GetPictureByIdx(idx)))
			continue;
		if (m_document != nullptr) {
			if (ibValueMetaObjectTemplateBase* creator = m_document->ConvertMetaObjectToType<ibValueMetaObjectTemplateBase>())
				creator->GetSpreadsheetDesc().DeletePicture(idx);
			m_document->Modify(true);
		}
		m_spreadsheetObject->DeletePicture(idx);
	}
}

#pragma endregion
