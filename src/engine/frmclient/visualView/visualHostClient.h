#ifndef _FRMCLIENT_VIEW_HOST_H__
#define _FRMCLIENT_VIEW_HOST_H__

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <wx/wx.h>

#include "frmclient/docView/docView.h"
#include "frmclient/docView/tabDocument.h"
#include "protocol/protocol.h"
#include "protocol/protocolNode.h"

#include "ctrl/frame.h"   // ibViewFetcher
#include "ctrl/form.h"
#include "deskgui/univ/panel.h"
#include "deskgui/univ/scrolwin.h"

class ibFrontendMainFrame;
class ibViewCommandBar;

// THE VIEW OF A TAB — the tab's form as the server writes it (the frame's View), drawn: the old desktop's ibVisualHost
// over the wire's node instead of the form — a frame around the window the controls
// scroll in, the command bar above that window, still while they scroll. The same walk builds it (GenerateControl): a
// window goes into the sizer it sits in, and so does a sizer, at the place its own node says.
//
// A frame of the same form is drawn into the controls there — a control added, removed, moved or made otherwise laid in
// among them where it changed (UpdateChildren); another form is built anew.
class FRMCLIENT_API ibVisualHostClient : public ibPanel {
public:

	ibVisualHostClient(ibFrontendMainFrame& frame, wxWindow* parent, long long tabId);
	virtual ~ibVisualHostClient();

	// The tab's View, drawn — a form, or the one control a view that is no form is (a spreadsheet document's sheet, a
	// gridbox's node); anything else is not drawn. `patch` — what of it the answer changed (the frame's patch's View):
	// only that is drawn again; none (a frame sent whole) — the whole view.
	void Draw(const ibProtocolNode& view, const ibProtocolNode& patch);

	// What the person did with a control, to the server — after the event that said so: the answer draws the view
	// again, and a control is not torn down inside its own handler.
	void Send(long long controlId, ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args);
	// …or a state event left for the next call to carry (ibFrontendMainFrame::Hold); false — Send it.
	bool Hold(long long controlId, ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args);

	// A control's fetches, of the view drawn now — the form it is on, named by its key; a view that is no form, by its tab.
	ibViewFetcher MakeFetcher(long long controlId) const;
	// The form drawn — its controls, and the one active now (the desktop's GetValueForm).
	ibValueForm* GetValueForm() const { return m_valueForm.get(); }
	// …and its command bar, drawn above its controls (the server's form's GetCommandBar).
	ibViewCommandBar* GetCommandBar() const { return m_commandBar.get(); }
	// The window the controls scroll in, filling this one under the command bar — the desktop's inner one.
	ibScrolled<ibPanel>* GetContentWindow() const { return m_contentWindow; }
	// The tab it draws in — whose document the form's is.
	long long GetTabId() const { return m_tabId; }
	// The control a window drawn is — none: no control's (the desktop's GetObjectBase).
	ibValueFrame* GetObjectBase(const wxObject* ibobject) const;

	// THE STUDIO'S HOST — the desktop's: the form drawn for its editor, what the person does with a control the
	// editor's — nothing of it goes to the server (Send, Hold).
	virtual bool IsStudioHost() const { return false; }
	// The window the controls are built in — the one they scroll in; a studio's host, its card's.
	virtual wxWindow* GetBackgroundWindow() const { return m_contentWindow; }
	// A click into it, as the application saw it before the window clicked did — a studio's host selects by it.
	virtual void OnClickFromApp(wxWindow* WXUNUSED(currentWindow), wxMouseEvent& WXUNUSED(event)) {}
	// …and a part of a control clicked that is a control of its own — a table's column by its header, the table by its
	// rows (the desktop's g_visualHostContext->SelectControl): a studio's host selects it in its editor.
	virtual void SelectControl(ibValueFrame* WXUNUSED(control)) {}
	// A control's properties fetched as the inspector shows it (ibValueFrame::Fetch) — a studio's host asks its editor,
	// which holds them or asks the server; a running form's control shows none. False: no answer.
	virtual bool Fetch(ibValueFrame* WXUNUSED(control)) { return true; }
	// A property of a control edited (ibValueFrame::OnPropertyChanged) — a studio's host gives it to its editor, which
	// draws it; nothing of it is the runtime's.
	virtual void ModifyProperty(ibProperty* WXUNUSED(property), const ibVariant& WXUNUSED(oldValue),
		const ibVariant& WXUNUSED(newValue)) {}
	// …and a control moved under `parent`, at `pos` among its children — a table's column by its header: a studio's
	// host gives it to its editor, whose command it is; the runtime's table tells the server itself (Send).
	virtual void MovePosition(ibValueFrame* WXUNUSED(control), ibValueFrame* WXUNUSED(parent), unsigned int WXUNUSED(pos)) {}

