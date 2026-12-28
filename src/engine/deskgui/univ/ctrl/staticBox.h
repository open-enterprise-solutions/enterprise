// FORKED from the wxUniversal theme engine (wx -> ib prefixes applied mechanically).
// Revive control by control: fix compile errors, add to the demo form (docs/private/deskgui.md,
// the porting workflow).

//////////////////////////////////////////////////////////////////////////////
// Name:        wx/univ/statbox.h
// Purpose:     ibStaticBox declaration
// Author:      Vadim Zeitlin
// Created:     15.08.00
// Copyright:   (c) 2000 SciTech Software, Inc. (www.scitechsoft.com)
// Licence:     ibWindows licence
///////////////////////////////////////////////////////////////////////////////

#ifndef _DESKGUI_UNIV_STATICBOX_H_
#define _DESKGUI_UNIV_STATICBOX_H_

#include "deskgui/deskgui.h"

#include <wx/containr.h>
#include <wx/sizer.h>

#include <concepts>   // std::derived_from - a box sizer's own constructor (ibStaticBoxSizer)
#include <utility>    // std::forward - what S is made with

#include "deskgui/univ/ctrl/control.h"
#include "deskgui/univ/sizer.h"   // ibBoxSizer — a form's row or column, a box made over it (ibStaticBoxSizer)

// SEAM vs univ: HOW A BOX STANDS OUT from what is round it (ibStaticBox::SetAccent) - and the room it keeps for it round
// what it holds (GetBordersForSizer): None, not at all - its label, if it has one, plain above what it holds; Weak, its
// label over a line; Strong, a frame with its label on it (the canon's box, and a dialog's); Fill, its label on a ground
// of its own, the content's (HasContentBackground). One box for every way a group is set apart - a form's layout is one
// whatever its accent (frmclient's ibValueLayout).
enum class ibStaticBoxAccent
{
    None,
    Weak,
    Strong,
    Fill
};

// SEAM vs univ: wxStaticBoxBase rides the native wxControl chain — derive
// from ibControl directly (NB: not the native wxStaticBox, so wxStaticBoxSizer
// can't host this box; ibStaticBoxSizer below does, and what it asks of the box
// is wxStaticBoxBase's, brought here). A NAVIGATION CONTAINER, as a panel is: TAB
// goes into what it holds - a box is a child of the panel it stands on, and wx's
// navigation passes over a child that takes no focus (containr.cpp), so a form's
// fields in a box were out of TAB's reach
class DESKGUI_API ibStaticBox : public wxNavigationEnabled<ibControl>
{
public:
    ibStaticBox() = default;

    ibStaticBox(wxWindow *parent,
                const wxString& label,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize)
    {
        Create(parent, wxID_ANY, label, pos, size);
    }

    ibStaticBox(wxWindow *parent, wxWindowID id,
                const wxString& label,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize,
                long style = 0,
                const wxString& name = wxASCII_STR(wxStaticBoxNameStr))
    {
        Create(parent, id, label, pos, size, style, name);
    }

    bool Create(wxWindow *parent,
                wxWindowID id,
                const wxString& label,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize,
                long style = 0,
                const wxString& name = wxASCII_STR(wxStaticBoxNameStr));

    // the origin of the static box is inside the border and under the label:
    // take account of this
    virtual wxPoint GetBoxAreaOrigin() const;

    // returning true from here ensures that we act as a container window for
    // our children
    virtual bool IsStaticBox() const override { return true; }

    // SEAM vs univ: a Fill's ground is the content's, the theme's in the look in
    // force - and what stands in it takes it as the surface under it
    virtual bool HasContentBackground() const override { return m_accent == ibStaticBoxAccent::Fill; }

    // wxStaticBoxBase's: the borders a sizer leaves inside the box - above its
    // contents and on their other sides; SEAM vs univ: as its accent draws
    virtual void GetBordersForSizer(int *borderTop, int *borderOther) const;

    // SEAM vs univ: how it stands out (ibStaticBoxAccent) - a frame until told
    void SetAccent(ibStaticBoxAccent accent);
    ibStaticBoxAccent GetAccent() const { return m_accent; }

    // SEAM vs univ: a box the person may COLLAPSE to its label - a chevron before
    // the label, and a press on the label's line says what the person wants of it
    // (wxEVT_COLLAPSIBLEPANE_CHANGED, wxCollapsiblePane's words). Whoever made the
    // box folds it - Collapse - with what it holds: it does not fold by itself
    void SetCollapsible(bool collapsible = true);
    bool IsCollapsible() const { return m_collapsible; }
    void Collapse(bool collapse = true);
    bool IsCollapsed() const { return m_collapsible && m_collapsed; }

    // wxStaticBoxBase's: destroy the box but not its children, which are
    // reparented to its parent - this is used by ibStaticBoxSizer, which owns
    // the box but not the windows it lays out
    void WXDestroyWithoutChildren();

protected:
    // SEAM vs univ: the label's size, as wxStaticBox (msw/statbox.cpp) answers
    // - wxWindowBase's best size is the extent of the box's children, which
    // grows with every layout that widens them
    virtual wxSize DoGetBestSize() const override;

