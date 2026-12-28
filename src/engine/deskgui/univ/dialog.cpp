// FORKED from wxWidgets: wxDialogBase's text sizer and buttons (src/common/dlgcmn.cpp) and wxStdDialogButtonSizer
// (src/common/sizer.cpp), of the library's static text and button (wx -> ib prefixes applied).

/////////////////////////////////////////////////////////////////////////////
// Name:        src/common/dlgcmn.cpp, src/common/sizer.cpp
// Purpose:     common (to all ports) wxDialog functions, wxStdDialogButtonSizer
// Author:      Vadim Zeitlin, Robert Roebling
// Created:     28.06.99
// Copyright:   (c) Vadim Zeitlin
// Licence:     wxWindows licence
/////////////////////////////////////////////////////////////////////////////

// For compilers that support precompilation, includes "wx.h".
#include <wx/wxprec.h>

#include "deskgui/univ/dialog.h"

#include <algorithm>
#include <vector>

#include <wx/app.h>   // wxApp::GetMainTopWindow
#include <wx/settings.h>

#include "deskgui/univ/textSizerWrapper.h"
#include "deskgui/univ/window.h"
#include "deskgui/univ/ctrl/button.h"
#include "deskgui/univ/ctrl/staticLine.h"

//-----------------------------------------------------------------------------
// ibDialog
//-----------------------------------------------------------------------------

wxIMPLEMENT_DYNAMIC_CLASS(ibDialog, wxDialog);

wxBEGIN_EVENT_TABLE(ibDialog, wxDialog)
    EVT_CHAR_HOOK(ibDialog::OnCharHook)
    EVT_CLOSE(ibDialog::OnCloseWindow)
wxEND_EVENT_TABLE()

bool ibDialog::Create(wxWindow *parent, wxWindowID id, const wxString& title, const wxPoint& pos, const wxSize& size,
                      long style, const wxString& name)
{
    // OVER THE WINDOW THAT TAKES THE INPUT: a parent taking none - a modal stands over it, disabling the windows under it
    // (wxWindowDisabler) - gives its place to the one shown that takes it, the innermost modal. Over the disabled one,
    // the dialog hidden found its owner disabled still - the modal it was opened from enabled again, not its owner - and
    // the system activated another program's window (2026-11-12, Max: "closing the second dialog activates anything -
    // the browser, Opera"). wx refuses a hidden parent for the same reason (wxDialogBase::CheckIfCanBeUsedAsParent). On
    // GTK3/Cocoa the dialog closed gives the focus back to its parent (transient for it) - the disabled window, not the modal
    if ( parent != nullptr && !wxGetTopLevelParent(parent)->IsEnabled() )
    {
        for ( wxWindow *window : wxTopLevelWindows )
            if ( window->IsShown() && window->IsEnabled() )
                parent = window;
    }

    // its shadow the system's, as every top-level window's of the theme (ibTopLevelWindow::Create) - Max, 2026-11-10:
    // "the dialogs should cast a shadow too"
    return ibTopLevelWindow<wxDialog>::Create(parent, id, title, pos, size, style, name);
}

// ⭐ A MODAL OUTLIVES THE WINDOW IT STANDS OVER. It runs a loop of its own, and what goes on in it may close the form under it:
// "Save the changes?" stood over a form as its code closed it, the form deleted its children, and the box - an object on the
// stack - was one of them: the heap was broken and the program gone (2026-12-26). Told that window goes, before its children
// do, it moves over the next one that stays.
int ibDialog::ShowModal()
{
    if ( wxWindow* const parent = GetParent() )
        parent->Bind(wxEVT_DESTROY, &ibDialog::OnParentDestroyed, this);

    const int code = ibTopLevelWindow<wxDialog>::ShowModal();

    if ( wxWindow* const parent = GetParent() )
        parent->Unbind(wxEVT_DESTROY, &ibDialog::OnParentDestroyed, this);
    return code;
}

