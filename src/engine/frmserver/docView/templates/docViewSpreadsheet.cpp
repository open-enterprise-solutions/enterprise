#include "docViewSpreadsheet.h"

#include "backend/appData.h"                   // ibApplicationInstance::GetActiveMetaData — the application a sheet is edited in
#include "backend/propertyManager/property/propertyPicture.h"   // ibPropertyPicture::SendPictures — what a picture may be chosen from
#include "backend/metadataApplication.h"       // ibMetaDataApplicationBase — the application, as the ibMetaData it is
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

	// THE TAB'S VIEW IS A GRIDBOX'S NODE — a client draws it with the one it draws a form's sheet with. The document's
	// sheet is its own and is not replaced: no Version, read once. Its grid lines and the labels round it as the document
	// says — shown, unless it was composed to be read as a page and says neither (a report in a form has none either way).
	const ibSpreadsheetObject& spreadsheet = document->GetSpreadsheet();
	frame.SetClsid(g_controlGridBoxCLSID);
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::GridLines, spreadsheet.GridLinesEnabled());
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::Headers, spreadsheet.HeadersEnabled());
	// …and whether it takes edits now and is printed fitted, as a form's sheet says it (ibValueGridBox::OnUpdate).
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::ReadOnly, !spreadsheet.IsEditable());
	state.SetValue(ibProtocol::ibForm::ibSpreadsheet::AutoScale, spreadsheet.AutoScaleEnabled());
}

bool ibSheetView::Fetch(const ibDataNode& request, ibDataNode& response)
{
	const ibSheetDocument* const document = dynamic_cast<const ibSheetDocument*>(GetDocument());
	if (document == nullptr || !ibFetchSpreadsheet(document->GetSpreadsheet(), request, response))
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

// The sheet is the document's own, so it saves and loads it itself rather than through Save/LoadObject. Its file is the
// session's temporary one (by its id), read and written in the format the name it came under says.
bool ibSheetFileDocument::DoOpenDocument(const ibString& filename)
{
	return ibSheetFormatReadTempFile(filename, m_spreadSheetDocument->GetSpreadsheetDesc());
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
