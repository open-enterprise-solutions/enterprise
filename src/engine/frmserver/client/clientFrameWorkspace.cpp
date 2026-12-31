#include "clientFrameWorkspace.h"

#include "backend/appData.h"
#include "backend/metadataApplication.h"   // the application the start page is the metaobject's of
#include "backend/moduleManager/moduleManager.h"
#include "backend/session/session.h"
#include "core/picturePredefined.h"   // the assistant's picture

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
	const bool fullTextSearchAllowed = IsSchemaAllowed(ibProtocol::ibSchema::ibKind::FullTextSearch);
	if (activeUserAllowed || assistantAllowed || fullTextSearchAllowed) {
		ibClientMenu administration;
		if (activeUserAllowed) {
			administration.Append(ibProtocol::ibSchema::ibKind::ActiveUser, _("Active users"));
			administration.AppendSeparator();
			administration.Append(ibProtocol::ibSchema::ibKind::AuditLog, _("Registration journal"));
		}
		if (fullTextSearchAllowed) {
			if (activeUserAllowed)
				administration.AppendSeparator();
			administration.Append(ibProtocol::ibSchema::ibKind::FullTextSearch, _("Full-text search index..."));
		}
		if ((activeUserAllowed || fullTextSearchAllowed) && assistantAllowed)
			administration.AppendSeparator();
		if (assistantAllowed) {
			ibClientMenu::Item& assistant = administration.Append(ibProtocol::ibSchema::ibKind::Assistant, ibProtocol::ibSchema::ibCommand::Open,
				_("Assistant window"));
			assistant.picture = g_picAssistantCLSID;
		}
		m_menu.AppendSubMenu(administration, _("Administration"));
	}

	ibClientMenu tools;
	tools.Append(ibProtocol::ibSchema::ibKind::Search, _("Find in data..."));
	tools.AppendSeparator();
	tools.Append(ibProtocol::ibSchema::ibKind::Debugging, _("Options..."));
	tools.Append(ibProtocol::ibSchema::ibKind::Style, _("Theme..."));   // the client's own window: nothing asked here
	m_menu.AppendSubMenu(tools, _("Tools"));

	ibClientMenu help;
	help.Append(ibProtocol::ibSchema::ibKind::About, _("About"));
	m_menu.AppendSubMenu(help, _("Help"));
}

bool ibClientFrameWorkspace::AllowRun()
{
	ibValueModuleManagerRuntimeApplication* const manager = GetSession()->GetManagerModule();
	return manager != nullptr && manager->StartMainModule();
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
