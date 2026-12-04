#include <wx/wxprec.h>

#include "deskgui/univ/sizer.h"

// ----------------------------------------------------------------------------
// ibBoxSizer
// ----------------------------------------------------------------------------

wxSize ibBoxSizer::CalcMin()
{
    // wxBoxSizer::CalcMin's walk, every shown item's least added up along the sizer, whatever its proportion; the
    // proportions only counted, for the room past it (RepositionChildren)
    m_totalProportion = 0;
    wxSize minSize;
    for ( wxSizerItem* const item : m_children )
    {
        if ( !item->IsShown() )
            continue;

        const wxSize sizeMinThis = item->CalcMin();
        m_totalProportion += item->GetProportion();
        SizeInMajorDir(minSize) += GetSizeInMajorDir(sizeMinThis);

        // across, the widest
        if ( GetSizeInMinorDir(sizeMinThis) > GetSizeInMinorDir(minSize) )
            SizeInMinorDir(minSize) = GetSizeInMinorDir(sizeMinThis);
    }

    return minSize;
}

// ----------------------------------------------------------------------------
// ibBestSizeOf
// ----------------------------------------------------------------------------

namespace
{

// Whether the least asked now is the best (ibBestSizeOf) — on this thread, as wx's layout runs on it.
thread_local bool s_bestAsked = false;

} // namespace

bool ibBestSizeAsked()
{
    return s_bestAsked;
}

// The sizer counts itself, as at its least — a row's and a column's items added up, a box's borders and title, a grid's
// cells of one size, a row that wraps — its windows answering their best: no walk of its own here, which had to learn
// by casts what each sizer was (2026-12-04, Max).
wxSize ibBestSizeOf(wxSizer& sizer)
{
    const bool asked = s_bestAsked;
    s_bestAsked = true;
    const wxSize best = sizer.GetMinSize();
    s_bestAsked = asked;
    return best;
}
