#ifndef __PRINT_PREVIEW_H__
#define __PRINT_PREVIEW_H__

/////////////////////////////////////////////////////////////////////////////
// Name:        deskgui/docview/print/printPreview.h
// Purpose:     the print window - wx's preview (src/common/prntbase.cpp) forked onto the theme's windows: the pages,
//              Print, and Page Setup - the parameters of the printing in a dialog of their own.
/////////////////////////////////////////////////////////////////////////////

#include "deskgui/deskgui.h"
#include "deskgui/univ/frame.h"

#include "deskgui/docview/print/printout.h"   // ibPrintout - what the window prints, and asks its paper of

#include <wx/print.h>

#include <memory>

class ibPrintPreview;
class ibPrintPreviewCanvas;
class ibPrintPreviewControlBar;

// THE PRINT WINDOW - wx's preview (wxPreviewFrame) as a frame of the theme: its title bar and status bar, a bar above a
// canvas of its own - Print, which opens the printer's own dialog for the printer, the copies and the pages (wx lists no
// printers on every port), Page Setup, the dialog of this printing's paper, its turn, the margins and a sheet's scale,
// the pages and the zoom, and Close (2026-11-25, Max: it stood on the screen as the system's window, not in our shell;
// 2026-12-16: the parameters behind a button of the bar, not beside the pages). wx's preview it is made over stays what
// is the port's - it measures the page for the printer (DetermineScaling, asked again when the paper changes) and holds
// the two printouts; the window shows them through its ibPrintPreview: which page, at what zoom, rendered into what
// bitmap, and the pages laid out again as the parameters change.
class DESKGUI_API ibPrintPreviewFrame : public ibFrame {
public:

	// over wx's preview, which it owns from then on, of the two printouts the preview holds - made together by
	// ibFrontendDocManager::CreatePreviewFrame, the one place a print window is made
	ibPrintPreviewFrame(wxPrintPreviewBase* preview, ibPrintout* printout, ibPrintout* forPrinting, wxWindow* parent,
		const wxString& title);
	virtual ~ibPrintPreviewFrame();

	// wx's (wxPreviewFrame::Initialize): the status bar, the bar above the canvas, the window sized to them, and every
	// other window of the program disabled while it is open
	void Initialize();

	ibPrintPreviewControlBar* GetControlBar() const { return m_controlBar; }

private:

	// Esc closes it, as wx's
	void OnChar(wxKeyEvent& event);

	std::unique_ptr<ibPrintPreview> m_printPreview;
	ibPrintPreviewCanvas* m_previewCanvas = nullptr;
	ibPrintPreviewControlBar* m_controlBar = nullptr;
};

#endif // !__PRINT_PREVIEW_H__
