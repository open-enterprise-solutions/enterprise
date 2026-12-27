#include "static.h"
#include "backend/backend_picture.h"      // ibBackendPicture::SendPicture — the picture by its id
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)

//****************************************************************************
//*                               Picture                                    *
//****************************************************************************

void ibStaticViewPicture::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	if (!m_propertyPicture->IsEmptyProperty())
		state.SetValue(ibProtocol::ibForm::ibState::Picture, ibBackendPicture::SendPicture(m_propertyPicture->GetValueAsPictureDesc(), GetMetaData()));
}

bool ibStaticViewPicture::ReadData(const ibDataNode& node)
{
	m_propertyPicture->SetNodeValue(node.GetProperty(m_propertyPicture->GetName()));
	return true;
}

bool ibStaticViewPicture::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyPicture->GetName(), m_propertyPicture->GetNodeValue());
	return true;
}
