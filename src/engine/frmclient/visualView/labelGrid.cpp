////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the form's grid of label columns
////////////////////////////////////////////////////////////////////////////

#include "labelGrid.h"

#include <algorithm>   // std::max — the widest of a column
#include <optional>    // the field before in a row, if any
#include <utility>     // std::pair — …its column and its place there
#include <wx/sizer.h>  // wxSizerItem::GetProportion — a row stretching a field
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

size_t ibLabelGrid::Add(ibTitle& title, size_t column)
{
	if (m_columns.size() <= column)
		m_columns.resize(column + 1);
	m_columns[column].push_back({ &title, false });
	return 1;
}

size_t ibLabelGrid::Add(const ibValueFrame& holder, int orient, size_t column)
{
	// A column: what it holds stands in the column it stands in, as many taken as the widest of it needs.
	if (orient != wxHORIZONTAL) {
		size_t taken = 0;
		for (unsigned int idx = 0; idx < holder.GetChildCount(); idx++)
			taken = std::max(taken, holder.GetChild(idx)->CollectLabelGrid(*this, column));
		return taken;
	}

	// A row: a field is followed by the next that takes a column — unless the row stretches it, giving it its width.
	size_t next = column;
	std::optional<std::pair<size_t, size_t>> before;   // the field before: its column and its place in it
	for (unsigned int idx = 0; idx < holder.GetChildCount(); idx++) {
		const ibValueFrame* const child = holder.GetChild(idx);
		const size_t at = next < m_columns.size() ? m_columns[next].size() : 0;
		const size_t width = child->CollectLabelGrid(*this, next);
		if (width == 0)
			continue;
		if (before.has_value())
			m_columns[before->first][before->second].followed = true;
		before.reset();
		// …a field itself: the title it put is its own window's, not one of a layout's in it
		const wxSizerItem* const item = child->GetSizerItem();
		if (m_columns[next].size() > at && m_columns[next][at].title->GetWindow() == child->GetWindow() &&
			(item == nullptr || item->GetProportion() == 0))
			before.emplace(next, at);
		next += width;
	}
	return next - column;
}

void ibLabelGrid::Align(wxWindow* root, const std::function<void()>& layOut)
{
	// Each as it asks first, its own title and frame: so the first column stands where it stands.
	for (const std::vector<ibCell>& column : m_columns) {
		for (const ibCell& cell : column) {
			cell.title->SetTitleWidth(wxDefaultCoord);
			cell.title->SetFrameWidth(wxDefaultCoord);
		}
	}

	std::vector<int> lefts;
	for (const std::vector<ibCell>& column : m_columns) {
		if (column.empty())
			continue;
		layOut();

		lefts.clear();
		int end = 0, frame = 0;
		for (const ibCell& cell : column) {
			lefts.push_back(GetLeftIn(cell.title->GetWindow(), root));
			end = std::max(end, lefts.back() + cell.title->GetTitleExtent().x);
			if (cell.followed)
				frame = std::max(frame, cell.title->GetWindow()->GetSize().x - cell.title->GetTitleWidth());
		}
		for (size_t idx = 0; idx < column.size(); idx++) {
			column[idx].title->SetTitleWidth(end - lefts[idx]);
			if (column[idx].followed)
				column[idx].title->SetFrameWidth(frame);
		}
	}
}
