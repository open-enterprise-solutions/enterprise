// FORKED from the wx numeric validators (wxIntegerValidator -> ibIntegerValidator, wxFloatingPointValidator ->
// ibFloatingPointValidator, mechanical ib prefixes). wx's find their field as a wxTextCtrl or a wxComboBox only, so
// on the library's field they asserted and filtered nothing; these find it as the library's text control.

/////////////////////////////////////////////////////////////////////////////
// Name:        src/common/valnum.cpp
// Purpose:     Numeric validator classes implementation
// Author:      Vadim Zeitlin based on the submission of Fulvio Senore
// Created:     2010-11-06
// Copyright:   (c) 2010 wxWidgets team
// Licence:     wxWindows licence
/////////////////////////////////////////////////////////////////////////////

// ============================================================================
// Declarations
// ============================================================================

// ----------------------------------------------------------------------------
// headers
// ----------------------------------------------------------------------------

// For compilers that support precompilation, includes "wx.h".
#include "wx/wxprec.h"


#include "deskgui/univ/numValidator.h"

#if wxUSE_VALIDATORS

#include "deskgui/univ/numFormatter.h"   // ibNumberFormatter - a number's text in the language's separators

#include <math.h>

// ============================================================================
// ibNumValidatorBase implementation
// ============================================================================

wxBEGIN_EVENT_TABLE(ibNumValidatorBase, wxValidator)
    EVT_CHAR(ibNumValidatorBase::OnChar)
    EVT_KILL_FOCUS(ibNumValidatorBase::OnKillFocus)
wxEND_EVENT_TABLE()

int ibNumValidatorBase::GetFormatFlags() const
{
    int flags = ibNumberFormatter::Style_None;
    if ( m_style & wxNUM_VAL_THOUSANDS_SEPARATOR )
        flags |= ibNumberFormatter::Style_WithThousandsSep;
    if ( m_style & wxNUM_VAL_NO_TRAILING_ZEROES )
        flags |= ibNumberFormatter::Style_NoTrailingZeroes;
    if ( m_style & wxNUM_VAL_SIGN_PLUS)
        flags |= ibNumberFormatter::Style_SignPlus;
    if ( m_style & wxNUM_VAL_SIGN_SPACE)
        flags |= ibNumberFormatter::Style_SignSpace;

    return flags;
}

void ibNumValidatorBase::SetWindow(wxWindow *win)
{
    wxValidator::SetWindow(win);

    // SEAM vs wx: the library's text control only - a combo box keeps its text in a child of its own
    if ( wxDynamicCast(m_validatorWindow, ibTextCtrl) )
        return;

    wxFAIL_MSG("Can only be used with ibTextCtrl");
}

ibTextCtrl *ibNumValidatorBase::GetTextEntry() const
{
    return wxDynamicCast(m_validatorWindow, ibTextCtrl);
}

void
ibNumValidatorBase::GetCurrentValueAndInsertionPoint(wxString& val,
                                                             int& pos) const
{
    ibTextCtrl * const control = GetTextEntry();
    if ( !control )
        return;

    val = control->GetValue();
    pos = control->GetInsertionPoint();

    long selFrom, selTo;
    control->GetSelection(&selFrom, &selTo);

    const long selLen = selTo - selFrom;
    if ( selLen )
    {
        // Remove selected text because pressing a key would make it disappear.
        val.erase(selFrom, selLen);

        // And adjust the insertion point to have correct position in the new
        // string.
        if ( pos > selFrom )
        {
            if ( pos >= selTo )
                pos -= selLen;
            else
                pos = selFrom;
        }
    }
}

bool ibNumValidatorBase::IsMinusOk(const wxString& val, int pos) const
{
    // We need to know if we accept negative numbers at all.
    if ( !CanBeNegative() )
        return false;

    // Minus is only ever accepted in the beginning of the string.
    if ( pos != 0 )
        return false;

    // And then only if there is no existing minus sign there.
    if ( !val.empty() && val[0] == '-' )
        return false;

    // Notice that entering '-' can make our value invalid, for example if
    // we're limited to -5..15 range and the current value is 12, then the
    // new value would be (invalid) -12. We consider it better to let the
    // user do this because perhaps he is going to press Delete key next to
    // make it -2 and forcing him to delete 1 first would be unnatural.
    //
    // TODO: It would be nice to indicate that the current control contents
    //       is invalid (if it's indeed going to be the case) once
    //       wxValidator supports doing this non-intrusively.
    return true;
}

void ibNumValidatorBase::OnChar(wxKeyEvent& event)
{
    // By default we just validate this key so don't prevent the normal
    // handling from taking place.
    event.Skip();

    if ( !m_validatorWindow )
        return;

    const wxUniChar ch = event.GetUnicodeChar();
    if ( ch == WXK_NONE )
    {
        // It's a character without any Unicode equivalent at all, e.g. cursor
        // arrow or function key, we never filter those.
        return;
    }

    if ( ch < WXK_SPACE || ch == WXK_DELETE )
    {
        // Allow ASCII control characters and Delete.
        return;
    }

    if ( event.GetModifiers() & ~wxMOD_SHIFT )
    {
        // Keys using modifiers other than Shift don't change the number, so
        // ignore them.
        return;
    }

    // Check if this character is allowed in the current state.
    wxString val;
    int pos;
    GetCurrentValueAndInsertionPoint(val, pos);

    // Minus is a special case because we can deal with it directly here, for
    // all the rest call the derived class virtual function.
    const bool ok = ch == '-' ? IsMinusOk(val, pos) : IsCharOk(val, pos, ch);
    if ( !ok )
    {
        if ( !wxValidator::IsSilent() )
            wxBell();

        // Do not skip the event in this case, stop handling it here.
        event.Skip(false);
    }
}

