// FORKED from the wx GENERIC spin control (wxSpinCtrl -> ibSpinCtrl, wxSpinCtrlDouble -> ibSpinCtrlDouble,
// mechanical ib prefixes): the library's text control and spin button in one.

///////////////////////////////////////////////////////////////////////////////
// Name:        src/generic/spinctlg.cpp
// Purpose:     implements ibSpinCtrl as a composite control
// Author:      Vadim Zeitlin
// Created:     29.01.01
// Copyright:   (c) 2001 Vadim Zeitlin <zeitlin@dptmaths.ens-cachan.fr>
// Licence:     wxWindows licence
///////////////////////////////////////////////////////////////////////////////

// For compilers that support precompilation, includes "wx.h".
#include <wx/wxprec.h>

#include "deskgui/univ/ctrl/spinCtrl.h"

#if wxUSE_SPINCTRL

#include <wx/textentry.h>     // wxTextEntryBase::IsUsedForEditing

#include "deskgui/univ/ctrl/spinButton.h"
#include "deskgui/univ/ctrl/textCtrl.h"
#include "deskgui/univ/numFormatter.h"   // ibNumberFormatter - a number's text in the language's separators
#include "deskgui/univ/numValidator.h"
#include "deskgui/univ/textValidator.h"

// ----------------------------------------------------------------------------
// helpers: FORKED from src/common/spinctrlcmn.cpp - wx keeps them in its DLL
// unexported (wx/private/spinctrl.h)
// ----------------------------------------------------------------------------

namespace ibSpinCtrlImpl
{

// Maximum number of digits returned by DetermineDigits().
const unsigned SPINCTRLDBL_MAX_DIGITS = 20;

wxString FormatAsHex(long val, long maxVal)
{
    // We format the value like this is for compatibility with (native
    // behaviour of) wxMSW
    wxString text;
    if ( maxVal < 0x10000 )
        text.Printf(wxS("0x%04lx"), val);
    else
        text.Printf(wxS("0x%08lx"), val);

    return text;
}

bool IsBaseCompatibleWithRange(int minVal, int maxVal, int base)
{
    // Negative values in the range are allowed only if base == 10
    return base == 10 || (minVal >= 0 && maxVal >= 0);
}

unsigned DetermineDigits(double inc)
{
    double ipart;
    inc = std::abs(std::modf(inc, &ipart));
    if ( inc > 0.0 )
    {
        return wxMin(SPINCTRLDBL_MAX_DIGITS, -static_cast<int>(floor(log10(inc))));
    }
    else
    {
        return 0;
    }
}

} // namespace ibSpinCtrlImpl

// ----------------------------------------------------------------------------
// constants
// ----------------------------------------------------------------------------

// The margin between the text control and the spin: the value here is the same
// as the margin between the spin button and its "buddy" text control in wxMSW,
// and the commonly used spacing on macOS, so the generic control looks
// similarly to the native one there, we might need to use different value for
// other platforms (and maybe even determine it dynamically?).
#ifdef __WXOSX__
static const wxCoord MARGIN = 4;
#else
static const wxCoord MARGIN = 1;
#endif

#define SPINCTRLBUT_MAX 32000 // large to avoid wrap around trouble

// ----------------------------------------------------------------------------
// ibSpinCtrlTextGeneric: text control used by spin control
// ----------------------------------------------------------------------------

class ibSpinCtrlTextGeneric : public ibTextCtrl
{
public:
    ibSpinCtrlTextGeneric(ibSpinCtrlGenericBase *spin, const wxString& value, long style=0)
        : ibTextCtrl(spin, wxID_ANY, value, wxDefaultPosition, wxDefaultSize,
                     // This is tricky: we want to honour all alignment flags
                     // except wxALIGN_CENTER_VERTICAL because it's the same
                     // as wxTE_PASSWORD and we definitely don't want to show
                     // asterisks in spin control. We also want to respect
                     // wxTE_PROCESS and the border flags as well.
                     style & (wxALIGN_MASK | wxBORDER_MASK | wxTE_PROCESS_ENTER)
                           & ~wxTE_PASSWORD)
    {
        m_spin = spin;

        InvalidateBestSize();

        // remove the default minsize, the spinctrl will have one instead
        SetSizeHints(wxDefaultCoord, wxDefaultCoord);
    }

