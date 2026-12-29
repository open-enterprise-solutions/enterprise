////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a spreadsheet of a view
////////////////////////////////////////////////////////////////////////////

#include "gridBox.h"

#include <algorithm>

#include <wx/wupdlock.h>

#include "core/core_exception.h"                                    // ibCoreException — the engine's refusal of a sheet

#include "frmclient/visualView/commandBar.h"
#include "frmclient/backend/serialize/dataProtocol.h"           // the sheet as the wire brought it
#include "frmclient/docView/templates/docViewSpreadsheet.h"    // the document it holds, and its view
#include "protocol/protocolStudio.h"                            // ibProtocol::ibSchema::ibProperties — a template's pictures

namespace {

// THE ROWS [first, first + count) OF THE SHEET as the server gave them — their node (none: refused or not given), the
// version they were read at and the rows the sheet has; with the first rows of a template's, the pictures a picture of it
// is chosen from (Pictures, ClassPictures — a picture property's row's). Asked on the box's thread, a part after another.
struct ibSheetRows {
	std::shared_ptr<ibDataNode> sheet;
	ibDataNode pictures;
	long long read = -1;
	int rows = 0;
};

ibSheetRows ibFetchSheetRows(const ibViewFetcher& fetcher, long long version, int first, int count)
{
	ibSheetRows fetched;
	fetched.read = version;
	try {
		ibProtocolNode request, answer;
		request.SetValue(ibProtocol::ibForm::ibSpreadsheet::Anchor, first)
			.SetValue(ibProtocol::ibForm::ibSpreadsheet::Count, count);
		if (fetcher(request, answer)) {
			// As it lies: a sheet has no types to be looked up by their words, and looked for in each of its cells they took a
			// third of reading it (2026-12-28).
			const ibProtocolNode sheet = answer.FindChild(ibProtocol::ibForm::ibSpreadsheet::Sheet);
			const ibDataNode* const body = sheet.GetBody();
			fetched.sheet = std::make_shared<ibDataNode>(body != nullptr ? *body : ibDataNode());
			fetched.rows = static_cast<int>(answer.GetInt(ibProtocol::ibForm::ibSpreadsheet::Rows));
			fetched.read = answer.GetInt(ibProtocol::ibForm::ibSpreadsheet::Version);
			for (const char* const name : { ibProtocol::ibSchema::ibProperties::Pictures, ibProtocol::ibSchema::ibProperties::ClassPictures }) {
				ibDataValue list;
				if (ibReadProtocolValue(answer, name, list))
					fetched.pictures.SetProperty(name, list);
			}
		}
	}
	catch (const ibCoreException&) {
		// …refused by the engine: the refusal is in the journal (the call's line), and the sheet shown stays.
		fetched.sheet.reset();
	}
	return fetched;
}

// THE SHEET'S PARTS as the server has them, s_partRows rows each — what an edit is compared with, so it hands back only
// the parts it changed.
std::vector<ibDataValue> ibSheetParts(const ibSpreadsheetDescription& spreadsheetDesc, int partRows)
{
	std::vector<ibDataValue> parts(std::max((spreadsheetDesc.GetShownRows() + partRows - 1) / partRows, 1));
	for (std::size_t part = 0; part < parts.size(); ++part)
		ibSpreadsheetDescriptionMemory::WriteNode(parts[part], spreadsheetDesc, static_cast<int>(part) * partRows, partRows);
	return parts;
}

} // namespace

//***********************************************************************************
//*                                    gridBox                                      *
//***********************************************************************************

ibValueGridBox::ibValueGridBox(ibVisualHostClient& host, long long controlId) : ibValueFrame(host, controlId),
m_gridDocument(new ibSpreadsheetGridBoxDocument()),
m_gridView(new ibSpreadsheetGridBoxView())                // empty until Create
{
	m_gridView->SetDocument(m_gridDocument);
	m_gridDocument->SetModifyHandler([this](const ibSpreadsheetDescription& spreadsheetDesc) { OnSheetModified(spreadsheetDesc); });
}