void ibNumValidatorBase::OnKillFocus(wxFocusEvent& event)
{
    event.Skip();

    ibTextCtrl * const control = GetTextEntry();
    if ( !control )
        return;

    // SEAM vs wx: the field found is a text control itself, its IsModified()/MarkDirty() at hand - wx cast once more
    // for them, as a combo's text entry has none
    const bool wasModified = control->IsModified();

    const wxString& value = control->GetValue();

    // If the control is currently empty and it hasn't been modified by the
    // user at all, leave it empty because just giving it focus and taking it
    // away again shouldn't change the value.
    if ( value.empty() && !wasModified )
        return;

    const wxString& valueNorm = NormalizeString(value);
    if ( control->GetValue() == valueNorm )
    {
        // Don't do anything at all if the value doesn't really change, even if
        // the control optimizes away the calls to ChangeValue() which don't
        // actually change it, it's easier to skip all the complications below
        // if we don't need to do anything.
        return;
    }

    control->ChangeValue(valueNorm);

    // When we changed the control value above, its "modified" status was reset
    // so we need to explicitly keep it marked as modified if it was so in the
    // first place.
    if ( wasModified )
        control->MarkDirty();
}

// ============================================================================
// ibIntegerValidatorBase implementation
// ============================================================================

wxString ibIntegerValidatorBase::ToString(LongestValueType value) const
{
    if ( CanBeNegative() )
    {
        return ibNumberFormatter::ToString(value, GetFormatFlags());
    }
    else
    {
        ULongestValueType uvalue = static_cast<ULongestValueType>(value);
        return ibNumberFormatter::ToString(uvalue, GetFormatFlags());
    }
}

bool
ibIntegerValidatorBase::FromString(const wxString& s,
                                   LongestValueType *value) const
{
    if ( CanBeNegative() )
    {
        return ibNumberFormatter::FromString(s, value);
    }
    else
    {
        // Parse as unsigned to ensure we don't accept minus sign here.
        ULongestValueType uvalue = 0;
        if ( !ibNumberFormatter::FromString(s, &uvalue) )
            return false;

        // This cast is lossless.
        *value = static_cast<LongestValueType>(uvalue);

        return true;
    }
}

bool
ibIntegerValidatorBase::IsCharOk(const wxString& val,
                                 int pos,
                                 wxChar ch) const
{
    // We only accept digits here (remember that '-' is taken care of by the
    // base class already).
    if ( ch < '0' || ch > '9' )
        return false;

    // And the value after insertion needs to be at least in the range
    // allowed on input.
    LongestValueType value;
    if ( !FromString(GetValueAfterInsertingChar(val, pos, ch), &value) )
        return false;

    return IsInInputRange(value);
}

// ============================================================================
// ibFloatingPointValidatorBase implementation
// ============================================================================

wxString ibFloatingPointValidatorBase::ToString(LongestValueType value) const
{
    // When using factor > 1 we're going to show more digits than are
    // significant in the real value, so decrease precision to account for it.
    int precision = m_precision;
    if ( precision && m_factor > 1 )
    {
        precision -= static_cast<int>(log10(static_cast<double>(m_factor)));
        if ( precision < 0 )
            precision = 0;
    }

    return ibNumberFormatter::ToString(value*m_factor,
                                       precision,
                                       GetFormatFlags());
}

bool
ibFloatingPointValidatorBase::FromString(const wxString& s,
                                         LongestValueType *value) const
{
    if ( !ibNumberFormatter::FromString(s, value) )
        return false;

    *value /= m_factor;

    return true;
}

bool
ibFloatingPointValidatorBase::IsCharOk(const wxString& val,
                                       int pos,
                                       wxChar ch) const
{
    const wxUniChar separator = ibNumberFormatter::GetDecimalSeparator();
    if ( ch == separator )
    {
        if ( val.find(separator) != wxString::npos )
        {
            // There is already a decimal separator, can't insert another one.
            return false;
        }

        // Prepending a separator before the minus sign isn't allowed.
        if ( pos == 0 && !val.empty() && val[0] == '-' )
            return false;

        // Otherwise always accept it, adding a decimal separator doesn't
        // change the number value and, in particular, can't make it invalid.
        // OTOH the checks below might not pass because strings like "." or
        // "-." are not valid numbers so parsing them would fail, hence we need
        // to treat it specially here.
        return true;
    }

    // Must be a digit then.
    if ( ch < '0' || ch > '9' )
        return false;

    // Check whether the value we'd obtain if we accepted this key passes some
    // basic checks.
    const wxString newval(GetValueAfterInsertingChar(val, pos, ch));

    LongestValueType value;
    if ( !FromString(newval, &value) )
        return false;

    // Also check that it doesn't have too many decimal digits.
    const size_t posSep = newval.find(separator);
    if ( posSep != wxString::npos && newval.length() - posSep - 1 > m_precision )
        return false;

    // Finally check whether it is at least in the range allowed on input.
    return IsInInputRange(value);
}

#endif // wxUSE_VALIDATORS
