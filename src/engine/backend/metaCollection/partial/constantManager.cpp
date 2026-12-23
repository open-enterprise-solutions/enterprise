////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : constants manager
////////////////////////////////////////////////////////////////////////////

#include "constantManager.h"


#include "backend/metaData.h"
#include "backend/objCtor.h"

ibClassId ibValueManagerDataObjectConstant::GetClassType() const
{
	return m_metaObject->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

ibString ibValueManagerDataObjectConstant::GetClassName() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

ibString ibValueManagerDataObjectConstant::GetString() const
{
	return m_metaObject->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_Manager);
}

enum Func {
	enSet = 0,
	enGet
};

void ibValueManagerDataObjectConstant::FillManagerMethods(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Set"), 1, ibT("Set(value : any)"));
	helper.AppendFunc(ibT("Get"), ibT("Get()"));
}

bool ibValueManagerDataObjectConstant::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	ibValuePtr<ibValueRecordDataObjectConstant> recordDataObjectValue(m_metaObject->CreateRecordDataObjectValue());

	switch (lMethodNum)
	{
	case enSet:
		recordDataObjectValue->SetConstValue(*paParams[0]);
		return true;
	case enGet:
		pvarRetValue = recordDataObjectValue->GetConstValue();
		return true;
	}

	return false;
}