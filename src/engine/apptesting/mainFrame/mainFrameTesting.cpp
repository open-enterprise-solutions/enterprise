////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the testing application's main window
////////////////////////////////////////////////////////////////////////////

#include "mainFrameTesting.h"

#include <wx/filename.h>

#include "apptesting/docManager/docViewScenarioRun.h"
#include "scenariosWindow.h"

ibFrontendMainFrameTesting::ibFrontendMainFrameTesting(std::unique_ptr<ibCommunicator> communicator,
	const wxString& user, const wxString& password, const wxString& title, const wxPoint& pos, const wxSize& size)
	: ibFrontendMainFrame(std::move(communicator), ibProtocol::ibLogin::ibMode::Testing, user, password, title, pos, size)
{
}

void ibFrontendMainFrameTesting::RunScenario(const wxString& scenario, const wxString& person)
{
	const bool isFile = wxFileName::FileExists(scenario);
	if (isFile)   // …as File - Open does, and its tab comes to the front
		m_docManager->CreateDocument(scenario, ibDOC_SILENT);
	if (const ibTabDocument* const document = FindDocument(GetActiveTab()))
		if (const ibScenarioRunView* const view = dynamic_cast<const ibScenarioRunView*>(document->GetFirstView()))
			view->GetWindow()->CallAfter(&ibScenariosWindow::RunAlone, isFile ? wxString() : scenario, person);
}
