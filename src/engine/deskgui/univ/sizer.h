#ifndef _DESKGUI_UNIV_SIZER_H_
#define _DESKGUI_UNIV_SIZER_H_

#include "deskgui/deskgui.h"

#include <wx/event.h>
#include <wx/sizer.h>
#include <wx/weakref.h>   // the bars a row or a column made: its window may go before it

#include <vector>

#include "deskgui/univ/window.h"

// An item's flag beside wx's own (wxSizerItem::SetFlag): the person sets the room it takes along a form's row or column,
// against the next item that has it - a bar stands between the two (ibSash)
constexpr int ibRESIZABLE = 0x10000;

// ----------------------------------------------------------------------------
// ibSash: the bar between two resizable items of a form's row or column (ibBoxSizer makes it, and places it as it lays
// them out). Moved, it gives the two their shares anew - their proportions, their sum kept, so what else is in the row
// stays as it is - neither under its least, laid out as it goes; let go of, it says so (ibEVT_SASH_DRAGGED, to the
// windows it is on): the shares of the sizer's resizable items are the person's now
// ----------------------------------------------------------------------------

class DESKGUI_API ibSash : public ibWindow
{
public:
    // orient - the bar's: wxVERTICAL between two that stand side by side
    ibSash(wxWindow* parent, wxSizer& sizer, wxOrientation orient);
    virtual ~ibSash();

    // the two it stands between
    void SetItems(wxSizerItem* item1, wxSizerItem* item2);

    // the mouse's alone: TAB goes past it
    virtual bool AcceptsFocus() const override { return false; }
    // the ground it stands on is its parent's
    virtual bool HasTransparentBackground() override { return true; }

protected:
    void OnPaint(wxPaintEvent& event);
    void OnLeftDown(wxMouseEvent& event);
    void OnMotion(wxMouseEvent& event);
    void OnLeftUp(wxMouseEvent& event);
    void OnMouseCaptureLost(wxMouseCaptureLostEvent& event);

private:
    // the way it is moved, of a point or a size
    int GetAlong(const wxPoint& point) const { return m_orient == wxVERTICAL ? point.x : point.y; }
    int GetAlong(const wxSize& size) const { return m_orient == wxVERTICAL ? size.x : size.y; }

    // the shares made the room each has: one that stands at its least has more than its share, the others less, and a bar
    // moved among them would move what is not beside it
    void SettleShares();
    void MoveBy(int distance);
    void EndDrag();

    wxSizer& m_sizer;
    const wxOrientation m_orient;
    wxSizerItem* m_item1 = nullptr;
    wxSizerItem* m_item2 = nullptr;
    int m_grabbed = 0;       // where on it the mouse took it
    bool m_moved = false;    // …and whether it has gone anywhere since

    wxDECLARE_EVENT_TABLE();
    wxDECLARE_NO_COPY_CLASS(ibSash);
};

// …let go of: the sizer whose resizable items have their proportions anew
class DESKGUI_API ibSashEvent : public wxNotifyEvent
{
public:
    explicit ibSashEvent(wxEventType type = wxEVT_NULL, int winid = 0, wxSizer* sizer = nullptr)
        : wxNotifyEvent(type, winid), m_sizer(sizer)
    {
    }

    wxSizer* GetSizer() const { return m_sizer; }

    virtual wxEvent* Clone() const override { return new ibSashEvent(*this); }

private:
    wxSizer* m_sizer;
};

wxDECLARE_EXPORTED_EVENT(DESKGUI_API, ibEVT_SASH_DRAGGED, ibSashEvent);

// ----------------------------------------------------------------------------
// ibBoxSizer: a form's row or column (frmclient: the form's content, a page, a layout - ibStaticBoxSizer<ibBoxSizer>) -
// SEAM vs wx: ITS LEAST IS ITS ITEMS' LEAST ADDED UP. wx's box sizer keeps the proportions in its least too: every item
// that stretches is given the least of the greediest per share (wxBoxSizer::CalcMin, the greatest least-to-proportion
// ratio times the shares), so a table over a notebook was as tall as the notebook and grew as fields went on its page
// (2026-12-04, Max: "now the box above grows"). The room past the least is shared by proportion as wx's shares it
// (RepositionChildren): an item whose share is under its least keeps its least, the rest share what is left. A dialog
// keeps wx's. BETWEEN TWO ITEMS THE PERSON SIZES (ibRESIZABLE) STANDS A BAR (ibSash): in the gap after the first of them,
// in no place of its own - the items are as many as were put in
// ----------------------------------------------------------------------------

class DESKGUI_API ibBoxSizer : public wxBoxSizer
{
public:
    explicit ibBoxSizer(int orient)
        : wxBoxSizer(orient)
    {
    }

    virtual ~ibBoxSizer();

    // the window the bars are made on, its items' own: the one it lays out, until told - a box's (ibStaticBoxSizer)
    void SetSashParent(wxWindow* parent) { m_sashParent = parent; }

    virtual wxSize CalcMin() override;
    virtual void RepositionChildren(const wxSize& minSize) override;

private:
    // the idx-th bar in the gap after item1, before the next one shown; item2 - the one it shares the room with
    void PlaceSash(size_t idx, wxSizerItem& item1, const wxSizerItem& next, wxSizerItem& item2);
    // …and those from the idx-th on, taken away
    void DestroySashes(size_t idx);

    wxWindow* m_sashParent = nullptr;
    std::vector<wxWeakRef<ibSash>> m_sashArray;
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
