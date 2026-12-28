#include "visualHostClient.h"

#include <functional>

#include <wx/fdrepdlg.h>   // wxEVT_FIND — Find, handed on to the active control

#include "frmclient/mainFrame/mainFrame.h"
#include "frmclient/visualView/visualHostClientPages.h"   // ibVisualHostPagesBar — the strip over an object's form

// ----------------------------------------------------------------------------
// ibFormVisualCommandProcessor
// ----------------------------------------------------------------------------

bool ibFormVisualCommandProcessor::Undo()
{
	m_document.DoCommand(ibProtocol::ibFrame::ibCommand::Undo);
	return true;
}

bool ibFormVisualCommandProcessor::Redo()
{
	m_document.DoCommand(ibProtocol::ibFrame::ibCommand::Redo);
	return true;
}

bool ibFormVisualCommandProcessor::CanUndo() const
{
	return m_document.IsCommandEnabled(ibProtocol::ibFrame::ibCommand::Undo);
}

bool ibFormVisualCommandProcessor::CanRedo() const
{
	return m_document.IsCommandEnabled(ibProtocol::ibFrame::ibCommand::Redo);
}

// ----------------------------------------------------------------------------
// ibVisualHostView
// ----------------------------------------------------------------------------

bool ibVisualHostView::OnCreate(ibFrontendDocument* doc, long flags)
{
	WatchFocus(true);
	// EVERY command passes by: which ids are the active control's is its view's to say.
	Bind(wxEVT_MENU, &ibVisualHostView::OnActiveControlCommand, this);
	// …and so does a choice on its toolbar (a sheet's Zoom): the toolbar's controls send wxEVT_CHOICE, not wxEVT_MENU.
	Bind(wxEVT_CHOICE, &ibVisualHostView::OnActiveControlCommand, this);
	// …and Find, as the doc manager hands it to the form's view (ibFrontendDocManager::OnFind).
	Bind(wxEVT_FIND, &ibVisualHostView::OnActiveControlCommand, this);
	Bind(wxEVT_FIND_NEXT, &ibVisualHostView::OnActiveControlCommand, this);

	return ibFrontendView::OnCreate(doc, flags);
}

bool ibVisualHostView::OnClose(bool deleteWindow)
{
	// The focus watch comes off before the window is let go.
	WatchFocus(false);
	return ibFrontendView::OnClose(deleteWindow);
}

// What a control prints as — ONE answer for both searches below: the view it holds prints it (a grid box
// prints as the spreadsheet document does, a text box as the text document), and a bare control prints
// nothing.
static ibPrintout* CreateControlPrintout(const ibValueFrame* control)
{
	ibFrontendView* const view = control->GetControlView();
	return view != nullptr ? view->OnCreatePrintout() : nullptr;
}

ibPrintout* ibVisualHostView::OnCreatePrintout()
{
	ibValueForm* const form = m_visualHost != nullptr ? m_visualHost->GetValueForm() : nullptr;
	if (form == nullptr)
		return nullptr;

	// ⭐ THE ACTIVE CONTROL FIRST: the cursor in a table's cell means that table.
	if (const ibValueFrame* const control = form->GetActiveControl()) {
		if (ibPrintout* const printout = CreateControlPrintout(control))
			return printout;
	}

	// …AND FAILING THAT, THE ONE THE FORM HAS. A report or a printed form holds a single table, and it
	// is what Print means wherever the cursor stands. With several, which one is meant is the person's
	// to say — by putting the cursor in it.
	ibPrintout* only = nullptr;
	int printable = 0;

	std::function<void(ibValueFrame*)> walk = [&](ibValueFrame* frame) {
		for (unsigned int idx = 0; idx < frame->GetChildCount(); idx++) {
			ibValueFrame* child = frame->GetChild(idx);
			if (ibPrintout* printout = CreateControlPrintout(child)) {
				if (printable++ == 0)
					only = printout;
				else
					delete printout;
			}
			walk(child);
		}
	};

	walk(form);

	if (printable == 1)
		return only;

	delete only;
	return nullptr;
}

//********************************************************************************************
//*                          The facade over the active control                              *
//********************************************************************************************

ibFrontendView* ibVisualHostView::GetActiveControlView() const
{
	const ibValueForm* const form = m_visualHost != nullptr ? m_visualHost->GetValueForm() : nullptr;
	const ibValueFrame* const control = form != nullptr ? form->GetActiveControl() : nullptr;
	return control != nullptr ? control->GetControlView() : nullptr;
}

#if wxUSE_MENUS
wxMenuBar* ibVisualHostView::CreateMenuBar() const
{
	if (ibFrontendView* view = GetActiveControlView())
		return view->CreateMenuBar();
	return nullptr;
}
#endif

void ibVisualHostView::OnCreateToolbar(ibAuiToolBar* toolbar)
{
	if (ibFrontendView* view = GetActiveControlView())
		view->OnCreateToolbar(toolbar);
}

