/////////////////////////////////////////////////////////////////////////////
// Name:        deskgui/docview/print/printout.cpp
// Purpose:     a printout of ours - wx's, on paper as its print parameters say
/////////////////////////////////////////////////////////////////////////////

#include "printout.h"

#include "core/print/printParameters.h"   // ibPrintParameters - the paper it goes on
#include "deskgui/docview/docView.h"   // docManager - the program's page

#include <wx/paper.h>     // wxThePrintPaperDatabase - a paper by its size

namespace {

// The paper and its turn as wx's print data has them - its database's paper of that size (it matches within a
// millimetre: Letter is 215.9 mm, the description's 216), or a paper of its own, the label's, the till roll's.
void SetPaper(wxPrintData& printData, const ibPrintParameters& printParams)
{
	const wxPaperSize paperId = wxThePrintPaperDatabase != nullptr
		? wxThePrintPaperDatabase->GetSize(wxSize(printParams.m_pageWidth * 10, printParams.m_pageHeight * 10)) : wxPAPER_NONE;
	printData.SetPaperId(paperId);
	printData.SetPaperSize(wxSize(printParams.m_pageWidth, printParams.m_pageHeight));
	printData.SetOrientation(printParams.m_orientation == ibPageOrientation_Landscape ? wxLANDSCAPE : wxPORTRAIT);
}

} // namespace

ibPrintout::ibPrintout(const wxString& title)
	: wxPrintout(title)
{
}

// THE PROGRAM'S PAGE - the page setup the document manager keeps - as print parameters have it, and back: the paper
// in millimetres, upright, its turn, the margins; no scale.
ibPrintParameters ibPrintout::GetPrintParameters() const
{
	ibPrintParameters printParams;
	if (docManager == nullptr)
		return printParams;

	const wxPageSetupDialogData& pageSetup = docManager->GetPageSetupDialogData();
	const wxSize paper = pageSetup.GetPaperSize();
	if (paper.x > 0 && paper.y > 0) {
		printParams.m_pageWidth = paper.x;
		printParams.m_pageHeight = paper.y;
	}
	printParams.m_orientation = pageSetup.GetPrintData().GetOrientation() == wxLANDSCAPE
		? ibPageOrientation_Landscape : ibPageOrientation_Portrait;
	printParams.m_marginLeft = pageSetup.GetMarginTopLeft().x;
	printParams.m_marginTop = pageSetup.GetMarginTopLeft().y;
	printParams.m_marginRight = pageSetup.GetMarginBottomRight().x;
	printParams.m_marginBottom = pageSetup.GetMarginBottomRight().y;
	return printParams;
}

void ibPrintout::SetPrintParameters(const ibPrintParameters& printParams)
{
	if (docManager == nullptr)
		return;

	wxPageSetupDialogData& pageSetup = docManager->GetPageSetupDialogData();
	SetPaper(pageSetup.GetPrintData(), printParams);
	pageSetup.SetPaperSize(wxSize(printParams.m_pageWidth, printParams.m_pageHeight));
	pageSetup.SetMarginTopLeft(wxPoint(printParams.m_marginLeft, printParams.m_marginTop));
	pageSetup.SetMarginBottomRight(wxPoint(printParams.m_marginRight, printParams.m_marginBottom));
}

// ⚠ THE PRINTER BY ITS NAME. Windows' print dialog shows a DEVMODE's turn only for a printer the DEVNAMES names, and
// wx names none until the person picks one (msw/printdlg.cpp, TransferFrom): a landscape A3 came up «Книжная» (Max,
// 2026-12-16; the same DEVMODE in a bare PrintDlgEx - no name, portrait; the name, landscape). Asked of the native
// data, the system's default printer comes in with its DEVMODE, and its name back with it.
void ibPrintout::ApplyPrintParameters(wxPrintData& printData) const
{
	if (printData.GetPrinterName().empty()) {
		printData.ConvertToNative();
		printData.ConvertFromNative();
	}
	SetPaper(printData, GetPrintParameters());
}
