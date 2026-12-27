////////////////////////////////////////////////////////////////////////////
//	Description : a text as a barcode, made by a script
////////////////////////////////////////////////////////////////////////////

#include "valueBarcode.h"
#include "valuePicture.h"   // the code handed over: a picture any picture's place takes

#include "backend/backend_exception.h"

// Order MUST match ibValueBarcode::Prop and ::Func - the number is the index into each table.
void ibValueBarcode_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(2, ibT("Barcode(type : BarcodeType, text : string)"));

	helper.AppendProp(ibT("Type"), true, false, ibNOT_FOUND);
	helper.AppendProp(ibT("Text"), true, false, ibNOT_FOUND);
	helper.AppendProp(ibT("ShowText"));
	helper.AppendProp(ibT("ErrorCorrection"));
	helper.AppendProp(ibT("Rotation"));

	helper.AppendFunc(ibT("GetPicture"), ibT("GetPicture()"));
}

ibValueBarcode::ibValueBarcode() : ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true) {}

bool ibValueBarcode::Init()
{
	ibBackendRuntimeException::Error(_("Barcode: the type and the text are said when the object is built - New Barcode(BarcodeType.EAN13, \"4820000000017\")"));
}

bool ibValueBarcode::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 2)
		return Init();
	m_barcode = ibBarcode(paParams[0]->ConvertToEnumValue<ibBarcodeType>(), paParams[1]->GetString());
	return true;
}

bool ibValueBarcode::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	switch (lPropNum) {
	case enShowText:
		m_barcode.ShowText(varPropVal.GetBoolean());
		return true;
	case enErrorCorrection:
		m_barcode.SetErrorCorrection(varPropVal.ConvertToEnumValue<ibBarcodeErrorCorrection>());
		return true;
	case enRotation:
		m_barcode.SetRotation(varPropVal.GetInteger());
		return true;
	}
	return false;
}

bool ibValueBarcode::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum) {
	case enType:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumBarcodeType>(m_barcode.GetType());
		return true;
	case enText:
		pvarPropVal = m_barcode.GetText();
		return true;
	case enShowText:
		pvarPropVal = m_barcode.IsTextShown();
		return true;
	case enErrorCorrection:
		pvarPropVal = ibValue::CreateEnumObject<ibValueEnumBarcodeErrorCorrection>(m_barcode.GetErrorCorrection());
		return true;
	case enRotation:
		pvarPropVal = m_barcode.GetRotation();
		return true;
	}
	return false;
}

bool ibValueBarcode::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** /*paParams*/, const long /*lSizeArray*/)
{
	switch (lMethodNum) {
	case enGetPicture: {
		ibPictureDescription picture;
		if (!ibBackendPicture::LoadFromData(m_barcode.CreatePicture().GetData(), picture))
			return false;
		const ibValuePtr<ibValuePicture> made(new ibValuePicture(picture));
		pvarRetValue = made;
		return true;
	}
	}
	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueBarcode, "Barcode", value_to_clsid("VL_BARC"));
ENUM_TYPE_REGISTER(ibValueEnumBarcodeType, "BarcodeType", enum_to_clsid("EN_BRCT"));
ENUM_TYPE_REGISTER(ibValueEnumBarcodeErrorCorrection, "BarcodeErrorCorrection", enum_to_clsid("EN_BREC"));
