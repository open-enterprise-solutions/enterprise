#ifndef __PRINTOUT_H__
#define __PRINTOUT_H__

/////////////////////////////////////////////////////////////////////////////
// Name:        deskgui/docview/print/printout.h
// Purpose:     a printout of ours - wx's, on paper as its print parameters say
/////////////////////////////////////////////////////////////////////////////

#include "deskgui/deskgui.h"

#include <wx/print.h>

// ⭐ A PRINTOUT OF OURS goes on paper as its print parameters say: its paper, its turn, its margins and, a sheet's, its
// scale - what the print window's settings edit (printPreview.h), and every one is asked the same two questions. A
// sheet answers with its document's description (ibGridEditorPrintout); any other with the program's page - the page
// setup the document manager keeps - where a scale does not act.
class DESKGUI_API ibPrintout : public wxPrintout {
public:

	explicit ibPrintout(const wxString& title);

	// Taken when the printout next lays its pages out (OnPreparePrinting) - the window has it done again at once.
	virtual struct ibPrintParameters GetPrintParameters() const;
	virtual void SetPrintParameters(const struct ibPrintParameters& printParams);

	// Its paper and its turn into the print data a printer opens with.
	void ApplyPrintParameters(wxPrintData& printData) const;
};

#endif // !__PRINTOUT_H__