	// Enter in a one-line field: the form's main button is pressed (ibValueFrame::PressDefault). False: it has none to press.
	bool PressDefault();

protected:

	// ⭐ A NODE READ BY ITS CONTROL — the one place a control reads what its node says: as it is built (Generate), and
	// drawn again where its node changed (UpdateNode). A studio's host reads its properties there too.
	virtual void ReadControl(ibValueFrame* control, const ibProtocolNode& node);
	// The scrolling fitted to what is drawn — a studio's host fits its card first.
	virtual void UpdateVirtualSize();

private:

	// An event as a call names it — the control, what happened to it, and the view it is of: sent, or held (Send, Hold).
	ibProtocolNode EventOf(long long controlId, ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args) const;
	// A key pressed anywhere in the form, before the control with the focus has it: the command whose key it is run
	// (ibValueFrame::PressShortcut).
	void OnCharHook(wxKeyEvent& event);

	// The form's own: its colours, its controls' orientation, its command bar.
	void UpdateForm(const ibProtocolNode& form);
	// …and the control its code took the person into, when its State says it anew: the focus goes there. A focus left on the
	// form's own ground goes into one of its controls.
	void UpdateActiveControl(const ibProtocolNode& form);

	void Build(const ibProtocolNode& form);
	// A node built — a control in the window and the sizer it sits in, at the place its node says — and what is in it,
	// under the control it is in (none: the form).
	void Generate(const ibProtocolNode& node, wxWindow* parent, wxSizer* sizer, ibValueFrame* parentControl);
	// A node of the frame, into its control drawn — what is in it, UpdateChildren draws.
	void UpdateNode(const ibProtocolNode& node);
	// …and only what its patch changed, down the patch: a control — or the form itself — whose node in the patch has
	// entries of its own.
	void UpdateNode(const ibProtocolNode& node, const ibProtocolNode& patch);
	
	// What is in a node, into what is drawn in its control — a control added, gone, moved or made otherwise laid in, each
	// that stayed drawn (UpdateNode) and gone into; its children made in `parent`, sitting in `sizer`. By the node's
	// `patch` when there is one (not IsNode: a frame sent whole, each compared with what was drawn). False — what is in it
	// cannot be laid in (a notebook's pages): it is made anew where it is, the form built anew.
	bool UpdateChildren(const ibProtocolNode& node, const ibProtocolNode& patch, ibValueFrame* control, wxWindow* parent,
		wxSizer* sizer);
	
	// ⭐ THE PLACE OF WHAT A HOLDER HOLDS — a layout's, a page's, the form's: each one's sizer item, by its own node and the
	// holder's, by the form's axes — whether it takes the width and the height there is (its State's Stretch, as the
	// server decided it), and the gap round it, half of the holder's along the holder (ibLayoutGap)
	// (Max, 2026-12-03: "a proportion is a thing nobody understands"). Laid where what is in the holder is drawn: Build,
	// Generate, UpdateChildren, and back up a patch (UpdateNode) — a control's change reaches the holders above it on the
	// way back. True: a place in it changed.
	bool PlaceChildren(const ibProtocolNode& holder);
	// …and the window what is in it stands in laid out again; the form's is, with the labels.
	void LayoutChildren(const ibProtocolNode& holder);
	// The bar between two of them left where the person moved it (ibSash): the shares of those that have one said to the server.
	void OnSashDragged(class ibSashEvent& event);

	// The label columns lined up (the desktop's CalculateLabelSize), the form laid out with them.
	void AlignLabels();

	void Clear();

	ibFrontendMainFrame& m_mainFrame;
	const long long      m_tabId;      // the tab it draws in — what a view that is no form is named by

	wxString    m_formKey;             // the form drawn, as an event names it; empty — a view that is no form
	std::string m_shape;               // the view as last built
	long long   m_activeVersion = 0;   // the ActiveVersion the form's State last said
	ibScrolled<ibPanel>* m_contentWindow = nullptr;   // the controls' window, scrolling under the command bar
	wxBoxSizer*          m_content = nullptr;         // the form's controls', laid out as the form says

	std::unique_ptr<ibViewCommandBar> m_commandBar;   // its window stands above the controls' (Build)

	std::map<long long, ibValueFrame*>   m_controls;   // by their node ids — held by the form's tree
	std::map<long long, ibProtocolNode>  m_drawn;      // their nodes as last drawn, less what is in them
	std::unique_ptr<ibValueForm>         m_valueForm;  // the form — its own controls in order are its children
};

// ----------------------------------------------------------------------------
// The form's document and view — the old desktop's ibFormVisualDocument / ibFormVisualEditView.
// The runtime that raised, closed and redrew the form there is the server's
// here: a tab the frame brings is a form raised, under the tab that owns it (Parent); a tab the frame no longer has is
// a form closed; the active tab's View is the form redrawn (ibFrontendMainFrame::DrawTabs).
// ----------------------------------------------------------------------------

