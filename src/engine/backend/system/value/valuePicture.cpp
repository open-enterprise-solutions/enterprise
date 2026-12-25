////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value picture 
////////////////////////////////////////////////////////////////////////////

#include "valuePicture.h"
#include "valueBinaryData.h"

//////////////////////////////////////////////////////////////////////

ibValuePicture::ibValuePicture(const ibPictureDescription& pictureDesc) :
	ibValue(ibValueTypes::TYPE_VALUE), m_pictureDesc(pictureDesc)
{
}

bool ibValuePicture::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;

	// Its bytes — read from a record, made by the script — or the file that holds them.
	ibValueBinaryData* data = nullptr;
	if (paParams[0]->ConvertToValue(data) && data != nullptr)
		return ibBackendPicture::LoadFromData(data->GetBuffer(), m_pictureDesc);
	return ibBackendPicture::LoadFromFile(
		paParams[0]->GetString(), m_pictureDesc);
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValuePicture, "StoragePicture", g_valuePictureCLSID);
