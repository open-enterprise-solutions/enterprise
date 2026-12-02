////////////////////////////////////////////////////////////////////////////
//	Description : "PictureLib" global — the engine's pictures a script
//	              names, `PictureLib.<Name>`: the set the engine ships,
//	              the same for every application. Read only; a property
//	              is one picture, a StoragePicture of its description.
//	              The application's own are "PictureApplicationLib".
////////////////////////////////////////////////////////////////////////////

#include "moduleManager.h"

#include "core/pictureRegistry.h"                       // ibPictureRegistry — the engine's pictures, by name
#include "backend/system/value/valuePicture.h"          // ibValuePicture — what a property reads as

ibValueModuleManager::ibValuePictureLibUnit::ibValuePictureLibUnit() :
	ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true)
{
	m_members.Bind(this, &ibValuePictureLibUnit::FillMembers);
}

ibValueModuleManager::ibValuePictureLibUnit::~ibValuePictureLibUnit()
{
}

// The registered pictures alone (picturePredefined.cpp): a class's icon is its class's, not a picture of the library —
// taken with them, `Report`, `Table` and `Resource` were two pictures each and the second one no name reached.
void ibValueModuleManager::ibValuePictureLibUnit::FillMembers(ibMemberTable& helper) const
{
	for (const ibPictureEntry& entry : ibPictureRegistry::GetArrayPicture())
		helper.AppendProp(entry.m_name, true, false, ibNOT_FOUND);
}

//****************************************************************************
//*                              Override attribute                          *
//****************************************************************************

bool ibValueModuleManager::ibValuePictureLibUnit::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibString& name = GetPropName(lPropNum);
	for (const ibPictureEntry& entry : ibPictureRegistry::GetArrayPicture()) {
		if (stringUtils::IsSameAs(name, entry.m_name)) {
			pvarPropVal = ibValue::CreateObjectValue<ibValuePicture>(ibPictureDescription(entry.m_id));
			return true;
		}
	}

	return false;
}