    virtual ~ibSpinCtrlTextGeneric()
    {
        // MSW sends extra kill focus event on destroy
        if (m_spin)
            m_spin->m_textCtrl = nullptr;

        m_spin = nullptr;
    }

    void OnChar( wxKeyEvent &event )
    {
        if ( !m_spin->ProcessWindowEvent(event) )
            event.Skip();
    }

    void OnTextEvent(wxCommandEvent& event)
    {
        wxCommandEvent eventCopy(event);
        eventCopy.SetEventObject(m_spin);
        eventCopy.SetId(m_spin->GetId());
        eventCopy.SetInt(wxAtoi(event.GetString()));
        m_spin->ProcessWindowEvent(eventCopy);
    }

    void OnKillFocus(wxFocusEvent& event)
    {
        if (m_spin)
            m_spin->ProcessWindowEvent(event);

        event.Skip();
    }

    // SEAM vs wx: ibTextCtrl answers its best size by the client's - sixteen lines wide - and wxWindowBase::GetBestSize
    // asks that first: the range's size below was never asked, and every spin control stood as wide as a field
    virtual wxSize DoGetBestClientSize() const override { return wxDefaultSize; }

    virtual wxSize DoGetBestSize() const override
    {
        wxString minVal = m_spin->DoValueToText(m_spin->m_min);
        wxString maxVal = m_spin->DoValueToText(m_spin->m_max);
        wxSize minValSize = GetSizeFromText(minVal);
        wxSize maxValSize = GetSizeFromText(maxVal);

        return wxSize(wxMax(minValSize.x, maxValSize.x), wxMax(minValSize.y, maxValSize.y));
    }

    ibSpinCtrlGenericBase *m_spin;

private:
    wxDECLARE_EVENT_TABLE();
};

wxBEGIN_EVENT_TABLE(ibSpinCtrlTextGeneric, ibTextCtrl)
    EVT_CHAR(ibSpinCtrlTextGeneric::OnChar)

    // Forward the text events to ibSpinCtrl itself adjusting them slightly in
    // the process.
    EVT_TEXT(wxID_ANY, ibSpinCtrlTextGeneric::OnTextEvent)

    // And we need to forward this one too as ibSpinCtrl is supposed to
    // generate it if wxTE_PROCESS_ENTER is used with it (and if it isn't,
    // we're never going to get EVT_TEXT_ENTER in the first place).
    EVT_TEXT_ENTER(wxID_ANY, ibSpinCtrlTextGeneric::OnTextEvent)

    EVT_KILL_FOCUS(ibSpinCtrlTextGeneric::OnKillFocus)
wxEND_EVENT_TABLE()

// ----------------------------------------------------------------------------
// ibSpinCtrlButtonGeneric: spin button used by spin control
// ----------------------------------------------------------------------------

class ibSpinCtrlButtonGeneric : public ibSpinButton
{
public:
    ibSpinCtrlButtonGeneric(ibSpinCtrlGenericBase *spin, int style)
        : ibSpinButton(spin, wxID_ANY, wxDefaultPosition,
                       wxDefaultSize, style | wxSP_VERTICAL)
    {
        m_spin = spin;

        SetRange(-SPINCTRLBUT_MAX, SPINCTRLBUT_MAX);

        // remove the default minsize, the spinctrl will have one instead
        SetSizeHints(wxDefaultCoord, wxDefaultCoord);
    }

    void OnSpinButton(wxSpinEvent& event)
    {
        if (m_spin)
            m_spin->OnSpinButton(event);
    }

    ibSpinCtrlGenericBase *m_spin;

private:
    wxDECLARE_EVENT_TABLE();
};

wxBEGIN_EVENT_TABLE(ibSpinCtrlButtonGeneric, ibSpinButton)
    EVT_SPIN_UP(  wxID_ANY, ibSpinCtrlButtonGeneric::OnSpinButton)
    EVT_SPIN_DOWN(wxID_ANY, ibSpinCtrlButtonGeneric::OnSpinButton)
