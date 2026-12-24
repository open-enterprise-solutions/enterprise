#ifndef __VISUAL_HOST_H__
#define __VISUAL_HOST_H__

// THE FORM'S HOST — who holds a form and takes its controls through their life, as the window's visual host did
// for the studio, the desktop and the web alike. With no window here, what it holds is the frame it draws; each
// control's node in it stands where the control's window stood.
//
//   CreateVisualHost   the title → OnCreate → the children → OnCreated    the form opened
//   UpdateVisualHost   the title → OnUpdate → the children → OnUpdated    the frame drawn
//   ClearVisualHost    the children → OnCleanup                           the form closed
//   CreateControl / RemoveControl                                         a control added to / taken off an open form
//   UpdateControl                                                         a control shows otherwise now (the form: all
//                                                                         of it) — drawn anew with the next frame
//   SelectControl      OnSelected                                         a control picked out (the client's Focus)
//
// A control asks the host what it is held by (IsStudioHost), never the process: a studio and a client may be
// one process.

#include "frmserver/frmserver.h"
#include "backend/backend_core.h"   // ibFormId

#include "core/serialize/dataBuilder.h"   // ibKeptNode — the frame as drawn last

#include <memory>
#include <set>

class FRMSERVER_API ibVisualHost {
public:

	virtual ~ibVisualHost();

	// The form held.
	virtual class ibValueForm* GetValueForm() const = 0;
	// Held for the studio's picture of the form, not for a person working in it.
	virtual bool IsStudioHost() const { return false; }
	// The title bar — the form's caption, as the host shows it: the client's view, as its document's title; the
	// studio's editor, on the card it draws.
	virtual void SetCaption(const ibString& strCaption) = 0;

	void CreateVisualHost();
	bool UpdateVisualHost(class ibDataNode& frame);
	void ClearVisualHost();
	// The client's tick (ibFormVisualDocument::RunIdleHandlers): a frame drawn a while ago is packed.
	void OnIdle() { m_drawnFrame.Pack(); }

	void CreateControl(class ibValueFrame* control, bool firstCreated = false);
	void UpdateControl(class ibValueFrame* control);
	void RemoveControl(class ibValueFrame* control);
	void SelectControl(class ibValueFrame* control);

protected:

	// A control's life as a host takes it — the studio's editor writes a new one's node with them (WriteClasses).
	void GenerateControl(class ibValueFrame* control, bool firstCreated = false);
	void RefreshControl(class ibValueFrame* control, class ibDataNode& node);
	// …and drawn again over the node it was drawn as: its own part read anew, each in it drawn there copied as it was,
	// one not there (added since) read whole.
	void RefreshControl(class ibValueFrame* control, class ibDataNode& node, const class ibDataNode& drawn);
	void ClearControl(class ibValueFrame* control);

private:

	// ⭐ THE FRAME AS DRAWN LAST, AND THE CONTROLS UPDATED SINCE — gathered as they change, never worked out by
	// comparing: the next frame draws those anew and keeps the rest as drawn.
	ibKeptNode         m_drawnFrame;
	std::set<ibFormId> m_updatedControlArray;
};

//********************************************************************************************
//*                                     The open form                                        *
//********************************************************************************************

// AN OPEN FORM, as the doc/view framework holds it: the document (whether it is modified, how it saves, who
// owns it, when it closes) and its view — the client's view of it, which draws the form into a frame.
// Nothing here is a window: a client draws the frame the view writes.

#include "frmserver/docView/docView.h"
#include "frmserver/visualView/ctrl/form.h"

// ⭐ THE VIEW IS THE FORM'S HOST — it holds the form for its client and draws its frame, so it takes the
// controls through their life (ibVisualHost): created as the view is, drawn with every frame, cleaned up when
// its document closes.
//
// The CLIENT's host, the desktop's and the web's (ibVisualHostClient) — a demonstration document's included:
// through it the studio shows a form as a person would see it. The studio's picture of a form being edited
// is the other host, its editor's (ibVisualEditorHost): its own class, with its own title and IsStudioHost.
class FRMSERVER_API ibFormVisualEditView : public ibView, public ibVisualHost {
public:

	// Made by its document (ibFormVisualDocument::DoCreateView), which it holds as the window host held its own.
	explicit ibFormVisualEditView(class ibFormVisualDocument* document) : m_document(document) {}

	virtual bool OnCreate(ibDocument* doc, long flags) override;
	virtual void OnUpdate(ibView* sender) override;
	virtual bool OnClose(bool deleteWindow = true) override;
	virtual void OnClosingDocument() override;

	// ⭐ THE FORM AS IT STANDS NOW — its controls as the studio saved them, each with what it shows at this
	// moment (ibVisualHost::UpdateVisualHost). Drawn anew only where it changed (UpdateControl) — the rest as drawn
	// last; what reaches a client is the difference.
	virtual void OnDraw(ibDataNode& frame) override;
	// …and its pages into its tab: the strip of them, or which one it is.
	virtual void OnDrawTab(ibDataNode& tab) const override;
	// A page picked on that strip.
	virtual bool OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args) override;

	// THE DOCUMENT'S TITLE FROM THE FORM'S CAPTION, the desktop host's own (ibVisualHostClient::SetCaption): a
	// caption the form has is the title; without one, what its source object says of itself (a new object's form
	// included), else the form's synonym. What a person reads the document as — its tab, a question about it.
	virtual void SetCaption(const ibString& strCaption) override;

	// THE SAME DOC/VIEW, A FACADE OVER THE FORM'S ACTIVE CONTROL (ibValueForm::GetActiveControl): when it holds
	// a view of its own (ibValueFrame::GetControlView — the grid box, the text box), activating the form
	// activates that view, as a view that shows it would be.
	virtual void OnActivateView(bool activate, ibView* activeView, ibView* deactiveView) override;

	// The active control's view — null when it is a bare control, or there is none.
	ibView* GetActiveControlView() const;

	// The form this view shows.
	virtual ibValueForm* GetValueForm() const override;

