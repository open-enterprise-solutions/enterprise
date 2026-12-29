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
	eRead,
};

ibValueRecordDataObjectCatalog::ibStandardCommandSet ibValueRecordDataObjectCatalog::GetStandardCommands(const ibFormType &formType)
{
	ibStandardCommandSet catalogActions(this);
	catalogActions.AddAction(ibT("SaveAndClose"), _("Save and close"), g_picSaveCLSID, true, eDefActionAndClose).SetDefault(true);
	catalogActions.AddAction(ibT("Save"), _("Save"), g_picSaveCLSID, true, eSave);
	catalogActions.AddSeparator();
	if (std::vector<ibCommandItem> commands; ibGetGenerationCommands(m_metaObject, commands))
		catalogActions.AddSubMenu(ibT("Generate"), _("Generate"), g_picGenerateCLSID, true, eGenerate, commands).SetModify(false).SetEnabled(!IsNewObject());   // creates a NEW object — doesn't modify THIS one
	catalogActions.AddSeparator();
	catalogActions.AddAction(ibT("Clone"), _("Clone"), g_picCloneCLSID, true, eCopy).SetModify(false).SetEnabled(m_metaObject->AccessRight_Write());   // a NEW one is made, for who may write it
	catalogActions.AddSeparator();
	catalogActions.AddAction(ibT("Read"), _("Read again"), g_picUndoCLSID, false, eRead).SetModify(false).SetEnabled(!IsNewObject());
	return catalogActions;
}

void ibValueRecordDataObjectCatalog::CallAsAction(const ibActionId &action, ibBackendValueForm* srcForm)
{
	switch (GetKindById(action))
	{
	case eDefActionAndClose:
		if (WriteObject())
			srcForm->CloseForm();
		break;
	case eSave: WriteObject(); break;
	case eCopy: CopyObject(true); break;
	case eRead: if (TryReadSource()) srcForm->UpdateForm(); break;
	case eGenerate: Generate(action); break;
	}
}