wxEND_EVENT_TABLE()

// ============================================================================
// ibSpinCtrlGenericBase
// ============================================================================

// ----------------------------------------------------------------------------
// ibSpinCtrlGenericBase creation
// ----------------------------------------------------------------------------

void ibSpinCtrlGenericBase::Init()
{
    m_value         = 0;
    m_min           = 0;
    m_max           = 100;
    m_increment     = 1;
    m_snap_to_ticks = false;

    m_spin_value    = 0;

    m_textCtrl = nullptr;
    m_spinButton  = nullptr;
}

bool ibSpinCtrlGenericBase::Create(wxWindow *parent,
                                   wxWindowID id,
                                   const wxString& value,
                                   const wxPoint& pos, const wxSize& size,
                                   long style,
                                   double min, double max, double initial,
                                   double increment,
                                   const wxString& name)
{
    // don't use borders for this control itself, it wouldn't look good with
    // the text control borders (but we might want to use style border bits to
    // select the text control style)
    const long styleWithoutBorder = (style & ~wxBORDER_MASK) | wxBORDER_NONE;

    if ( !ibControl::Create(parent, id, wxDefaultPosition, wxDefaultSize,
                            styleWithoutBorder,
                            wxDefaultValidator, name) )
    {
        return false;
    }

    m_min = min;
    m_max = max;
    m_increment = increment;

    // Note that AdjustAndSnap() uses the variables set above, so only call it
    // after assigning the values to them.
    m_value = AdjustAndSnap(initial);

    // the string value overrides the numeric one (for backwards compatibility
    // reasons and also because it is simpler to specify the string value which
    // comes much sooner in the list of arguments and leave the initial
    // parameter unspecified)
    if ( !value.empty() )
    {
        double d;
        if ( DoTextToValue(value, &d) )
            m_value = AdjustAndSnap(d);
    }

    m_textCtrl   = new ibSpinCtrlTextGeneric(this, DoValueToText(m_value), style);
    m_spinButton = new ibSpinCtrlButtonGeneric(this, styleWithoutBorder);

    // ensure correct start value also if non-zero
    m_spinButton->SetValue( m_value );

#if wxUSE_TOOLTIPS
    m_textCtrl->SetToolTip(GetToolTipText());
    m_spinButton->SetToolTip(GetToolTipText());
#endif // wxUSE_TOOLTIPS

    ResetTextValidator();

    m_spin_value = m_spinButton->GetValue();

    SetInitialSize(size);
    Move(pos);

    return true;
}

ibSpinCtrlGenericBase::~ibSpinCtrlGenericBase()
{
    // delete the controls now, don't leave them alive even though they would
    // still be eventually deleted by our parent - but it will be too late, the
    // user code expects them to be gone now

    if (m_textCtrl)
    {
        // null this since MSW sends KILL_FOCUS on deletion, see ~ibSpinCtrlTextGeneric
        wxDynamicCast(m_textCtrl, ibSpinCtrlTextGeneric)->m_spin = nullptr;

        ibSpinCtrlTextGeneric *text = (ibSpinCtrlTextGeneric*)m_textCtrl;
        m_textCtrl = nullptr;
        delete text;
    }

    wxDELETE(m_spinButton);
}

wxWindowList ibSpinCtrlGenericBase::GetCompositeWindowParts() const
{
    wxWindowList parts;
    parts.push_back(m_textCtrl);
    parts.push_back(m_spinButton);
    return parts;
}

// ----------------------------------------------------------------------------
// geometry
// ----------------------------------------------------------------------------

wxSize ibSpinCtrlGenericBase::DoGetBestSize() const
{
    return DoGetSizeFromTextSize(m_textCtrl->GetBestSize().x, -1);
}

wxSize ibSpinCtrlGenericBase::DoGetSizeFromTextSize(int xlen, int ylen) const
{
    const wxSize sizeBtn = m_spinButton->GetBestSize();
    const wxSize sizeText = m_textCtrl->GetSizeFromTextSize(xlen, ylen);

    // Note that we don't use the button height here, as it can be
    // much greater than that of a text control that we want to resemble.
    return wxSize(sizeText.x + sizeBtn.x + MARGIN, sizeText.y);
}

