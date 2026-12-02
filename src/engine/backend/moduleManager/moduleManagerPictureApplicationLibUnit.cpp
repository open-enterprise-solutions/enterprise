////////////////////////////////////////////////////////////////////////////
//	Description : "PictureApplicationLib" global — the application's own
//	              pictures a script names, `PictureApplicationLib.<Name>`:
//	              its Picture objects, read off its metadata at every
//	              ask. Read only; a property is one picture, a
//	              StoragePicture of its description. The engine's are
//	              "PictureLib".
////////////////////////////////////////////////////////////////////////////

#include "moduleManager.h"
#include "backend/metaData.h"

#include "backend/metaCollection/metaPictureObject.h"   // ibValueMetaObjectPicture — what a property names
#include "backend/system/value/valuePicture.h"          // ibValuePicture — what a property reads as

ibValueModuleManager::ibValuePictureApplicationLibUnit::ibValuePictureApplicationLibUnit(ibMetaData* metaData) :
	ibValue(ibValueTypes::TYPE_VALUE, true), m_metaData(metaData)
{
}

ibValueModuleManager::ibValuePictureApplicationLibUnit::~ibValuePictureApplicationLibUnit()
{
}

//****************************************************************************
//*                              Override attribute                          *
//****************************************************************************

// The application's Picture objects are its root's children of that kind, so each question walks one row of the
// tree: a list kept here would be the stale one — read once, it missed every picture added after it.

long ibValueModuleManager::ibValuePictureApplicationLibUnit::FindProp(const ibString& strPropName) const
{
	if (m_metaData == nullptr)
		return ibNOT_FOUND;

	const std::vector<ibValueMetaObjectPicture*> pictures = m_metaData->GetAnyArrayObject<ibValueMetaObjectPicture>(g_metaPictureCLSID);
	for (size_t at = 0; at < pictures.size(); ++at)
		if (stringUtils::IsSameAs(pictures[at]->GetName(), strPropName))
			return (long)at;
	return ibNOT_FOUND;
}

long ibValueModuleManager::ibValuePictureApplicationLibUnit::GetNProps() const
{
	if (m_metaData == nullptr)
		return 0;
	return (long)m_metaData->GetAnyArrayObject<ibValueMetaObjectPicture>(g_metaPictureCLSID).size();
}

const ibString& ibValueModuleManager::ibValuePictureApplicationLibUnit::GetPropName(const long lPropNum) const
{
	static const ibString s_absent;
	if (m_metaData == nullptr || lPropNum < 0)
		return s_absent;

	const std::vector<ibValueMetaObjectPicture*> pictures = m_metaData->GetAnyArrayObject<ibValueMetaObjectPicture>(g_metaPictureCLSID);
	if (lPropNum >= (long)pictures.size())
		return s_absent;
	// A metaobject MAKES its name rather than holding it: it goes into this thread's one slot, as the metaobject
	// collection's does (metaObjectCollection.cpp), and every caller copies it on the spot.
	static thread_local ibString s_made;
	s_made = pictures[lPropNum]->GetName();
	return s_made;
}

bool ibValueModuleManager::ibValuePictureApplicationLibUnit::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_metaData == nullptr || lPropNum < 0)
		return false;

	const std::vector<ibValueMetaObjectPicture*> pictures = m_metaData->GetAnyArrayObject<ibValueMetaObjectPicture>(g_metaPictureCLSID);
	if (lPropNum >= (long)pictures.size())
		return false;

	pvarPropVal = ibValue::CreateObjectValue<ibValuePicture>(ibPictureDescription(pictures[lPropNum]->GetGuid()));
	return true;
}
