#include "notebook.h"
#include "form.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode — an event's arguments
#include "backend/appData.h"

bool ibValueNotebook::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	switch (event) {
	case ibProtocol::ibEvent::ibKind::Page: OnPageChanged(args.GetValue<ibFormId>(ibProtocol::ibEvent::Page)); return true;
	case ibProtocol::ibEvent::ibKind::Move: OnEndDrag((unsigned int)args.GetValue<std::int32_t>(ibProtocol::ibEvent::Position)); return true;
	default:                  return ibValueWindow::OnClientEvent(event, args);
	}
}

bool ibValueNotebook::IsSubscribed(ibProtocol::ibEvent::ibKind event) const
{
	if (event == ibProtocol::ibEvent::ibKind::Page)
		return HasHandler(m_eventOnPageChanged) || HasHandler(ibT("refreshDisplay"));
	return ibValueWindow::IsSubscribed(event);
}

void ibValueNotebook::OnPageChanged(const ibFormId& pageId)
{
	ibValueNotebookPage* activePage = nullptr;
	for (unsigned int i = 0; i < GetChildCount(); i++) {
		ibValueNotebookPage* child = dynamic_cast<ibValueNotebookPage*>(GetChild(i));
		ibASSERT(child);
		if (child != nullptr && child->GetControlId() == pageId)
			activePage = child;
	}

	if (activePage == nullptr)
		return;
	m_shownPage = pageId;
	if (m_activePage == activePage)
		return;

	m_activePage = activePage;

	CallAsEvent(
		m_eventOnPageChanged, ibValue(m_activePage)
	);

	// …and the form's RefreshDisplay, the form drawn whole. With nothing to run on it the notebook alone is drawn.
	if (IsSubscribed(ibProtocol::ibEvent::ibKind::Page))
		m_formOwner->RefreshForm();
}

void ibValueNotebook::OnEndDrag(unsigned int position)
{
	// A form open in the studio keeps the page order it was designed with.
	if (!appData->StudioMode())
		ChangeChildPosition(m_activePage, position);
}
