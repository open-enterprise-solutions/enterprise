#ifndef __CONTROL_PRINTER_H__
#define __CONTROL_PRINTER_H__

#include <wx/wx.h>
#include <wx/print.h>
#include <wx/dynarray.h>
#include <wx/dc.h>
#include <wx/tokenzr.h>
#include <wx/textfile.h>

#include <functional>   // the one told how the sheet goes on paper, set in the print window (SetPrintHandler)

#include "gridEditor.h"
#include "deskgui/docview/print/printout.h"   // ibPrintout — what the print window asks of it

#define wxGP_SHOW_NONE		0x0000 //never show row or column labels
#define wxGP_SHOW_CL		0x0001 //show column labels on first page/s
#define wxGP_SHOW_RL		0x0002 //show row labels on first page/s
#define wxGP_SHOW_CL_ALWAYS 0x0004 //show column labels	on all pages
#define wxGP_SHOW_RL_ALWAYS 0x0008 //show row labels on all pages
#define wxGP_DEFAULT		0x0010 //default, shows all labels on all the pages.

class FRMCLIENT_API ibGridEditorPrintout : public ibPrintout {
public:

	ibGridEditorPrintout(const wxString& title = wxT("ibGridEditorPrintout"));
	ibGridEditorPrintout(const std::shared_ptr<ibSpreadsheetObject>& doc, int style = wxGP_SHOW_NONE, const wxString& title = wxT("ibGridEditorPrintout"));

	void SetStyle(int style);
	int GetStyle() const;
	void SetUserScale(float scale);

	// Told how the sheet goes on paper when the print window sets it (SetPrintParameters) — whoever made the printout
	// keeps it: a form's box hands it to the server (ibGridEditor::SetPrintHandler).
	void SetPrintHandler(std::function<void(const ibPrintParameters&)> handler) { m_printHandler = std::move(handler); }

	bool HasColValue(int col) const {
		for (int row = 0; row < m_doc->GetNumberRows(); row++) {
			if (m_doc->IsEmptyCell(row, col))
				return true;
		}
		return false;
	}

	bool HasRowValue(int row) const {
		for (int col = 0; col < m_doc->GetNumberCols(); col++) {
			if (m_doc->IsEmptyCell(row, col))
				return true;
		}
		return false;
	}

	virtual bool OnPrintPage(int page);
	virtual bool HasPage(int page);
	virtual void GetPageInfo(int* minPage, int* maxPage, int* selPageFrom, int* selPageTo);
	virtual bool DrawPage(wxDC* dc, int page);

	// HOW THE SHEET GOES ON PAPER: the paper, its turn, the margins and the scale. A printout starts with its
	// document's; set in the print window (its Page Setup), they are the document's from then on, printed or not — and
	// the one who asked hears it (SetPrintHandler).
	virtual ibPrintParameters GetPrintParameters() const override { return m_printParameters; }
	virtual void SetPrintParameters(const ibPrintParameters& printParams) override;

protected:

	virtual void OnPreparePrinting();
	void CalculateScale(wxDC* dc); //calculates the scale so that the printout represents the screen

	// The page as this DC has it: the scale (the screen's, the user's, the fitting's), the margin and the
	// room between the margins. Asked by BOTH the pagination and the drawing, so the two cannot disagree -
	// the preview's DC and the printer's are different sizes, and each is laid out against its own.
	void ArrangePage(wxDC* dc);

	// How wide the content is, in the units the sheet is measured in - the row labels when they are
	// printed, and every column of the sheet, the last one included.
	int ContentWidth() const;
	// …and how tall - the column labels when they are printed, and every row at the height it prints at.
	int ContentHeight() const;

protected:

	// `fitMode` is the CELL's own placement, asked of the document — the printout reads the document,
	// not the grid, so it has to be told here. It is the last parameter and defaults to none because
	// the column and row headers drawn through this are drawn as they are.
	static void DrawTextInRectangle(wxDC& dc, const wxString& strValue, wxRect& rect, const wxFont& font, const wxColour& fontClr, int horizAlign = wxALIGN_LEFT, int vertAlign = wxALIGN_TOP, int textOrientation = wxHORIZONTAL, ibGridFitMode fitMode = ibGridFitMode());

	// WHAT THE CELL SAYS — the one place that turns a stored value into the text on paper.
	wxString CellText(int row, int col) const;

	// WHERE A PAGE MAY BREAK — the row/column asked for, or the start of the merged block it fell
	// inside of. A break has to be a place where nothing is torn in half.
	int RowBreakAt(int row) const;
	int ColBreakAt(int col) const;

	// THE HEIGHT A ROW PRINTS AT — the one the screen shows it at (ibSpreadsheetRowHeight): its own, or its
	// automatic height. Worked out once per printing (OnPreparePrinting), for the pagination and the drawing.
	int RowSize(int row) const;

	// A margin's millimetres in the sheet's units.
	static int SheetPixels(int millimetres);

private:

	std::shared_ptr<ibSpreadsheetObject> m_doc;

	std::vector<int> m_rowHeights;

	int m_style;

	int m_minPage;
	int m_maxPage;
	int m_selPageFrom;
	int m_selPageTo;
	int m_maxWidth;
	int m_maxHeight;
	wxArrayInt m_rowsPerPage;
	wxArrayInt m_colsPerPage;
	float m_screenScale;
	float m_userScale;
	float m_overallScale;

	// How it goes on paper — its document's at first; the margins ArrangePage scales to the printer, never by the
	// description's scale, which is m_printScale once the page is arranged.
	ibPrintParameters m_printParameters;
	float m_printScale = 1.0f;
	std::function<void(const ibPrintParameters&)> m_printHandler;

	//styles
	bool m_showCl;
	bool m_showRl;
	bool m_showClAlways;
	bool m_showRlAlways;
};

#endif // _CONTROL_PRINTER_H_
