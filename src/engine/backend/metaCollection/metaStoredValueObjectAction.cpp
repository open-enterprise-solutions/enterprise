#include "metaStoredValueObject.h"

enum
{
	eDefActionAndClose = 1,
	eSave,
};


ibValueRecordDataObjectConstant::ibStandardCommandSet ibValueRecordDataObjectConstant::GetStandardCommands(const ibFormType& formType)
{
	ibStandardCommandSet catalogActions(this);
	catalogActions.AddAction(ibT("SaveAndClose"), _("Save and close"), g_picSaveCLSID, true, eDefActionAndClose).SetDefault(true);
	catalogActions.AddAction(ibT("Save"), _("Save"), g_picSaveCLSID, true, eSave);
	return catalogActions;
}

void ibValueRecordDataObjectConstant::CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm)
{
	switch (lNumAction)
	{
	case eDefActionAndClose:
		if (SetConstValue(m_constValue))
			srcForm->CloseForm();
		break;
	case eSave: 
		SetConstValue(m_constValue); 
		break;
	}
}