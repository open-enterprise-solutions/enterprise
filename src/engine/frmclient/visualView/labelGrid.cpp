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

	// …then each column of more than one, in the order they were made: a column opened in a row stands after the one its
	// row stands in, so where it starts is where that one ends — laid out before it.
	std::vector<int> lefts;
	for (const std::vector<ibTitle*>& column : m_columns) {
		if (column.size() < 2)
			continue;
		layOut();

		lefts.clear();
		int end = 0;
		for (const ibTitle* const title : column) {
			lefts.push_back(GetLeftIn(title->GetWindow(), root));
			end = std::max(end, lefts.back() + title->GetTitleExtent().x);
		}
		for (size_t idx = 0; idx < column.size(); idx++)
			column[idx]->SetTitleWidth(end - lefts[idx]);
	}
}