void ibDialog::OnParentDestroyed(wxWindowDestroyEvent& event)
{
    event.Skip();
    wxWindow* const parent = GetParent();
    if ( event.GetWindow() != parent )
        return;     // a window in it goes

    // the ones it stands on may be going with it, the outermost first
    wxWindow* next = parent->GetParent();
    while ( next != nullptr && next->IsBeingDeleted() )
        next = next->GetParent();
    if ( next == nullptr )
        next = wxApp::GetMainTopWindow();
    if ( next == nullptr || next == parent || next == this || next->IsBeingDeleted() )
        return;     // the program ends

#ifdef __WXMSW__
    Reparent(next);
#else
    // wxWindow's of GTK and Cocoa puts a child into its parent's own; a dialog is in none, its owner's list alone changes
    wxWindowBase::Reparent(next);
#endif
    next->Bind(wxEVT_DESTROY, &ibDialog::OnParentDestroyed, this);
}

wxSizer *ibDialog::CreateTextSizer(const wxString& message, int widthMax)
{
    ibTextSizerWrapper wrapper(this);

    return CreateTextSizer(message, wrapper, widthMax);
}

wxSizer *ibDialog::CreateTextSizer(const wxString& message,
                                   ibTextSizerWrapper& wrapper,
                                   int widthMax)
{
    // I admit that this is complete bogus, but it makes
    // message boxes work for pda screens temporarily..
    const bool is_pda = wxSystemSettings::GetScreenType() <= wxSYS_SCREEN_PDA;
    if (is_pda)
    {
        widthMax = wxSystemSettings::GetMetric( wxSYS_SCREEN_X, this ) - 25;
    }

    return wrapper.CreateSizer(message, widthMax);
}

wxSizer *ibDialog::CreateButtonSizer(long flags)
{
    return CreateStdDialogButtonSizer(flags);
}

wxSizer *ibDialog::CreateSeparatedSizer(wxSizer *sizer)
{
    // Mac Human Interface Guidelines recommend not to use static lines as
    // grouping elements
#if !defined(__WXMAC__)
    wxBoxSizer *topsizer = new wxBoxSizer(wxVERTICAL);
    topsizer->Add(new ibStaticLine(this),
                   wxSizerFlags().Expand().DoubleBorder(wxBOTTOM));
    topsizer->Add(sizer, wxSizerFlags().Expand());
    sizer = topsizer;
#endif // !__WXMAC__

    return sizer;
}

wxSizer *ibDialog::CreateSeparatedButtonSizer(long flags)
{
    wxSizer *sizer = CreateButtonSizer(flags);
    if ( !sizer )
        return nullptr;

    return CreateSeparatedSizer(sizer);
}

ibStdDialogButtonSizer *ibDialog::CreateStdDialogButtonSizer(long flags)
{
    ibStdDialogButtonSizer *sizer = new ibStdDialogButtonSizer();

    ibButton *ok = nullptr;
    ibButton *yes = nullptr;
    ibButton *no = nullptr;

    if (flags & wxOK)
    {
        ok = new ibButton(this, wxID_OK);
        sizer->AddButton(ok);
    }

    if (flags & wxCANCEL)
    {
        ibButton *cancel = new ibButton(this, wxID_CANCEL);
        sizer->AddButton(cancel);
    }

    if (flags & wxYES)
    {
        yes = new ibButton(this, wxID_YES);
        sizer->AddButton(yes);
    }

    if (flags & wxNO)
    {
        no = new ibButton(this, wxID_NO);
        sizer->AddButton(no);
    }

    if (flags & wxAPPLY)
    {
        ibButton *apply = new ibButton(this, wxID_APPLY);
        sizer->AddButton(apply);
    }

    if (flags & wxCLOSE)
    {
        ibButton *close = new ibButton(this, wxID_CLOSE);
        sizer->AddButton(close);
    }

    if (flags & wxHELP)
    {
        ibButton *help = new ibButton(this, wxID_HELP);
        sizer->AddButton(help);
    }

    if (flags & wxNO_DEFAULT)
    {
        if (no)
        {
            no->SetDefault();
            no->SetFocus();
        }
    }
    else
    {
        if (ok)
        {
            ok->SetDefault();
            ok->SetFocus();
        }
        else if (yes)
        {
            yes->SetDefault();
            yes->SetFocus();
        }
    }

    if (flags & wxOK)
        SetAffirmativeId(wxID_OK);
    else if (flags & wxYES)
        SetAffirmativeId(wxID_YES);
    else if (flags & wxCLOSE)
        SetAffirmativeId(wxID_CLOSE);

    sizer->Realize();

    return sizer;
}

