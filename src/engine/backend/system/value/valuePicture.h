#ifndef __VALUE_PICTURE_H__
#define __VALUE_PICTURE_H__

#include "backend/compiler/value.h"
#include "backend/backend_picture.h"

constexpr ibClassId g_valuePictureCLSID = value_to_clsid("SY_PICTR");

//picture support
class BACKEND_API ibValuePicture : public ibValue {
	public:

	ibValuePicture(const ibPictureDescription& pictureDesc = ibPictureDescription(0));
	virtual bool Init(ibValue** paParams, const long lSizeArray);

	virtual bool IsEmpty() const {
		return m_pictureDesc.IsEmptyPicture();
	}

	// That it is a picture (Max, 2026-12-02) — it holds a picture and knows nothing of where it came from.
	virtual ibString GetString() const override { return ibT("Picture"); }

	const ibPictureDescription& GetPictureDesc() const { return m_pictureDesc; }

protected:

	ibPictureDescription m_pictureDesc;
};

#endif