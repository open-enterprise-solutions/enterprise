#include "docManagerTesting.h"

#include "core/fileKind.h"
#include "frmserver/docView/templates/docViewScenarios.h"
#include "frmserver/schema/testing/scenarios.h"

ibDocManagerTesting::ibDocManagerTesting()
	: ibDocManager()
{
	AddDocTemplate<ibScenarioListDocument, ibScenariosView>(g_metaScenarioCLSID,
		ibTRANSLATE("Testing"), ibEmptyString, ibEmptyString, _("Scenarios Doc"), _("Scenarios View"), ibTEMPLATE_INVISIBLE);
	AddDocTemplate<ibScenarioFileDocument, ibScenariosView>(g_metaScenarioCLSID, ibTRANSLATE("External scenario"), ibFileMask(ibFileKind::Scenario), ibFileExtension(ibFileKind::Scenario), _("Scenario Doc"), _("Scenario View"), ibTEMPLATE_VISIBLE | ibTEMPLATE_ONLY_OPEN);
	RegisterSchema(ibProtocol::ibSchema::ibKind::Scenarios, std::make_unique<ibSchemaScenarios>());
}
