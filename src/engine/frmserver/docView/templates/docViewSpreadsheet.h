#ifndef __GRID_H__
#define __GRID_H__

#include "frmserver/docView/docView.h"
#include "core/spreadsheet/spreadsheetObject.h"   // ibSpreadsheetObject — the sheet the document holds
#include "backend/sheetFormat/sheetFormat.h"      // which formats this document can be saved as

// ----------------------------------------------------------------------------
// Edit form classes
// ----------------------------------------------------------------------------

// The view of a spreadsheet document — its sheet drawn as a gridbox draws its own: a gridbox's node, the sheet read by a
// client the same way (ibFetchSpreadsheet).
class FRMSERVER_API ibSheetView : public ibMetaView
{
public:
	ibSheetView() : ibMetaView() {}

	virtual void OnDraw(ibDataNode& frame) override;
	virtual ibProtocol::ibView::ibKind GetViewKind() const override { return ibProtocol::ibView::ibKind::Spreadsheet; }
	virtual bool Fetch(const ibDataNode& request, ibDataNode& response) override;
	// The sheet the person edited on the client, handed over (Change {Sheet}) — the document's sheet from then on; a cell
	// clicked (Cell {Row, Col}) — the value it is bound to, opened.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;
};

// ----------------------------------------------------------------------------
// ibSheetDocument: ibDocument and its sheet married
// ----------------------------------------------------------------------------

#include "backend/metaCollection/metaTemplateObject.h"

class FRMSERVER_API ibSheetDocument : public ibMetaDocument {
public:

	virtual ibPictureDescription GetIcon() const {
		return ibPictureDescription(g_metaSharedTemplateCLSID);
	}

	ibSheetDocument() : ibMetaDocument() {}

	// The sheet the document holds…
	virtual const ibSpreadsheetObject& GetSpreadsheet() const = 0;
	// …which of its states a client reads (Version): it moves with every change the sheet tells and with another sheet
	// put in its place, so the client reads the sheet again; the person's own edit leaves it — their client holds that
	// sheet already.
	virtual std::int32_t GetVersion() const = 0;
	// …changed: the sheet the person left, the document's from then on — modified.
	virtual void SetSpreadsheetDesc(ibSpreadsheetDescription&& spreadsheetDesc) = 0;
	// …set in the print window's Page Setup: how the person set it on paper, the sheet's from then on — a PDF saved
	// after goes on it — and kept under its print parameters' key; the paper changes nothing in the sheet, nothing is
	// modified.
	virtual void SetPrintParameters(const ibPrintParameters& printParams) = 0;

private:
	ibSheetDocument(const ibSheetDocument&) = delete;
	ibSheetDocument& operator=(const ibSheetDocument&) = delete;
};

// ----------------------------------------------------------------------------
// A very simple spreadsheet document class
// ----------------------------------------------------------------------------

class FRMSERVER_API ibSheetFileDocument : public ibSheetDocument {
public:

	ibSheetFileDocument(const std::shared_ptr<ibSpreadsheetObject>& spreadSheetDocument = std::make_shared<ibSpreadsheetObject>());
	virtual ~ibSheetFileDocument();

	virtual bool OnNewDocument() override {

		// notice that there is no need to either reset nor even check the
		// modified flag here as the document itself is a new object (this is only
		// called from CreateDocument()) and so it shouldn't be saved anyhow even
		// if it is modified -- this could happen if the user code creates
		// documents pre-filled with some user-entered (and which hence must not be
		// lost) information

		SetDocumentSaved(false);

		const ibString name = GetDocumentManager()->MakeNewDocumentName();

		SetTitle(name);
		SetFilename(name, true);
		Modify(true);

		return true;
	}

	virtual const ibSpreadsheetObject& GetSpreadsheet() const override { return *m_spreadSheetDocument; }
	virtual std::int32_t GetVersion() const override { return m_version; }
	virtual void SetSpreadsheetDesc(ibSpreadsheetDescription&& spreadsheetDesc) override {
		m_spreadSheetDocument->GetSpreadsheetDesc() = std::move(spreadsheetDesc);
		Modify(true);
	}
	virtual void SetPrintParameters(const ibPrintParameters& printParams) override;

	// Every table format it writes — ours, a workbook, a Word document (core/spreadsheet/sheetFormat.h).
	virtual ibString GetSaveFilter() const override;

	// THE ONE DOOR A SHEET IS SHOWN THROUGH — another in the place of the one held (a form's box given a model, a compose
	// delivered): heard from then on instead of the one before, and the version moves.
	void SetSpreadsheetDocument(const std::shared_ptr<ibSpreadsheetObject>& spreadSheetDocument);
	const std::shared_ptr<ibSpreadsheetObject>& GetSpreadsheetDocument() const { return m_spreadSheetDocument; }

protected:

	virtual bool DoSaveDocument(const ibString& filename) override;
	virtual bool DoOpenDocument(const ibString& filename) override;

	std::shared_ptr<ibSpreadsheetObject> m_spreadSheetDocument;

private:

	// THE DOCUMENT IS ITS SHEET'S VIEW — what the sheet tells moves the version (docViewSpreadsheet.cpp).
	class ibVersionNotifier;

	ibSheetFileDocument(const ibSheetFileDocument&) = delete;
	ibSheetFileDocument& operator=(const ibSheetFileDocument&) = delete;

	std::shared_ptr<ibSpreadsheetNotifier> m_notifier;
	std::int32_t m_version = 0;
};

// ----------------------------------------------------------------------------
// The document and view a form's grid box holds (docview-fork.md, "the form is a facade")
// ----------------------------------------------------------------------------

// A spreadsheet file document — it holds the sheet the box shows and saves it as every format the registry
// writes — in no manager's list and no tab of its own.
class FRMSERVER_API ibSheetGridBoxDocument : public ibSheetFileDocument {
public:

	ibSheetGridBoxDocument();

	// The box holds this document, not its views — none of them going takes it along.
	virtual void OnChangedViewList() override {}

private:

	ibSheetGridBoxDocument(const ibSheetGridBoxDocument&) = delete;
	ibSheetGridBoxDocument& operator=(const ibSheetGridBoxDocument&) = delete;
};

// Its view, for as long as the box lives. Its frame is the box's, not one of its own, so there is no title to mark.
class FRMSERVER_API ibSheetGridBoxView : public ibSheetView {
public:

	ibSheetGridBoxView() : ibSheetView() {}

	virtual void OnChangeFilename() override {}
};

#endif
