////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the testing application's tab of scenarios
////////////////////////////////////////////////////////////////////////////

#include "docViewScenarioRun.h"

#include <wx/sizer.h>

#include "apptesting/mainFrame/scenariosWindow.h"

bool ibScenarioRunView::OnCreate(ibFrontendDocument* docBase, long flags)
{
	m_window = new ibScenariosWindow(m_viewFrame, wxStaticCast(docBase, ibScenarioRunDocument)->GetTabId());
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_window, 1, wxEXPAND);
	m_viewFrame->SetSizer(sizer);
	return ibFrontendView::OnCreate(docBase, flags);
}

TAB_DOCUMENT_REGISTER(ibScenarioRunDocument, ibProtocol::ibView::ibKind::ScenarioList)
