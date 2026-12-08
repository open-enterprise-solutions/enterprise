#include "docView.h"

#if wxUSE_DOC_VIEW_ARCHITECTURE

#include "frmclient/mainFrame/objinspect/objinspect.h"

void ibMetaDocument::SetActiveObject(ibPropertyObject* object)
{
	m_activeObject = object != nullptr ? object->weak_from_this() : std::weak_ptr<ibPropertyObject>();
}

void ibMetaView::Activate(bool activate)
{
	// The frame first — frozen until the work is done, so what changes in the inspector is shown once — and the view's own
	// (OnActivateView): a form editor's element, a module's object, a sheet's area.
	ibFrontendView::Activate(activate);

	ibObjectInspector* const inspector = objectInspector;
	if (inspector == nullptr)
		return;

	ibMetaDocument* const document = GetDocument();
	if (!activate) {
		if (document != nullptr)
			document->SetActiveObject(inspector->GetSelectedObject());
		inspector->SelectObject(nullptr);
	}
	else if (inspector->GetSelectedObject() == nullptr && document != nullptr) {
		const std::shared_ptr<ibPropertyObject> kept = document->GetActiveObject();
		inspector->SelectObject(kept.get());
	}
}

#endif // wxUSE_DOC_VIEW_ARCHITECTURE
