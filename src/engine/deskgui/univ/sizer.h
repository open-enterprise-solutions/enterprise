#ifndef _DESKGUI_UNIV_SIZER_H_
#define _DESKGUI_UNIV_SIZER_H_

#include "deskgui/deskgui.h"

#include <wx/sizer.h>

#include <vector>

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
// ibWrapSizer: a row (or a column) broken into lines where the next item does not fit - SEAM vs wx: ITS GAPS STAND
// BETWEEN, as a grid's do (wxGridSizer::SetHGap, SetVGap): between two items of a line and between two lines, none at an
// edge. wx's has no gaps: a border round each item stood for them and kept half of one at the edge too, since where a line
// begins is known only as it is laid out - a row that wraps never stood level with the rows round it. Broken as wx's is
// (wxWrapSizer), a line laid out as a form's row (ibBoxSizer)
// ----------------------------------------------------------------------------

class DESKGUI_API ibWrapSizer : public wxBoxSizer
{
public:
    explicit ibWrapSizer(int orient)
        : wxBoxSizer(orient)
    {
    }

    void SetHGap(int gap) { m_hgap = gap; }
    void SetVGap(int gap) { m_vgap = gap; }
    int GetHGap() const { return m_hgap; }
    int GetVGap() const { return m_vgap; }

    // broken at the room it was told last; before it is told any, one item to a line - it can go that narrow
    virtual wxSize CalcMin() override;
    virtual wxSize CalcMinSizeFromKnownDirection(int direction, int size, int availableOtherDir) override;
    virtual void RepositionChildren(const wxSize& minSize) override;

private:
    using ibLine = std::vector<wxSizerItem*>;

    int GetMajorGap() const { return m_orient == wxHORIZONTAL ? m_hgap : m_vgap; }
    int GetMinorGap() const { return m_orient == wxHORIZONTAL ? m_vgap : m_hgap; }

    // the shown items, line by line, in a room so long; what a line takes, and what all of them do
    std::vector<ibLine> BreakLines(int room) const;
    wxSize CalcLine(const ibLine& line) const;
    wxSize CalcLines(const std::vector<ibLine>& lines) const;
    // …and the shortest room whose lines are no higher than that
    std::vector<ibLine> FitLines(int minor) const;

    int m_hgap = 0;
    int m_vgap = 0;
    int m_direction = 0;   // which way the room it was told last runs; 0 - told none
    int m_room = 0;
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
