#include "clientChildFrame.h"
#include "clientFrame.h"

ibClientChildFrame::ibClientChildFrame(ibClientFrame* frame, std::int32_t id, ibDocument* doc, ibView* view, const ibString& title)
	: ibDocChildFrameAnyBase(doc, view), m_frame(frame), m_id(id), m_title(title)
{
}

ibClientChildFrame::~ibClientChildFrame()
{
	// The view and the document are gone by now (ibDocument::DeleteAllViews deletes both, and the frame
	// erases the tab only after it): forget them, so the base does not tell a freed view it lost its frame.
	m_childView = nullptr;
	m_childDocument = nullptr;
}

ibString ibClientChildFrame::GetTitle() const
{
	const ibDocument* const document = GetDocument();
	ibString title = document != nullptr && !document->GetTitle().IsEmpty() ? document->GetTitle() : m_title;
	// …and "*" while its document is modified — what the desktop's view put into its frame's label
	// (ibView::OnChangeFilename); the client shows the title as it is given.
	if (document != nullptr && document->IsModified())
		title += ibT("*");
	return title;
}

bool ibClientChildFrame::Show(bool show)
{
	if (!show || m_frame == nullptr)
		return false;
	return m_frame->ActivateTab(this);
}

bool ibClientChildFrame::Close(bool force)
{
	if (m_frame == nullptr)
		return false;
	// ⚠ THE DOCUMENT IS ASKED HERE, in the work of the close, and nowhere after: a form's BeforeClose and "save changes?"
	// wait for the person, and an answer comes only in the work. The views going at the end of the request
	// (DrainPendingCloses) ask nothing. Not when the frame itself closes its documents: nobody is there to answer.
	if (ibDocument* const document = GetDocument()) {
		if (document->IsClosing())
			return true;
		if (!m_frame->IsClosingWindow() && !document->CanClose(force))
			return false;
	}
	m_frame->MarkTabForClose(this);
	return true;
}
