////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : dataTool
////////////////////////////////////////////////////////////////////////////

#include "dataTool.h"

ibValueRecordDataObjectDataTool::ibStandardCommandSet ibValueRecordDataObjectDataTool::GetStandardCommands(const ibFormType &formType)
{
	return ibStandardCommandSet(this);
}

void ibValueRecordDataObjectDataTool::CallAsAction(const ibActionId &action, ibBackendValueForm *srcForm)
{
}