#include "docViewSpreadsheet.h"

#include "backend/appData.h"                   // ibApplicationInstance::GetActiveMetaData — the application a sheet is edited in
#include "backend/propertyManager/property/propertyPicture.h"   // ibPropertyPicture::SendPictures — what a picture may be chosen from
#include "backend/metadataApplication.h"       // ibMetaDataApplicationBase — the application, as the ibMetaData it is
#include "backend/settings/settingsPrint.h"    // ibSavePrintSettings — a person's Page Setup, kept under its key
#include "backend/sheetFormat/sheetFormat.h"   // the file is the session's temporary one
#include "frmserver/visualView/ctrl/gridBox.h"   // the sheet drawn and read as a gridbox's

// ----------------------------------------------------------------------------
// ibSheetView implementation
// ----------------------------------------------------------------------------

void ibSheetView::OnDraw(ibDataNode& frame)
{
	const ibSheetDocument* const document = dynamic_cast<const ibSheetDocument*>(GetDocument());
	if (document == nullptr)
		return;

	// THE TAB'S VIEW IS A GRIDBOX'S NODE — a client draws it with the one it draws a form's sheet with, and reads the sheet
	// again when its Version moves: the document's sheet is the script's too (Show), written after it was shown. Its grid
	// lines and the labels round it as the document says — shown, unless it was composed to be read as a page and says
	// neither (a report in a form has none either way).
	const ibSpreadsheetObject& spreadsheet = document->GetSpreadsheet();
	frame.SetClsid(g_controlGridBoxCLSID);
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Version, document->GetVersion());
	// …or that it is composed still: the client's wheel, a report's, over the tab until it comes.
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ComposeState, static_cast<std::int32_t>(spreadsheet.IsComposing()
		? ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composing : ibProtocol::ibForm::ibSpreadsheet::ibComposeState::Composed));
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridLines, spreadsheet.GridLinesEnabled());
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Headers, spreadsheet.HeadersEnabled());
	// …and whether it takes edits now and how it goes on paper, as a form's sheet says it (ibValueGridBox::OnUpdate).
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ReadOnly, !spreadsheet.IsEditable());
	ibDataValue paper;
	ibPrintParametersMemory::WriteNode(paper, spreadsheet.GetPrintParameters());
	state.SetField(ibProtocol::ibForm::ibSpreadsheet::PrintParameters, paper);
}

bool ibSheetView::Fetch(const ibDataNode& request, ibDataNode& response)
{
	const ibSheetDocument* const document = dynamic_cast<const ibSheetDocument*>(GetDocument());
	if (document == nullptr)
		return false;
	// Of which sheet: the client takes the part as the one of that version (ibValueGridBox::Fetch).
	response.SetValue(ibProtocol::ibForm::ibSpreadsheet::Version, document->GetVersion());
	if (!ibFetchSpreadsheet(document->GetSpreadsheet(), request, response))
		return false;
	// …and, with the first rows of one being edited, the pictures a picture of it may be chosen from — the application's
	// it is edited in and the engine's, as a template's are (ibSpreadsheetTemplateView::Fetch). Offered only a template's,
	// a sheet of a file had its picture's Application list empty.
	if (document->GetSpreadsheet().IsEditable() && request.GetValue<std::int32_t>(ibProtocol::ibForm::ibSpreadsheet::Anchor) == 0)
		ibPropertyPicture::SendPictures(response, ibApplicationInstance::GetActiveMetaData());
	return true;
}

bool ibSheetView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibSheetDocument* const document = dynamic_cast<ibSheetDocument*>(GetDocument());
	if (document == nullptr)
		return false;

	switch (event) {
	case ibProtocol::ibEvent::ibKind::Cell: {
		// A CELL BOUND TO A VALUE OPENS IT — the desktop editor's double click (ibGridEditor::OnMouseLeftDown): asked of
		// the sheet, opened by the runtime; on a sheet being edited the click is the edit's. The cell as Fetch wrote it —
		// from 1.
		const ibSpreadsheetObject& spreadsheet = document->GetSpreadsheet();
		const int row = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Row) - 1, col = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Col) - 1;
		if (spreadsheet.IsEditable() || row < 0 || col < 0)
			return true;
		ibString bound;
		spreadsheet.GetCellDetailsParameter(row, col, bound);
		ibVariant held;
		if (!bound.IsEmpty() && spreadsheet.GetParameter(bound, held)) {
			ibValue boundValue = ibValue(held);
			boundValue.ShowValue();
		}
		return true;
	}
	case ibProtocol::ibEvent::ibKind::Change: {
		// THE SHEET AS THE PERSON LEFT IT — whole, or a part of its rows that takes the place of those rows in the sheet
		// as it stands: a client that reads the sheet a part at a time hands back the parts it changed.
		ibSpreadsheetDescription sheet = document->GetSpreadsheet().GetSpreadsheetDesc();
		if (!ibChangeSpreadsheet(args, sheet))
			return false;
		document->SetSpreadsheetDesc(std::move(sheet));
		return true;
	}
	case ibProtocol::ibEvent::ibKind::PageSetup: {
		// SET IN THE PRINT WINDOW — how the person set the sheet on paper (ibGridEditorPrintout::SetPrintParameters),
		// the sheet's from then on: a PDF saved after goes on it, an Excel workbook keeps it.
		const auto setUp = args.FindField(ibProtocol::ibEvent::PrintParameters);
		ibPrintParameters printParams;
		if (!setUp || !ibPrintParametersMemory::ReadNode(*setUp, printParams))
			return false;
		document->SetPrintParameters(printParams);
		return true;
	}
	default:
		return false;
	}
}

// ----------------------------------------------------------------------------
// ibSheetDocument: ibDocument and its sheet married
// ----------------------------------------------------------------------------

