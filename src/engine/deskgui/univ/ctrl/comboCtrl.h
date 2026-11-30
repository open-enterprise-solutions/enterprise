// OWN deskgui control: the host of a drop-down (wx's wxComboCtrl, common/combocmn + generic/combog) - a field, the
// ibTextCtrl it holds (a read-only one for wxCB_READONLY), with its ▾ shown and what an ibComboPopup drops down set as
// its list. Taken out of ibComboBox (2026-11-10): the combo box is this host with a list (ibVListBoxComboPopup,
// comboBox.cpp). Since 2026-11-30 the frame, the ▾, the list and the strip of the value's picture are the field's
// (ibTextCtrl::ShowDropDownButton, SetPopupControl, SetCustomPaintWidth): a list drops through the one control, and the
// combo had drawn its own arrow beside the field's buttons (Max: "the combo box draws its arrow, and a separate button
// beside it"). The combo keeps what makes it one: its value as the field's, the keys first, a read-only value clicked.

#ifndef _DESKGUI_UNIV_COMBOCTRL_H_
#define _DESKGUI_UNIV_COMBOCTRL_H_

#include "deskgui/deskgui.h"

#include "deskgui/univ/inputHandler.h"
#include "deskgui/univ/ctrl/control.h"

#include <wx/combo.h>   // wxCC_SPECIAL_DCLICK - wx's flag, as wxCB_READONLY

class ibTextCtrl;

// ----------------------------------------------------------------------------
// actions
// ----------------------------------------------------------------------------

// show/hide the popup
#define ibACTION_COMBOBOX_POPUP       wxT("popup")
#define ibACTION_COMBOBOX_DISMISS     wxT("dismiss")

// ----------------------------------------------------------------------------
// ibComboPopup: what a field drops down (wx's wxComboPopup)
// ----------------------------------------------------------------------------

// A popup is its own control - a window made in the field's transient window and destroyed with it, as wx's list and
// calendar popups are; the field shows it, sizes it and asks it to paint the value's strip (ibTextCtrl::SetPopupControl).
class DESKGUI_API ibComboPopup
{
public:
    virtual ~ibComboPopup() = default;

    // the popup's window, made in parent - the field's transient window
    virtual bool Create(wxWindow* parent) = 0;
    virtual wxWindow* GetControl() = 0;

    // the field's value, as it is set (SetValue, ChangeValue) and as the popup opens: a list takes its item for the
    // chosen one, a calendar its day (wx's wxComboCtrlBase::OnSetValue and ShowPopup)
    virtual void SetStringValue(const wxString& value);

    // the popup's size under the field: minWidth is the field's width, prefHeight its wish (wxDefaultCoord: none),
    // maxHeight the room on the screen
    virtual wxSize GetAdjustedSize(int minWidth, int prefHeight, int maxHeight) = 0;

    // the popup is shown, sized: a list is told its items and marks the chosen one (wx's wxComboPopup::OnPopup)
    virtual void OnPopup();

    // the field's strip of SetCustomPaintWidth, left of its text: the value's picture
    virtual void PaintComboControl(wxDC& dc, const wxRect& rect);

    // a double click on the value of a read-only host of wxCC_SPECIAL_DCLICK: a list steps to its next item
    virtual void OnComboDoubleClick();

    // the field it drops from
    ibTextCtrl* GetTextCtrl() const { return m_text; }

protected:
    // the field, set as it takes the popup (ibTextCtrl::SetPopupControl)
    ibTextCtrl* m_text = nullptr;

    friend class ibTextCtrl;
};

// ----------------------------------------------------------------------------
// ibComboCtrl: a field with a list
// ----------------------------------------------------------------------------

class DESKGUI_API ibComboCtrl : public ibControl
{
public:
    // ctors and such
    ibComboCtrl() { Init(); }

    ibComboCtrl(wxWindow *parent,
                wxWindowID id,
                const wxString& value = wxEmptyString,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize,
                long style = 0,
                const wxValidator& validator = wxDefaultValidator,
                const wxString& name = wxASCII_STR(wxComboBoxNameStr))
    {
        Init();

        (void)Create(parent, id, value, pos, size, style, validator, name);
    }

    bool Create(wxWindow *parent,
                wxWindowID id,
                const wxString& value = wxEmptyString,
                const wxPoint& pos = wxDefaultPosition,
                const wxSize& size = wxDefaultSize,
                long style = 0,
                const wxValidator& validator = wxDefaultValidator,
                const wxString& name = wxASCII_STR(wxComboBoxNameStr));

    virtual ~ibComboCtrl();

    // actions
    virtual bool PerformAction(const ibControlAction& action,
                               long numArg = -1l,
                               const wxString& strArg = wxEmptyString) override;

    virtual ibInputHandler *DoGetStdInputHandler(ibInputHandler *handlerDef) override
    {
        return GetStdInputHandler(handlerDef);
    }

    // a field, as the text box it is made of: it lives on the content colour. Its read-only value is a box that takes
    // the surface under it (ibTextCtrl::HasContentBackground) - this; a choice stood grey inside beside a white field
    // once that box stopped being content by itself (2026-11-12, Max). On GTK3/Cocoa the same - the combo is the
    // engine's there too
    virtual bool HasContentBackground() const override { return true; }

    // value access (the full wxTextEntry surface lives on the field; the host only needs the value semantics)
    wxString GetValue() const;
    void SetValue(const wxString& value);
    void ChangeValue(const wxString& value);
    void SetInsertionPointEnd();

    bool IsEditable() const { return !HasFlag(wxCB_READONLY); }

    // the field - its frame, its ▾ and its list (ShowPopup, HidePopup, SetPopupControl)
    ibTextCtrl* GetTextCtrl() const { return m_text; }

    static ibInputHandler *GetStdInputHandler(ibInputHandler *handlerDef);

protected:
    // geometry
    virtual wxSize DoGetBestClientSize() const override;

    // event handlers
    void OnSetFocus(wxFocusEvent& event);
    void OnSize(wxSizeEvent& event);

    // common part of all ctors
    void Init();

private:
    // the field (read-only one for wxCB_READONLY) — the combo IS a field + a list
    ibTextCtrl *m_text;

    wxDECLARE_EVENT_TABLE();
    wxDECLARE_DYNAMIC_CLASS(ibComboCtrl);
};

#endif // _DESKGUI_UNIV_COMBOCTRL_H_
