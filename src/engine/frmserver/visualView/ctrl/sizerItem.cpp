#include "frame.h"   // ibValueFrame — the control it answers as; sizerItem.h with it
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)
#include "form.h"


//**********************************************************************************
//*                          the place, as its control                             *
//**********************************************************************************

ibString ibSizerItem::GetClassName() const
{
	return m_control->GetClassName();
}

ibString ibSizerItem::GetObjectTypeName() const
{
	return m_control->GetObjectTypeName();
}

bool ibSizerItem::IsEditable() const
{
	return m_control->IsEditable();
}

const ibMetaData* ibSizerItem::GetMetaData() const
{
	return m_control->GetMetaData();
}

//**********************************************************************************
//*                                    Data										   *
//**********************************************************************************

bool ibSizerItem::ReadData(const ibDataNode& node)
{
	m_propertyHorizontalStretch->SetNodeValue(node.GetProperty(m_propertyHorizontalStretch->GetName()));
	m_propertyVerticalStretch->SetNodeValue(node.GetProperty(m_propertyVerticalStretch->GetName()));
	return true;
}

bool ibSizerItem::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyHorizontalStretch->GetName(), m_propertyHorizontalStretch->GetNodeValue());
	node.SetProperty(m_propertyVerticalStretch->GetName(), m_propertyVerticalStretch->GetNodeValue());
	return true;
}

//**********************************************************************************
//*                        the room it takes in its holder                          *
//**********************************************************************************

int ibSizerItem::GetStretch(int along) const
{
	// Auto asked once, and only where an axis says it: a layout's walks what it holds, and asked per axis the walk doubled
	// at every layout down
	const ibStretch horizontal = m_propertyHorizontalStretch->GetValueAsEnum();
	const ibStretch vertical = m_propertyVerticalStretch->GetValueAsEnum();
	const int automatic = horizontal == ibStretch_Auto || vertical == ibStretch_Auto ? m_control->GetAutoStretch(along) : 0;
	const auto axis = [automatic](ibStretch stretch, int one) {
		switch (stretch) {
		case ibStretch_Yes:
			return one;
		case ibStretch_No:
			return 0;
		default:
			return automatic & one;
		}
	};
	return axis(horizontal, ibOrientation_Horizontal) | axis(vertical, ibOrientation_Vertical);
}

bool ibSizerItem::IsResizable() const
{
	// Each axis asked along itself: a layout fills its holder across whatever it holds.
	return (GetStretch(ibOrientation_Horizontal) & ibOrientation_Horizontal) != 0 && (GetStretch(ibOrientation_Vertical) & ibOrientation_Vertical) != 0;
}

void ibSizerItem::OnUpdate(ibDataNode& state) const
{
	const ibValueFrame* const holder = m_control->GetParent();
	state.SetValue(ibProtocol::ibForm::ibState::Stretch, GetStretch(holder != nullptr ? holder->GetOrient() : 0));
	if (IsResizable())
		state.SetValue(ibProtocol::ibForm::ibState::Resizable, true);
}
