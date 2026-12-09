////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : visual editor
////////////////////////////////////////////////////////////////////////////

#include "visualEditor.h"
#include "visualEditorDragItem.h"   // ibFormDragItem / ibSourceDragItem / ibCommandDragItem — the polymorphic drop kinds

#include "frmclient/mainFrame/mainFrame.h"
#include "frmclient/visualView/commandBar.h"   // ibViewCommandBar — a drop on a command bar joins it, a tool pressed selects its command
#include <wx/sizer.h>   // wxSizerItem — the highlight is drawn out to the border of a control's place (GetSizerItem)
#include <functional>   // std::function — the windows a layout's box runs over, bound in turn (SetSelection)

#include <wx/dataobj.h>   // wxDataObjectComposite — accept every registered drag kind on one target
#include <wx/utils.h>     // wxFindWindowAtPoint (point -> widget hit-test)

#include "deskgui/univ/theme.h"          // the canvas: the theme's panel ground, in the look in force
#include "deskgui/univ/colourScheme.h"   // wxTHEME_COLOUR

// Form-editor drop target: receives a node dragged from a form-editor tree and enacts it on the form. It registers
// the draggable KINDS (ibFormDragItem — a source path → a bound control, a command → a command button); OnData
// matches the received wire format to a kind, decodes it and hands it to the surface's applier. Shared by the form
// CANVAS and the OBJECT TREE — each supplies only its point→frame resolver and its editor-bound applier. Adding a
// draggable is a new ibFormDragItem subclass registered below; OnData never changes.
ibSourceDragDropTarget::ibSourceDragDropTarget(PointResolver resolver, DropApply apply, bool deferred)
	: m_resolver(std::move(resolver)), m_apply(std::move(apply)), m_deferred(deferred)
{
	// The registered kinds — the ONE place they are listed. A composite carries one sub-object per kind so OnData
	// can read the received kind's bytes back (the composite owns them; m_data keeps non-owning, index-parallel refs).
	m_items.push_back(std::make_unique<ibSourceDragItem>());    // oes_source_drag — the preferred (common) format
	m_items.push_back(std::make_unique<ibCommandDragItem>());   // oes_command_drag

	wxDataObjectComposite* composite = new wxDataObjectComposite();
	bool preferred = true;
	for (const std::unique_ptr<ibFormDragItem>& item : m_items) {
		wxCustomDataObject* data = new wxCustomDataObject(item->GetFormat());
		composite->Add(data, preferred);
		m_data.push_back(data);
		preferred = false;
	}
	SetDataObject(composite);
}

ibSourceDragDropTarget::~ibSourceDragDropTarget() = default;

wxDragResult ibSourceDragDropTarget::OnData(wxCoord x, wxCoord y, wxDragResult def)
{
	if (!GetData())
		return wxDragNone;
	wxDataObjectComposite* composite = static_cast<wxDataObjectComposite*>(GetDataObject());
	if (composite == nullptr)
		return wxDragNone;

	const wxDataFormat fmt = composite->GetReceivedFormat();
	for (size_t i = 0; i < m_items.size(); ++i) {
		ibFormDragItem* item = m_items[i].get();
		if (item->GetFormat() != fmt)
			continue;
		wxCustomDataObject* data = m_data[i];
		if (data != nullptr && data->GetSize() > 0) {
			ibReaderMemory reader(data->GetData(), (int)data->GetSize());
			if (item->LoadPayload(reader) && m_apply) {
				ibValueFrame* target = m_resolver ? m_resolver(x, y) : nullptr;
				if (m_deferred) {
					// DEFER out of the OS drop callback: a target on a tablebox goes with it when the apply draws the
					// form anew → use-after-free. Clone the DECODED item so it outlives THIS target, and run the apply
					// after the drag unwinds.
					DropApply apply = m_apply;
					std::shared_ptr<ibFormDragItem> clone(item->Clone());
					wxTheApp->CallAfter([apply, clone, target]() { apply(*clone, target); });
				}
				else {
					m_apply(*item, target);
				}
			}
		}
		return def;
	}
	return def;
}

