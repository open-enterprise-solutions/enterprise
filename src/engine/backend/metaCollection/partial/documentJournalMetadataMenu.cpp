////////////////////////////////////////////////////////////////////////////
//	Description : document journal metaData - menu
////////////////////////////////////////////////////////////////////////////

#include "documentJournal.h"
#include "backend/metaData.h"

// The journal's one module — offered here the way every kind with modules offers them.
bool ibValueMetaObjectDocumentJournal::CollectContextMenu(std::vector<ibMetaMenuItem>& items)
{
	items.emplace_back(ibMetaMenuKind::Module, ibT("ManagerModule"), _("Open manager module"), m_propertyManagerModule->GetMetaObject());
	return false;
}