bool ibDialog::SendCloseButtonClickEvent()
{
    int idCancel = GetEscapeId();
    switch ( idCancel )
    {
        case wxID_NONE:
            // The user doesn't want this dialog to close "implicitly".
            break;

        case wxID_ANY:
            // this value is special: it means translate Esc to wxID_CANCEL
            // but if there is no such button, then fall back to wxID_OK
            if ( ibButton::ClickIfPossible(wxDynamicCast(FindWindow(wxID_CANCEL), ibButton)) )
                return true;
            idCancel = GetAffirmativeId();
            wxFALLTHROUGH;

        default:
            // translate Esc to button press for the button with given id
            if ( ibButton::ClickIfPossible(wxDynamicCast(FindWindow(idCancel), ibButton)) )
                return true;
    }

    return false;
}

void ibDialog::OnCharHook(wxKeyEvent& event)
{
    // SEAM vs wx: a dialog with no button to click for it closes as by its × - the key was left unanswered there
    if ( IsEscapeKey(event) && (SendCloseButtonClickEvent() || (HasFlag(wxCLOSE_BOX) && Close())) )
    {
        // Skip the call to event.Skip() below, we did handle this key.
        return;
    }

    // ENTER CLICKS THE BUTTON - the focused one, else the default one - as wxMSW's dialog navigation does for wxButton
    // (wxWindowMSW::MSWProcessMessage): it found no ibButton, and the native dialog swallowed the key (Max, 2026-11-10:
    // "Enter does not react"). A window taking every key itself (wxWANTS_CHARS: a field, the code editor, a table) keeps
    // Enter, as wx leaves it to a window that wants it - a field clicks the default button itself
    // (ibTextCtrl::ClickDefaultButtonIfPossible)
    const int key = event.GetKeyCode();
    if ( (key == WXK_RETURN || key == WXK_NUMPAD_ENTER) && !event.HasModifiers() )
    {
        wxWindow *const focus = FindFocus();
        if ( ibButton::ClickIfPossible(wxDynamicCast(focus, ibButton)) )
            return;

        bool wantsEnter = false;
        for ( wxWindow *win = focus; win != nullptr && win != this && !wantsEnter; win = win->GetParent() )
            wantsEnter = win->HasFlag(wxWANTS_CHARS);
        if ( !wantsEnter && ibButton::ClickIfPossible(wxDynamicCast(GetDefaultItem(), ibButton)) )
            return;
    }

    // wxDialogBase's: a button of wx's own
    event.Skip();
}

void ibDialog::OnCloseWindow(wxCloseEvent& event)
{
    // wxDialogBase's guard: the handler of the button clicked may call Close() itself
    static std::vector<ibDialog *> closing;

    if ( std::find(closing.begin(), closing.end(), this) != closing.end() )
        return;

    closing.push_back(this);

    // When a previously hidden (necessarily modeless) dialog is being closed,
    // we must not perform the usual validation and data transfer steps as they
    // had been already done when it was hidden.
    const bool clicked = IsShown() && SendCloseButtonClickEvent();

    closing.erase(std::find(closing.begin(), closing.end(), this));

    // wxDialogBase's: a button of wx's own, else EndDialog(wxID_CANCEL)
    if ( !clicked )
        event.Skip();
}

bool ibIsModalShown()
{
    for ( wxWindow *window : wxTopLevelWindows )
        if ( window->IsKindOf(CLASSINFO(wxDialog)) && static_cast<wxDialog *>(window)->IsModal() )
            return true;
    return false;
}

//-----------------------------------------------------------------------------
// ibStdDialogButtonSizer
//-----------------------------------------------------------------------------

