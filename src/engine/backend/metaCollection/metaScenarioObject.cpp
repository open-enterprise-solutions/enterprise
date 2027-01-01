////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : a scenario — the application's own tests
////////////////////////////////////////////////////////////////////////////

#include "metaScenarioObject.h"

#include "core/serialize/dataBuilder.h"

void ibValueMetaObjectScenario::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Object) {
		list.SetDefaultProcedure(ibT("OnStart"), ibContentHelper::eProcedureHelper, {});
		list.SetDefaultProcedure(ibT("OnFinish"), ibContentHelper::eProcedureHelper, {});
	}
}

bool ibValueMetaObjectScenario::CollectContextMenu(std::vector<ibMetaMenuItem>& items)
{
	items.emplace_back(ibMetaMenuKind::Module, ibT("ScenarioModule"), _("Open scenario module"),
		m_propertyScenarioModule->GetMetaObject(), 0, ID_METATREE_OPEN_MODULE);
	return false;
}

//***********************************************************************
//*                             lifecycle                               *
//***********************************************************************

bool ibValueMetaObjectScenario::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	return ibValueMetaObject::OnCreateMetaObject(metaData, flags) && (*m_propertyScenarioModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectScenario::OnLoadMetaObject(ibMetaData* metaData)
{
	return (*m_propertyScenarioModule)->OnLoadMetaObject(metaData) && ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectScenario::OnSaveMetaObject(int flags)
{
	return (*m_propertyScenarioModule)->OnSaveMetaObject(flags) && ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectScenario::OnDeleteMetaObject()
{
	return (*m_propertyScenarioModule)->OnDeleteMetaObject() && ibValueMetaObject::OnDeleteMetaObject();
}

bool ibValueMetaObjectScenario::OnBeforeRunMetaObject(int flags)
{
	return (*m_propertyScenarioModule)->OnBeforeRunMetaObject(flags) && ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectScenario::OnAfterRunMetaObject(int flags)
{
	return (*m_propertyScenarioModule)->OnAfterRunMetaObject(flags) && ibValueMetaObject::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectScenario::OnBeforeCloseMetaObject()
{
	return (*m_propertyScenarioModule)->OnBeforeCloseMetaObject() && ibValueMetaObject::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectScenario::OnAfterCloseMetaObject()
{
	return (*m_propertyScenarioModule)->OnAfterCloseMetaObject() && ibValueMetaObject::OnAfterCloseMetaObject();
}

bool ibValueMetaObjectScenario::ReadData(const ibDataNode& node)
{
	if (!ibValueMetaObject::ReadData(node))
		return false;
	m_propertyScenarioModule->SetNodeValue(node.GetProperty(m_propertyScenarioModule->GetName()));
	return true;
}

bool ibValueMetaObjectScenario::WriteData(ibDataNode& node) const
{
	if (!ibValueMetaObject::WriteData(node))
		return false;
	node.SetProperty(m_propertyScenarioModule->GetName(), m_propertyScenarioModule->GetNodeValue());
	return true;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectScenario, "Scenario", g_metaScenarioCLSID);
