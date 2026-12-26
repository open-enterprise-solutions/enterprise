////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the layout of a view
////////////////////////////////////////////////////////////////////////////

#include "layout.h"

#include <algorithm>   // std::max — at least one column; std::min — what a grid's cells keep round them
#include <vector>      // the label columns of a grid's columns

#include "deskgui/typeconv.h"
#include "deskgui/univ/ctrl/staticBox.h"
#include "core/style/style.h"   // ibStyle::Platform — a Fill accent's ground in the light look
#include "frmclient/visualView/labelGrid.h"   // ibLabelGrid — what a layout holds, in the form's label columns

namespace {

// The form's ordinary gap — Single: half of it a side, in pixels, what a sizer item's border was by default before the
// gaps were the layout's.
constexpr int kGapSingle = 5;

// The box's accent for the layout's (ibProtocol::ibForm::ibProperty::ibLayoutAccent); one of a newer server this client
// does not know, a frame.
ibStaticBoxAccent AccentOf(const ibProtocolNode& node)
{
	switch (static_cast<ibProtocol::ibForm::ibProperty::ibLayoutAccent>(node.GetInt(ibProtocol::ibForm::ibProperty::Accent))) {
	case ibProtocol::ibForm::ibProperty::ibLayoutAccent::None:
		return ibStaticBoxAccent::None;
	case ibProtocol::ibForm::ibProperty::ibLayoutAccent::Weak:
		return ibStaticBoxAccent::Weak;
	case ibProtocol::ibForm::ibProperty::ibLayoutAccent::Fill:
		return ibStaticBoxAccent::Fill;
	default:
		return ibStaticBoxAccent::Strong;
	}
}

} // namespace

int ibLayoutGap(const ibProtocolNode& node, const char* spacing)
{
	switch (static_cast<ibProtocol::ibForm::ibProperty::ibSpacing>(node.GetInt(spacing))) {
	case ibProtocol::ibForm::ibProperty::ibSpacing::None:
		return 0;
	case ibProtocol::ibForm::ibProperty::ibSpacing::Half:
		return kGapSingle / 2;
	case ibProtocol::ibForm::ibProperty::ibSpacing::Double:
		return kGapSingle * 2;
	default:
		return kGapSingle;
	}
}

int ibLayoutGap(const ibProtocolNode& holder)
{
	const int along = ibOrientOf(holder);
	const int x = ibLayoutGap(holder, ibProtocol::ibForm::ibProperty::HorizontalSpacing);
	const int y = ibLayoutGap(holder, ibProtocol::ibForm::ibProperty::VerticalSpacing);
	return ibIsLayoutWrapped(holder) || along == 0 ? std::min(x, y) : along == wxHORIZONTAL ? x : y;
}

bool ibIsLayoutPlain(const ibProtocolNode& node)
{
	return node.GetType() == ibProtocol::ibForm::ibType::Layout &&
		node.GetInt(ibProtocol::ibForm::ibProperty::Accent) == static_cast<int>(ibProtocol::ibForm::ibProperty::ibLayoutAccent::None) &&
		node.FindChild(ibProtocol::ibForm::ibState::State).GetString(ibProtocol::ibForm::ibState::Title).IsEmpty() &&
		node.GetString(ibProtocol::ibForm::ibProperty::BackgroundColour).IsEmpty();
}

bool ibIsLayoutWrapped(const ibProtocolNode& node)
{
	return node.GetType() == ibProtocol::ibForm::ibType::Layout &&
		node.GetInt(ibProtocol::ibForm::ibProperty::Grouping) == static_cast<int>(ibProtocol::ibForm::ibProperty::ibLayoutGrouping::HorizontalWrap);
}

int ibOrientOf(const ibProtocolNode& holder)
{
	const wxString type = holder.GetType();
	if (type == ibProtocol::ibForm::ibType::Layout) {
		switch (static_cast<ibProtocol::ibForm::ibProperty::ibLayoutGrouping>(holder.GetInt(ibProtocol::ibForm::ibProperty::Grouping))) {
		case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::Horizontal:
		case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::HorizontalWrap:
			return wxHORIZONTAL;
		case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::Grid:
			return 0;
		default:
			return wxVERTICAL;
		}
	}
	if (type == ibProtocol::ibForm::ibType::Page || type == ibProtocol::ibForm::ibType::ClientForm)
		return static_cast<int>(holder.GetInt(ibProtocol::ibForm::ibProperty::Orient, wxVERTICAL));
	return 0;
}