ibValueGridBox::~ibValueGridBox()
{
	// The sheet's read stopped at its next part and waited out — it speaks to the communicator the window holds; what it
	// would hand the UI asks m_alive, gone first.
	m_alive.reset();
	if (m_fetchThread.joinable())
		m_fetchThread.join();

	// The view is closed, left empty — the editor went with the box's window — and goes first: it is the document's.
	m_gridView->Close(false);

	wxDELETE(m_gridView);
	wxDELETE(m_gridDocument);
}

ibFrontendView* ibValueGridBox::GetControlView() const
{
	// An empty view (closed, not created again) has nothing to hand on.
	return m_gridView->GetGridCtrl() != nullptr ? m_gridView : nullptr;
}

void ibValueGridBox::Create(wxWindow* parent, const ibProtocolNode& node)
{
	// The sheet's frame is the box's, round its command bar too - as a table's (ibValueModelTableBox::Create).
	m_panel = new ibPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTAB_TRAVERSAL | wxBORDER_SIMPLE);
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);

	// The chrome: its command bar above it.
	m_commandBar = std::make_unique<ibViewCommandBar>(m_panel, GetVisualHost(), [this](ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args) {
		Send(event, args);
	});
	sizer->Add(m_commandBar->GetWindow(), 0, wxEXPAND);

	// The box's view is created the way a document's view is — its frame is the box's window, and its OnCreate makes
	// the editor.
	m_gridView->SetFrame(m_panel);
	if (!m_gridView->OnCreate(m_gridDocument, 0))
		return;

	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();

	gridWindow->EnableProperty(true);
	gridWindow->EnableGridArea(false);
	gridWindow->EnableGridLines(false);
	// NOTHING AT ITS SIDES — no labels round the sheet, the rows' numbers nor the columns' — unless its State asks for
	// them (the server's: a tab's spreadsheet whose document shows them, a template being edited). A form's sheet is a report
	// to read; whoever means to lay it out asks for them (Show headers), and an update keeps that (Max, 2026-11-25).
	if (!node.FindChild(ibProtocol::ibForm::ibState::State).GetBool(ibProtocol::ibForm::ibSpreadsheet::Headers)) {
		gridWindow->HideRowLabels();
		gridWindow->HideColLabels();
	}

	// WHAT IT SHOWS until the server's sheet comes (Update): one of its own, not to be edited — the desktop's box shows its
	// model's from here on. An editor with none had nothing a change is taken from (the studio's crash, 2026-10-20), and
	// an empty one edited would be handed over in place of the server's.
	auto document = std::make_shared<ibSpreadsheetObject>();
	document->EnableEditing(false);
	m_gridDocument->SetSpreadsheetDocument(document);

	// Its least is its command bar and the sheet's frame (ibGridEditor::DoGetBestSize) — the rest is the room its holder
	// gives it, and its MinimumSize where the form sets one; none of its own (a size of its own stood here, 150 × 75, and
	// a side the form left at -1 took the grid's best, all it holds, 2026-12-04).
	sizer->Add(gridWindow, 1, wxEXPAND);
	m_panel->SetSizer(sizer);

	m_fetcher = MakeFetcher();

	// A DOUBLE left click opens the cell's value — the editor's own event, the question asked of the server: what this
	// figure is made of is its sheet's to say.
	gridWindow->Bind(ibEVT_GRID_CELL_LEFT_DCLICK, &ibValueGridBox::OnCellLeftClick, this);
	gridWindow->SetPrintHandler([this](const ibPrintParameters& printParams) { OnPageSetup(printParams); });
}