void ibSpinCtrlGenericBase::DoMoveWindow(int x, int y, int width, int height)
{
    ibControl::DoMoveWindow(x, y, width, height);

    // position the subcontrols inside the client area

    // Use GetBestSize instead of GetSize to get the size of the spin control.
    // This fixes a problem on wxMSW when the size is set after a DPI change.
    // GetSize returns the old, invalid, size. GetBestSize will return the size
    // that the control should be. Normally, GetBestSize and GetSize should
    // always return the same value because the size of the spinButton never
    // changes.
    wxSize sizeBtn = m_spinButton->GetBestSize();

    wxCoord wText = width - sizeBtn.x - MARGIN;
    m_textCtrl->SetSize(0, 0, wText, height);
    m_spinButton->SetSize(0 + wText + MARGIN, 0, wxDefaultCoord, height);
}

// ----------------------------------------------------------------------------
// operations forwarded to the subcontrols
// ----------------------------------------------------------------------------

void ibSpinCtrlGenericBase::SetFocus()
{
    if ( m_textCtrl )
        m_textCtrl->SetFocus();
}

bool ibSpinCtrlGenericBase::Enable(bool enable)
{
    if ( !ibSpinCtrlBase::Enable(enable) )
        return false;

    m_spinButton->Enable(enable);
    m_textCtrl->Enable(enable);

    return true;
}

bool ibSpinCtrlGenericBase::Show(bool show)
{
    if ( !ibControl::Show(show) )
        return false;

    // under GTK Show() is called the first time before we are fully
    // constructed
    if ( m_spinButton )
    {
        m_spinButton->Show(show);
        m_textCtrl->Show(show);
    }

    return true;
}


bool ibSpinCtrlGenericBase::SetBackgroundColour(const wxColour& colour)
{
    // We need to provide this otherwise the entire composite window
    // background and therefore the between component spaces
    // will be changed.
    if ( m_textCtrl )
        return m_textCtrl->SetBackgroundColour(colour);

    return true;
}

// ----------------------------------------------------------------------------
// Handle sub controls events
// ----------------------------------------------------------------------------

wxBEGIN_EVENT_TABLE(ibSpinCtrlGenericBase, ibSpinCtrlBase)
    EVT_CHAR(ibSpinCtrlGenericBase::OnTextChar)
    EVT_KILL_FOCUS(ibSpinCtrlGenericBase::OnTextLostFocus)
    EVT_MOUSEWHEEL(ibSpinCtrlGenericBase::OnMouseWheel)
wxEND_EVENT_TABLE()

void ibSpinCtrlGenericBase::OnSpinButton(wxSpinEvent& event)
{
    event.Skip();

    // Pressing the spin button should also give the focus to the text part of
    // the control, at least this is how the native control behaves under MSW.
    SetFocus();

    // Sync the textctrl since the user expects that the button will modify
    // what they see in the textctrl.
    SyncSpinToText(SendEvent_None);

    int spin_value = event.GetPosition();
    double step = (event.GetEventType() == wxEVT_SCROLL_LINEUP) ? 1 : -1;

    // Use the spinbutton's acceleration, if any, but not if wrapping around
    if (((spin_value >= 0) && (m_spin_value >= 0)) || ((spin_value <= 0) && (m_spin_value <= 0)))
        step *= abs(spin_value - m_spin_value);

    double value = AdjustToFitInRange(m_value + step*m_increment);

    // Ignore the edges when it wraps since the up/down event may be opposite
    // They are in GTK and Mac
    if (abs(spin_value - m_spin_value) > SPINCTRLBUT_MAX)
    {
        m_spin_value = spin_value;
        return;
    }

    m_spin_value = spin_value;

    // Notify about the change in ibTextCtrl too.
    if ( DoSetValue(value, SendEvent_Text) )
        DoSendEvent();
}

void ibSpinCtrlGenericBase::OnTextLostFocus(wxFocusEvent& event)
{
    if ( SyncSpinToText(SendEvent_Text) )
        DoSendEvent();

    event.Skip();
}

