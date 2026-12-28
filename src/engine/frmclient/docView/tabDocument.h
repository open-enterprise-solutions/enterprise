#ifndef _FRMCLIENT_TAB_DOCUMENT_H__
#define _FRMCLIENT_TAB_DOCUMENT_H__

#include "frmclient/backend/metaData.h"   // the application the tab shows — the door it hands on
#include "frmclient/docView/docView.h"
#include "protocol/protocol.h"
#include "protocol/protocolNode.h"

// ----------------------------------------------------------------------------
// THE DOCUMENT OF A TAB THE SERVER RAISED — what every tab is, whatever its view: the tab it is (by its id), closed and
// saved by the server, modified and taking commands as the tab says. ⚠ NO TEMPLATE, as the desktop's had none: made for
// each tab the frame brings (ibFrontendMainFrame::DrawTabs) by the tab's Kind (Make), each kind with a document of its
// own registered at the bottom of its source (TAB_DOCUMENT_REGISTER) — a form (ibFormVisualDocument), the registration
// journal (ibAuditLogDocument), the studio's own in the studio.
// ----------------------------------------------------------------------------

class FRMCLIENT_API ibTabDocument : public ibMetaDocument {
public:

	explicit ibTabDocument(long long tabId);
	// …and gone out of the frame's tabs (ibFrontendMainFrame::RemoveDocument).
	virtual ~ibTabDocument();

	long long GetTabId() const { return m_tabId; }
	// WHICH PAGE OF ITS PARENT'S FORM IT IS (the tab's Page) — shown in the parent's window, not as a tab; none (0) — it is no page.
	long long GetPage() const;
	// …its window's one on show: a form and its pages stand in one window, and one of them is seen.
	virtual bool IsShownInTab() const { return true; }
	virtual void ShowInTab() {}
	// …and the application it shows, as a door to hand on: what the server answers asked with this tab (a tree's
	// file, a form's or a module's application).
	ibMetaData GetMetaData() const { return ibMetaData(m_tabId); }

	virtual wxString GetUniqueIdentifier() const override;

	virtual bool OnCloseDocument() override;

	// A child when the server raised it under a form (SetDocParent) — the doc manager's answer, not a metadata document's
	// "always".
	virtual bool IsChildDocument() const override { return ibFrontendDocument::IsChildDocument(); }

	// Closed with the form that owns it when the server closed it too — its tab is gone from the frame; one the server
	// kept goes on under the doc manager.
	virtual bool IsCloseOnOwnerClose() const override;

	// ⚠ THE SERVER'S ANSWER: modified is "the tab takes Save now".
	virtual bool IsModified() const override;
	virtual void Modify(bool WXUNUSED(modify)) override {}

	// The server closes it, asking about what is unsaved — and may keep it; the tab goes when the frame says so. A tab
	// the frame no longer has was closed there: the document goes with it.
	virtual bool Close() override;
	// A form is saved where it is, by the server; a document of a file, where the person keeps it — asked where the first
	// time (Save as), saved by the server as a file of that name and taken down to it (DoSaveDocument).
	virtual bool Save() override;
	virtual bool SaveAs() override;
	// What it saves as — the server's, the tab's Formats; empty: a form.
	virtual wxString GetSaveFilter() const override;

	// What is unsaved the server asks about, on its own close.
	virtual bool OnSaveModified() override { return true; }
	virtual void OnSaveBeforeForceClose() override {}

	// THE FRAME'S VIEW OF THE TAB, drawn while it is the active one — `patch`: what the answer changed of it; none — the
	// whole view. A view of its own (the journal's) reads itself, and draws nothing of the frame's.
	virtual void DrawView(const ibProtocolNode& WXUNUSED(view), const ibProtocolNode& WXUNUSED(patch)) {}

	// Does the tab take this command now — the server's answer, the tab's Commands.
	bool IsCommandEnabled(ibProtocol::ibFrame::ibCommand command) const;
	// The command done to it, by the server — after whatever the window is doing now.
	void DoCommand(ibProtocol::ibFrame::ibCommand command) const;

	// WHAT THE TAB'S VIEW IS ASKED, AND TOLD — the view of a tab that is no form, named by the tab: what it answers
	// (fetch {Tab, Request}; false — refused, or no frame), and what the person did in it (event {Tab, Event, Args}),
	// posted as the person's acts are.
	bool Fetch(const ibProtocolNode& request, ibProtocolNode& answer) const;
	void Post(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args = ibProtocolNode()) const;
	// …or left for the next call to carry (Pending), the latest of its kind in place of the one before: what the view
	// hands back without the person asking for anything yet (a module's text as the focus leaves it). Posted where the
	// server takes none held.
	void Hold(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args = ibProtocolNode()) const;
	// …or made now, its answer settled before this returns: what is asked next depends on it — a module's edit that moved
	// its lines, its breakpoints drawn again right after (ibCodeEditor::SaveModule). Held, a later one took its place;
	// posted, the question went first.
	bool Call(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args = ibProtocolNode()) const;

	// The State of the view in the frame that opened the tab — set while its views are made (OnCreate), empty after:
	// what a view reads as it is made may ride there.
	void SetOpeningState(const ibProtocolNode& state) { m_openingState = state; }
	const ibProtocolNode& GetOpeningState() const { return m_openingState; }
	// The View it was drawn with last — the frame's, while it was the active tab (ibFrontendMainFrame::DrawView): what it
	// is drawn again from, whole, when the look changes while it is shown beside the active one in a book split in two
	// (ibFrontendMainFrame::OnSysColourChanged).
	void SetDrawnView(const ibProtocolNode& view) { m_drawnView = view; }
	const ibProtocolNode& GetDrawnView() const { return m_drawnView; }

	// A TAB'S DOCUMENT, BY ITS KIND — the one registered for that kind; a form's for a kind none is registered for, and for
	// a form's tab, which names no kind.
	static ibTabDocument* Make(ibProtocol::ibView::ibKind kind, long long tabId);
	// …and how a kind's document is made, registered as its source is loaded (TAB_DOCUMENT_REGISTER).
	static void Register(ibProtocol::ibView::ibKind kind, ibTabDocument* (*make)(long long tabId));

protected:

	virtual bool DoSaveDocument(const wxString& file) override;

private:

	// The event as the server reads it, whichever way it goes: event {Tab, Event, Args}.
	ibProtocolNode EventOf(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args) const;

	const long long m_tabId;
	ibProtocolNode m_openingState;
	ibProtocolNode m_drawnView;
};

// A kind of tab and the document made for it — at the bottom of the document's source, as a value type is registered
// (VALUE_TYPE_REGISTER).
#define TAB_DOCUMENT_REGISTER(class_info, kind)\
	[[maybe_unused]] static const bool ibMAKE_UNIQUE_NAME(s_tab_document_reg_) = (ibTabDocument::Register(kind,\
		[](long long tabId) -> ibTabDocument* { return new class_info(tabId); }), true);

#endif
