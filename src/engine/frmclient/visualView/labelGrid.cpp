////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the form's grid of label columns
////////////////////////////////////////////////////////////////////////////

#include "labelGrid.h"

#include <algorithm>   // std::max — where the furthest title of a column ends
#include <wx/sizer.h>  // wxSizerItem::IsShown — the first shown in a row
#include <wx/window.h>

#include "frmclient/visualView/ctrl/frame.h"   // ibValueFrame — a holder, what it holds

namespace {

// Where a window's left edge stands in a window it is drawn in, whatever stands between: a frame's box, a page.
int GetLeftIn(const wxWindow* window, const wxWindow* root)
{
	int left = 0;
	for (const wxWindow* step = window; step != nullptr && step != root; step = step->GetParent()) {
		left += step->GetPosition().x;
		const wxWindow* const parent = step->GetParent();
		if (parent != nullptr && parent != root)
			left += parent->GetClientAreaOrigin().x;
	}
	return left;
}

// The titles of a column ending at one x, where the furthest of them ends; one alone in it keeps its own width. False:
// they ended there already.
bool AlignColumn(const std::vector<ibLabelGrid::ibTitle*>& column, const wxWindow* root)
{
	std::vector<int> lefts;
	int end = 0;
	for (const ibLabelGrid::ibTitle* const title : column) {
		lefts.push_back(GetLeftIn(title->GetWindow(), root));
		end = std::max(end, lefts.back() + title->GetTitleExtent().x);
	}
	bool changed = false;
	for (size_t idx = 0; idx < column.size(); idx++) {
		const int width = column[idx]->GetTitleWidth();
		column[idx]->SetTitleWidth(column.size() < 2 ? wxDefaultCoord : end - lefts[idx]);
		changed = changed || column[idx]->GetTitleWidth() != width;
	}
	return changed;
}

} // namespace

void ibLabelGrid::Add(ibTitle& title, size_t column)
{
	if (m_columns.size() <= column)
		m_columns.resize(column + 1);
	m_columns[column].push_back(&title);
}

void ibLabelGrid::Add(const ibValueFrame& holder, int orient, size_t column)
{
	// In a row only the first shown stands in the column the row stands in: what follows it starts where it ends.
	bool first = true;
	for (unsigned int idx = 0; idx < holder.GetChildCount(); idx++) {
		const ibValueFrame* const child = holder.GetChild(idx);
		const wxSizerItem* const item = child->GetSizerItem();
		if (item != nullptr && !item->IsShown())
			continue;
		child->CollectLabelGrid(*this, orient == wxHORIZONTAL && !first ? AddColumn() : column, orient);
		first = false;
	}
}

size_t ibLabelGrid::AddColumn()
{
	m_columns.emplace_back();
	return m_columns.size() - 1;
}

void ibLabelGrid::Align(wxWindow* root, const std::function<void()>& layOut)
{
	// Each as wide first as its own title: so the first column stands where it stands, and a title alone in its column
	// keeps its own. One lined up below is given that width measured, not left to ask it: left so, a title measures its
	// text at every question the layouts put to it, a fifth of a studio's time over a form being edited (2026-12-23).
	for (const std::vector<ibTitle*>& column : m_columns) {
		for (ibTitle* const title : column)
			title->SetTitleWidth(column.size() < 2 ? wxDefaultCoord : title->GetTitleExtent().x);
	}

	// …then every column at once, and again while that left one out of line. What stands before a column in its row moves
	// the whole of it, not one title past another, so one pass is enough as a rule, and the next finds them in line. Laid out
	// for each column in turn, that was nearly half of what the client drew a form it opened in (2026-12-26, a sale of 52
	// controls). No more passes than columns.
	for (size_t pass = 0; pass < m_columns.size(); pass++) {
		layOut();
		if (!Align(root))
			return;
	}
	layOut();
}

bool ibLabelGrid::Align(const wxWindow* root)
{
	bool changed = false;
	for (const std::vector<ibTitle*>& column : m_columns)
		changed = AlignColumn(column, root) || changed;
	return changed;
}
