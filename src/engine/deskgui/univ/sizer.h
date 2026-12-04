#ifndef _DESKGUI_UNIV_SIZER_H_
#define _DESKGUI_UNIV_SIZER_H_

#include "deskgui/deskgui.h"

#include <wx/sizer.h>

// ----------------------------------------------------------------------------
// ibBoxSizer: a form's row or column (frmclient: the form's content, a page, a layout - ibStaticBoxSizer<ibBoxSizer>) -
// SEAM vs wx: ITS LEAST IS ITS ITEMS' LEAST ADDED UP. wx's box sizer keeps the proportions in its least too: every item
// that stretches is given the least of the greediest per share (wxBoxSizer::CalcMin, the greatest least-to-proportion
// ratio times the shares), so a table over a notebook was as tall as the notebook and grew as fields went on its page
// (2026-12-04, Max: "now the box above grows"). The room past the least is shared by proportion as wx's shares it
// (RepositionChildren): an item whose share is under its least keeps its least, the rest share what is left. A dialog
// keeps wx's
// ----------------------------------------------------------------------------

class DESKGUI_API ibBoxSizer : public wxBoxSizer
{
public:
    explicit ibBoxSizer(int orient)
        : wxBoxSizer(orient)
    {
    }

    virtual wxSize CalcMin() override;
};

// ----------------------------------------------------------------------------
// ibBestSizeOf: the size a sizer lays out at, what it holds at its best - SEAM vs wx: A SIZER KNOWS ITS LEAST ALONE
// (CalcMin), and a window holding one answers its best with it (wxWindowBase::DoGetBestSize): a table's least is its
// frame, its best the frame and a few rows (ibDataViewCtrl::GetMinSize), so a form's card at its sizer's least showed
// the tables without rows. The sizer is asked its least while its windows are asked their best (ibBestSizeAsked) - it
// counts itself as it always does, whatever sizer it is
// ----------------------------------------------------------------------------

DESKGUI_API wxSize ibBestSizeOf(wxSizer& sizer);
// …asked within it: a window whose least and best are two (ibDataViewCtrl::GetMinSize) answers its least with its best
DESKGUI_API bool ibBestSizeAsked();

#endif // _DESKGUI_UNIV_SIZER_H_