void ibVisualHostView::OnActivateView(bool activate, ibFrontendView* WXUNUSED(activeView), ibFrontendView* deactiveView)
{
	if (ibFrontendView* view = GetActiveControlView())
		view->OnActivateView(activate, view, deactiveView);
}

void ibVisualHostView::WatchFocus(bool watch)
{
	wxWindow* const frame = dynamic_cast<wxWindow*>(GetFrame());
	if (frame == nullptr)
		return;

	if (watch)
		frame->Bind(wxEVT_CHILD_FOCUS, &ibVisualHostView::OnChildFocus, this);
	else
		frame->Unbind(wxEVT_CHILD_FOCUS, &ibVisualHostView::OnChildFocus, this);
}

// ⭐ THE ACTIVE CONTROL IS PUT WHERE THE FOCUS GOES — the host it went into is the one the person is in, and in it the
// first control of its form on the way from the focused window up. A focus outside every host (a menu, a toolbar, the
// preview, a cell's header) leaves both where they were. The chrome is rebuilt only when the view it comes from
// changes, and after the focus has settled.
void ibVisualHostView::OnChildFocus(wxChildFocusEvent& event)
{
	event.Skip();   // the focus goes where it was going; this only watches it

	wxWindow* const focus = wxWindow::FindFocus();
	if (ibVisualHostClient* const host = FindVisualHost(focus))
		m_visualHost = host;

	if (ibValueForm* const form = m_visualHost != nullptr ? m_visualHost->GetValueForm() : nullptr) {
		wxWindow* const frame = dynamic_cast<wxWindow*>(GetFrame());
		for (wxWindow* window = focus; window != nullptr && window != frame; window = window->GetParent()) {
			if (ibValueFrame* control = m_visualHost->GetObjectBase(window)) {
				form->SetActiveControl(control);
				break;
			}
		}
	}

	const ibFrontendView* const shown = GetActiveControlView();
	if (shown == m_shownControlView)
		return;

	m_shownControlView = shown;

	// The chrome, and the view it now comes from is ACTIVATED, as a document's view is when its tab is —
	// a grid box shows its sheet's properties in the inspector, as a spreadsheet document does.
	CallAfter([this]() {
		if (mainFrame != nullptr && GetFrame() != nullptr) {
			mainFrame->ActivateView(this, true);
			OnActivateView(true, this, nullptr);
		}
	});
}

// ⭐ THE FORM IS A FACADE over the view its active control holds. That view answers its own commands, LOCALLY —
// it hands nothing further up, since up is where the command came from. Anything else goes on its usual way.
//
// Save and Save as are asked of the document behind the control, as the desktop asks them — and here that document is
// a copy of the server's, which saves itself where it is kept: handed to the server. Then they go on to the form's
// document, which saves the server's (ibFormVisualDocument::Save) — after it, on the same road.
//
// Find, over a control with no view of its own (a table), is asked of its window: the control looks there itself.
void ibVisualHostView::OnActiveControlCommand(wxCommandEvent& event)
{
	ibFrontendView* const view = GetActiveControlView();
	if (view == nullptr) {
		const ibValueForm* const form = m_visualHost != nullptr ? m_visualHost->GetValueForm() : nullptr;
		const ibValueFrame* const control = form != nullptr ? form->GetActiveControl() : nullptr;
		wxWindow* const window = control != nullptr ? control->GetWindow() : nullptr;
		const bool find = event.GetEventType() == wxEVT_FIND || event.GetEventType() == wxEVT_FIND_NEXT;
		if (!find || window == nullptr || !window->GetEventHandler()->ProcessEventLocally(event))
			event.Skip();
		return;
	}

	if (event.GetId() == wxID_SAVE || event.GetId() == wxID_SAVEAS) {
		view->GetDocument()->Save();
		event.Skip();
		return;
	}

	if (!view->ProcessEventLocally(event))
		event.Skip();
}

// ----------------------------------------------------------------------------
// ibFormVisualEditView
// ----------------------------------------------------------------------------

bool ibFormVisualEditView::OnCreate(ibFrontendDocument* doc, long flags)
{
	// What the person does in the form goes to the server through the main window — a view that is no form, named by
	// its tab.
	const ibFormVisualDocument* const document = static_cast<ibFormVisualDocument*>(doc);
	m_visualHost = new ibVisualHostClient(*ibFrontendMainFrame::GetFrame(), m_viewFrame, document->GetTabId());

	if (document->IsEmbedded()) {
		// …beside its form's, out of sight until it is the tab shown (ShowInTab).
		m_visualHost->Hide();
		m_viewFrame->GetSizer()->Add(m_visualHost, 1, wxEXPAND);
		return ibVisualHostView::OnCreate(doc, flags);
	}

	m_pagesBar = new ibVisualHostPagesBar(m_viewFrame, [document](long long page) {
		ibProtocolNode args;
		if (page != 0)
			args.SetValue(ibProtocol::ibEvent::Page, page);
		document->Post(ibProtocol::ibEvent::ibKind::Page, args);
	});
	wxBoxSizer* const sizer = new wxBoxSizer(wxVERTICAL);
	sizer->Add(m_pagesBar, 0, wxEXPAND);
	sizer->Add(m_visualHost, 1, wxEXPAND);
	m_viewFrame->SetSizer(sizer);

	return ibVisualHostView::OnCreate(doc, flags);
}

