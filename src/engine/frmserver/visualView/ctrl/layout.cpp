#include "layout.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)

namespace {

// Shown — and a layout, with something shown in it: one with nothing shown takes no room a layout above stretches by.
bool IsShown(const ibValueFrame& control)
{
	if (!control.IsVisible())
		return false;
	if (control.GetComponentType() != COMPONENT_TYPE_SIZER)
		return true;
	for (unsigned int idx = 0; idx < control.GetChildCount(); idx++) {
		const ibValueFrame* const child = control.GetChild(idx);
		if (child != nullptr && IsShown(*child))
			return true;
	}
	return false;
}

} // namespace

//****************************************************************************
//*                                Layout                                    *
//****************************************************************************

ibValueLayout::ibValueLayout() : ibValueControl()
{
	// The frame owns the layout's place in the sizer above, attached: its properties are the layout's.
	m_sizerItem = std::make_unique<ibSizerItem>(this);
	AttachPropertyObject(m_sizerItem.get());
}

ibString ibValueLayout::GetControlTitle() const
{
	if (!m_propertyTitle->IsEmptyProperty())
		return m_propertyTitle->GetValueAsTranslateString();

	return ibValueControl::GetControlTitle();
}

void ibValueLayout::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	// How it lays out and stands out, its font and colours are the schema's: the client reads them off the properties
	// as saved. The title and the tooltip are resolved here into the user's language; a layout the feature options of
	// this base make unavailable is not shown, whatever its own Visible says.
	state.SetValue(ibProtocol::ibForm::ibState::Title, m_propertyTitle->GetValueAsTranslateString());
	state.SetValue(ibProtocol::ibForm::ibState::Tooltip, m_propertyTooltip->GetValueAsTranslateString());
	state.SetValue(ibProtocol::ibForm::ibState::Enabled, m_propertyEnabled->GetValueAsBoolean());
	state.SetValue(ibProtocol::ibForm::ibState::Visible, IsVisible());
	// …and the room it takes in the holder it stands in, decided here for every client
	const ibValueFrame* const holder = GetParent();
	state.SetValue(ibProtocol::ibForm::ibState::Stretch, GetStretch(holder != nullptr ? holder->GetOrient() : 0));
}

bool ibValueLayout::IsVisible() const
{
	return m_propertyVisible->GetValueAsBoolean() && IsAvailable();
}

ibOrientation ibValueLayout::GetOrient() const
{
	switch (m_propertyGrouping->GetValueAsEnum()) {
	case ibLayoutGrouping_Horizontal:
	case ibLayoutGrouping_HorizontalWrap:
		return ibOrientation_Horizontal;
	case ibLayoutGrouping_Grid:
		return static_cast<ibOrientation>(0);
	default:
		return ibOrientation_Vertical;
	}
}

int ibValueLayout::GetAutoStretch(int along) const
{
	// Across the holder whatever it holds; along it where something shown in it takes the room along it too — asked
	// along the holder's axis all the way down: a column in a row of fields fills the row across, which is no room the
	// row takes down the form. Asked of its stretch first, so a button's command is resolved (IsVisible) only where it
	// would count.
	int inside = 0;
	for (unsigned int idx = 0; idx < GetChildCount(); idx++) {
		const ibValueFrame* const child = GetChild(idx);
		if (child == nullptr)
			continue;
		const int stretch = child->GetStretch(along);
		if ((stretch & along) != 0 && IsShown(*child))
			inside |= stretch;
	}
	return ((ibOrientation_Horizontal | ibOrientation_Vertical) & ~along) | (inside & along);
}

void ibValueLayout::OnPropertyRefresh()
{
	ibValueControl::OnPropertyRefresh();

	const bool grid = m_propertyGrouping->GetValueAsEnum() == ibLayoutGrouping_Grid;
	HideProperty(m_propertyRows, !grid);
	HideProperty(m_propertyCols, !grid);
}

//**********************************************************************************
//*                                    Data										   *
//**********************************************************************************

bool ibValueLayout::ReadData(const ibDataNode& node)
{
	m_propertyGrouping->SetNodeValue(node.GetProperty(m_propertyGrouping->GetName()));
	m_propertyAccent->SetNodeValue(node.GetProperty(m_propertyAccent->GetName()));
	m_propertyTitle->SetNodeValue(node.GetProperty(m_propertyTitle->GetName()));
	m_propertyRows->SetNodeValue(node.GetProperty(m_propertyRows->GetName()));
	m_propertyCols->SetNodeValue(node.GetProperty(m_propertyCols->GetName()));
	m_propertyMinSize->SetNodeValue(node.GetProperty(m_propertyMinSize->GetName()));
	m_propertyHorizontalSpacing->SetNodeValue(node.GetProperty(m_propertyHorizontalSpacing->GetName()));
	m_propertyVerticalSpacing->SetNodeValue(node.GetProperty(m_propertyVerticalSpacing->GetName()));
	m_propertyThroughAlign->SetNodeValue(node.GetProperty(m_propertyThroughAlign->GetName()));
	m_propertyFont->SetNodeValue(node.GetProperty(m_propertyFont->GetName()));
	m_propertyFG->SetNodeValue(node.GetProperty(m_propertyFG->GetName()));
	m_propertyBG->SetNodeValue(node.GetProperty(m_propertyBG->GetName()));
	m_propertyTooltip->SetNodeValue(node.GetProperty(m_propertyTooltip->GetName()));
	m_propertyEnabled->SetNodeValue(node.GetProperty(m_propertyEnabled->GetName()));
	m_propertyVisible->SetNodeValue(node.GetProperty(m_propertyVisible->GetName()));

	if (!m_sizerItem->ReadData(node))
		return false;

	return ibValueControl::ReadData(node);
}

bool ibValueLayout::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyGrouping->GetName(), m_propertyGrouping->GetNodeValue());
	node.SetProperty(m_propertyAccent->GetName(), m_propertyAccent->GetNodeValue());
	node.SetProperty(m_propertyTitle->GetName(), m_propertyTitle->GetNodeValue());
	node.SetProperty(m_propertyRows->GetName(), m_propertyRows->GetNodeValue());
	node.SetProperty(m_propertyCols->GetName(), m_propertyCols->GetNodeValue());
	node.SetProperty(m_propertyMinSize->GetName(), m_propertyMinSize->GetNodeValue());
	node.SetProperty(m_propertyHorizontalSpacing->GetName(), m_propertyHorizontalSpacing->GetNodeValue());
	node.SetProperty(m_propertyVerticalSpacing->GetName(), m_propertyVerticalSpacing->GetNodeValue());
	node.SetProperty(m_propertyThroughAlign->GetName(), m_propertyThroughAlign->GetNodeValue());
	node.SetProperty(m_propertyFont->GetName(), m_propertyFont->GetNodeValue());
	node.SetProperty(m_propertyFG->GetName(), m_propertyFG->GetNodeValue());
	node.SetProperty(m_propertyBG->GetName(), m_propertyBG->GetNodeValue());
	node.SetProperty(m_propertyTooltip->GetName(), m_propertyTooltip->GetNodeValue());
	node.SetProperty(m_propertyEnabled->GetName(), m_propertyEnabled->GetNodeValue());
	node.SetProperty(m_propertyVisible->GetName(), m_propertyVisible->GetNodeValue());

	if (!m_sizerItem->WriteData(node))
		return false;

	return ibValueControl::WriteData(node);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

CONTROL_TYPE_REGISTER(ibValueLayout, "Layout", "Sizer", g_controlLayoutCLSID);