void ibValueLayout::Create(wxWindow* parent, const ibProtocolNode& node)
{
	// The grouping and the accent are what it is built with: a new one builds the layout anew (the host's shape), never
	// turns this one.
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);
	m_box = new ibStaticBox(parent, wxID_ANY, state.GetString(ibProtocol::ibForm::ibState::Title));
	m_box->SetAccent(AccentOf(node));

	// The sizer of its grouping, the box in it — a grouping of a newer server this client does not know, a column.
	switch (static_cast<ibProtocol::ibForm::ibProperty::ibLayoutGrouping>(node.GetInt(ibProtocol::ibForm::ibProperty::Grouping))) {
	case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::Horizontal:
		m_sizer = new ibStaticBoxSizer<ibBoxSizer>(m_box, wxHORIZONTAL);
		break;
	case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::HorizontalWrap:
		m_lines = new ibStaticBoxSizer<ibWrapSizer>(m_box, wxHORIZONTAL);
		m_sizer = m_lines;
		break;
	case ibProtocol::ibForm::ibProperty::ibLayoutGrouping::Grid:
		m_cells = new ibStaticBoxSizer<wxGridSizer>(m_box, static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Rows)),
			static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Cols)), 0, 0);
		break;
	default:
		m_sizer = new ibStaticBoxSizer<ibBoxSizer>(m_box, wxVERTICAL);
		break;
	}
}

void ibValueLayout::Update(const ibProtocolNode& node)
{
	// A grid's rows and columns, and the gaps between its cells, a wrapping row's between its controls and its lines — a plain
	// one's whole; else the rest of each of its two over the least of them, which each keeps round it (the host's
	// PlaceChildren).
	const int x = ibLayoutGap(node, ibProtocol::ibForm::ibProperty::HorizontalSpacing);
	const int y = ibLayoutGap(node, ibProtocol::ibForm::ibProperty::VerticalSpacing);
	const int border = ibIsLayoutPlain(node) ? 0 : std::min(x, y);
	if (m_cells != nullptr) {
		m_cells->SetRows(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Rows)));
		m_cells->SetCols(static_cast<int>(node.GetInt(ibProtocol::ibForm::ibProperty::Cols)));
		m_cells->SetHGap(2 * (x - border));
		m_cells->SetVGap(2 * (y - border));
	}
	if (m_lines != nullptr) {
		m_lines->SetHGap(2 * (x - border));
		m_lines->SetVGap(2 * (y - border));
	}
	m_throughAlign = static_cast<ibProtocol::ibForm::ibProperty::ibThroughAlign>(
		node.GetInt(ibProtocol::ibForm::ibProperty::ThroughAlign));

	// Its least size is the sizer's — the box's own is not what the sizer asks (ibStaticBoxSizer::CalcMin); the box is its
	// window: its title, its look, whether it is enabled and shown — what is in it with it — and its tooltip: the State's,
	// which the server reads with the title in the person's language.
	GetSizer()->SetMinSize(typeConv::StringToSize(node.GetString(ibProtocol::ibForm::ibProperty::MinimumSize)));
	const wxString title = node.FindChild(ibProtocol::ibForm::ibState::State).GetString(ibProtocol::ibForm::ibState::Title);
	if (m_box->GetLabel() != title) {
		m_box->SetLabel(title);
		m_box->InvalidateBestSize();
	}
	UpdateWindow(m_box, node, GetPlatformBackground());
}

wxSizer* ibValueLayout::GetSizer() const
{
	if (m_cells != nullptr)
		return m_cells;
	return m_sizer;
}

wxWindow* ibValueLayout::GetChildParent() const
{
	return m_box;
}

void ibValueLayout::CollectLabelGrid(ibLabelGrid& grid, size_t column, int orient) const
{
	if (GetSizer() == nullptr)
		return;

	// Its ThroughAlign: Use — in the column it stands in; DontUse — in one of its own; Auto — in its own when it is a
	// column standing in a row, as columns side by side line up each their own.
	const bool apart = m_throughAlign == ibProtocol::ibForm::ibProperty::ibThroughAlign::DontUse ||
		(m_throughAlign == ibProtocol::ibForm::ibProperty::ibThroughAlign::Auto && orient == wxHORIZONTAL &&
			m_sizer != nullptr && m_sizer->GetOrientation() == wxVERTICAL);
	const size_t own = apart ? grid.AddColumn() : column;

	if (m_sizer != nullptr) {
		// …along its direction
		grid.Add(*this, m_sizer->GetOrientation(), own);
		return;
	}

	// …a grid's in the order the sizer lays them out, row by row: the cells of its first column in the column it stands
	// in, those of each other column one under another in a column of that one's own — side by side in their row
	const size_t cols = static_cast<size_t>(std::max(m_cells->GetEffectiveColsCount(), 1));
	std::vector<size_t> columns{ own };
	for (unsigned int idx = 0; idx < GetChildCount(); idx++) {
		const size_t cell = idx % cols;
		while (columns.size() <= cell)
			columns.push_back(grid.AddColumn());
		GetChild(idx)->CollectLabelGrid(grid, columns[cell], wxHORIZONTAL);
	}
}

wxColour ibValueLayout::GetPlatformBackground() const
{
	if (m_box == nullptr || m_box->GetAccent() != ibStaticBoxAccent::Fill)
		return wxNullColour;
	return typeConv::ColourToWxColour(std::get<ibColour>(ibStyle::Platform().Get(ibStyleItem::FieldBackground, ibStyleLook::Light)));
}

CONTROL_REGISTER(ibValueLayout, ibProtocol::ibForm::ibType::Layout)