class ibFormVisualDocument;

// The form's undo — the server's: what may be undone and redone now is the tab's answer, and either is done there.
class FRMCLIENT_API ibFormVisualCommandProcessor : public wxCommandProcessor {
public:

	explicit ibFormVisualCommandProcessor(const ibFormVisualDocument& document) : m_document(document) {}

	virtual bool Undo() override;
	virtual bool Redo() override;

	virtual bool CanUndo() const override;
	virtual bool CanRedo() const override;

private:

	const ibFormVisualDocument& m_document;
};

// ⭐ THE VIEW OF FORM HOSTS, A FACADE OVER THE ACTIVE CONTROL of the form the person is in (ibValueForm::GetActiveControl,
// which this view puts as the focus moves; docview-fork.md). When it holds a view of its own (ibValueFrame::GetControlView
// — the grid box, the text box), the form hands that view the menu, the toolbar, the commands, activation, printing,
// saving and undo, as a view that shows it would. A form's tab has one host (ibFormVisualEditView); the start page one in
// each of its cells (ibHomePageView).
class FRMCLIENT_API ibVisualHostView : public ibMetaView {
public:

	// Its hosts made, a derived view's OnCreate calls this: the focus is watched, and every command passes by.
	virtual bool OnCreate(ibFrontendDocument* doc, long flags) override;
	virtual bool OnClose(bool deleteWindow = true) override;

	virtual ibPrintout* OnCreatePrintout() override;

#if wxUSE_MENUS
	virtual wxMenuBar* CreateMenuBar() const override;
#endif
	virtual void OnCreateToolbar(ibAuiToolBar* toolbar) override;
	virtual void OnActivateView(bool activate, ibFrontendView* activeView, ibFrontendView* deactiveView) override;

	// The host a window of the view is in — none: it is in none (a cell's header). A form's tab: its one host, filling it.
	virtual ibVisualHostClient* FindVisualHost(wxWindow* WXUNUSED(window)) const { return m_visualHost; }

	// The host the person is in — the one the focus went into last.
	ibVisualHostClient* GetVisualHost() const { return m_visualHost; }
	// The active control's view — null when it is a bare control, or there is none.
	ibFrontendView* GetActiveControlView() const;

protected:

	ibVisualHostClient* m_visualHost = nullptr;

private:

	// The focus is watched on the view's window, which an EMBEDDED form does not own and which outlives
	// it — so the watch is taken off in OnClose, before the view lets the window go.
	void WatchFocus(bool watch);
	void OnChildFocus(wxChildFocusEvent& event);
	void OnActiveControlCommand(wxCommandEvent& event);

	const ibFrontendView* m_shownControlView = nullptr;   // whose chrome is shown now — compared, never followed
};

// The form's view in its tab — one host, filling it. The pages of the form stand in the same window, each with a host of its own
// beside this one, under the strip of them: one is shown.
class FRMCLIENT_API ibFormVisualEditView : public ibVisualHostView {
public:

	virtual bool OnCreate(ibFrontendDocument* doc, long flags) override;
	virtual bool OnClose(bool deleteWindow = true) override;
	virtual void OnDraw(wxDC* WXUNUSED(dc)) override {}

	// `host` shown in the form's window and no other — this one, or a page's — with the strip as the form's tab has it.
	void ShowHost(ibVisualHostClient* host, long long page);

	// The tab's View — the frame's while the tab is the active one — drawn into it, by what the patch changed (none: whole).
	void Draw(const ibProtocolNode& view, const ibProtocolNode& patch);

private:

	class ibVisualHostPagesBar* m_pagesBar = nullptr;   // a page has none: it stands under its form's
};

// The tab of a form — the form's view in it, and the form's undo.
class FRMCLIENT_API ibFormVisualDocument : public ibTabDocument {
public:

	explicit ibFormVisualDocument(long long tabId);

	// The form drawn — the frame's View, as the patch changed it.
	virtual void DrawView(const ibProtocolNode& view, const ibProtocolNode& patch) override;

	// A page stands in the window of the form it is of.
	virtual wxWindow* GetChildDocumentWindow(const ibFrontendDocument* child) const override;
	virtual bool IsShownInTab() const override;
	virtual void ShowInTab() override;

	// While the form's active control is a document of its own, the undo is that document's.
	virtual wxCommandProcessor* GetCommandProcessor() const override;
	// The form's undo is the server's (ibProtocol::ibFrame::ibCommand::Undo).
	virtual wxCommandProcessor* OnCreateCommandProcessor() override;

	ibFormVisualEditView* GetFirstView() const;

protected:

	virtual ibFrontendView* DoCreateView() override;
};

#endif