void ibSpinCtrlGenericBase::OnTextChar(wxKeyEvent& event)
{
    if ( !HasFlag(wxSP_ARROW_KEYS) )
    {
        event.Skip();
        return;
    }

    double value = m_value;
    switch ( event.GetKeyCode() )
    {
        case WXK_UP :
            value += m_increment;
            break;

        case WXK_DOWN :
            value -= m_increment;
            break;

        case WXK_PAGEUP :
            value += m_increment * 10.0;
            break;

        case WXK_PAGEDOWN :
            value -= m_increment * 10.0;
            break;

        default:
            event.Skip();
            return;
    }

    value = AdjustToFitInRange(value);

    SyncSpinToText(SendEvent_None);

    // No need to send event, it was already generated by ibTextCtrl itself.
    if ( DoSetValue(value, SendEvent_None) )
        DoSendEvent();
}

void ibSpinCtrlGenericBase::OnMouseWheel(wxMouseEvent& event)
{
    if ( event.GetWheelAxis() != wxMOUSE_WHEEL_VERTICAL || event.GetWheelRotation() == 0 )
    {
        event.Skip();
        return;
    }

    double value = m_value;

    if( event.GetWheelRotation() > 0 )
    {
        value += m_increment;
    }
    else if ( event.GetWheelRotation() < 0 )
    {
        value -= m_increment;
    }

    value = AdjustToFitInRange(value);

    SyncSpinToText(SendEvent_None);

    // No need to send event, it was already generated by ibTextCtrl itself.
    if ( DoSetValue(value, SendEvent_None) )
        DoSendEvent();
}

// ----------------------------------------------------------------------------
// Textctrl functions
// ----------------------------------------------------------------------------

bool ibSpinCtrlGenericBase::SyncSpinToText(SendEvent sendEvent)
{
    if ( !m_textCtrl || !m_textCtrl->IsModified() )
        return false;

    double textValue;
    if ( DoTextToValue(m_textCtrl->GetValue(), &textValue) )
    {
        if (textValue > m_max)
            textValue = m_max;
        else if (textValue < m_min)
            textValue = m_min;
    }
    else // text contents is not a valid number at all
    {
        // replace its contents with the last valid value
        textValue = m_value;
    }

    // we must always set the value here, even if it's equal to m_value, as
    // otherwise we could be left with an out of range value when leaving the
    // text control and the current value is already m_max for example
    return DoSetValue(textValue, sendEvent);
}

// ----------------------------------------------------------------------------
// changing value and range
// ----------------------------------------------------------------------------

wxString ibSpinCtrlGenericBase::GetTextValue() const
{
    return m_textCtrl ? m_textCtrl->GetValue() : wxString();
}

void ibSpinCtrlGenericBase::SetValue(const wxString& text)
{
    wxCHECK_RET( m_textCtrl, wxT("invalid call to ibSpinCtrl::SetValue") );

    double val;
    if ( DoTextToValue(text, &val) && InRange(val) )
    {
        DoSetValue(val, SendEvent_None);
    }
    else // not a number at all or out of range
    {
        m_value = m_min;

        m_textCtrl->ChangeValue(text);
        m_textCtrl->SelectAll();
    }
}

double ibSpinCtrlGenericBase::AdjustAndSnap(double val) const
{
    if ( val < m_min )
        val = m_min;
    if ( val > m_max )
        val = m_max;

    if ( m_snap_to_ticks && (m_increment != 0) )
    {
        double snap_value = val / m_increment;

        if (wxFinite(snap_value)) // FIXME what to do about a failure?
        {
            if ((snap_value - floor(snap_value)) < (ceil(snap_value) - snap_value))
                val = floor(snap_value) * m_increment;
            else
                val = ceil(snap_value) * m_increment;
        }
    }

    return val;
}