void ibValueGridBox::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	m_commandBar->Update(state.FindChild(ibProtocol::ibForm::ibCommandBar::CommandBar));

	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	if (gridWindow == nullptr)
		return;

	m_composeState = static_cast<ibProtocol::ibForm::ibSpreadsheet::ibComposeState>(state.GetInt(ibProtocol::ibForm::ibSpreadsheet::ComposeState));
	m_composeError = state.GetString(ibProtocol::ibForm::ibSpreadsheet::Error);

	// ANOTHER SHEET ON SHOW — composed again, replaced: read into a document's sheet of its own, a part after another, and
	// put on show WHOLE when its last part lands — the editor then shows it as the desktop's shows the one its model holds,
	// and what reads the sheet (printing, saving, searching, copying) reads all of it. Read on the box's own thread: the
	// window is not held for it, as it is not for a list's page — a report's sheet is megabytes, and the start page stood
	// white while one was read (2026-12-03). Not while its report composes it: the sheet that Version names is about to be
	// replaced, and the frame its delivery sends names the new one.
	const long long version = state.GetInt(ibProtocol::ibForm::ibSpreadsheet::Version);
	if (version != m_version && version != m_fetchVersion && m_composeState != ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing) {
		m_fetchVersion = version;
		// The read before is not wanted any more: it stops at its next part, and what it would hand over is dropped.
		m_alive = std::make_shared<bool>(true);
		if (m_fetchThread.joinable())
			m_fetchThread.join();
		m_fetchThread = std::thread([this, fetcher = m_fetcher, alive = std::weak_ptr<bool>(m_alive), version,
			readOnly = state.GetBool(ibProtocol::ibForm::ibSpreadsheet::ReadOnly)]() {
			// ⭐ THE PARTS ONE AFTER ANOTHER — each a short task in the server's queue, the window's calls between them. The
			// first says the version the sheet came at; one that came at another ends the read: composed again on its way,
			// and the frame that says so reads it anew.
			auto document = std::make_shared<ibSpreadsheetObject>();
			ibSpreadsheetDescription& spreadsheetDesc = document->GetSpreadsheetDesc();
			long long read = version;
			bool whole = false;
			std::vector<ibDataValue> parts;
			ibDataNode pictures;
			try {
				for (int first = 0, count = s_partRows; !alive.expired(); first += count, count = s_readRows) {
					const ibSheetRows fetched = ibFetchSheetRows(fetcher, version, first, count);
					if (fetched.sheet == nullptr || (first != 0 && fetched.read != read))
						break;
					if (first == 0) {
						read = fetched.read;
						pictures = fetched.pictures;
						ibSpreadsheetDescriptionMemory::ReadNode(ibDataValue::Child(fetched.sheet), spreadsheetDesc);
					}
					else
						ibSpreadsheetDescriptionMemory::ReadNode(ibDataValue::Child(fetched.sheet), spreadsheetDesc, first, count);
					spreadsheetDesc.SetNumberRows(fetched.rows);
					if (first + count >= fetched.rows) {
						whole = true;
						break;
					}
					wxTheApp->CallAfter([this, alive, shown = first == 0 ? std::make_shared<ibSpreadsheetObject>(spreadsheetDesc) : nullptr,
						read = first + count, rows = fetched.rows]() {
						if (!alive.lock())
							return;
						if (shown != nullptr)
							OnFirstRowsFetched(shown);
						if (m_preview != nullptr)
							m_preview->ShowComposeState(ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing,
								ibString::Format(_("Reading the rows: %d of %d"), read, rows));
					});
				}
				// …and a sheet that takes edits — as the State said when the read began — keeps its parts as they came, so an
				// edit hands back only the ones it changed.
				if (whole && !readOnly)
					parts = ibSheetParts(spreadsheetDesc, s_partRows);
			}
			catch (const std::exception& err) {
				// …and nothing out of the box's thread — an escape ends the process: a part that cannot be read (a value of
				// another kind than its field's) ends the read, and the sheet shown stays.
				ibJournalWarning(ibT("gridbox"), ibT("a sheet was not read: %s"), ibString::FromUTF8(err.what()));
				whole = false;
				parts.clear();
			}
			document->EnableEditing(!readOnly);
			wxTheApp->CallAfter([this, alive, version, read, document = whole ? document : std::shared_ptr<ibSpreadsheetObject>(),
				parts = std::move(parts), pictures = std::move(pictures)]() mutable {
				if (alive.lock())
					OnSheetFetched(version, read, document, std::move(parts), pictures);
			});
		});
	}

	// …and whether it takes edits NOW — the State's, said in every frame: a script that turns editing on or off on the
	// sheet on show is seen here, the sheet not read again.
	EnableEditing(!state.GetBool(ibProtocol::ibForm::ibSpreadsheet::ReadOnly));
	// …and how it goes on paper, the same way.
	auto paper = std::make_shared<ibDataNode>();
	ibReadProtocolNode(state.FindChild(ibProtocol::ibForm::ibSpreadsheet::PrintParameters), *paper);
	ibPrintParameters printParams;
	ibPrintParametersMemory::ReadNode(ibDataValue::Child(paper), printParams);
	SetPrintParameters(printParams);

	// What the sheet is to its report — «Composing…» over it until it is delivered and read whole, the word to compose
	// again once the setting changed since it was built, or why it was not composed.
	if (m_fetchVersion != -1)
		gridWindow->ShowComposeState(ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing);
	else
		gridWindow->ShowComposeState(m_composeState, m_composeError);
	// The grid lines a document's sheet shows; a report's are its cells' borders.
	gridWindow->EnableGridLines(state.GetBool(ibProtocol::ibForm::ibSpreadsheet::GridLines));
	// …and the areas a template's sheet shows, as the desktop's editor of one did.
	gridWindow->EnableGridArea(state.GetBool(ibProtocol::ibForm::ibSpreadsheet::GridArea));

	UpdateWindow(m_panel, node);
	// …and its command bar takes the box's look (the desktop's ApplyLook(part)).
	ApplyLook(m_commandBar->GetWindow(), node);
}

