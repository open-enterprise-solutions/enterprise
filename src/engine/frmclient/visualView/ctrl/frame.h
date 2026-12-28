#ifndef _FRMCLIENT_VIEW_CONTROL_H__
#define _FRMCLIENT_VIEW_CONTROL_H__

#include <functional>
#include <memory>
#include <vector>

#include <wx/wx.h>

#include "protocol/protocol.h"
#include "protocol/protocolNode.h"

#include "frmclient/backend/compiler/value.h"                   // a control is a counted value, held by its parent
#include "frmclient/backend/backend_form.h"                     // ibBackendControlFrame — a control that holds a value
#include "frmclient/backend/propertyManager/propertyObject.h"   // a control is a property object, as the desktop's is
#include "frmclient/visualView/formdefs.h"                      // COMPONENT_TYPE_* — what a control is in the form's tree

class ibVisualHostClient;
class ibValueForm;
class ibDataViewColumnGroup;
class ibFrontendView;
class ibViewCommandBar;

class ibTabDocument;

// A CONTROL THAT HOLDS A VALUE — the old desktop's ibControlFrame:what the shared value
// choice (ibTypeControlFactory::ChooseValue) reads the current value through and puts the chosen one back through. A
// settings window's value cell is one.
class FRMCLIENT_API ibControlFrame : public ibBackendControlFrame {
public:

	//get value control and guid
	virtual bool GetControlValue(ibValue& WXUNUSED(pvarControlVal)) const override { return false; }
	// ...AND WRITE IT BACK. Default arg = clear (what "empty" means is the type's business).
	virtual bool SetControlValue(const ibValue& WXUNUSED(varControlVal) = ibValue()) { return false; }
	virtual ibGuid GetControlGuid() const override { return ibGuid::newGuid(); }

	virtual ibValueForm* GetOwnerForm() const { return nullptr; }
	virtual ibClassId GetClassType() const override { return 0; }
	virtual ibTabDocument* GetVisualDocument() const { return nullptr; }

	virtual bool HasQuickChoice() const = 0;
	virtual void ChoiceProcessing(ibValue& vSelected) = 0;

	// THE CHOICE'S WINDOW WENT — chosen or not (the client's): a calculator or a calendar drawn for a server's question
	// answers it then (ibProtocol::ibRequest::ibKind::SimpleChoice).
	virtual void ChoiceDismissed() {}
};

// What the person is typing and has not given yet — the text, and where the caret stands in it.
struct ibViewEdit {
	wxString text;
	long     insertion = 0;
};

// A fetch of a control's — a table's rows, a spreadsheet's cells: the Request asked, the answer as it came; false —
// refused. It speaks to the communicator alone, so it may be called from a thread of the control's own.
using ibViewFetcher = std::function<bool(const ibProtocolNode& request, ibProtocolNode& answer)>;