bool ibSpinCtrlGenericBase::DoSetValue(double val, SendEvent sendEvent)
{
    wxCHECK_MSG( m_textCtrl, false, wxT("invalid call to ibSpinCtrl::SetValue") );

    val = AdjustAndSnap(val);

    wxString str(DoValueToText(val));

    if ((val != m_value) || (str != m_textCtrl->GetValue()))
    {
        if ( !DoTextToValue(str, &m_value ) )    // wysiwyg for textctrl
            m_value = val;

        switch ( sendEvent )
        {
            case SendEvent_None:
                m_textCtrl->ChangeValue(str);
                break;

            case SendEvent_Text:
                m_textCtrl->SetValue(str);
                break;
        }

        m_textCtrl->SelectAll();
        m_textCtrl->DiscardEdits();
        return true;
    }

    return false;
}

double ibSpinCtrlGenericBase::AdjustToFitInRange(double value) const
{
    if (value < m_min)
        value = HasFlag(wxSP_WRAP) ? m_max : m_min;
    if (value > m_max)
        value = HasFlag(wxSP_WRAP) ? m_min : m_max;

    return value;
}

void ibSpinCtrlGenericBase::DoSetRange(double min, double max)
{
    // Negative values in the range are allowed only if base == 10
    if ( !ibSpinCtrlImpl::IsBaseCompatibleWithRange(min, max, GetBase()) )
    {
        return;
    }

    if ( min != m_min || max != m_max )
        m_textCtrl->InvalidateBestSize();

    m_min = min;
    if ( m_value < m_min )
        DoSetValue(m_min, SendEvent_None);
    m_max = max;
    if ( m_value > m_max )
        DoSetValue(m_max, SendEvent_None);

    ResetTextValidator();
}

void ibSpinCtrlGenericBase::DoSetIncrement(double inc)
{
    m_increment = inc;
}

void ibSpinCtrlGenericBase::SetSnapToTicks(bool snap_to_ticks)
{
    m_snap_to_ticks = snap_to_ticks;
    DoSetValue(m_value, SendEvent_None);
}

void ibSpinCtrlGenericBase::SetSelection(long from, long to)
{
    wxCHECK_RET( m_textCtrl, wxT("invalid call to ibSpinCtrl::SetSelection") );

    m_textCtrl->SetSelection(from, to);
}

//-----------------------------------------------------------------------------
// ibSpinCtrl
//-----------------------------------------------------------------------------

// SEAM vs wx: its class info lived in src/common/spinctrlcmn.cpp, with the native ports'
wxIMPLEMENT_DYNAMIC_CLASS(ibSpinCtrl, ibControl);

bool ibSpinCtrl::SetBase(int base)
{
    // Currently we only support base 10 and 16. We could add support for base
    // 8 quite easily but wxMSW doesn't support it natively so don't bother.
    if ( base != 10 && base != 16 )
        return false;

    if ( base == m_base )
        return true;

    // For negative values in the range only base == 10 is allowed
    if ( !ibSpinCtrlImpl::IsBaseCompatibleWithRange(m_min, m_max, base) )
        return false;

    // Update the current control contents to show in the new base: be careful
    // to call DoTextToValue() before changing the base...
    double val;
    const bool hasValidVal = DoTextToValue(m_textCtrl->GetValue(), &val);

    m_base = base;

    m_textCtrl->InvalidateBestSize();
    ResetTextValidator();

    // ... but DoValueToText() after doing it.
    if ( hasValidVal )
        m_textCtrl->ChangeValue(DoValueToText(val));

    return true;
}

void ibSpinCtrl::DoSendEvent()
{
    wxSpinEvent event( wxEVT_SPINCTRL, GetId());
    event.SetEventObject( this );
    event.SetPosition(GetValue());
    event.SetString(m_textCtrl->GetValue());
    GetEventHandler()->ProcessEvent( event );
}

bool ibSpinCtrl::DoTextToValue(const wxString& text, double *val)
{
    long lval;
    if ( !text.ToLong(&lval, GetBase()) )
        return false;

    *val = static_cast<double>(lval);

    return true;
}

wxString ibSpinCtrl::DoValueToText(double val)
{
    switch ( GetBase() )
    {
        case 16:
            return ibSpinCtrlImpl::FormatAsHex(static_cast<long>(val), GetMax());

        default:
            wxFAIL_MSG( wxS("Unsupported spin control base") );
            wxFALLTHROUGH;

        case 10:
            return wxString::Format("%ld", static_cast<long>(val));
    }
}