bool ibFormVisualEditView::OnClose(bool deleteWindow)
{
	if (!ibVisualHostView::OnClose(deleteWindow))
		return false;

	// A page's window is its form's: the host goes, the window stays.
	if (m_pagesBar == nullptr && m_visualHost != nullptr) {
		m_visualHost->Destroy();
		m_visualHost = nullptr;
	}
	return true;
}

void ibFormVisualEditView::ShowHost(ibVisualHostClient* host, long long page)
{
	std::vector<ibVisualHostPagesBar::ibPage> pages;
	const ibProtocolNode tab = ibFrontendMainFrame::GetFrame()->FindTab(static_cast<ibFormVisualDocument*>(GetDocument())->GetTabId());
	for (const ibProtocolNode& shown : tab.FindChild(ibProtocol::ibFrame::ibTab::Pages).Children())
		pages.push_back({ shown.GetInt(ibProtocol::ibFrame::ibTab::Page), shown.GetString(ibProtocol::ibFrame::ibTab::Title),
			shown.GetBool(ibProtocol::ibFrame::ibTab::Enabled) });
	const bool strip = !pages.empty();
	const bool relaid = m_pagesBar->IsShown() != strip || !host->IsShown();
	m_pagesBar->SetPages(pages, page);
	if (!relaid)
		return;

	for (wxSizerItem* const item : m_viewFrame->GetSizer()->GetChildren()) {
		if (item->GetWindow() != m_pagesBar)
			item->Show(item->GetWindow() == host);
	}
	m_viewFrame->Layout();
}

void ibFormVisualEditView::Draw(const ibProtocolNode& view, const ibProtocolNode& patch)
{
	if (m_visualHost != nullptr)
		m_visualHost->Draw(view, patch);
}

// ----------------------------------------------------------------------------
// ibFormVisualDocument
// ----------------------------------------------------------------------------

ibFormVisualDocument::ibFormVisualDocument(long long tabId)
	: ibTabDocument(tabId)
{
}

void ibFormVisualDocument::DrawView(const ibProtocolNode& view, const ibProtocolNode& patch)
{
	if (ibFormVisualEditView* const formView = GetFirstView())
		formView->Draw(view, patch);
}

wxWindow* ibFormVisualDocument::GetChildDocumentWindow(const ibFrontendDocument* child) const
{
	// Whatever is opened under a form is a tab the server raised (ibFrontendMainFrame::DrawTabs).
	const ibFormVisualEditView* const formView = GetFirstView();
	return formView != nullptr && static_cast<const ibTabDocument*>(child)->GetPage() != 0 ? formView->GetFrame() : nullptr;
}

bool ibFormVisualDocument::IsShownInTab() const
{
	const ibFormVisualEditView* const formView = GetFirstView();
	const ibVisualHostClient* const host = formView != nullptr ? formView->GetVisualHost() : nullptr;
	return host != nullptr && host->IsShown();
}

void ibFormVisualDocument::ShowInTab()
{
	const ibFormVisualDocument* const form = IsEmbedded() ? static_cast<const ibFormVisualDocument*>(m_documentParent) : this;
	if (ibFormVisualEditView* const formView = form->GetFirstView())
		formView->ShowHost(GetFirstView()->GetVisualHost(), GetPage());
}

ibFormVisualEditView* ibFormVisualDocument::GetFirstView() const
{
	return static_cast<ibFormVisualEditView*>(ibFrontendDocument::GetFirstView());
}

wxCommandProcessor* ibFormVisualDocument::GetCommandProcessor() const
{
	// While the form's active control is a document of its own, the undo is that document's.
	const ibFormVisualEditView* const formView = GetFirstView();
	if (const ibFrontendView* const view = formView != nullptr ? formView->GetActiveControlView() : nullptr)
		return view->GetDocument()->GetCommandProcessor();
	return ibFrontendDocument::GetCommandProcessor();
}

wxCommandProcessor* ibFormVisualDocument::OnCreateCommandProcessor()
{
	return new ibFormVisualCommandProcessor(*this);
}

ibFrontendView* ibFormVisualDocument::DoCreateView()
{
	return new ibFormVisualEditView();
}

TAB_DOCUMENT_REGISTER(ibFormVisualDocument, ibProtocol::ibView::ibKind::Form)