private:

	class ibFormVisualDocument* m_document;
};

class FRMSERVER_API ibFormVisualCommandProcessor : public ibCommandProcessor {
public:
	virtual bool CanUndo() const override { return false; }
	virtual bool CanRedo() const override { return false; }
};

class FRMSERVER_API ibFormVisualDocument : public ibDocument {
public:

	ibFormVisualDocument(ibValueForm* valueForm);
	virtual ~ibFormVisualDocument();

	// A form document is a runtime document: its metadata is read, never edited, so this is a const accessor
	// of its own rather than the metadata-editing documents' contract.
	virtual const class ibMetaData* GetMetaData() const;

	virtual bool IsVisualDemonstrationDoc() const { return false; }

	virtual bool OnCreate(const ibString& /*path*/, long flags) override;
	virtual bool OnCloseDocument() override;

	virtual bool IsCloseOnOwnerClose() const override;

	// The gate of its close (ibDocument::CanClose): the form's beforeClose may refuse, then what is unsaved is asked about.
	virtual bool OnSaveModified() override;

	virtual bool IsModified() const override { return m_documentModified; }
	virtual void Modify(bool modify) override;
	virtual bool Save() override;
	virtual bool SaveAs() override { return true; }

	// The facade on the document's side: the undo asked for is the active control's document's while it has
	// one; the form's own otherwise.
	virtual ibCommandProcessor* GetCommandProcessor() const override;

	virtual void SetDocParent(ibDocument* docParent) override;

	// The form it holds.
	virtual ibValueForm* GetValueForm() const override;

	ibFormVisualEditView* GetFirstView() const;
	const ibUniqueKey& GetFormKey() const;
	bool CompareFormKey(const ibUniqueKey& formKey) const;

	// ⭐ THE PAGES OF AN OBJECT'S FORM — what stands beside it in its tab: which it is — the id of the attribute the object leads it by —
	// and its title.
	struct ibPage {
		ibAppMetaId m_page;
		ibString    m_title;
	};
	// Brings a page up: a form made with the object in it, this document's child, opened the first time it is asked for — the form itself,
	// for no page. False: there is no such page now, or its form refused to open.
	bool ShowPage(const ibAppMetaId& page);
	// …and all it has, as they were when it opened: which they are the application says, and a walk over the whole of it for each answer
	// was half of that answer's time. False — it has none.
	bool GetPages(std::vector<ibPage>& pages) const;
	// Which page of its parent it is; none — it is no page.
	const ibAppMetaId& GetPage() const { return m_page; }
	void SetPage(const ibAppMetaId& page) { m_page = page; }

	// The pages an object's form has, of what the person may open. False — it has none, as a list or a data tool: there is no one object.
	static bool GetPages(const ibSourceDataObject* sourceObject, std::vector<ibPage>& pages);

	// THE FORM REGISTRY — which open form a key names. Asked of the CURRENT CLIENT's documents (its document
	// manager's, and their children): two clients opening the same object hold two forms, and neither finds
	// the other's.
	static ibUniqueKey CreateFormUniqueKey(const ibBackendControlFrame* ownerControl,
		const ibSourceDataObject* sourceObject, const ibUniqueKey& formGuid);

	static ibValueForm* FindFormByUniqueKey(const ibBackendControlFrame* ownerControl,
		const ibSourceDataObject* sourceObject, const ibUniqueKey& formGuid);

	static ibValueForm* FindFormByUniqueKey(const ibUniqueKey& guid);
	static ibValueForm* FindFormByControlUniqueKey(const ibUniqueKey& guid);
	static ibValueForm* FindFormBySourceUniqueKey(const ibUniqueKey& guid);

	static ibFormVisualDocument* FindDocByUniqueKey(const ibUniqueKey& guid);

	// The open form a client names — by its key's guid, as its view draws it (ibFormVisualEditView::OnDraw).
	static ibValueForm* FindFormByGuid(const ibGuid& guid);

	// Every open form of the current client runs its due idle handlers (ibValueForm::RunIdleHandlers), and its view does
	// its own (ibVisualHost::OnIdle) — the client's tick, on its session.
	static void RunIdleHandlers();

	static bool UpdateFormUniqueKey(const ibUniqueKeyPair& guid);
	static void UpdateFormByTypeGuid(const ibUniqueKey& guid);

	// A notification to every open form of the current client (NotifyForms, #921), in the order they were opened.
	static void NotifyForms(const ibString& name, const ibValue& parameter, const ibValue& source);

protected:
	virtual ibView* DoCreateView() override;
private:
	ibFormVisualDocument* FindPage(const ibAppMetaId& page) const;

	ibValuePtr<ibValueForm> m_valueForm;
	ibAppMetaId             m_page;
	std::vector<ibPage>     m_pageArray;
};

class FRMSERVER_API ibFormVisualDocumentDemo : public ibFormVisualDocument {
public:

	ibFormVisualDocumentDemo(ibValueForm* valueForm) :
		ibFormVisualDocument(valueForm)
	{
	}

	virtual bool IsVisualDemonstrationDoc() const { return true; }

	// A demonstration shows a form, it does not run it: nothing of it is saved, so nothing marks it modified (Max,
	// 2026-11-24 — a date typed into a tried-out form asked to save on close).
	virtual void Modify(bool) override {}
};

#endif