void ibSpinCtrl::ResetTextValidator()
{
#if wxUSE_VALIDATORS
    if ( GetBase() == 10 )
    {
        ibIntegerValidator<int> validator;
        validator.SetRange(GetMin(), GetMax());
        m_textCtrl->SetValidator(validator);
    }
    else // == 16
    {
        ibTextValidator validator(wxFILTER_XDIGITS);
        m_textCtrl->SetValidator(validator);

    }
#endif // wxUSE_VALIDATORS
}

//-----------------------------------------------------------------------------
// ibSpinCtrlDouble
//-----------------------------------------------------------------------------

wxIMPLEMENT_DYNAMIC_CLASS(ibSpinCtrlDouble, ibSpinCtrlGenericBase);

bool
ibSpinCtrlDouble::Create(wxWindow *parent,
                         wxWindowID id,
                         const wxString& value,
                         const wxPoint& pos,
                         const wxSize& size,
                         long style,
                         double min, double max, double initial,
                         double inc,
                         const wxString& name)
{
    DoSetDigits(ibSpinCtrlImpl::DetermineDigits(inc));

    return ibSpinCtrlGenericBase::Create(parent, id, value, pos, size,
                                         style, min, max, initial,
                                         inc, name);
}

void ibSpinCtrlDouble::DoSendEvent()
{
    wxSpinDoubleEvent event( wxEVT_SPINCTRLDOUBLE, GetId());
    event.SetEventObject( this );
    event.SetValue(m_value);
    event.SetString(m_textCtrl->GetValue());
    GetEventHandler()->ProcessEvent( event );
}

bool ibSpinCtrlDouble::DoTextToValue(const wxString& text, double *val)
{
    return ibNumberFormatter::FromString(text, val);
}

wxString ibSpinCtrlDouble::DoValueToText(double val)
{
    return ibNumberFormatter::ToString(val, m_digits);
}

void ibSpinCtrlDouble::SetIncrement(double inc)
{
    if ( inc == m_increment )
        return;

    DoSetIncrement(inc);

    const unsigned digits = ibSpinCtrlImpl::DetermineDigits(inc);

    // We don't decrease the number of digits here, as this is unnecessary and
    // could be undesirable, but we do increase it if the current number is not
    // high enough to show the numbers without losing precision.
    if ( digits > m_digits )
        DoSetDigitsAndUpdate(digits);
}

void ibSpinCtrlDouble::SetDigits(unsigned digits)
{
    wxCHECK_RET( digits <= ibSpinCtrlImpl::SPINCTRLDBL_MAX_DIGITS,
                 "too many digits for wxSpinCtrlDouble" );

    if ( digits == m_digits )
        return;

    DoSetDigitsAndUpdate(digits);
}

void ibSpinCtrlDouble::DoSetDigitsAndUpdate(unsigned digits)
{
    DoSetDigits(digits);

    ResetTextValidator();
    m_textCtrl->InvalidateBestSize();

    DoSetValue(m_value, SendEvent_None);
}

void ibSpinCtrlDouble::DoSetDigits(unsigned digits)
{
    m_digits = digits;
}

void ibSpinCtrlDouble::ResetTextValidator()
{
#if wxUSE_VALIDATORS
    ibFloatingPointValidator<double> validator(m_digits);
    validator.SetRange(m_min, m_max);
    m_textCtrl->SetValidator(validator);
#endif // wxUSE_VALIDATORS
}

//-----------------------------------------------------------------------------
// ibSpinCtrlBase: FORKED from src/common/spinctrlcmn.cpp
//-----------------------------------------------------------------------------

#if wxUSE_ACCEL

bool
ibSpinCtrlBase::ClaimsKeyBeforeAccelerator(const wxKeyEvent& event,
                                           int WXUNUSED(command)) const
{
    return wxTextEntryBase::IsUsedForEditing(event);
}

#endif // wxUSE_ACCEL

#endif // wxUSE_SPINCTRL
