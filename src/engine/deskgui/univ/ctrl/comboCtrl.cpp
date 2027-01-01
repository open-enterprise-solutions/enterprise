// OWN deskgui control — see comboCtrl.h.

#include <wx/wxprec.h>

#include "deskgui/univ/ctrl/comboCtrl.h"

#if wxUSE_COMBOBOX

#ifndef WX_PRECOMP
    #include <wx/validate.h>
#endif

#include "deskgui/univ/ctrl/textCtrl.h"

// ----------------------------------------------------------------------------
// ibComboPopup
// ----------------------------------------------------------------------------

void ibComboPopup::SetStringValue(const wxString& WXUNUSED(value))
{
}

void ibComboPopup::OnPopup()
{
}

void ibComboPopup::PaintComboControl(wxDC& WXUNUSED(dc), const wxRect& WXUNUSED(rect))
{
}

void ibComboPopup::OnComboDoubleClick()
{
}

// ----------------------------------------------------------------------------
// ibComboCtrl creation
// ----------------------------------------------------------------------------

wxIMPLEMENT_DYNAMIC_CLASS(ibComboCtrl, ibControl);

wxBEGIN_EVENT_TABLE(ibComboCtrl, ibControl)
    EVT_SET_FOCUS(ibComboCtrl::OnSetFocus)
    EVT_SIZE(ibComboCtrl::OnSize)
wxEND_EVENT_TABLE()

void ibComboCtrl::Init()
{
    m_text = nullptr;
}

bool ibComboCtrl::Create(wxWindow *parent,
                         wxWindowID id,
                         const wxString& value,
                         const wxPoint& pos,
                         const wxSize& size,
                         long style,
                         const wxValidator& validator,
                         const wxString& name)
{
    // the frame is the field's - a text field's by default; the combo has none round it
    long border = style & wxBORDER_MASK;
    if ( border == 0 )
        border = wxBORDER_SUNKEN;

    if ( !ibControl::Create(parent, id, pos, size, (style & ~wxBORDER_MASK) | wxBORDER_NONE, validator, name) )
        return false;

    // the combo IS a field + a list: the value always lives in an ibTextCtrl child (read-only one for wxCB_READONLY),
    // its ▾ shown - born over the whole of it: a combo created at its final size (a cell's editor) gets no EVT_SIZE
    // after this
    m_text = new ibTextCtrl(this, wxID_ANY, value,
                            wxPoint(0, 0), GetClientSize(),
                            border |
                            ((style & wxCB_READONLY) ? wxTE_READONLY : 0) |
                            (style & wxTE_PROCESS_ENTER));
    m_text->ShowDropDownButton();

    // a read-only combo is a choice: its value is not typed but picked - the ▾ the read-only field locked is given
    // back (ibTextCtrl::IsChoice)
    if ( style & wxCB_READONLY )
        m_text->EnableDropDownButton(true);

    // forward the text events under our id
    const auto forwardText = [this](wxCommandEvent& event) {
        wxCommandEvent evt(event.GetEventType(), GetId());
        evt.SetEventObject(this);
        evt.SetString(event.GetString());
        ProcessWindowEvent(evt);
    };
    m_text->Bind(wxEVT_TEXT, forwardText);
    m_text->Bind(wxEVT_TEXT_ENTER, forwardText);

    // the keys pressed in the text are the combo's first (wx's wxComboBoxExtraInputHandler): its input handler walks
    // the items, a cell's grid moves on with Tab and Enter - what it leaves goes to the text; Tab never does
    m_text->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& event) {
        wxKeyEvent redirected(event);
        redirected.SetId(GetId());
        redirected.SetEventObject(this);
        if ( !GetEventHandler()->ProcessEvent(redirected) && event.GetKeyCode() != WXK_TAB )
            event.Skip();
    });

    // ...and the focus it loses is the combo's: a cell it edits is written once it is left (ibDataViewEditorCtrlEvtHandler)
    m_text->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& event) {
        event.Skip();
        wxFocusEvent lost(wxEVT_KILL_FOCUS, GetId());
        lost.SetEventObject(this);
        lost.SetWindow(event.GetWindow());
        ProcessWindowEvent(lost);
    });

    if ( style & wxCB_READONLY )
    {
        // a click on the read-only value - the strip of its picture too - opens the drop-down, as the ▾ does
        // (ibTextCtrl::OnDropDownButton) - unless a double click steps the value (wxCC_SPECIAL_DCLICK): then the ▾
        // opens it
        m_text->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& event) {
            if ( HasFlag(wxCC_SPECIAL_DCLICK) )
            {
                event.Skip();
                return;
            }
            m_text->SetFocus();
            if ( m_text->IsPopupShown() )
                m_text->HidePopup();
            else
                m_text->ShowPopup();
        });
        m_text->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& event) {
            ibComboPopup* const popup = m_text->GetPopupControl();
            if ( HasFlag(wxCC_SPECIAL_DCLICK) && popup != nullptr )
                popup->OnComboDoubleClick();
            else
                event.Skip();
        });
    }

    SetInitialSize(size);
    CreateInputHandler(ibINP_HANDLER_COMBOBOX);

    return true;
}