// ----------------------------------------------------------------------------
// ibSheetFileDocument: ibDocument and its sheet married
// ----------------------------------------------------------------------------

// ⭐ THE DOCUMENT IS ITS SHEET'S VIEW, as a table is its model's (ibValueModelTableBox::ibTableModelView). A form's code
// fills in place the sheet a box or a tab shows, and nothing hands it over again (#862): whatever the sheet tells changes
// what a client shows of it, so the version moves, and the client reads the sheet again with its next frame. How the sheet
// is shown — its editing, its grid lines, the labels round it — is said in the frame itself.
class ibSheetFileDocument::ibVersionNotifier : public ibSpreadsheetNotifier {
public:

	explicit ibVersionNotifier(ibSheetFileDocument* document) : m_document(document) {}

	virtual void ClearSpreadsheet() override { Changed(); }
	virtual void EnableEditing(bool) override {}
	virtual void EnableGridLines(bool) override {}
	virtual void EnableHeaders(bool) override {}
	virtual void SetLangCode(const ibString&) override { Changed(); }

	virtual void SetRowSize(int, int) override { Changed(); }
	virtual void SetColSize(int, int) override { Changed(); }
	virtual void SetRowFreeze(int) override { Changed(); }
	virtual void SetColFreeze(int) override { Changed(); }

	virtual void SetCellBackgroundColour(int, int, const ibColour&) override { Changed(); }
	virtual void SetCellTextColour(int, int, const ibColour&) override { Changed(); }
	virtual void SetCellTextOrient(int, int, const int) override { Changed(); }
	virtual void SetCellFont(int, int, const ibFont&) override { Changed(); }
	virtual void SetCellAlignment(int, int, const int, const int) override { Changed(); }
	virtual void SetCellBorderLeft(int, int, const ibSpreadsheetBorderDescription&) override { Changed(); }
	virtual void SetCellBorderRight(int, int, const ibSpreadsheetBorderDescription&) override { Changed(); }
	virtual void SetCellBorderTop(int, int, const ibSpreadsheetBorderDescription&) override { Changed(); }
	virtual void SetCellBorderBottom(int, int, const ibSpreadsheetBorderDescription&) override { Changed(); }
	virtual void SetCellSize(int, int, int, int) override { Changed(); }
	virtual void SetCellFitMode(int, int, ibSpreadsheetCellDescription::ibFitMode) override { Changed(); }
	virtual void SetCellReadOnly(int, int, bool) override { Changed(); }

	virtual void AddRowBrake(int) override { Changed(); }
	virtual void AddColBrake(int) override { Changed(); }
	virtual void DeleteRowBrake(int) override { Changed(); }
	virtual void DeleteColBrake(int) override { Changed(); }
	virtual void SetRowBrake(int) override { Changed(); }
	virtual void SetColBrake(int) override { Changed(); }

	virtual void SetCellFillType(int, int, ibSpreadsheetFillType) override { Changed(); }
	virtual void SetCellValue(int, int, const ibString&) override { Changed(); }
	virtual void SetParameter(const ibString&, const ibVariant&) override { Changed(); }

	virtual void PutArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override { Changed(); }
	virtual void JoinArea(const std::shared_ptr<ibSpreadsheetObject>&, unsigned int) override { Changed(); }
	virtual void RowAreaAdded(unsigned int, unsigned int, unsigned int) override { Changed(); }
	virtual void ColAreaAdded(unsigned int, unsigned int, unsigned int) override { Changed(); }
	virtual void DrawingsChanged() override { Changed(); }

private:

	void Changed() { ++m_document->m_version; }

	ibSheetFileDocument* const m_document;
};

ibSheetFileDocument::ibSheetFileDocument(const std::shared_ptr<ibSpreadsheetObject>& spreadSheetDocument) : ibSheetDocument(),
	m_spreadSheetDocument(spreadSheetDocument), m_notifier(spreadSheetDocument->AddNotifier<ibVersionNotifier>(this))
{
	m_childDoc = false;
}

// The sheet may outlive the document — a script holds it — and tells nobody that is gone.
ibSheetFileDocument::~ibSheetFileDocument()
{
	m_spreadSheetDocument->RemoveNotifier(m_notifier);
}

void ibSheetFileDocument::SetSpreadsheetDocument(const std::shared_ptr<ibSpreadsheetObject>& spreadSheetDocument)
{
	m_spreadSheetDocument->RemoveNotifier(m_notifier);
	m_spreadSheetDocument = spreadSheetDocument;
	m_notifier = m_spreadSheetDocument->AddNotifier<ibVersionNotifier>(this);
	++m_version;
}

void ibSheetFileDocument::SetPrintParameters(const ibPrintParameters& printParams)
{
	m_spreadSheetDocument->SetPrintParameters(printParams);
	ibSavePrintSettings(*m_spreadSheetDocument);
}

// The sheet is the document's own, so it saves and loads it itself rather than through Save/LoadObject. Its file is the
// session's temporary one (by its id), read and written in the format the name it came under says.
bool ibSheetFileDocument::DoOpenDocument(const ibString& filename)
{
	return ibSheetFormatReadTempFile(filename, *m_spreadSheetDocument);
}

ibString ibSheetFileDocument::GetSaveFilter() const
{
	return ibSheetFormatSaveFilter();
}

bool ibSheetFileDocument::DoSaveDocument(const ibString& filename)
{
	return ibSheetFormatWriteTempFile(filename, GetSpreadsheet());
}

// ----------------------------------------------------------------------------
// ibSheetGridBoxDocument / View: the document a form's grid box holds, and its view
// ----------------------------------------------------------------------------

ibSheetGridBoxDocument::ibSheetGridBoxDocument() : ibSheetFileDocument()
{
	SetTitle(_("Spreadsheet document"));
}