///////////////////////////////////////////////////////////////////////////////

ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::ibVisualEditorHost(ibVisualEditor* handler, wxWindow* parent, long long tabId) :
	ibVisualHostClient(*ibFrontendMainFrame::GetFrame(), parent, tabId),
	m_formHandler(handler)
{
	// The canvas the card sits on — the window the host scrolls in: the panels' ground, so the form card stands off it;
	// taken again when the look changes.
	ibScrolled<ibPanel>* const canvas = GetContentWindow();
	canvas->SetOwnBackgroundColour(wxTHEME_COLOUR(FRAME));
	canvas->Bind(wxEVT_SYS_COLOUR_CHANGED, [canvas](wxSysColourChangedEvent& event) {
		canvas->SetOwnBackgroundColour(wxTHEME_COLOUR(FRAME));
		event.Skip();
	});

	m_back = new ibDesignerWindow(GetContentWindow(), wxID_ANY, wxPoint(10, 10));
	m_back->GetEventHandler()->Connect(wxID_ANY, wxEVT_LEFT_DOWN, wxMouseEventHandler(ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnClickBackPanel), nullptr, this);
	// The card resized by its border — the form selected (the desktop's EVT_INNER_FRAME_RESIZED entry).
	m_back->GetEventHandler()->Connect(wxID_ANY, wxEVT_INNER_FRAME_RESIZED, wxCommandEventHandler(ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnResizeBackPanel), nullptr, this);

	// The form canvas accepts any registered drag KIND: a source path → a bound control, a command → a bound
	// command button. It supplies only the RESOLVER (map the OS drop point to the ibValueFrame under it, by
	// walking wx parents to the owning object — the same resolution a click uses) and the APPLIER (run the decoded
	// item's ApplyDrop with THIS editor). A null resolve is fine: a source falls back to the form root, a command
	// climbs to the nearest command bar (the server's).
	m_back->GetFrameContentPanel()->SetDropTarget(
		new ibSourceDragDropTarget(
			[this](wxCoord x, wxCoord y) -> ibValueFrame* {
				const wxPoint screenPt = m_back->GetFrameContentPanel()->ClientToScreen(wxPoint(x, y));
				wxWindow* const hit = wxFindWindowAtPoint(screenPt);
				ibValueFrame* target = nullptr;
				for (wxWindow* w = hit; w != nullptr && target == nullptr; w = w->GetParent())
					target = GetObjectBase(w);
				// A command dropped on a command bar (the form's or a tablebox's) joins THAT bar — a new item, not a free
				// button. Its control handed to CreateCommandButton; cleared when the drop is elsewhere.
				const ibValueFrame* const barOwner = GetCommandBarOwner(hit);
				m_formHandler->SetPendingDropBar(barOwner != nullptr ? barOwner->GetControlId() : 0);
				return target;
			},
			[this](const ibFormDragItem& item, ibValueFrame* target) { item.ApplyDrop(m_formHandler, target); }));
}

