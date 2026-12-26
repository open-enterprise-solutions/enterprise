#include "notebook.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)
#include "form.h"
#include "frmserver/visualView/visualHost.h"   // IsStudioHost, CreateControl — the studio's new notebook gets its first page

//***********************************************************************************
//*                                 Value Notebook                                  *
//***********************************************************************************

ibValueNotebook::ibValueNotebook() : ibValueWindow(), m_activePage(nullptr)
{
	m_members.Bind(this, &ibValueNotebook::FillControlMembers);
}

//***********************************************************************************
//*                                 Special Notebook func                           *
//***********************************************************************************

void ibValueNotebook::AddNotebookPage(ibVisualHost* host)
{
	ibASSERT(m_formOwner);

	// Named, numbered and put on the notebook by the form (NewObject), then built as the studio's add builds one.
	ibValueFrame* newNotebookPage = m_formOwner->NewObject(g_controlNotebookPageCLSID, this);
	if (newNotebookPage != nullptr)
		host->CreateControl(newNotebookPage, true);
}

void ibValueNotebook::OnCreated(ibVisualHost* host, bool firstCreated)
{
	if (host->IsStudioHost() && GetChildCount() == 0
		&& firstCreated) {
		ibValueNotebook::AddNotebookPage(host);
	}
}

//***********************************************************************************
//*                                  Update                                         *
//***********************************************************************************

ibValueNotebookPage* ibValueNotebook::GetActivePage() const
{
	// A page taken off the notebook (hidden, or switched off by the feature options) leaves the
	// selection on the first page that is still on it.
	if (m_activePage != nullptr && m_activePage->IsVisible())
		return m_activePage;
	for (unsigned int i = 0; i < GetChildCount(); i++) {
		ibValueNotebookPage* child = dynamic_cast<ibValueNotebookPage*>(GetChild(i));
		if (child != nullptr && child->IsVisible())
			return child;
	}
	return nullptr;
}

void ibValueNotebook::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	ibValueWindow::OnUpdate(state, host);

	ibValueNotebookPage* selectedPage = GetActivePage();
	const ibFormId activePage = selectedPage != nullptr ? selectedPage->GetControlId() : ibFormId();
	if (m_shownPage != activePage) {
		m_shownPage = activePage;
		++m_pageVersion;
	}
	state.SetValue(ibProtocol::ibForm::ibNotebook::ActivePage, activePage);
	state.SetValue(ibProtocol::ibForm::ibNotebook::Version, m_pageVersion);
}

//**********************************************************************************
//*                                   Data		                                   *
//**********************************************************************************

bool ibValueNotebook::ReadData(const ibDataNode& node)
{
	m_propertyOrient->SetNodeValue(node.GetProperty(m_propertyOrient->GetName()));

	//events
	m_eventOnPageChanged->SetNodeValue(node.GetProperty(m_eventOnPageChanged->GetName()));
	return ibValueWindow::ReadData(node);
}

bool ibValueNotebook::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertyOrient->GetName(), m_propertyOrient->GetNodeValue());

	//events
	node.SetProperty(m_eventOnPageChanged->GetName(), m_eventOnPageChanged->GetNodeValue());
	return ibValueWindow::WriteData(node);
}

//**********************************************************************************

// A method's data is its place on its binder's level, counted from 0 — this order IS FillControlMembers' order.
enum Func {
	enPages = 0,
	enActivePage,
	enSetActivePage,
};

void ibValueNotebook::FillControlMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Pages"), ibT("Pages()"));
	helper.AppendFunc(ibT("ActivePage"), ibT("ActivePage()"));
	helper.AppendFunc(ibT("SetActivePage"), 1, ibT("SetActivePage(page : NotebookPage)"));
}

#include "backend/system/value/valueMap.h"
#include "backend/backend_exception.h"   // a page that is not this notebook's, or is not shown, said

bool ibValueNotebook::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)       //method call
{
	switch (m_members.GetMethodData(lMethodNum, this, &ibValueNotebook::FillControlMembers))
	{
	case enPages:
	{
		ibValueStructure* structurePage = new ibValueStructure(true);
		for (unsigned int i = 0; i < GetChildCount(); i++) {
			ibValueNotebookPage* notebookPage = dynamic_cast<ibValueNotebookPage*>(GetChild(i));
			if (notebookPage) {
				structurePage->Insert(notebookPage->GetControlName(), ibValue(notebookPage));
			}
		}
#pragma message("nouverbe to nouverbe: needs more work!")
		pvarRetValue = structurePage;
		return true; 
	}
	case enActivePage:
		pvarRetValue = GetActivePage();
		return true;
	case enSetActivePage: {
		// ⭐ CODE SHOWS A PAGE (#881) — a form that remembers the page the person left open, a panel whose page a
		// switch chooses. A page of this notebook that is shown becomes the active one, as the person's click makes it,
		// in the next frame; OnPageChanged is the person's and is not raised. Another notebook's page, a value that is
		// no page, or a page hidden raises, naming it.
		ibValueNotebookPage* page = nullptr;
		if (!paParams[0]->ConvertToValue(page) || page->GetOwner() != this)
			ibBackendRuntimeException::Error(_("'%s' is not a page of '%s'"), paParams[0]->GetString(), GetControlName());
		if (!page->IsVisible())
			ibBackendRuntimeException::Error(_("The page '%s' of '%s' is not shown"), page->GetControlName(), GetControlName());
		m_activePage = page;
		return true;
	}
	}

	return ibValueWindow::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

CONTROL_TYPE_REGISTER(ibValueNotebook, "Pages", "Pages", g_controlNotebookCLSID);