wxWindow* ibValueGridBox::GetWindow() const
{
	return m_panel;
}

//*******************************************************************
//*                             Events                              *
//*******************************************************************

void ibValueGridBox::OnSheetFetched(long long version, long long read, const std::shared_ptr<ibSpreadsheetObject>& document,
	std::vector<ibDataValue> parts, const ibDataNode& pictures)
{
	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	if (gridWindow == nullptr)
		return;

	// THE SHEET ON SHOW NOW, whole, of the version it came at — which may be past the one asked. One that brought none is
	// asked no more, and the sheet shown stays, its parts with it.
	m_fetchVersion = -1;
	if (document != nullptr) {
		m_version = read;
		m_parts = std::move(parts);
		gridWindow->SetPictureChoices(pictures);
		m_gridDocument->SetSpreadsheetDocument(document);
		// …edited or only read as the State says now — it may have said otherwise while the sheet was on its way.
		EnableEditing(m_editable);
		SetPrintParameters(m_printParameters);
	}
	else
		m_version = version;
	EndPreview();   // …once the sheet is in: the one before would be seen between
	gridWindow->ShowComposeState(m_composeState, m_composeError);
}

void ibValueGridBox::OnFirstRowsFetched(const std::shared_ptr<ibSpreadsheetObject>& document)
{
	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	EndPreview();
	if (gridWindow == nullptr)
		return;
	const wxWindowUpdateLocker locker(m_panel);
	document->EnableEditing(false);
	m_preview = new ibGridEditor(m_gridDocument, m_panel, wxID_ANY);
	m_preview->EnableEditing(false);
	m_preview->EnableProperty(false);
	m_preview->EnableGridArea(false);
	m_preview->EnableGridLines(gridWindow->GridLinesEnabled());
	if (gridWindow->GetRowLabelSize() == 0)
		m_preview->HideRowLabels();
	if (gridWindow->GetColLabelSize() == 0)
		m_preview->HideColLabels();
	m_preview->LoadDocument(document);
	const bool focused = gridWindow->HasFocus();
	m_panel->GetSizer()->Replace(gridWindow, m_preview);
	gridWindow->Hide();
	m_panel->Layout();
	if (focused)
		m_preview->SetFocus();
}

