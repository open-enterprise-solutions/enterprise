////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the layout of a view - cells of one size (Grid)
////////////////////////////////////////////////////////////////////////////

#include "layout.h"

#include <algorithm>   // std::max — the columns its cells take (CollectLabelGrid)

void ibLayoutViewGrid::Create(wxWindow* /*parent*/, const ibProtocolNode& node)
{
	m_grid = new wxGridSizer(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Rows)),
		static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Cols)), 0, 0);
}

void ibLayoutViewGrid::Update(const ibProtocolNode& node)
{
	m_grid->SetRows(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Rows)));
	m_grid->SetCols(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Cols)));
}

wxSizer* ibLayoutViewGrid::GetSizer() const
{
	return m_grid;
}

size_t ibLayoutViewGrid::CollectLabelGrid(const ibValueFrame& layout, ibLabelGrid& grid, size_t column) const
{
	// …in the order the sizer lays them out, row by row: a cell with no caption takes no column, as a row's item with
	// none takes none
	const size_t cols = static_cast<size_t>(std::max(m_grid->GetEffectiveColsCount(), 1));
	size_t taken = 0;
	for (unsigned int idx = 0; idx < layout.GetChildCount(); idx++) {
		const size_t cell = column + idx % cols;
		const size_t width = layout.GetChild(idx)->CollectLabelGrid(grid, cell);
		if (width != 0)
			taken = std::max(taken, cell - column + width);
	}
	return taken;
}