ibComboCtrl::~ibComboCtrl()
{
    // m_text is our child — destroyed by wxWindow, its list with it
}

// ----------------------------------------------------------------------------
// value
// ----------------------------------------------------------------------------

// the list follows the value set, in the field (ibTextCtrl::DoSetValue)
wxString ibComboCtrl::GetValue() const
{
    return m_text->GetValue();
}

void ibComboCtrl::SetValue(const wxString& value)
{
    m_text->SetValue(value);
}

void ibComboCtrl::ChangeValue(const wxString& value)
{
    m_text->ChangeValue(value);
}

void ibComboCtrl::SetInsertionPointEnd()
{
    m_text->SetInsertionPointEnd();
}

// ----------------------------------------------------------------------------
// geometry
// ----------------------------------------------------------------------------

// as wide as a field, its ▾ taking its room from the text as every button of a field does (ibTextCtrl::ShowButton) -
// a choice is as wide as its widest item (ibChoice)
wxSize ibComboCtrl::DoGetBestClientSize() const
{
    return m_text ? m_text->GetBestSize() : wxSize(100, GetCharHeight() + 8);
}

void ibComboCtrl::OnSize(wxSizeEvent& event)
{
    if ( m_text )
        m_text->SetSize(GetClientSize());

    event.Skip();
}

// ----------------------------------------------------------------------------
// input
// ----------------------------------------------------------------------------

// the focus given to the host is its field's - the keys are typed there, its frame shows the focus: a grid's editor, a
// date picker's part reached by Tab (wx's wxComboCtrlBase::OnFocusEvent, its main window). A choice's field has no
// caret (ibTextCtrl::IsChoice): a read-only host kept the focus itself while the frame was its own
void ibComboCtrl::OnSetFocus(wxFocusEvent& event)
{
    event.Skip();

    if ( m_text && !m_text->HasFocus() )
        m_text->SetFocus();
}

bool ibComboCtrl::PerformAction(const ibControlAction& action,
                                long numArg,
                                const wxString& strArg)
{
    if ( action == ibACTION_COMBOBOX_POPUP )
        m_text->ShowPopup();
    else if ( action == ibACTION_COMBOBOX_DISMISS )
        m_text->HidePopup();
    else
        return ibControl::PerformAction(action, numArg, strArg);

    return true;
}

/* static */
ibInputHandler *ibComboCtrl::GetStdInputHandler(ibInputHandler *handlerDef)
{
    // mouse handling is done by our own event handlers; keyboard goes to the
    // editable child — the default control chain is enough here
    return handlerDef;
}

#endif // wxUSE_COMBOBOX