wxWindow* ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::GetBackgroundWindow() const
{
	return m_back->GetFrameContentPanel();
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnClickFromApp(wxWindow* currentWindow, wxMouseEvent& event)
{
	if (event.GetEventType() == wxEVT_LEFT_DOWN) {
		OnLeftClickFromApp(currentWindow);
	}
	else if (event.GetEventType() == wxEVT_RIGHT_DOWN) {
		OnRightClickFromApp(currentWindow, event);
	}
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnClickBackPanel(wxMouseEvent& event)
{
	m_formHandler->SelectObject(m_formHandler->GetValueForm());
	event.Skip();
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnResizeBackPanel(wxCommandEvent& event)
{
	if (ibValueForm* const valueForm = m_formHandler->GetValueForm())
		m_formHandler->SelectObject(valueForm, true);
	event.Skip();
}

bool ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnLeftClickFromApp(wxWindow* currentWindow)
{
	// A TOOL OF A COMMAND BAR — the bar's command it runs is selected, as the desktop's bar did in the studio
	// (BuildCommandBarToolBar: SelectPropertyObject of FindItemByCommandId); a standard command is no item of the bar —
	// the bar's owner then, as a click on the bar elsewhere.
	if (ibValueFrame* const barOwner = GetCommandBarOwner(currentWindow)) {
		const ibViewCommandBar* const bar = barOwner->GetCommandBar();
		const ibProtocolNode entry = bar->FindEntryByPosition(bar->GetWindow()->ScreenToClient(wxGetMousePosition()));
		if (entry.Has(ibProtocol::ibForm::ibCommandBar::Position))
			m_formHandler->GetObjectTree()->SelectCommandItem(barOwner->GetControlId(),
				{ static_cast<unsigned int>(entry.GetInt(ibProtocol::ibForm::ibCommandBar::Position)) });
		else
			m_formHandler->SelectObject(barOwner);
		return true;
	}

	// A control's window, or one inside it; none up to the canvas — the form (the desktop's form was the content
	// panel's own object).
	wxWindow* wnd = currentWindow;
	while (wnd != nullptr && wnd != this) {
		ibValueFrame* founded = GetObjectBase(wnd);
		if (founded != nullptr) {
			ibValueFrame* oldObj = m_formHandler->GetSelectedObject();
			if (oldObj == nullptr || founded != oldObj->GetParent())
				m_formHandler->SelectObject(founded);
			return true;
		}
		wnd = wnd->GetParent();
	}

	m_formHandler->SelectObject(m_formHandler->GetValueForm());
	return true;
}

bool ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::OnRightClickFromApp(wxWindow* currentWindow, wxMouseEvent& event)
{
	// ON A COMMAND BAR — the bar's own menu (Add command, Paste), not its owner's (a table's "Add column"): the one its
	// node in the tree pops, as the desktop's bar popped it (BuildCommandBarToolBar, wxEVT_RIGHT_DOWN).
	if (const ibValueFrame* const barOwner = GetCommandBarOwner(currentWindow)) {
		ibValueLayerObject* const layer = m_formHandler->GetObjectTree()->FindEntry(barOwner->GetControlId());
		if (layer == nullptr)
			return false;
		ibMenu menu;
		layer->PrepareDefaultMenu(&menu);
		const int sel = GetPopupMenuSelectionFromUser(menu, ScreenToClient(currentWindow->ClientToScreen(event.GetPosition())));
		if (sel != wxID_NONE)
			layer->ExecuteMenu(sel);
		return true;
	}

	// The control the click is on, as a left click finds it — none: the form, which takes a paste.
	ibValueFrame* founded = nullptr;
	for (wxWindow* wnd = currentWindow; wnd != nullptr && wnd != this && founded == nullptr; wnd = wnd->GetParent())
		founded = GetObjectBase(wnd);
	if (founded == nullptr)
		founded = m_formHandler->GetValueForm();
	if (founded == nullptr)
		return false;

	if (founded != m_formHandler->GetSelectedObject())
		m_formHandler->SelectObject(founded);

	// On the stack: PopupMenu does NOT take ownership, and it blocks until the menu is dismissed, so the selection is
	// fully handled before the scope ends.
	ibVisualEditorItemPopupMenu menu(m_formHandler, currentWindow, founded);
	menu.UpdateUI(&menu);
	// over the host (an ib window), at the click: the window clicked may be a native one (a command bar)
	PopupMenu(&menu, ScreenToClient(currentWindow->ClientToScreen(event.GetPosition())));
	return true;
}

ibValueFrame* ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::GetCommandBarOwner(wxWindow* window) const
{
	// The control the window is in (none: the form) asked for its bar — the window is on it when the bar's is among
	// those it stands in.
	ibValueFrame* owner = nullptr;
	for (wxWindow* w = window; w != nullptr && owner == nullptr; w = w->GetParent())
		owner = GetObjectBase(w);
	if (owner == nullptr)
		owner = m_formHandler->GetValueForm();
	const ibViewCommandBar* const bar = owner != nullptr ? owner->GetCommandBar() : nullptr;
	for (wxWindow* w = window; bar != nullptr && w != nullptr; w = w->GetParent()) {
		if (w == bar->GetWindow())
			return owner;
	}
	return nullptr;
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::ClearObjectSelect()
{
	m_back->ClearSelection();
	m_back->Refresh();
}

// THE DESKTOP'S SetObjectSelect over the client's controls: what a control is drawn as is asked of it (GetWindow,
// GetSizer, a layout's box GetChildParent) instead of the desktop's host (GetWxObject), and the panel the box is drawn on
// is the window it sits in — a page's or a column's box is its notebook's or its table's, the first of its parents that
// is drawn as a window.
void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::SetObjectSelect(ibValueFrame* obj)
{
	if (obj == nullptr || obj == m_formHandler->GetValueForm()) {
		ClearObjectSelect();
		return;
	}

	// THE CONTROL AND ITS PARENTS HEAR IT, as the desktop's SetObjectSelect said it to them (OnSelected): a page, or the
	// page a selected control sits on, shows itself in its notebook.
	for (ibValueFrame* selected = obj; selected != nullptr; selected = selected->GetParent())
		selected->OnSelected();

	// The first of it and its parents that is drawn — a column has no window of its own, its table has.
	ibValueFrame* drawn = obj;
	while (drawn != nullptr && drawn->GetWindow() == nullptr && drawn->GetSizer() == nullptr)
		drawn = drawn->GetParent();
	if (drawn == nullptr || drawn == m_formHandler->GetValueForm()) {
		ClearObjectSelect();
		return;
	}

	wxSizer* sizer = nullptr;
	wxWindow* item = nullptr;
	wxWindow* selPanel = nullptr;

	if (wxWindow* const window = drawn->GetWindow()) {
		// A notebook's page is boxed as its notebook (the desktop's: asked of the control's class).
		ibValueFrame* const notebook = drawn->GetClassName() == ibProtocol::ibForm::ibType::Page ? drawn->GetParent() : nullptr;
		wxWindow* const boxed = notebook != nullptr && notebook->GetWindow() != nullptr ? notebook->GetWindow() : window;
		item = boxed;
		selPanel = boxed->GetParent();
	}
	else {
		sizer = drawn->GetSizer();
		// A layout's sizer holds the box what is in it is built in (GetChildParent), standing where the sizer stands: it is
		// boxed inside that box, at its edge — drawn on the panel, the box covered the frame; outside it, the layout it
		// stands in may end where it does (a layout drawing nothing round it lays its own out to its edge); and a sizer
		// laid out in another layout's box stands in that box's coordinates, not its containing window's.
		if (wxWindow* const own = drawn->GetChildParent()) {
			item = own;
			selPanel = own;
		}
		else {
			selPanel = sizer->GetContainingWindow();
		}
	}

	m_back->SetSelection(drawn, item, sizer, selPanel);

	m_back->Refresh();
	if (selPanel != nullptr)
		selPanel->Refresh();
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::ScrollToObject(ibValueFrame* obj)
{
	wxWindow* const win = obj != nullptr ? obj->GetWindow() : nullptr;
	if (win == nullptr)
		return;

	// The card scrolls in the canvas.
	ibScrolled<ibPanel>* const canvas = GetContentWindow();
	int stepx, stepy;
	canvas->GetScrollPixelsPerUnit(&stepx, &stepy);
	const wxRect viewRect(canvas->GetClientRect());
	const wxRect winRect(canvas->ScreenToClient(win->GetScreenPosition()), win->GetSize());
	if (viewRect.Contains(winRect) || stepx <= 0 || stepy <= 0)
		return;

	int startx, starty;
	canvas->GetViewStart(&startx, &starty);
	if (winRect.GetTop() < 0 || winRect.GetBottom() > viewRect.GetHeight())
		starty += (winRect.GetTop() < 0 ? winRect.GetTop() : winRect.GetBottom() - viewRect.GetHeight() + stepy) / stepy;
	if (winRect.GetLeft() < 0 || winRect.GetRight() > viewRect.GetWidth())
		startx += (winRect.GetLeft() < 0 ? winRect.GetLeft() : winRect.GetRight() - viewRect.GetWidth() + stepx) / stepx;

	canvas->Freeze();
	canvas->Scroll(startx, starty);
	canvas->Thaw();
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::SetCaption(const wxString& strCaption)
{
	m_back->SetTitle(strCaption);
	m_back->SetTitleStyle(wxCAPTION);
	m_back->ShowTitleBar(true);
}

void ibVisualEditorNotebook::ibVisualEditor::ibVisualEditorHost::UpdateVirtualSize()
{
	// The card at its best size, the form's; the canvas scrolls over the card and the margin it stands at.
	m_back->Layout();
	m_back->SetClientSize(m_back->GetBestSize());

	// Unscrolled: scrolled, the card stands where the scrolling moved it, and the canvas would shrink by twice that.
	ibScrolled<ibPanel>* const canvas = GetContentWindow();
	const wxPoint margin = canvas->CalcUnscrolledPosition(m_back->GetPosition());
	canvas->SetVirtualSize(m_back->GetSize() + wxSize(margin.x * 2, margin.y * 2));
	canvas->Refresh();
}

/////////////////////////////////////////////////////////////////////////////////

ibDesignerWindow::ibDesignerWindow(wxWindow* parent, wxWindowID id, const wxPoint& pos)
	: ibInnerFrame(parent, id, pos, wxDefaultSize, 0)
{
	ShowTitleBar(false);
	SetBackgroundColour(wxTHEME_COLOUR(FRAME));   // the panels' ground, so the form card stands off it

	Bind(wxEVT_PAINT, &ibDesignerWindow::OnPaint, this);
	// …taken again when the look changes
	Bind(wxEVT_SYS_COLOUR_CHANGED, [this](wxSysColourChangedEvent& event) {
		SetBackgroundColour(wxTHEME_COLOUR(FRAME));
		event.Skip();
	});
}

void ibDesignerWindow::SetSelection(ibValueFrame* object, wxWindow* window, wxSizer* sizer, wxWindow* panel)
{
	m_selectedObject = object;
	m_selectedWindow = window;
	m_selectedSizer = sizer;
	m_selectedPanel = panel;

	// Bound once: the same handler unbound first, so a panel selected again is not painted twice.
	if (panel != nullptr && panel != this) {
		panel->Unbind(wxEVT_PAINT, &ibDesignerWindow::OnPanelPaint, this);
		panel->Bind(wxEVT_PAINT, &ibDesignerWindow::OnPanelPaint, this);
	}

	// …and, a box drawn inside the window boxed (a layout's), every window in it the box's line runs over: it stands over
	// the panel there, and paints its part of the line (OnPanelPaint) — a layout drawing nothing round what it holds lays
	// a layout in it out to its own edge, whose box covered the line there. A window the line misses, and all in it, is
	// passed by.
	wxRect rect;
	if (panel == nullptr || panel != window || !GetSelectionRect(rect))
		return;
	const wxRect outer = wxRect(rect).Inflate(2);
	const wxRect inner = wxRect(rect).Deflate(2);
	const std::function<void(wxWindow*)> bindCrossed = [&](wxWindow* holder) {
		for (wxWindow* const child : holder->GetChildren()) {
			const wxRect at(panel->ScreenToClient(child->GetScreenPosition()), child->GetSize());
			if (!child->IsShown() || !at.Intersects(outer) || inner.Contains(at))
				continue;
			child->Unbind(wxEVT_PAINT, &ibDesignerWindow::OnPanelPaint, this);
			child->Bind(wxEVT_PAINT, &ibDesignerWindow::OnPanelPaint, this);
			bindCrossed(child);
		}
	};
	bindCrossed(panel);
}

bool ibDesignerWindow::GetSelectionRect(wxRect& rect) const
{
	if (m_selectedWindow != nullptr) {
		if (m_selectedPanel == nullptr || !m_selectedWindow->IsShown())
			return false;
		// Through the screen: a window in a static box stands in the box, not in the panel.
		rect = wxRect(m_selectedPanel->ScreenToClient(m_selectedWindow->GetScreenPosition()), m_selectedWindow->GetSize());
		// A layout's box is boxed inside it, the line's two pixels at its edge (SetObjectSelect).
		if (m_selectedPanel == m_selectedWindow) {
			rect.Deflate(1);
			return true;
		}
	}
	else if (m_selectedSizer != nullptr) {
		// Where the scrolling of its window puts it.
		wxPoint position = m_selectedSizer->GetPosition();
		if (const ibScrollHelper* scrolled = dynamic_cast<const ibScrollHelper*>(m_selectedSizer->GetContainingWindow()))
			position = scrolled->CalcScrolledPosition(position);
		rect = wxRect(position, m_selectedSizer->GetSize());
	}
	else {
		return false;
	}

	// Out to the border its place in the sizer gives it (ibVisualHostClient::PlaceChildren) on the sides it borders;
	// elsewhere a pixel round a window and nothing round a sizer.
	const wxSizerItem* const item = m_selectedObject != nullptr ? m_selectedObject->GetSizerItem() : nullptr;
	const int least = m_selectedWindow != nullptr ? 1 : 0;
	const int border = item != nullptr && item->GetBorder() != 0 ? item->GetBorder() : least;
	const auto side = [item, border, least](int direction) {
		return item != nullptr && (item->GetFlag() & direction) != 0 ? border : least;
	};

	rect.x -= side(wxLEFT);
	rect.y -= side(wxTOP);
	rect.width += side(wxLEFT) + side(wxRIGHT);
	rect.height += side(wxTOP) + side(wxBOTTOM);

	// …and inside the window it is drawn on, the line's two pixels in it, as a layout's box is above: a layout drawing
	// nothing round what it holds lays it out to its own edge, and the line's outer pixel there fell on the window round it,
	// which draws none — a field first in a row had the top of its box half as thick (2026-12-04). The window's room is its
	// sizer's where it lays out by one of its own: a scrolled one's, all it scrolls over.
	if (m_selectedPanel != nullptr) {
		const wxSizer* const own = m_selectedPanel->GetSizer();
		const wxRect room = own != nullptr ? wxRect(own->GetPosition(), own->GetSize())
			: wxRect(m_selectedPanel->GetClientSize());
		rect.Intersect(wxRect(room).Deflate(1));
	}
	return true;
}

void ibDesignerWindow::DrawSelection(wxDC& dc) const
{
	wxRect rect;
	if (!GetSelectionRect(rect))
		return;

	dc.SetPen(wxPen(m_selectedSizer != nullptr ? *wxBLUE : *wxRED, 2, wxPENSTYLE_SHORT_DASH));
	dc.SetBrush(*wxTRANSPARENT_BRUSH);
	dc.DrawRectangle(rect);
}

void ibDesignerWindow::OnPaint(wxPaintEvent& event)
{
	// THE CARD FIRST, THE BOX OVER IT: the card paints the whole of itself (ibWindow::OnPaint, from its buffer), so the
	// box drawn before its pass was painted over. Its pass runs here, and the box goes on the same paint after it.
	ibInnerFrame::OnPaint(event);

	if (m_selectedPanel == nullptr || m_selectedPanel != GetFrameContentPanel())
		return;

	// The box in the panel's coordinates, where the panel stands in the card — through the screen, as the box itself.
	wxPaintDC dc(this);
	const wxPoint origin = ScreenToClient(m_selectedPanel->GetScreenPosition());
	dc.SetDeviceOrigin(origin.x, origin.y);
	DrawSelection(dc);
}

void ibDesignerWindow::OnPanelPaint(wxPaintEvent& event)
{
	// The panel the box is drawn on, or a window in it the box's line runs over (SetSelection).
	wxWindow* const panel = wxDynamicCast(event.GetEventObject(), wxWindow);
	if (m_panelPainting || panel == nullptr || m_selectedPanel == nullptr ||
		(panel != m_selectedPanel && !m_selectedPanel->IsDescendant(panel))) {
		event.Skip();
		return;
	}

	// THE PANEL FIRST, THE BOX OVER IT: an ib panel paints the whole of itself (ibWindow::OnPaint, from its buffer), so
	// the box drawn before its pass was painted over. Its pass runs here — the event again, past this handler — and the
	// box goes on the same paint after it (one paint DC per window and paint: the panel's and this one are the same).
	m_panelPainting = true;
	wxPaintEvent own(event);
	panel->GetEventHandler()->ProcessEvent(own);
	m_panelPainting = false;

	// …a window in it at the panel's coordinates, through the screen, as the box itself.
	wxPaintDC dc(panel);
	if (panel != m_selectedPanel) {
		const wxPoint origin = panel->ScreenToClient(m_selectedPanel->ClientToScreen(wxPoint(0, 0)));
		dc.SetDeviceOrigin(origin.x, origin.y);
	}
	DrawSelection(dc);
}