ibStdDialogButtonSizer::ibStdDialogButtonSizer()
    : wxBoxSizer(wxHORIZONTAL)
{
    bool is_pda = (wxSystemSettings::GetScreenType() <= wxSYS_SCREEN_PDA);
    // If we have a PDA screen, put yes/no button over
    // all other buttons, otherwise on the left side.
    if (is_pda)
        m_orient = wxVERTICAL;
}

void ibStdDialogButtonSizer::AddButton(ibButton *mybutton)
{
    switch (mybutton->GetId())
    {
        case wxID_OK:
        case wxID_YES:
        case wxID_SAVE:
            m_buttonAffirmative = mybutton;
            break;
        case wxID_APPLY:
            m_buttonApply = mybutton;
            break;
        case wxID_NO:
            m_buttonNegative = mybutton;
            break;
        case wxID_CANCEL:
        case wxID_CLOSE:
            m_buttonCancel = mybutton;
            break;
        case wxID_HELP:
        case wxID_CONTEXT_HELP:
            m_buttonHelp = mybutton;
            break;
        default:
            break;
    }
}

void ibStdDialogButtonSizer::SetAffirmativeButton( ibButton *button )
{
    m_buttonAffirmative = button;
}

void ibStdDialogButtonSizer::SetNegativeButton( ibButton *button )
{
    m_buttonNegative = button;
}

void ibStdDialogButtonSizer::SetCancelButton( ibButton *button )
{
    m_buttonCancel = button;
}