void ibValueGridBox::EndPreview()
{
	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	if (m_preview == nullptr || gridWindow == nullptr)
		return;
	const wxWindowUpdateLocker locker(m_panel);
	const bool focused = m_preview->HasFocus();
	int col = 0, row = 0;
	m_preview->GetViewStart(&col, &row);
	m_panel->GetSizer()->Replace(m_preview, gridWindow);
	gridWindow->Show();
	m_panel->Layout();
	gridWindow->Scroll(col, row);   // …where the person had scrolled to
	if (focused)
		gridWindow->SetFocus();
	m_preview->Destroy();
	m_preview = nullptr;
}

// THE SHEET ON SHOW EDITED OR ONLY READ — the document told, its editor with it (ibSpreadsheetNotifier::EnableEditing).
// Not the box's own empty sheet shown till the server's comes: edited, it would be handed over in place of the server's.
void ibValueGridBox::EnableEditing(bool editable)
{
	m_editable = editable;
	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	std::shared_ptr<ibSpreadsheetObject> document;
	if (gridWindow == nullptr || m_version == -1 || !gridWindow->GetActiveDocument(document) || document == nullptr
		|| document->IsEditable() == editable)
		return;
	// …a sheet that comes to take edits keeps its parts as they are now — the server's, nothing edited in it yet.
	if (editable && m_parts.empty())
		m_parts = ibSheetParts(document->GetSpreadsheetDesc(), s_partRows);
	document->EnableEditing(editable);
}

// HOW THE SHEET ON SHOW GOES ON PAPER — the document told: its printout asks it.
void ibValueGridBox::SetPrintParameters(const ibPrintParameters& printParams)
{
	m_printParameters = printParams;
	const ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	std::shared_ptr<ibSpreadsheetObject> document;
	if (gridWindow != nullptr && gridWindow->GetActiveDocument(document) && document != nullptr)
		document->SetPrintParameters(printParams);
}

// ⭐ THE SHEET CHANGED HERE IS HANDED TO THE SERVER — each part of it that is not as it was read, in the form it came
// in: the server's rows from then on, and a document's tab marked modified by the server. Rows past the sheet the server
// has are parts of their own, empty there — on to the pictures' corners, as the server counts them (GetShownRows).
void ibValueGridBox::OnSheetModified(const ibSpreadsheetDescription& spreadsheetDesc)
{
	const std::size_t parts = static_cast<std::size_t>((spreadsheetDesc.GetShownRows() + s_partRows - 1) / s_partRows);
	if (parts > m_parts.size())
		m_parts.resize(parts);

	for (std::size_t part = 0; part < m_parts.size(); ++part) {
		const int first = static_cast<int>(part) * s_partRows;
		ibDataValue sheet;
		if (!ibSpreadsheetDescriptionMemory::WriteNode(sheet, spreadsheetDesc, first, s_partRows) || sheet == m_parts[part])
			continue;

		ibProtocolNode args;
		ibWriteProtocolNode(*sheet.AsChild(), args.Child(ibProtocol::ibForm::ibSpreadsheet::Sheet));
		args.SetValue(ibProtocol::ibForm::ibSpreadsheet::Anchor, first)
			.SetValue(ibProtocol::ibForm::ibSpreadsheet::Count, s_partRows);
		Send(ibProtocol::ibEvent::ibKind::Change, args);
		m_parts[part] = std::move(sheet);
	}
}

void ibValueGridBox::OnPageSetup(const ibPrintParameters& printParams)
{
	// Kept for a sheet still on its way, as the State's is — and handed over.
	m_printParameters = printParams;
	ibDataValue setUp;
	ibPrintParametersMemory::WriteNode(setUp, printParams);
	ibProtocolNode args;
	ibWriteProtocolNode(*setUp.AsChild(), args.Child(ibProtocol::ibEvent::PrintParameters));
	Send(ibProtocol::ibEvent::ibKind::PageSetup, args);
}

void ibValueGridBox::OnCellLeftClick(ibGridEvent& event)
{
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Row, event.GetRow() + 1)
		.SetValue(ibProtocol::ibEvent::Col, event.GetCol() + 1);
	Send(ibProtocol::ibEvent::ibKind::Cell, args);
}

CONTROL_REGISTER(ibValueGridBox, ibProtocol::ibForm::ibType::Spreadsheet)
