#include "propertyPicture.h"
#include "backend/propertyManager/property/variant/variantPicture.h"
#include "core/serialize/dataBuilder.h"   // ibDataValue — node value (Binary, transitional)

////////////////////////////////////////////////////////////////////////

ibVariant ibPropertyExternalPicture::CreateVariantData(const ibExternalPictureDescription& id)
{
	return ibVariant(new ibVariantExternalPicture(id));
}

////////////////////////////////////////////////////////////////////////

ibPicture ibPropertyExternalPicture::GetValueAsPicture() const
{
	return get_cell_variant<ibVariantExternalPicture>()->GetPicture();
}

const ibExternalPictureDescription& ibPropertyExternalPicture::GetValueAsPictureDesc() const
{
	return get_cell_variant<ibVariantExternalPicture>()->GetExternalPictureDesc();
}

ibGuid ibPropertyExternalPicture::GetValueAsVersion() const
{
	return get_cell_variant<ibVariantExternalPicture>()->GetPictureVersion();
}

void ibPropertyExternalPicture::SetValue(const ibExternalPictureDescription& val)
{
	m_propValue = CreateVariantData(val);
}

////////////////////////////////////////////////////////////////////////

bool ibPropertyExternalPicture::IsEmptyProperty() const {
	return get_cell_variant<ibVariantExternalPicture>()->IsEmptyPicture();
}

#include "backend/system/value/valuePicture.h"


//base property for "external picture"
// It holds the image itself: one of the engine's or of the application's is shown by naming it, and a copy would be a second image.
bool ibPropertyExternalPicture::SetDataValue(const ibValue& varPropVal)
{
	const ibPictureDescription& given = varPropVal.ConvertToType<ibValuePicture>()->GetPictureDesc();
	if (given.m_type != eFromFile)
		return false;
	SetValue(given.m_img_data);
	return true;
}

bool ibPropertyExternalPicture::GetDataValue(ibValue& pvarPropVal) const
{
	pvarPropVal = ibValue::CreateObjectValue<ibValuePicture>(GetValueAsPictureDesc());
	return true;
}

bool ibPropertyExternalPicture::ReadNodeValue(const ibDataValue& value)
{
	// Read whole, then set: the cell is a new value, with a version of its own — never written in place.
	ibExternalPictureDescription read;
	if (!ibExternalPictureDescriptionMemory::ReadNode(value, read))
		return false;
	SetValue(read);
	return true;
}

bool ibPropertyExternalPicture::WriteNodeValue(ibDataValue& value) const
{
	return ibExternalPictureDescriptionMemory::WriteNode(value, GetValueAsPictureDesc());
}