void ibStdDialogButtonSizer::Realize()
{
    // Helper used to move the most recently added button after the previously
    // added one in TAB order.
    class TabOrderUpdater
    {
    public:
        TabOrderUpdater()
            : m_lastAdded(nullptr)
        {
        }

        void Add(ibButton* btn)
        {
            if ( m_lastAdded )
            {
                // Button should follow previous one in the keyboard navigation
                // order.
                btn->MoveAfterInTabOrder(m_lastAdded);
            }

            m_lastAdded = btn;
        }

    private:
        ibButton* m_lastAdded;
    };

    TabOrderUpdater tabOrder;

#ifdef __WXMAC__
        Add(0, 0, 0, wxLEFT, 6);
        if (m_buttonHelp)
        {
            Add((wxWindow*)m_buttonHelp, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, 6);
            tabOrder.Add(m_buttonHelp);
        }

        if (m_buttonNegative){
            // HIG POLICE BULLETIN - destructive buttons need extra padding
            // 24 pixels on either side
            Add((wxWindow*)m_buttonNegative, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, 12);
            tabOrder.Add(m_buttonNegative);
        }

        // extra whitespace between help/negative and cancel/ok buttons
        Add(0, 0, 1, wxEXPAND, 0);

        if (m_buttonCancel){
            Add((wxWindow*)m_buttonCancel, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, 6);
            // Cancel or help should be default
            // m_buttonCancel->SetDefaultButton();

            tabOrder.Add(m_buttonCancel);
        }

        // Ugh, Mac doesn't really have apply dialogs, so I'll just
        // figure the best place is between Cancel and OK
        if (m_buttonApply)
        {
            Add((wxWindow*)m_buttonApply, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, 6);
            tabOrder.Add(m_buttonApply);
        }

        if (m_buttonAffirmative){
            Add((wxWindow*)m_buttonAffirmative, 0, wxALIGN_CENTRE | wxLEFT, 6);

            if (m_buttonAffirmative->GetId() == wxID_SAVE){
                // these buttons have set labels under Mac so we should use them
                m_buttonAffirmative->SetLabel(_("Save"));
                if (m_buttonNegative)
                    m_buttonNegative->SetLabel(_("Don't Save"));
            }
            tabOrder.Add(m_buttonAffirmative);
        }

        // Extra space around and at the right
        Add(12, 40);
#elif defined(__WXGTK__)
        // http://library.gnome.org/devel/hig-book/stable/windows-alert.html.en
        // says that the correct button order is
        //
        //      [Help]                  [Alternative] [Cancel] [Affirmative]

        // Flags ensuring that margins between the buttons are 6 pixels.
        const wxSizerFlags
            flagsBtn = wxSizerFlags().Centre().Border(wxLEFT | wxRIGHT, 3);

        // Margin around the entire sizer button should be 12.
        AddSpacer(9);

        if (m_buttonHelp)
        {
            Add(m_buttonHelp, flagsBtn);
            tabOrder.Add(m_buttonHelp);
        }

        // Align the rest of the buttons to the right.
        AddStretchSpacer();

        if (m_buttonNegative)
        {
            Add(m_buttonNegative, flagsBtn);
            tabOrder.Add(m_buttonNegative);
        }

        if (m_buttonApply)
        {
            Add(m_buttonApply, flagsBtn);
            tabOrder.Add(m_buttonApply);
        }

        if (m_buttonCancel)
        {
            Add(m_buttonCancel, flagsBtn);
            tabOrder.Add(m_buttonCancel);
        }

        if (m_buttonAffirmative)
        {
            Add(m_buttonAffirmative, flagsBtn);
            tabOrder.Add(m_buttonAffirmative);
        }

        // Ensure that the right margin is 12 as well.
        AddSpacer(9);
#elif defined(__WXMSW__)
        // Windows

        // right-justify buttons
        Add(0, 0, 1, wxEXPAND, 0);

        if (m_buttonAffirmative){
            Add((wxWindow*)m_buttonAffirmative, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonAffirmative->ConvertDialogToPixels(wxSize(2, 0)).x);
            tabOrder.Add(m_buttonAffirmative);
        }

        if (m_buttonNegative){
            Add((wxWindow*)m_buttonNegative, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonNegative->ConvertDialogToPixels(wxSize(2, 0)).x);
            tabOrder.Add(m_buttonNegative);
        }

        if (m_buttonCancel){
            Add((wxWindow*)m_buttonCancel, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonCancel->ConvertDialogToPixels(wxSize(2, 0)).x);
            tabOrder.Add(m_buttonCancel);
        }

        if (m_buttonApply)
        {
            Add((wxWindow*)m_buttonApply, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonApply->ConvertDialogToPixels(wxSize(2, 0)).x);
            tabOrder.Add(m_buttonApply);
        }

        if (m_buttonHelp)
        {
            Add((wxWindow*)m_buttonHelp, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonHelp->ConvertDialogToPixels(wxSize(2, 0)).x);
            tabOrder.Add(m_buttonHelp);
        }
#else
        // GTK+1 and any other platform

        // Add(0, 0, 0, wxLEFT, 5); // Not sure what this was for but it unbalances the dialog
        if (m_buttonHelp)
        {
            Add((wxWindow*)m_buttonHelp, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonHelp->ConvertDialogToPixels(wxSize(4, 0)).x);
            tabOrder.Add(m_buttonHelp);
        }

        // extra whitespace between help and cancel/ok buttons
        Add(0, 0, 1, wxEXPAND, 0);

        if (m_buttonApply)
        {
            Add((wxWindow*)m_buttonApply, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonApply->ConvertDialogToPixels(wxSize(4, 0)).x);
            tabOrder.Add(m_buttonApply);
        }

        if (m_buttonAffirmative){
            Add((wxWindow*)m_buttonAffirmative, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonAffirmative->ConvertDialogToPixels(wxSize(4, 0)).x);
            tabOrder.Add(m_buttonAffirmative);
        }

        if (m_buttonNegative){
            Add((wxWindow*)m_buttonNegative, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonNegative->ConvertDialogToPixels(wxSize(4, 0)).x);
            tabOrder.Add(m_buttonNegative);
        }

        if (m_buttonCancel){
            Add((wxWindow*)m_buttonCancel, 0, wxALIGN_CENTRE | wxLEFT | wxRIGHT, m_buttonCancel->ConvertDialogToPixels(wxSize(4, 0)).x);
            // Cancel or help should be default
            // m_buttonCancel->SetDefaultButton();
            tabOrder.Add(m_buttonCancel);
        }

#endif
}