    // get the size of the border
    wxRect GetBorderGeometry() const;

    // draw the control
    void OnPaint(wxPaintEvent& event);
    void OnLeftDown(wxMouseEvent& event);

private:
    // SEAM vs univ: where a Weak box's line runs - under its label
    // the label's height, or the chevron's line where there is none
    int GetHeadHeight() const;
    int GetLineY() const;

    // SEAM vs univ: the accent drawn now - no frame round a box collapsed to its
    // label, there is nothing in it to hold apart
    ibStaticBoxAccent GetDrawnAccent() const;

    // SEAM vs univ: the room the chevron takes before the label, none for a box
    // that does not collapse
    int GetExpanderRoom() const;

    ibStaticBoxAccent m_accent = ibStaticBoxAccent::Strong;
    bool m_collapsible = false;
    bool m_collapsed = false;

    wxDECLARE_DYNAMIC_CLASS(ibStaticBox);
    wxDECLARE_EVENT_TABLE();
};

// ----------------------------------------------------------------------------
// ibStaticBoxSizer: wxStaticBoxSizer (wx/sizer.h, src/common/sizer.cpp) of the
// library's static box - SEAM vs wx: THE SIZER IT IS, ANY (S): wx's is a box
// sizer alone; a row that wraps and a grid are set apart by a box as a row and a
// column are (frmclient's ibValueLayout). S is wxBoxSizer (a dialog's),
// ibBoxSizer (a form's row or column), ibWrapSizer or wxGridSizer
// ----------------------------------------------------------------------------

template <class S>
class ibStaticBoxSizer : public S
{
public:
    // the box, and what S is made with: a box's orientation, a grid's rows and
    // columns
    template <class... Args>
    ibStaticBoxSizer(ibStaticBox *box, Args&&... args)
        : S(std::forward<Args>(args)...),
          m_staticBox(box)
    {
        wxASSERT_MSG( box, wxT("ibStaticBoxSizer needs a static box") );

        // do this so that our Detach() is called if the static box is destroyed
        // before we are
        m_staticBox->SetContainingSizer(this);

        // what it holds stands on the box, a bar between two of them too
        if constexpr ( std::derived_from<S, ibBoxSizer> )
            this->SetSashParent(box);
    }

    ibStaticBoxSizer(int orient, wxWindow *win, const wxString& label = wxEmptyString)
        requires std::derived_from<S, wxBoxSizer>
        : ibStaticBoxSizer(new ibStaticBox(win, wxID_ANY, label), orient)
    {
    }

    virtual ~ibStaticBoxSizer();

    virtual wxSize CalcMin() override;
    virtual void RepositionChildren(const wxSize& minSize) override;

    // SEAM vs wx: what it holds is told the room inside its borders, as it is
    // laid out in it - a row that wraps breaks its lines at that width
    virtual wxSize CalcMinSizeFromKnownDirection(int direction, int size, int availableOtherDir) override;

    ibStaticBox *GetStaticBox() const
        { return m_staticBox; }

    // override to hide/show the static box as well
    virtual void ShowItems (bool show) override;
    virtual bool AreAnyItemsShown() const override;

    virtual bool Detach( wxWindowBase *window ) override;
    virtual bool Detach( wxSizer *sizer ) override { return S::Detach(sizer); }
    virtual bool Detach( int index ) override { return S::Detach(index); }

protected:
    ibStaticBox   *m_staticBox;

    virtual wxSizerItem* DoInsert(size_t index, wxSizerItem *item) override;

private:
    // Return true if we have any by recursively examining all children of this
    // sizer.
    bool CheckForNonBoxChildren(wxSizer* sizer) const;

    // Return true if this particular window is not a child of the static box.
    bool CheckIfNonBoxChild(wxWindow* win) const;

    // Set to true if there are any items _not_ using the associated static box
    // as parent in this sizer (either directly in it or in its child sizers).
    bool m_hasNonBoxChildren = false;

    wxDECLARE_NO_COPY_CLASS(ibStaticBoxSizer);
};

// MADE ONCE, IN DESKGUI (staticBox.cpp), for the sizers a box is made over, as the frame's and the dialog's are (topLevel.h
// says why)
#ifdef DESKGUI_EXPORTS
#ifdef _MSC_VER
    #pragma warning(push)
    #pragma warning(disable: 4661)
#endif // _MSC_VER
extern template class ibStaticBoxSizer<wxBoxSizer>;
extern template class ibStaticBoxSizer<ibBoxSizer>;
extern template class ibStaticBoxSizer<ibWrapSizer>;
extern template class ibStaticBoxSizer<wxGridSizer>;
#ifdef _MSC_VER
    #pragma warning(pop)
#endif // _MSC_VER
#else
extern template class DESKGUI_API ibStaticBoxSizer<wxBoxSizer>;
extern template class DESKGUI_API ibStaticBoxSizer<ibBoxSizer>;
extern template class DESKGUI_API ibStaticBoxSizer<ibWrapSizer>;
extern template class DESKGUI_API ibStaticBoxSizer<wxGridSizer>;
#endif // DESKGUI_EXPORTS

#endif // _DESKGUI_UNIV_STATICBOX_H_
