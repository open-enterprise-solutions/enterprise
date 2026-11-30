// FORKED from the wxUniversal theme engine (wx -> ib prefixes applied mechanically).
// Revive control by control: fix compile errors, add to the demo form (docs/private/deskgui.md,
// the porting workflow).

///////////////////////////////////////////////////////////////////////////////
// Name:        wx/univ/menuitem.h
// Purpose:     ibMenuItem class for wxUniversal
// Author:      Vadim Zeitlin
// Created:     05.05.01
// Copyright:   (c) 2001 SciTech Software, Inc. (www.scitechsoft.com)
// Licence:     ibWindows licence
///////////////////////////////////////////////////////////////////////////////

#ifndef _DESKGUI_UNIV_MENUITEM_H_
#define _DESKGUI_UNIV_MENUITEM_H_

#include "deskgui/deskgui.h"

#include <wx/accel.h>      // wxAcceleratorEntry - the label's key, held (m_accel)
#include <wx/menu.h>
#include <wx/menuitem.h>

class ibMenu;

// ----------------------------------------------------------------------------
// ibMenuItem implements wxMenuItemBase
// ----------------------------------------------------------------------------

// SEAM vs univ: there wxMenuItem itself was the univ class, so the generic
// wxMenuBase machinery (wxMenuItemList, DoAppend(wxMenuItem*), GetSubMenu())
// trafficked in the same type. Here the native wxMenuItem still exists, so we
// derive from it to stay castable along a single chain; its native behaviour
// is dead weight — every univ-relevant virtual is overridden below and the
// items are only ever shown by the univ popup machinery, never by an HMENU.
class DESKGUI_API ibMenuItem : public wxMenuItem
{
public:
    // ctor & dtor
    ibMenuItem(ibMenu *parentMenu = nullptr,
               int id = wxID_SEPARATOR,
               const wxString& name = wxEmptyString,
               const wxString& help = wxEmptyString,
               wxItemKind kind = wxITEM_NORMAL,
               ibMenu *subMenu = nullptr);
    virtual ~ibMenuItem();

    // override base class virtuals to update the item appearance on screen
    virtual void SetItemLabel(const wxString& text) override;
    virtual void SetCheckable(bool checkable) override;
    // the label's key as UpdateAccelInfo parsed it, or nullptr
    virtual wxAcceleratorEntry *GetAccel() const override;

    virtual void Enable(bool enable = true) override;
    virtual void Check(bool check = true) override;
    // the state is the item's own, as univ's: wxMSW's IsChecked asks the menu's HMENU, which never holds this item -
    // GetMenuState answered -1 for it, every bit set, and every check item stood checked whatever was clicked
    // (2026-11-12, Max: the spreadsheet's "Show cells"). On GTK3 the native one asks a GtkCheckMenuItem the item has
    // not; Cocoa's keeps the base's state as well
    virtual bool IsChecked() const override { return wxMenuItemBase::IsChecked(); }

    // we add some extra functions which are also available under MSW from
    // wxOwnerDrawn class - they will be moved to wxMenuItemBase later
    // hopefully
    void SetBitmaps(const wxBitmapBundle& bmpChecked,
                    const wxBitmapBundle& bmpUnchecked = wxBitmapBundle());
    virtual void SetBitmap(const wxBitmapBundle& bmp) override { SetBitmaps(bmp); }
    wxBitmap GetBitmap(bool checked) const
      { return GetBitmapFromBundle(checked ? m_bitmap : m_bmpUnchecked); }
    virtual wxBitmap GetBitmap() const override
      { return GetBitmap(true); }

    void SetDisabledBitmap( const wxBitmapBundle& bmpDisabled )
      { m_bmpDisabled = bmpDisabled; }
    wxBitmap GetDisabledBitmap() const
      { return GetBitmapFromBundle(m_bmpDisabled); }

    // mark item as belonging to the given radio group
    void SetAsRadioGroupStart();
    void SetRadioGroupStart(int start);
    void SetRadioGroupEnd(int end);
    int GetRadioGroupStart();
    int GetRadioGroupEnd();

    // wxUniv-specific methods for implementation only starting from here

    // get the accel index of our label or -1 if none
    int GetAccelIndex() const { return m_indexAccel; }

    // get the accel string (displayed to the right of the label)
    const wxString& GetAccelString() const { return m_strAccel; }

    // set/get the y coord and the height of this item: note that it must be
    // set first and retrieved later, the item doesn't calculate it itself
    void SetGeometry(wxCoord y, wxCoord height)
    {
        m_posY = y;
        m_height = height;
    }

    wxCoord GetPosition() const
    {
        wxASSERT_MSG( m_posY != wxDefaultCoord, wxT("must call SetHeight first!") );

        return m_posY;
    }

    wxCoord GetHeight() const
    {
        wxASSERT_MSG( m_height != wxDefaultCoord, wxT("must call SetHeight first!") );

        return m_height;
    }

    // the key as a menu shows it right of a label, the platform's way: on the Mac the signs of Control, Option, Shift
    // and Command before the key, as its own menus draw one; elsewhere wx's words, as wxMSW's menu writes the key it
    // parsed (a label's RawCtrl is Ctrl there). The studio's welcome shows its keys so too
    static wxString GetAccelString(const wxAcceleratorEntry& accel);

protected:
    // notify the menu about the change in this item
    inline void NotifyMenu();

    // set the accel index and string from text
    void UpdateAccelInfo();

    // the bitmaps (may be invalid, then they're not used)
    wxBitmapBundle m_bmpUnchecked,
                   m_bmpDisabled;

    // the positions of the first and last items of the radio group this item
    // belongs to or -1: start is the radio group start and is valid for all
    // but first radio group items (m_isRadioGroupStart == false), end is valid
    // only for the first one
    union
    {
        int start;
        int end;
    } m_radioGroup;

    // does this item start a radio group?
    bool m_isRadioGroupStart;

    // the position of the accelerator in our label, -1 if none
    int m_indexAccel;

    // the accel string (i.e. "Ctrl-Q" or "Alt-F1")
    wxString m_strAccel;

    // …and the key it names, not IsOk() if none or one wx does not know
    wxAcceleratorEntry m_accel;

    // the position and height of the displayed item
    wxCoord m_posY,
            m_height;

private:
    wxDECLARE_DYNAMIC_CLASS(ibMenuItem);
};

#endif // _DESKGUI_UNIV_MENUITEM_H_

