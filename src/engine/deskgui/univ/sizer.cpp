#include <wx/wxprec.h>

#include "deskgui/univ/sizer.h"

#include <climits>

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
// ibWrapSizer
// ----------------------------------------------------------------------------

std::vector<ibWrapSizer::ibLine> ibWrapSizer::BreakLines(int room) const
{
    std::vector<ibLine> lines;
    int left = 0;
    for ( wxSizerItem* const item : m_children )
    {
        if ( !item->IsShown() )
            continue;

        // the first of a line stands in it whether it fits or not: it would fit no better in the next
        const int major = GetSizeInMajorDir(item->GetMinSizeWithBorder());
        if ( lines.empty() || GetMajorGap() + major > left )
        {
            lines.emplace_back();
            left = room - major;
        }
        else
        {
            left -= GetMajorGap() + major;
        }
        lines.back().push_back(item);
    }
    return lines;
}

wxSize ibWrapSizer::CalcLine(const ibLine& line) const
{
    int major = GetMajorGap() * (static_cast<int>(line.size()) - 1), minor = 0;
    for ( const wxSizerItem* const item : line )
    {
        const wxSize least = item->GetMinSizeWithBorder();
        major += GetSizeInMajorDir(least);
        minor = wxMax(minor, GetSizeInMinorDir(least));
    }
    return SizeFromMajorMinor(major, minor);
}

wxSize ibWrapSizer::CalcLines(const std::vector<ibLine>& lines) const
{
    int major = 0, minor = lines.empty() ? 0 : GetMinorGap() * (static_cast<int>(lines.size()) - 1);
    for ( const ibLine& line : lines )
    {
        const wxSize least = CalcLine(line);
        major = wxMax(major, GetSizeInMajorDir(least));
        minor += GetSizeInMinorDir(least);
    }
    return SizeFromMajorMinor(major, minor);
}

std::vector<ibWrapSizer::ibLine> ibWrapSizer::FitLines(int minor) const
{
    // from one item to a line, longer by the least that takes one more item to some line
    std::vector<ibLine> lines = BreakLines(0);
    while ( lines.size() > 1 && GetSizeInMinorDir(CalcLines(lines)) > minor )
    {
        int room = INT_MAX;
        for ( size_t n = 0; n + 1 < lines.size(); n++ )
        {
            const int next = GetSizeInMajorDir(lines[n + 1].front()->GetMinSizeWithBorder());
            room = wxMin(room, GetSizeInMajorDir(CalcLine(lines[n])) + GetMajorGap() + next);
        }
        lines = BreakLines(wxMax(room, GetSizeInMajorDir(CalcLines(lines))));
    }
    return lines;
}

wxSize ibWrapSizer::CalcMin()
{
    for ( wxSizerItem* const item : m_children )
    {
        if ( item->IsShown() )
            item->CalcMin();
    }

    if ( m_direction == (m_orient ^ wxBOTH) )
        return CalcLines(FitLines(m_room));

    // as long as its longest item, so that a window made narrower breaks it again, and as high as its lines in the room it
    // has now
    const std::vector<ibLine> single = BreakLines(0);
    int minor = 0;
    if ( m_direction == m_orient )
    {
        minor = GetSizeInMinorDir(CalcLines(BreakLines(m_room)));
    }
    else
    {
        for ( const ibLine& line : single )
            minor = wxMax(minor, GetSizeInMinorDir(CalcLine(line)));
    }
    return SizeFromMajorMinor(GetSizeInMajorDir(CalcLines(single)), minor);
}

wxSize ibWrapSizer::CalcMinSizeFromKnownDirection(int direction, int size, int WXUNUSED(availableOtherDir))
{
    if ( m_children.empty() )
        return wxDefaultSize;

    m_direction = direction;
    m_room = size;

    // the least as whoever is made of this counts it - a box adds its borders (ibStaticBoxSizer) - and as long as its
    // lines are, not as its longest item
    wxSize least = CalcMin();
    if ( m_direction == m_orient )
    {
        SizeInMajorDir(least) += GetSizeInMajorDir(CalcLines(BreakLines(m_room)))
                                    - GetSizeInMajorDir(CalcLines(BreakLines(0)));
    }
    return least;
}

void ibWrapSizer::RepositionChildren(const wxSize& WXUNUSED(minSize))
{
    wxPoint at(m_position);
    for ( const ibLine& line : BreakLines(GetSizeInMajorDir(m_size)) )
    {
        // A line is a row for as long as it places its items: the row shares out what is left of it, and lines them up. An
        // item is this sizer's all the while, lent to the row and taken back, its window told so each way.
        ibBoxSizer row(m_orient);
        row.SetContainingWindow(m_containingWindow);
        for ( wxSizerItem* const item : line )
        {
            if ( item != line.front() )
                row.AddSpacer(GetMajorGap());
            if ( wxWindow* const window = item->GetWindow() )
                window->SetContainingSizer(nullptr);
            row.Add(item);
        }

        const int minor = GetSizeInMinorDir(CalcLine(line));
        row.SetDimension(at, SizeFromMajorMinor(GetSizeInMajorDir(m_size), minor));

        for ( wxSizerItem* const item : line )
        {
            row.GetChildren().DeleteObject(item);   // the list's node only
            if ( wxWindow* const window = item->GetWindow() )
            {
                window->SetContainingSizer(nullptr);
                window->SetContainingSizer(this);
            }
        }
        PosInMinorDir(at) += minor + GetMinorGap();
    }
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
