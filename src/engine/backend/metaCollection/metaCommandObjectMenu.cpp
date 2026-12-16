////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : command metaobject menu
////////////////////////////////////////////////////////////////////////////

#include "metaCommandObject.h"
#include "backend/metaData.h"

bool ibValueMetaObjectCommand::CollectContextMenu(std::vector<ibMetaMenuItem>& items)
{
	if (ibValueMetaObjectManagerModule* module = m_propertyCommandModule->GetMetaObject())
		items.emplace_back(ibMetaMenuKind::Module, ibT("CommandModule"), _("Open command module"), module);
	return false;
}

