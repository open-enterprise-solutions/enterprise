////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a spreadsheet of a view
////////////////////////////////////////////////////////////////////////////

#include "gridBox.h"

#include <algorithm>

#include "core/exception.h"                                    // ibCoreException — the engine's refusal of a sheet

#include "frmclient/visualView/commandBar.h"
#include "frmclient/backend/serialize/dataProtocol.h"           // the sheet as the wire brought it
#include "frmclient/docView/templates/docViewSpreadsheet.h"    // the document it holds, and its view

namespace {

// THE ROWS [first, first + count) OF THE SHEET as the server gave them — their node (none: refused or not given), the
// version they were read at, the rows the sheet has and whether it takes edits. Asked on the box's thread, a part after
// another.
struct ibSheetRows {
	std::shared_ptr<ibDataNode> sheet;
	long long read = -1;
	int rows = 0;
	bool readOnly = true;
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
			fetched.sheet = std::make_shared<ibDataNode>();
			ibReadProtocolNode(answer.FindChild(ibProtocol::ibForm::ibSpreadsheet::Sheet), *fetched.sheet);
			fetched.rows = static_cast<int>(answer.GetInt(ibProtocol::ibForm::ibSpreadsheet::Rows));
			fetched.readOnly = answer.GetBool(ibProtocol::ibForm::ibSpreadsheet::ReadOnly);
			fetched.read = answer.GetInt(ibProtocol::ibForm::ibSpreadsheet::Version);
		}
	}
	catch (const ibCoreException&) {
		// …refused by the engine: the refusal is in the journal (the call's line), and the sheet shown stays.
		fetched.sheet.reset();
	}
	return fetched;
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
	// NOTHING AT ITS SIDES — no labels round the sheet, the rows' numbers nor the columns' — unless it is a document's
	// sheet, as its State says by its grid lines (the server's: a tab's spreadsheet, a template being edited). A form's
	// sheet is a report to read; whoever means to lay it out asks for them (Show headers), and an update keeps that
	// (Max, 2026-11-25).
	if (!node.FindChild(ibProtocol::ibForm::ibState::State).GetBool(ibProtocol::ibForm::ibSpreadsheet::GridLines)) {
		gridWindow->HideRowLabels();
		gridWindow->HideColLabels();
	}

	// WHAT IT SHOWS until the server's sheet comes (Update): one of its own, not to be edited — the desktop's box shows its
	// model's from here on. An editor with none had nothing a change is taken from (the studio's crash, 2026-10-20), and
	// an empty one edited would be handed over in place of the server's.
	auto document = std::make_shared<ibSpreadsheetObject>();
	document->EnableEditing(false);
	m_gridDocument->SetSpreadsheetDocument(document);

	sizer->Add(gridWindow, 1, wxEXPAND);
	m_panel->SetSizer(sizer);
	// ⚠ A SIZE OF ITS OWN, as the table's — never the grid's best one: that is every row the grid holds, and the grid
	// fills itself with rows to the size it is given (FillVisibleArea), so a view that scrolls to fit it grew without
	// end. A form's box is given its MinimumSize by the server; a document's sheet in a tab is given none.
	m_panel->SetMinSize(m_panel->FromDIP(wxSize(150, 75)));

	m_fetcher = MakeFetcher();

	// A DOUBLE left click opens the cell's value — the editor's own event, the question asked of the server: what this
	// figure is made of is its sheet's to say.
	gridWindow->Bind(ibEVT_GRID_CELL_LEFT_DCLICK, &ibValueGridBox::OnCellLeftClick, this);
}

void ibValueGridBox::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);

	m_commandBar->Update(state.FindChild(ibProtocol::ibForm::ibCommandBar::CommandBar));

	ibGridEditor* const gridWindow = m_gridView->GetGridCtrl();
	if (gridWindow == nullptr)
		return;

	m_composeState = static_cast<ibProtocol::ibForm::ibSpreadsheet::ibComposeState>(state.GetInt(ibProtocol::ibForm::ibSpreadsheet::ComposeState));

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
		m_fetchThread = std::thread([this, fetcher = m_fetcher, alive = std::weak_ptr<bool>(m_alive), version]() {
			// ⭐ THE PARTS ONE AFTER ANOTHER — each a short task in the server's queue, the window's calls between them. The
			// first says the version the sheet came at; one that came at another ends the read: composed again on its way,
			// and the frame that says so reads it anew.
			auto document = std::make_shared<ibSpreadsheetObject>();
			ibSpreadsheetDescription& spreadsheetDesc = document->GetSpreadsheetDesc();
			long long read = version;
			bool readOnly = true, whole = false;
			std::vector<ibDataValue> parts;
			try {
				for (int first = 0; !alive.expired(); first += s_partRows) {
					const ibSheetRows fetched = ibFetchSheetRows(fetcher, version, first, s_partRows);
					if (fetched.sheet == nullptr || (first != 0 && fetched.read != read))
						break;
					if (first == 0) {
						read = fetched.read;
						readOnly = fetched.readOnly;
						ibSpreadsheetDescriptionMemory::ReadNode(ibDataValue::Child(fetched.sheet), spreadsheetDesc);
					}
					else
						ibSpreadsheetDescriptionMemory::ReadNode(ibDataValue::Child(fetched.sheet), spreadsheetDesc, first, s_partRows);
					spreadsheetDesc.SetNumberRows(fetched.rows);
					if (first + s_partRows >= fetched.rows) {
						whole = true;
						break;
					}
				}
				// …and a sheet that takes edits keeps its parts as they came, so an edit hands back only the ones it changed.
				if (whole && !readOnly) {
					parts.resize(std::max((spreadsheetDesc.GetNumberRows() + s_partRows - 1) / s_partRows, 1));
					for (std::size_t part = 0; part < parts.size(); ++part)
						ibSpreadsheetDescriptionMemory::WriteNode(parts[part], spreadsheetDesc, static_cast<int>(part) * s_partRows, s_partRows);
				}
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
				parts = std::move(parts)]() mutable {
				if (alive.lock())
					OnSheetFetched(version, read, document, std::move(parts));
			});
		});
	}

	// What the sheet is to its report — «Composing…» over it until it is delivered and read whole, or the word to compose
	// again once the setting changed since it was built.
	gridWindow->ShowComposeState(m_fetchVersion != -1 ? ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing : m_composeState);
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
	std::vector<ibDataValue> parts)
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
		m_gridDocument->SetSpreadsheetDocument(document);
	}
	else
		m_version = version;
	gridWindow->ShowComposeState(m_composeState);
}

// ⭐ THE SHEET CHANGED HERE IS HANDED TO THE SERVER — each part of it that is not as it was read, in the form it came
// in: the server's rows from then on, and a document's tab marked modified by the server. Rows past the sheet the server
// has are parts of their own, empty there.
void ibValueGridBox::OnSheetModified(const ibSpreadsheetDescription& spreadsheetDesc)
{
	const std::size_t parts = static_cast<std::size_t>((spreadsheetDesc.GetNumberRows() + s_partRows - 1) / s_partRows);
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

void ibValueGridBox::OnCellLeftClick(ibGridEvent& event)
{
	ibProtocolNode args;
	args.SetValue(ibProtocol::ibEvent::Row, event.GetRow() + 1)
		.SetValue(ibProtocol::ibEvent::Col, event.GetCol() + 1);
	Send(ibProtocol::ibEvent::ibKind::Cell, args);
}

CONTROL_REGISTER(ibValueGridBox, ibProtocol::ibForm::ibType::Spreadsheet)
