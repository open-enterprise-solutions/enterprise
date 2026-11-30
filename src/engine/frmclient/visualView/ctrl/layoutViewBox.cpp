////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the layout of a view - a row or a column (Box)
////////////////////////////////////////////////////////////////////////////

#include "layout.h"

#include "frmclient/visualView/labelGrid.h"   // ibLabelGrid::Add — a row or a column of titles

void ibLayoutViewBox::Create(wxWindow* /*parent*/, const ibProtocolNode& node)
{
	m_box = new wxBoxSizer(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Orient, wxVERTICAL)));
}

void ibLayoutViewBox::Update(const ibProtocolNode& node)
{
	m_box->SetOrientation(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Orient, m_box->GetOrientation())));
}

wxSizer* ibLayoutViewBox::GetSizer() const
{
	return m_box;
}

size_t ibLayoutViewBox::CollectLabelGrid(const ibValueFrame& layout, ibLabelGrid& grid, size_t column) const
{
	return grid.Add(layout, m_box->GetOrientation(), column);
}
