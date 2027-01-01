#include "clientFrameWorkspace.h"

#include "backend/appData.h"
#include "backend/metadataApplication.h"   // the application the start page is the metaobject's of
#include "backend/moduleManager/moduleManager.h"
#include "backend/session/session.h"
#include "core/picturePredefined.h"   // the items' pictures

#include "frmserver/docView/docManagerWorkspace.h"
#include "frmserver/docView/templates/docViewHomePage.h"

ibClientFrameWorkspace::ibClientFrameWorkspace(ibSessionHolder&& holder, ibClientInstance* clientInstance)
	: ibClientFrame(std::move(holder), clientInstance)
{
	m_docManager = new ibDocManagerWorkspace;
}

void ibClientFrameWorkspace::OnCreate()
{
	InitializeDefaultMenu();
}

void ibClientFrameWorkspace::InitializeDefaultMenu()
{
	// The runtime's menus a right closes are not there at all — the right is the schema's own.
	if (IsSchemaAllowed(ibProtocol::ibSchema::ibKind::AllFunctions)) {
		ibClientMenu operations;
		operations.Append(ibProtocol::ibSchema::ibKind::AllFunctions, _("All operations..."));
		m_menu.AppendSubMenu(operations, _("Operations"));
	}

	// The assistant stands last in Administration, as the studio's does, for whom the roles give it
	// (AccessRight_Assistant). Its window stands on the access running.
	const bool activeUserAllowed = IsSchemaAllowed(ibProtocol::ibSchema::ibKind::ActiveUser);
	const bool assistantAllowed = IsSchemaAllowed(ibProtocol::ibSchema::ibKind::McpServer);
	if (activeUserAllowed || assistantAllowed) {
		ibClientMenu administration;
		if (activeUserAllowed) {
			administration.Append(ibProtocol::ibSchema::ibKind::ActiveUser, _("Active users"), g_picUserActiveCLSID);
			administration.Append(ibProtocol::ibSchema::ibKind::AuditLog, _("Registration journal"), g_picReportViewCLSID);
		}
		if (activeUserAllowed && assistantAllowed)
			administration.AppendSeparator();
		if (assistantAllowed)
			administration.Append(ibProtocol::ibSchema::ibKind::Assistant, ibProtocol::ibSchema::ibCommand::Open, _("Assistant window"), g_picAssistantCLSID);
		m_menu.AppendSubMenu(administration, _("Administration"));
	}

	ibClientMenu tools;
	tools.Append(ibProtocol::ibSchema::ibKind::Debugging, _("Options..."), g_picComposerSettingsCLSID);
	tools.Append(ibProtocol::ibSchema::ibKind::Style, _("Theme..."), g_picParametersCLSID);   // the client's own window: nothing asked here
	m_menu.AppendSubMenu(tools, _("Tools"));

	ibClientMenu help;
	help.Append(ibProtocol::ibSchema::ibKind::About, _("About"), g_picInformationCLSID);
	m_menu.AppendSubMenu(help, _("Help"));
}

bool ibClientFrameWorkspace::AllowRun()
{
	ibValueModuleManagerRuntimeApplication* const manager = GetSession()->GetManagerModule();
	return manager != nullptr && manager->StartMainModule();
}

bool ibClientFrameWorkspace::AllowClose()
{
	ibValueModuleManagerRuntimeApplication* const manager = GetSession()->GetManagerModule();
	return manager == nullptr || manager->ExitMainModule();
}

void ibClientFrameWorkspace::CreateStartupPage()
{
	// WHAT OnStart OPENED STAYS IN FRONT: the page takes its place ahead of it among the tabs, and the person stands where the
	// application brought them - a cashier at the till.
	const ibDocManager* const documentManager = ibDocManager::GetDocumentManager();
	ibDocument* const opened = documentManager != nullptr ? documentManager->GetCurrentDocument() : nullptr;

	// The page is the application's: its metaobject is handed in from the application this client works in.
	if (const ibMetaDataApplicationBase* const metaData = GetSession()->GetMetaData())
		ibHomePageDocument::ShowHomePage(metaData->GetRootMetaObject());

	if (opened != nullptr)
		opened->Activate();
}