// A CONTROL OF A VIEW — one node of the tab's form as this client draws it: the old desktop's ibValueFrame
// cut down to its drawing half, Create and Update. What it shows comes from the node — what
// the form saved it with, and its State, what the server reads it as now; what the person does with it goes back to
// the server as an event, by the control's id. It keeps no value of its own: the next frame says what it shows.
//
// No handle into the frame is kept past a draw — the next answer changes the frame under it; what a control needs
// between draws it copies.
//
// THE FORM'S TREE HOLDS ITS CONTROLS, as the desktop's does (ibPropertyObjectHelper): a parent holds its children — their
// order, where one moves to — and lets them go with it.
class FRMCLIENT_API ibValueFrame : public ibValue,
	public ibPropertyObjectHelper<ibValueFrame> {
public:

	// The control drawn for a node of that type — a placeholder in its place for a type this client does not draw yet
	// (IsPlaceholder); held once it is added to its parent.
	static ibValueFrame* Make(const wxString& type, ibVisualHostClient& host, long long controlId);
	// …and how a control of a type is made, registered as its source is loaded (CONTROL_REGISTER).
	static void Register(const wxString& type, ibValueFrame* (*make)(ibVisualHostClient& host, long long controlId));
	// The desktop's ApplyLook: the font and the colours, where the form set them - a colour it leaves empty the platform's,
	// the theme's in the look in force: a kind's own background (GetPlatformBackground) the theme's for it,
	// `themedBackground` - none, left to the theme as the control's kind and state have it. A form's too, onto its window
	// and its bar, with its ground (ibVisualHostClient::UpdateForm).
	static void ApplyLook(wxWindow* window, const ibProtocolNode& node, const wxColour& platformBackground = wxNullColour,
		const wxColour& themedBackground = wxNullColour);

	virtual ~ibValueFrame() = default;

	// ⭐ ITS PROPERTIES ARE THE SERVER'S — which a control has, and which a person may arrange: the client declares none
	// (Max, 2026-10-14). The form's editor is asked with them, a control's rows each (ibProtocol::ibRequest::ibKind::FormEditor),
	// and receives them (ibPropertyObject::Receive).

	virtual ibString GetClassName() const override { return m_className; }
	virtual ibString GetObjectTypeName() const override { return m_className; }
	virtual bool IsEditable() const override { return true; }

	// Its properties fetched as the inspector shows it, through its host (ibVisualHostClient::Fetch).
	virtual bool Fetch() override;
	// One of them edited — the desktop's, told to the editor the form is drawn for (g_visualHostContext there; its host
	// here, which a studio's host passes on).
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	// Its name, as the frame says it (the node's Name).
	const wxString& GetControlName() const { return m_name; }
	void SetControlName(const wxString& name) { m_name = name; }
	// The control of its form with that name — none: nullptr (the desktop's).
	ibValueFrame* FindControlByName(const wxString& controlName) const;
	// What a person reads it as in the form's tree — the desktop's GetControlTitle, answered by the server where the
	// metadata is (its State's Caption, a form's or a page's Title: the synonym of what it is bound to when no Title is
	// set); none said — its class.
	virtual wxString GetControlTitle() const { return !m_title.IsEmpty() ? m_title : wxString(ibGetTranslation(m_className)); }
	void SetControlTitle(const wxString& title) { m_title = title; }

	// The events the server is subscribed to on it — its State's Subscribed (protocol 3): something there runs on them.
	// Any other state event waits for the client's next call (Send); an event done that is listed the server answers
	// before the client acts on it (a table's Open).
	void SetSubscribedEvents(const std::vector<ibProtocolNode>& events);
	bool IsSubscribed(ibProtocol::ibEvent::ibKind event) const { return (m_subscribedEvents & (1u << static_cast<int>(event))) != 0; }
	// Resize — the bar beside it left where the person moved it (ibVisualHostClient::OnSashDragged): its share of the room.
	void OnResized(int share);

	// Open in the object tree; offered at all (the base's feature options are the server's: what it draws is offered).
	void SetExpanded(bool expanded) { m_expanded = expanded; }
	bool GetExpanded() const { return m_expanded; }
	virtual bool IsAvailable() const { return true; }

	// A child moved among the others — the helper's mechanism, opened by the owner (ibPropertyObjectHelper).
	bool ChangeChildPosition(ibValueFrame* obj, unsigned int pos);
	// Its place in the sizer above (the server's ibSizerItem — its node says it): none, laid out by none.
	wxSizerItem* GetSizerItem() const;

	// Built in the window, from the node; Update then draws what it shows — and draws it again for each frame of the
	// same shape.
	virtual void Create(wxWindow* parent, const ibProtocolNode& node) = 0;
	virtual void Update(const ibProtocolNode& node) = 0;
	// …and only what the frame's patch changed in it (`patch` — its node there): drawn whole, unless the control knows
	// which of its parts a patch names.
	virtual void Update(const ibProtocolNode& node, const ibProtocolNode& /*patch*/) { Update(node); }
	// Selected in the studio — it, or a control inside it (the desktop's OnSelected, said by the editor's host to the
	// control and its parents): a page shows itself in its notebook. Nothing goes to the server.
	virtual void OnSelected() {}
	// A key pressed in the form, written as a Shortcut is ("Ctrl+N", ibVisualHostClient::OnCharHook): the command whose
	// Shortcut it is, pressed here - its bar's, a button's. False: none.
	virtual bool PressShortcut(const wxString& shortcut);
	// Enter in a one-line field of the form (ibVisualHostClient::PressDefault): the form's main button, pressed. False: not it.
	virtual bool PressDefault() { return false; }

	// What it is in the layout — a window or a sizer.
	virtual wxWindow* GetWindow() const { return nullptr; }
	virtual wxSizer*  GetSizer() const { return nullptr; }
	// The window what is in it is built in: its own, a framed group's box; none — the one it was built in.
	virtual wxWindow* GetChildParent() const { return GetWindow(); }
	// Its titles in the form's label grid, in the column it stands in — in a holder laid out along `orient`. None of
	// its own.
	virtual void CollectLabelGrid(class ibLabelGrid& /*grid*/, size_t /*column*/, int /*orient*/) const {}
	// A placeholder in the place of a control of a type this client does not draw yet (Make): what is in it is not built.
	virtual bool IsPlaceholder() const { return false; }
	// The group a table's column built in it hangs on: a table's root group, a column group; none — no table.
	virtual ibDataViewColumnGroup* GetColumnHolder() const { return nullptr; }
	// The view it holds of its own — a grid box's sheet, a text box's text (the desktop's GetControlView): what the
	// form's view hands its menu, toolbar, commands and undo to while it is the active control. None — a bare control.
	virtual ibFrontendView* GetControlView() const { return nullptr; }
	// The command bar it holds — a table's, a grid box's (the server's GetCommandBar); none — no bar of its own.
	virtual ibViewCommandBar* GetCommandBar() const { return nullptr; }
	// The background the platform gives its kind when its author picks none, in the light look (the web client's
	// platformBackground): what an author's ink alone was chosen against (ApplyLook) - with none chosen, the desktop leaves
	// it to the theme, as the control's state has it. None — the form's ground, and with none chosen the theme's for
	// the control's kind: it stands on the surface under it.
	virtual wxColour GetPlatformBackground() const { return wxNullColour; }

	// An edit under way, carried over a rebuild into the control built anew for the same node: a frame that changes
	// the form under the person's hands loses nothing of what is typed, and commits nothing of it.
	virtual bool SaveEdit(ibViewEdit& /*edit*/) const { return false; }
	virtual void RestoreEdit(const ibViewEdit& /*edit*/) {}

	// Its id — what the server names it by.
	long long GetControlId() const { return m_controlId; }

protected:

	ibValueFrame(ibVisualHostClient& host, long long controlId) : m_host(host), m_controlId(controlId) {}

	// …each of its rows, the server's property (ibPropertySerializable).
	virtual ibProperty* CreateProperty(ibPropertyCategory* cat, ibDataNode&& row) override;

	// The host it is drawn in — the desktop's visualHost its Create was given.
	ibVisualHostClient& GetVisualHost() const { return m_host; }

	// What the person did, to the server — Args, what the event says with it.
	void Send(ibProtocol::ibEvent::ibKind event) const;
	void Send(ibProtocol::ibEvent::ibKind event, const ibProtocolNode& args) const;

	// Its fetches — kept by whoever reads with them, on whichever thread.
	ibViewFetcher MakeFetcher() const;

	// The desktop's UpdateWindow: the sizes and the look the form saved; enabled, shown and the tooltip as State says.
	static void UpdateWindow(wxWindow* window, const ibProtocolNode& node, const wxColour& platformBackground = wxNullColour,
		const wxColour& themedBackground = wxNullColour);

private:

	friend class ibValueForm;   // the control made active is told to the server as its own event

	ibValueFrame* DoFindControlByName(const wxString& controlName, ibValueFrame* top) const;

	ibVisualHostClient& m_host;
	long long           m_controlId;   // a form's — the view's, as it is drawn (ibValueForm::SetControlId)

	wxString m_className;      // its node's type — the server's class name
	wxString m_name;           // its node's Name (GetControlName)
	wxString m_title;          // what the server says it is called (GetControlTitle)
	bool     m_expanded = true;
	unsigned m_subscribedEvents = 0;   // a bit per ibProtocol::ibEvent::ibKind — its State's Subscribed
};

// A node's type and the control made for it — at the bottom of the control's source, as a tab's document is registered
// (TAB_DOCUMENT_REGISTER).
#define CONTROL_REGISTER(class_info, type)\
	[[maybe_unused]] static const bool ibMAKE_UNIQUE_NAME(s_control_reg_) = (ibValueFrame::Register(type,\
		[](ibVisualHostClient& host, long long controlId) -> ibValueFrame* { return new class_info(host, controlId); }), true);

#endif
