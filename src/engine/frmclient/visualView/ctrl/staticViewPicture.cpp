////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a static of a view - a picture (Picture)
////////////////////////////////////////////////////////////////////////////

#include "static.h"
#include "pictureArea.h"

#include "frmclient/win/picture.h"   // ibProtocolPictureData - the picture by its id, as it is kept

void ibStaticViewPicture::Create(wxWindow* parent, const ibProtocolNode& /*node*/)
{
	m_area = new ibPictureArea(parent);
	m_area->EnableEnlarge();
}

void ibStaticViewPicture::Update(const ibProtocolNode& node)
{
	const ibProtocolNode state = node.FindChild(ibProtocol::ibForm::ibState::State);
	const wxString id = state.GetString(ibProtocol::ibForm::ibState::Picture);
	m_area->SetPicture(!id.IsEmpty() ? ibProtocolPictureData(id) : ibPicture(state.GetBinary(ibProtocol::ibForm::ibState::Picture)));
}

wxWindow* ibStaticViewPicture::GetWindow() const
{
	return m_area;
}
