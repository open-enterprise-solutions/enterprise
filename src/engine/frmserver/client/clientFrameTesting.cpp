#include "clientFrameTesting.h"

#include "backend/metaCollection/metaObject.h"   // the scenarios' picture
#include "core/picturePredefined.h"

#include "frmserver/docView/docManagerTesting.h"
#include "frmserver/docView/templates/docViewScenarios.h"

ibClientFrameTesting::ibClientFrameTesting(ibSessionHolder&& holder, ibClientInstance* clientInstance)
	: ibClientFrame(std::move(holder), clientInstance)
{
	m_docManager = new ibDocManagerTesting;
}

void ibClientFrameTesting::OnCreate()
{
	SetTitle(ibString::Format(_("%s - testing"), GetTitle()));

	ibClientMenu administration;
	administration.Append(ibProtocol::ibSchema::ibKind::Scenarios, ibProtocol::ibSchema::ibCommand::Open, _("Testing"), g_metaScenarioCLSID);
	// …who is in the base while it is tested - the runs among them, each as the person it is run as - and what has been written down.
	if (IsSchemaAllowed(ibProtocol::ibSchema::ibKind::ActiveUser)) {
		administration.Append(ibProtocol::ibSchema::ibKind::ActiveUser, _("Active users"), g_picUserActiveCLSID);
		administration.Append(ibProtocol::ibSchema::ibKind::AuditLog, _("Registration journal"), g_picReportViewCLSID);
	}
	m_menu.AppendSubMenu(administration, _("Administration"));

	ibClientMenu tools;
	if (IsSchemaAllowed(ibProtocol::ibSchema::ibKind::McpServer))
		tools.Append(ibProtocol::ibSchema::ibKind::McpServer, _("Options..."), g_picComposerSettingsCLSID);
	tools.Append(ibProtocol::ibSchema::ibKind::Style, _("Theme..."), g_picParametersCLSID);   // the client's own window: nothing asked here
	m_menu.AppendSubMenu(tools, _("Tools"));

	ibClientMenu help;
	help.Append(ibProtocol::ibSchema::ibKind::About, _("About"), g_picInformationCLSID);
	m_menu.AppendSubMenu(help, _("Help"));
}

void ibClientFrameTesting::CreateStartupPage()
{
	// What this program is opened for: ahead of every other tab, and closed by nobody, as the workspace's start page.
	if (const ibScenarioListDocument* const list = ibScenarioListDocument::Show(); list != nullptr && list->GetFirstView() != nullptr)
		LockTab(list->GetFirstView()->GetDocChildFrame());
}

bool ibClientFrameTesting::AllowRun()
{
	namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
	if (IsSchemaAllowed(ibProtocol::ibSchema::ibKind::Scenarios))
		return true;
	ShowModalMessage(_("The scenarios are run by whoever may administer the data: they work as other people of the base."),
		ibString(), style::OK | style::Centre | style::IconError);
	return false;
}
