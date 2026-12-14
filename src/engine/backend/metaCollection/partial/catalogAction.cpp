////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : catalog action
////////////////////////////////////////////////////////////////////////////

#include "catalog.h"

enum
{
	eDefActionAndClose = 1,
	eSave,
	eCopy,
	eGenerate, 
	eMarkAsDelete,
};

ibValueRecordDataObjectCatalog::ibStandardCommandSet ibValueRecordDataObjectCatalog::GetStandardCommands(const ibFormType &formType)
{
	ibStandardCommandSet catalogActions(this);
	catalogActions.AddAction(ibT("SaveAndClose"), _("Save and close"), g_picSaveCLSID, true, eDefActionAndClose).SetDefault(true);
	catalogActions.AddAction(ibT("Save"), _("Save"), g_picSaveCLSID, true, eSave);
	catalogActions.AddSeparator();
	catalogActions.AddAction(ibT("Generate"), _("Generate"), g_picGenerateCLSID, true, eGenerate).SetModify(false);   // creates a NEW object — doesn't modify THIS one
	catalogActions.AddSeparator();
	catalogActions.AddAction(ibT("Clone"), _("Clone"), g_picCloneCLSID, true, eCopy);
	return catalogActions;
}

void ibValueRecordDataObjectCatalog::CallAsAction(const ibActionId &action, ibBackendValueForm* srcForm)
{
	switch (action)
	{
	case eDefActionAndClose:
		if (WriteObject())
			srcForm->CloseForm();
		break;
	case eSave: WriteObject(); break;
	case eGenerate: Generate(); break;
	case eCopy: CopyObject(true); break;
	}
}
