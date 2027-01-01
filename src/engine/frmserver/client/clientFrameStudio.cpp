#include "clientFrameStudio.h"

#include "backend/appData.h"
#include "backend/debugger/debugClient.h"
#include "backend/metadataApplication.h"
#include "backend/session/session.h"

#include "core/picturePredefined.h"   // the assistant's item's picture

#include "frmserver/docView/docManagerStudio.h"

#include "clientDebugger.h"

ibClientFrameStudio::ibClientFrameStudio(ibSessionHolder&& holder, ibClientInstance* clientInstance)
	: ibClientFrame(std::move(holder), clientInstance), m_metaTree(this)
{
	m_docManager = new ibDocManagerStudio;
}

ibClientFrameStudio::~ibClientFrameStudio()
{
	// RemoveBridge destroys it — the adapter owns what it holds.
	if (m_debugger != nullptr && debugClient != nullptr)
		debugClient->RemoveBridge(m_debugger);
}

void ibClientFrameStudio::OnCreate()
{
	InitializeDefaultMenu();

	ibSession* const session = GetSession();
	if (debugClient != nullptr && session != nullptr) {
		m_debugger = new ibClientDebugger(session->GetApplicationInstance(), GetClientInstance());
		debugClient->AddBridge(m_debugger);
	}
}

bool ibClientFrameStudio::AllowRun()
{
	ibMetaDataApplicationBase* const metaData = GetSession()->GetMetaData();
	if (metaData == nullptr || !metaData->AccessRight_Administration())
		return false;
	return m_metaTree.Load(std::static_pointer_cast<ibMetaDataApplicationBase>(metaData->shared_from_this()));
}

void ibClientFrameStudio::OnDraw(ibDataNode& state)
{
	m_metaTree.OnDraw(state.Child(ibProtocol::ibFrame::MetaData));
}

void ibClientFrameStudio::BackendError(const ibString& strFileName,
	const ibString& strDocPath, const long line,
	const ibString& strErrorMessage)
{
	// With its place: the client opens the module at the error when its line is double-clicked (the desktop's
	// ibOutputWindow).
	Message(strErrorMessage, ibStatusMessage::ibStatusMessage_Error, strFileName, strDocPath, line);
}

void ibClientFrameStudio::InitializeDefaultMenu()
{
	// File and Edit are the client's doc manager's. The studio's items stand whatever the rights; the schema's own
	// right switches its item off (as drawn).
	ibClientMenu administration;
	administration.Append(ibProtocol::ibSchema::ibKind::UserList, _("Users"));
	administration.Append(ibProtocol::ibSchema::ibKind::ActiveUser, _("Active users"));
	administration.AppendSeparator();
	administration.Append(ibProtocol::ibSchema::ibKind::AuditLog, _("Registration journal"));
	administration.AppendSeparator();
	administration.Append(ibProtocol::ibSchema::ibKind::WebAddress, _("Web addresses"));
	administration.AppendSeparator();
	administration.Append(ibProtocol::ibSchema::ibKind::Scenarios, ibProtocol::ibSchema::ibCommand::Open, _("Testing"));
	administration.AppendSeparator();
	administration.Append(ibProtocol::ibSchema::ibKind::Database, ibProtocol::ibSchema::ibCommand::Load, _("Restore database"));
	administration.Append(ibProtocol::ibSchema::ibKind::Database, ibProtocol::ibSchema::ibCommand::Save, _("Dump database"));
	administration.AppendSeparator();
	administration.Append(ibProtocol::ibSchema::ibKind::Database, ibProtocol::ibSchema::ibCommand::Clear, _("Clear database"));
	administration.AppendSeparator();
	ibClientMenu::Item& assistant = administration.Append(ibProtocol::ibSchema::ibKind::Assistant, ibProtocol::ibSchema::ibCommand::Open,
		_("Assistant window"));
	assistant.picture = g_picAssistantCLSID;
	m_menu.AppendSubMenu(administration, _("Administration"));

	ibClientMenu tools;
	tools.Append(ibProtocol::ibSchema::ibKind::McpServer, _("Options..."));
	tools.Append(ibProtocol::ibSchema::ibKind::Style, _("Theme..."));   // the client's own window: nothing asked here
	m_menu.AppendSubMenu(tools, _("Tools"));
}
