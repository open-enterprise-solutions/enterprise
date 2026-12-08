#ifndef _FRMCLIENT_DOC_VIEW_H__
#define _FRMCLIENT_DOC_VIEW_H__

/////////////////////////////////////////////////////////////////////////////
// Name:        frmclient/docView/docView.h
// Purpose:     the thin client's half of the doc/view: the metadata adapter
//              over the desktop's doc/view (deskgui/docview/docView.h).
/////////////////////////////////////////////////////////////////////////////

#include "deskgui/docview/docView.h"

#if wxUSE_DOC_VIEW_ARCHITECTURE

#include "frmclient/frmclient.h"   // FRMCLIENT_API
#include "frmclient/backend/metaCollection/metaObject.h"

#include <memory>

// ============================================================================
// THE METADATA DOCUMENT AND VIEW — the old desktop's ibMetaDocument / ibMetaView, as the
// documents copied from the desktop call them. A document's metaobject is the server's: the client's has none, and
// ConvertMetaObjectToType answers none.
// ============================================================================

class FRMCLIENT_API ibMetaDocument : public ibFrontendDocument {
public:

    ibMetaDocument() : m_metaObject(nullptr), m_childDoc(true) {}

    virtual ibValueMetaObject* GetMetaObject() const { return m_metaObject; }

    template <typename T>
    inline T* ConvertMetaObjectToType() {
        ibValueMetaObject* object = GetMetaObject();
        return object != nullptr ? object->ConvertToType<T>() : nullptr;
    }

    // What the inspector showed for it, held while another page is shown (ibMetaView::Activate) — a form's element, a
    // sheet's area, a tree's row. Held weakly: what has gone since is not shown again.
    void SetActiveObject(ibPropertyObject* object);
    std::shared_ptr<ibPropertyObject> GetActiveObject() const { return m_activeObject.lock(); }

    // Treats every metadata doc as "child" regardless of m_documentParent.
    virtual bool IsChildDocument() const override { return m_childDoc; }

protected:

    ibValueMetaObject* m_metaObject;	// current metadata object — none on the client
    bool m_childDoc;

private:

    std::weak_ptr<ibPropertyObject> m_activeObject;
};

class FRMCLIENT_API ibMetaView : public ibFrontendView {
public:

    ibMetaDocument* GetDocument() const {
        return dynamic_cast<ibMetaDocument*>(m_viewDocument);
    }

    // ⭐ THE PAGE LEFT, ITS DOCUMENT KEEPS WHAT THE INSPECTOR SHOWED AND THE INSPECTOR IS EMPTIED; THE PAGE COME BACK TO,
    // the view shows its own (OnActivateView) or the document what it kept — none: nothing. A view with nothing of its own
    // left the last page's on show — a tested form under the properties of the field selected in its editor (2026-12-08).
    virtual void Activate(bool activate) override;
    virtual void OnDraw(wxDC* WXUNUSED(dc)) override {}
};

#endif // wxUSE_DOC_VIEW_ARCHITECTURE

#endif // _FRMCLIENT_DOC_VIEW_H__
