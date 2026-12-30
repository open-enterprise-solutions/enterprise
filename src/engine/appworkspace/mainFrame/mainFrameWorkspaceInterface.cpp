#include "mainFrameWorkspace.h"

#include <functional>
#include <vector>

#include <variant>   // std::get — a style's value
#include <wx/artprov.h>
#include <wx/renderer.h>
#include <wx/popupwin.h>
#include <wx/dcbuffer.h>
#include <wx/settings.h>   // wxSystemSettings::GetAppearance — the look in force
#include <wx/config.h>     // the panel's view, kept on this machine
#include "deskgui/univ/menu.h"   // the panel's own menu — its three views (ibMenu, as the window takes it)

#include "core/style/style.h"   // ibStyle::Platform — the panel's colours
#include "deskgui/typeconv.h"
#include "frmclient/win/picture.h"   // the pictures, as they travel
#include "deskgui/univ/theme.h"          // the text of the panel's pages: the theme's alternate text
#include "deskgui/univ/colourScheme.h"
#include "deskgui/univ/ctrl/control.h"
#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/scrolwin.h"
#include "deskgui/univ/ctrl/staticBitmap.h"
#include "deskgui/univ/popupWindow.h"   // ibPopupWindow — the panel, the theme's popup

// THE SECTION PANEL — the desktop's (enterprise/mainFrame/mainFrameWorkspaceInterface.cpp) on the thin client: the
// same buttons, the same page in its popup, drawn line for line; what it shows is the server's schema Sections
// (frmserver/schema/workspace/sections.cpp) instead of the application read here, and a link opens its item through
// the schema's command — the window's call (ibFrontendMainFrameWorkspace::CreateSubSystem).

// THE PANEL'S COLOURS ARE THE PLATFORM STYLE'S, in the look in force, as the theme's (deskgui/univ/theme/lunaTheme.cpp)
// and the same tiers as the rest of the window: the panel the navigation ground, a section at rest the secondary one,
// the open section and its page the content, the line between them the chrome (docs/private/ui-palette.md). Taken as
// the panel is made, and again when the look changes (the panel's and its sections' OnSysColourChanged); a page that
// pops up takes them as it is made.
static wxColour StyleColour(ibStyleItem item)
{
	return typeConv::ColourToWxColour(std::get<ibColour>(ibStyle::Platform().Get(item,
		wxSystemSettings::GetAppearance().IsDark() ? ibStyleLook::Dark : ibStyleLook::Light)));
}

// THE PANEL'S VIEW — how a section is drawn: its picture and caption, its picture alone (a narrow column, the caption on
// hover) or its caption alone. The person's choice, from the panel's own menu; the client's, kept on this machine as the
// theme is (wxConfig — the browser keeps its own the same way, window/sections.js), numbered in the order the menu lists
// them. None chosen: pictures and captions.
enum class ibSectionsView {
	PicturesAndCaptions = 0,
	Pictures            = 1,
	Captions            = 2,
};

constexpr const wxChar* kSectionsViewEntry = wxT("SectionsView");

static ibSectionsView KeptSectionsView()
{
	switch (wxConfig::Get()->ReadLong(kSectionsViewEntry, static_cast<long>(ibSectionsView::PicturesAndCaptions))) {
	case static_cast<long>(ibSectionsView::Pictures):
		return ibSectionsView::Pictures;
	case static_cast<long>(ibSectionsView::Captions):
		return ibSectionsView::Captions;
	default:
		return ibSectionsView::PicturesAndCaptions;
	}
}

// A link's picture as an icon — what a link draws.
static wxIcon IconOf(const ibProtocolNode& item)
{
	wxIcon icon;
	const wxBitmap picture = ibProtocolPicture(item, ibProtocol::ibSchema::ibSections::Icon);
	if (picture.IsOk())
		icon.CopyFromBitmap(picture);
	return icon;
}

class ibSubSystemWindow : public ibWindow {

	// ----------------------------------------------------------------------------
	// ibSubSystemButton: search button used by search control
	// ----------------------------------------------------------------------------

	class ibSubSystemButton : public ibControl {

		wxString ChopText(wxDC& dc, const wxString& text, int max_size) {

			wxCoord x, y;

			// first check if the text fits with no problems
			dc.GetMultiLineTextExtent(text, &x, &y);
			if (x <= max_size)
				return text;
			unsigned int i, len = text.Length();
			unsigned int last_good_length = 0;
			for (i = 0; i < len; ++i) {

				wxString s = text.Left(i);
				s += wxT("...");
				dc.GetMultiLineTextExtent(s, &x, &y);
				if (x > max_size)
					break;
				last_good_length = i;
			}

			wxString ret = text.Left(last_good_length);
			ret += wxT("...");
			return ret;
		}

	public:

		void SetPopupWindow(wxPopupTransientWindow* wnd) {

			m_popupWindow = wnd;

			if (!wnd) {
				m_mainWindow->m_activeButton = nullptr;

				// A press outside the open panel closes it (the transient window does that on the way
				// down), and the release that ends the same press then arrives at whatever is under the
				// pointer. When that is this button the panel would be shut and opened again in the same
				// click, so a person could never put a section away by clicking its button.
				if (wxGetMouseState().LeftIsDown())
					m_closedByPressAt = wxGetLocalTimeMillis();
			}

			ibSubSystemButton::Refresh();
			ibSubSystemButton::Update();
		}

		void DismissPopupWindow() {

			if (m_popupWindow != nullptr)
				m_popupWindow->Dismiss();
		}

		const ibProtocolNode& GetSection() const { return m_section; }
		ibSubSystemWindow* GetMainWindow() const { return m_mainWindow; }

		// painted whole as it is sized: its tab and its shade are drawn across it
		ibSubSystemButton(ibSubSystemWindow* mainWindow, wxWindowID id, const ibProtocolNode& section)
			: ibControl(mainWindow, id, wxDefaultPosition, wxDefaultSize, wxNO_BORDER | wxFULL_REPAINT_ON_RESIZE),
			m_section(section), m_popupWindow(nullptr),
			m_mainWindow(mainWindow), m_bitmap(ibProtocolPicture(section, ibProtocol::ibSchema::ibSections::Picture)), m_eventType(wxEVT_BUTTON) {

			SetLabel(section.GetString(ibProtocol::ibSchema::ibSections::Title));
			ApplyView();

			m_normalFont = *wxNORMAL_FONT;
			m_selectedFont = *wxNORMAL_FONT;
			m_selectedFont.SetWeight(wxFONTWEIGHT_BOLD);
			m_measuringFont = m_selectedFont;

			ApplyThemeColours();

			SetCursor(wxCURSOR_HAND);
			SetBackgroundStyle(wxBG_STYLE_PAINT);
			EnableVisibleFocus(false);   // AcceptsFocus() alone does not stop the native view drawing its ring
		}

		virtual wxWindow* GetMainWindowOfCompositeControl() override { return m_mainWindow; }

		// Its caption on hover when the panel draws pictures alone — the only place it is then said.
		void ApplyView() {
			SetToolTip(m_mainWindow->GetView() == ibSectionsView::Pictures ? GetLabel() : wxString());
			Refresh();
		}

		// The section is shown by its own painting (bold, lighter fill when open); a focus ring on top of
		// that is macOS drawing the blue ring around a button that was clicked.
		bool AcceptsFocus() const override { return false; }

	protected:

		// The section's tiers - as it is made, and again when the look changes (OnSysColourChanged).
		void ApplyThemeColours() {
			// ⭐ NOT GREY (an accountant's review, 2026-09-22 — "too grey"; Max: "the selected one must be white, and a
			// section is not grey by default either", "whiter"). A section at rest is all but white with dark text,
			// lighter than the panel under it so it still reads as a button; the OPEN one is white and bold. It was
			// the dusty border colour darkened to 75 %, with white text — a slab of mid-grey down the window's side.
			// In the dark look the same tiers, dark (StyleColour).
			m_activeColour = wxTHEME_COLOUR(WINDOW);
			m_baseColour = StyleColour(ibStyleItem::SecondaryNavigation);   // #F5F7F8 in the light, a breath of blue

			m_borderPen = wxPen(StyleColour(ibStyleItem::DesktopBackground));
			m_baseColourPen = wxPen(m_activeColour);
		}

		void OnSysColourChanged(wxSysColourChangedEvent& event) {
			ApplyThemeColours();
			Refresh();
			event.Skip();
		}

		void OnLeftUp(wxMouseEvent& event) {
			const bool endsClosingPress = m_closedByPressAt != 0 && (wxGetLocalTimeMillis() - m_closedByPressAt) < 1500;
			m_closedByPressAt = 0;
			if (endsClosingPress)
				return;

			// Clicking the open section closes it. That click used to be the one case this
			// handler skipped, and the transient window does not dismiss itself here either,
			// so a panel could not be put away at all.
			if (m_popupWindow != nullptr) {
				DismissPopupWindow();
			}
			else {
				// The open panel belongs to the button that opened it, not to this one.
				if (m_mainWindow->m_activeButton != nullptr && m_mainWindow->m_activeButton != this)
					m_mainWindow->m_activeButton->DismissPopupWindow();

				wxCommandEvent open(m_eventType, m_mainWindow->GetId());

				open.SetEventObject(this);
				open.SetString(GetLabel());
				open.SetExtraLong(true);

				GetEventHandler()->ProcessEvent(open);
			}

			ibSubSystemButton::Refresh();
			ibSubSystemButton::Update();
		}

		void OnPaint(wxPaintEvent& e) {

			wxPaintDC dc(this);

			// Clear the background in case of a user bitmap with alpha channel
			dc.SetBrush(m_mainWindow->GetBackgroundColour());
			dc.Clear();

			wxCoord normal_textx, normal_texty;
			wxCoord selected_textx, selected_texty;
			wxCoord texty;

			// if the caption is empty, measure some temporary text
			wxString caption = GetLabel();
			if (caption.empty())
				caption = wxT("Xj");

			dc.SetFont(m_selectedFont);
			dc.GetMultiLineTextExtent(caption, &selected_textx, &selected_texty);

			dc.SetFont(m_normalFont);
			dc.GetMultiLineTextExtent(caption, &normal_textx, &normal_texty);

			// figure out the size of the tab
			wxSize tab_size = GetSize();

			wxCoord tab_height = tab_size.y;//tab_size.y -3;
			wxCoord tab_width = tab_size.x;

			wxRect in_rect = GetSize();//GetRect();

			wxCoord tab_x = in_rect.x;
			wxCoord tab_y = in_rect.y;// +in_rect.height - tab_height;

			bool active = m_popupWindow != nullptr;

			// select pen, brush and font for the tab to be drawn
			if (active) {
				dc.SetFont(m_selectedFont);
				texty = selected_texty;
			}
			else {
				dc.SetFont(m_normalFont);
				texty = normal_texty;
			}

			// create points that will make the tab outline
			int clip_width = tab_width;
			if (tab_x + clip_width > in_rect.x + in_rect.width)
				clip_width = (in_rect.x + in_rect.width) - tab_x;

			// since the above code above doesn't play well with WXDFB or WXCOCOA,
			// we'll just use a rectangle for the clipping region for now --		
			dc.SetClippingRegion(tab_x, tab_y, clip_width, tab_height);

			wxPoint border_points[6];
			if (m_flags & ibAUI_NB_BOTTOM) {
				border_points[0] = wxPoint(tab_x, tab_y);
				border_points[1] = wxPoint(tab_x, tab_y + tab_height - 6);
				border_points[2] = wxPoint(tab_x + 2, tab_y + tab_height - 4);
				border_points[3] = wxPoint(tab_x + tab_width - 2, tab_y + tab_height - 4);
				border_points[4] = wxPoint(tab_x + tab_width, tab_y + tab_height - 6);
				border_points[5] = wxPoint(tab_x + tab_width, tab_y);
			}
			else //if (m_flags & ibAUI_NB_TOP) {}
			{
				border_points[0] = wxPoint(tab_x, tab_y + tab_height);
				border_points[1] = wxPoint(tab_x, tab_y);
				border_points[2] = wxPoint(tab_x, tab_y);
				border_points[3] = wxPoint(tab_x + tab_width, tab_y);
				border_points[4] = wxPoint(tab_x + tab_width, tab_y);
				border_points[5] = wxPoint(tab_x + tab_width, tab_y + tab_height);

			}
			// TODO: else if (m_flags &ibAUI_NB_LEFT) {}
			// TODO: else if (m_flags &ibAUI_NB_RIGHT) {}

			int drawn_tab_yoff = border_points[1].y;
			int drawn_tab_height = border_points[0].y - border_points[1].y;

			wxColor back_color = m_baseColour;
			if (active) {

				// draw active tab
				// draw base background color
				wxRect r(tab_x, tab_y, tab_width, tab_height);
				dc.SetPen(wxPen(m_activeColour));
				dc.SetBrush(wxBrush(m_activeColour));
				dc.DrawRectangle(r.x, r.y, r.width, r.height);

				// this white helps fill out the gradient at the top of the tab
				wxColor gradient = m_activeColour;

				if (m_flags & ibAUI_NB_BOTTOM) {

					dc.SetPen(wxPen(gradient));
					dc.SetBrush(wxBrush(gradient));
					dc.DrawRectangle(r.x - 2, r.y - 1, r.width + 3, r.height + 4);

					// these two points help the rounded corners appear more antisynonymed
					dc.SetPen(wxPen(m_activeColour));

					dc.DrawPoint(r.x - 2, r.y - 1);
					dc.DrawPoint(r.x - r.width + 2, r.y - 1);
				}
				else {

					dc.SetPen(wxPen(gradient));
					dc.SetBrush(wxBrush(gradient));
					dc.DrawRectangle(r.x + 2, r.y + 1, r.width - 3, r.height - 5);

					// these two points help the rounded corners appear more antisynonymed
					dc.SetPen(wxPen(m_activeColour));


					dc.DrawPoint(r.x + 2, r.y + 1);
					dc.DrawPoint(r.x + r.width - 2, r.y + 1);

					dc.DrawPoint(r.x + 2, r.y + r.height - 5);
					dc.DrawPoint(r.x + r.width - 2, r.y + r.height - 5);

				}

				// set rectangle down a bit for gradient drawing
				r.SetHeight(r.GetHeight() / 2);
				r.x += 2;
				r.width -= 3;

				r.y += r.height;
				r.y -= 6;

				// draw gradient background
				wxColor top_color = gradient;
				wxColor bottom_color = gradient;

				dc.GradientFillLinear(r, bottom_color, top_color, wxNORTH);
			}
			else {

				// draw inactive tab
				wxRect r(tab_x, tab_y, tab_width, tab_height);

				// -- draw top gradient fill for glossy look
				wxColor top_color = m_baseColour;
				wxColor bottom_color = top_color;// .ChangeLightness(160);

				dc.GradientFillLinear(r, bottom_color, top_color, wxNORTH);

				// -- draw bottom fill for glossy look
				top_color = m_baseColour;
				bottom_color = m_baseColour;
				dc.GradientFillLinear(r, top_color, bottom_color, wxSOUTH);
			}

			// draw tab outline
			dc.SetPen(m_borderPen);
			dc.SetBrush(*wxTRANSPARENT_BRUSH);

			// there are two horizontal grey lines at the bottom of the tab control,
			// this gets rid of the top one of those lines in the tab control
			if (active) {

				if (m_flags & ibAUI_NB_BOTTOM)
					dc.SetPen(wxPen(m_baseColour.ChangeLightness(170)));
				// TODO: else if (m_flags &ibAUI_NB_LEFT) {}
				// TODO: else if (m_flags &ibAUI_NB_RIGHT) {}
				else //for ibAUI_NB_TOP
					dc.SetPen(m_baseColourPen);

				dc.DrawLine(border_points[0].x + 1,
					border_points[0].y,
					border_points[5].x,
					border_points[5].y);
			}

			int text_offset;
			int bitmap_offset = 0;
			const ibSectionsView view = m_mainWindow->GetView();

			if (view == ibSectionsView::Pictures && m_bitmap.IsOk()) {
				// The picture alone, in the middle of the button; the caption is its tooltip (ApplyView). A section with no
				// picture says its caption, as in the captions' view: a blank button names nothing.
				dc.DrawBitmap(m_bitmap,
					tab_x + (tab_width - m_bitmap.GetLogicalWidth()) / 2,
					drawn_tab_yoff + (drawn_tab_height / 2) - (m_bitmap.GetLogicalHeight() / 2),
					true);
				dc.DestroyClippingRegion();
				return;
			}

			if (m_bitmap.IsOk() && view == ibSectionsView::PicturesAndCaptions) {

				bitmap_offset = tab_x + ibControl::FromDIP(8);

				// draw bitmap
				dc.DrawBitmap(m_bitmap,
					bitmap_offset,
					drawn_tab_yoff + (drawn_tab_height / 2) - (m_bitmap.GetLogicalHeight() / 2),
					true);

				text_offset = bitmap_offset + m_bitmap.GetLogicalWidth();
				text_offset += ibControl::FromDIP(3); // bitmap padding
			}
			else {
				text_offset = tab_x + ibControl::FromDIP(8);
			}

			wxString draw_text = ChopText(dc,
				caption,
				tab_width - (text_offset - tab_x));

			// draw tab text — the content's on both, the open one told by its bold: white text was for the dark slab the
			// section used to be
			dc.SetTextForeground(wxTHEME_COLOUR(CONTROL_TEXT));

			dc.DrawText(draw_text,
				text_offset,
				drawn_tab_yoff + (drawn_tab_height) / 2 - (texty / 2) - 1);

			// The open section is told by its white and its bold: the dotted focus rectangle the tab art drew round its
			// caption is gone (2026-11-13, Max's look at the application)

			dc.DestroyClippingRegion();
		}

	private:

		unsigned int m_flags = ibAUI_NB_TOP | ibAUI_NB_LEFT;   // the tool bar's ibAUI_TB_TEXT stood here: the same bit

		ibProtocolNode m_section;   // a tree of its own (Clone) — the panel outlives the answer it came in
		wxPopupTransientWindow* m_popupWindow;
		wxLongLong m_closedByPressAt = 0;

		ibAuiToolBarItem item;

		wxFont m_normalFont;
		wxFont m_selectedFont;
		wxFont m_measuringFont;
		wxColour m_baseColour;

		wxPen m_baseColourPen;
		wxPen m_borderPen;

		wxColour m_activeColour;

		ibSubSystemWindow* m_mainWindow;
		wxBitmap m_bitmap;
		wxEventType   m_eventType;

		wxDECLARE_EVENT_TABLE();
	};

	// ⭐ THE COMMANDS OF A BLOCK OF A SECTION'S PAGE — each an icon and a caption, left-aligned, with no button around it.
	//
	// It was a wxButton with wxBORDER_NONE | wxBU_LEFT and an underlined font. On macOS a native button
	// centres its caption whatever wxBU_LEFT says, paints the system's grey over the colour it was given,
	// and a white background was set on it besides — so the page read as a column of centred, underlined,
	// grey words on white strips over a cream page. This draws the rows itself: icon and caption from the
	// left edge, the page's own colour behind them, and the underline only while the pointer is over the
	// words (the underline that says "this is a link" is shown at the moment it is useful).
	//
	// ONE WINDOW FOR ALL OF THEM: a window and a timer to each, a section of a hundred and thirty commands moved them all
	// at every notch of the wheel, and the page hung behind it (2026-12-30).
	class ibCommandLinks : public ibControl {
	public:

		// `open` — what a click on a link opens: the schema's Item, and how (its Type: a new item in Create, the default
		// anywhere else).
		ibCommandLinks(wxWindow* parent, const ibProtocolNode& block, std::function<void(long long item, int type)> open)
			: m_open(std::move(open))
		{
			ibControl::Create(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);

			SetBackgroundStyle(wxBG_STYLE_PAINT);
			SetForegroundColour(wxTHEME_COLOUR(CONTROL_TEXT_ALTERNATE));
			EnableVisibleFocus(false);

			// The caption is four points larger than the system's normal text: it is what a person came to
			// read, and it sits under a heading that is bold.
			wxFont font = *wxNORMAL_FONT;
			font.SetPointSize(font.GetPointSize() + 4);
			font.SetUnderlined(false);
			SetFont(font);

			wxClientDC dc(this);
			dc.SetFont(font);
			for (const ibProtocolNode& item : block.Children()) {
				ibLink link;
				link.m_caption = item.GetString(ibProtocol::ibSchema::ibSections::Title);
				link.m_icon = IconOf(item);
				link.m_item = item.GetInt(ibProtocol::ibSchema::ibSections::Item);
				link.m_type = static_cast<int>(item.GetInt(ibProtocol::ibSchema::ibSections::Type));

				const wxSize text = dc.GetTextExtent(link.m_caption);
				link.m_width = TextLeft(link) + text.x + 2 * Pad();
				m_rowHeight = wxMax(m_rowHeight, wxMax(link.m_icon.IsOk() ? link.m_icon.GetHeight() : 0, text.y) + 2 * Pad());
				m_links.push_back(std::move(link));
			}

			Bind(wxEVT_PAINT,        &ibCommandLinks::OnPaint,        this);
			Bind(wxEVT_MOTION,       &ibCommandLinks::OnMotion,       this);
			Bind(wxEVT_LEAVE_WINDOW, &ibCommandLinks::OnLeave,        this);
			Bind(wxEVT_LEFT_UP,      &ibCommandLinks::OnLeftUp,       this);
			Bind(wxEVT_ERASE_BACKGROUND, [](wxEraseEvent&) {});   // painted in full in OnPaint

			// The section page lives in a wxPopupTransientWindow, which holds the mouse while it is open;
			// on macOS that leaves the rows without motion and leave events. So the pointer is also looked
			// at from a timer, and the underline follows it even when nothing is delivered to the window.
			m_hoverTimer.SetOwner(this);
			Bind(wxEVT_TIMER, &ibCommandLinks::OnHoverTick, this);
			m_hoverTimer.Start(50);

			SetInitialSize(DoGetBestSize());
		}

		// The links do not take the focus. They live in a wxPopupTransientWindow, which closes itself when the
		// focus leaves it; a press on a row that took the focus closed the page before the release could
		// activate the row, and the release then went to the button that had the focus before.
		bool AcceptsFocus() const override { return false; }

	protected:

		wxSize DoGetBestSize() const override
		{
			int width = 0;
			for (const ibLink& link : m_links)
				width = wxMax(width, link.m_width);
			return wxSize(width, m_rowHeight * static_cast<int>(m_links.size()));
		}

	private:

		struct ibLink {
			wxString  m_caption;
			wxIcon    m_icon;
			long long m_item = 0;
			int       m_type = 0;
			int       m_width = 0;   // the icon and the words: the part of the row that is the command
		};

		int Gap() const { return FromDIP(8); }
		int Pad() const { return FromDIP(2); }

		int TextLeft(const ibLink& link) const { return link.m_icon.IsOk() ? link.m_icon.GetWidth() + Gap() : 0; }

		wxRect RowRect(int row) const { return wxRect(0, row * m_rowHeight, GetClientSize().x, m_rowHeight); }

		// The link under a point — on its icon or its words, not on the empty stretch to the right of them; none, wxNOT_FOUND.
		int LinkAt(const wxPoint& point) const
		{
			if (m_links.empty() || point.x < 0 || point.y < 0)
				return wxNOT_FOUND;
			const int row = point.y / m_rowHeight;
			return row < static_cast<int>(m_links.size()) && point.x < m_links[row].m_width ? row : wxNOT_FOUND;
		}

		void SetHovered(int row)
		{
			if (m_hovered == row)
				return;
			for (const int changed : { m_hovered, row })
				if (changed != wxNOT_FOUND)
					RefreshRect(RowRect(changed));
			m_hovered = row;
			ApplyCursor();
		}

		// The pointer shape comes from the window that holds the mouse, which in the section page is the
		// popup and not this one, so it is set on both.
		void ApplyCursor()
		{
			const wxCursor cursor = m_hovered != wxNOT_FOUND ? wxCursor(wxCURSOR_HAND) : wxNullCursor;
			SetCursor(cursor);
			for (wxWindow* parent = GetParent(); parent != nullptr; parent = parent->GetParent()) {
				parent->SetCursor(cursor);
				if (dynamic_cast<wxPopupTransientWindow*>(parent) != nullptr)
					break;
			}
		}

		void OnMotion(wxMouseEvent& event)
		{
			SetHovered(LinkAt(event.GetPosition()));
			event.Skip();
		}

		void OnLeave(wxMouseEvent& event)
		{
			SetHovered(wxNOT_FOUND);
			event.Skip();
		}

		void OnHoverTick(wxTimerEvent&)
		{
			// what is scrolled off the page is under no pointer
			const wxPoint pointer = wxGetMousePosition();
			const wxWindow* page = GetParent();
			if (!IsShownOnScreen() || !page->GetClientRect().Contains(page->ScreenToClient(pointer))) {
				SetHovered(wxNOT_FOUND);
				return;
			}
			SetHovered(LinkAt(ScreenToClient(pointer)));
			if (m_hovered != wxNOT_FOUND)
				ApplyCursor();   // the system puts the arrow back whenever the pointer moves
		}

		void OnLeftUp(wxMouseEvent& event)
		{
			event.Skip();
			if (const int row = LinkAt(event.GetPosition()); row != wxNOT_FOUND)
				m_open(m_links[row].m_item, m_links[row].m_type);
		}

		void OnPaint(wxPaintEvent&)
		{
			// The buffer is of what is to be painted, not of the window: it is as tall as all its links, and a scrolled page
			// shows a strip more of it at a notch.
			wxPaintDC paint(this);
			const wxRect shown = GetUpdateRegion().GetBox();
			if (shown.IsEmpty())
				return;
			paint.SetDeviceOrigin(shown.x, shown.y);
			wxBufferedDC dc(&paint, shown.GetSize());
			dc.SetDeviceOrigin(-shown.x, -shown.y);

			// Behind the rows is whatever the page behind them is — no colour of their own.
			dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
			dc.Clear();

			const wxFont font = GetFont();
			dc.SetTextForeground(GetForegroundColour());

			for (int row = 0; row < static_cast<int>(m_links.size()); ++row) {
				const wxRect rect = RowRect(row);
				if (!rect.Intersects(shown))
					continue;
				const ibLink& link = m_links[row];
				if (link.m_icon.IsOk())
					dc.DrawIcon(link.m_icon, 0, rect.y + (rect.height - link.m_icon.GetHeight()) / 2);
				dc.SetFont(row == m_hovered ? font.Underlined() : font);
				dc.DrawText(link.m_caption, TextLeft(link), rect.y + (rect.height - dc.GetCharHeight()) / 2);
			}
		}

		std::vector<ibLink> m_links;
		int      m_rowHeight = 0;
		int      m_hovered = wxNOT_FOUND;   // the row under the pointer
		wxTimer  m_hoverTimer;
		std::function<void(long long item, int type)> m_open;
	};

	class ibPopupSubWindow : public ibPopupWindow<wxPopupTransientWindow> {

		class ibScrolledSubWindow : public ibScrolled<ibWindow> {

		public:

			ibScrolledSubWindow() : ibScrolled<ibWindow>() {}
			ibScrolledSubWindow(ibPopupSubWindow* parent,
				wxWindowID winid = wxID_ANY) : ibScrolled<ibWindow>(parent, winid, wxDefaultPosition, wxDefaultSize, wxBORDER_SUNKEN | wxHSCROLL | wxVSCROLL), m_popupWindow(parent)
			{
				wxBoxSizer* sizerMain = new wxBoxSizer(wxHORIZONTAL);
				wxBoxSizer* sizerLeft = new wxBoxSizer(wxVERTICAL);
				std::vector<wxBoxSizer*> actions;

				// THE PAGE — the schema's blocks, in the panel's order (frmserver/schema/workspace/sections.cpp, PageOf). The
				// left column: the section's own items at the top under no heading (Important first), the navigation
				// groups the application declares, each subsection with what it and its own hold. The right column —
				// THE ACTIONS PANEL: the platform's groups (Create, Reports, Service), then the declared ones.
				for (const ibProtocolNode& block : m_popupWindow->GetSection().FindChild(ibProtocol::ibSchema::ibSections::Blocks).Children()) {
					const wxString title = block.GetString(ibProtocol::ibSchema::ibSections::Title);
					if (block.GetInt(ibProtocol::ibSchema::ibSections::Column) == static_cast<int>(ibProtocol::ibSchema::ibSections::ibColumn::Right)) {
						actions.push_back(CreateCaptionedBlock(title, block, ibProtocolPicture(block, ibProtocol::ibSchema::ibSections::Picture),
							block.GetString(ibProtocol::ibSchema::ibSections::Tooltip)));
						continue;
					}
					// The section's own items stand under its name, as the actions stand under theirs: the page has its head,
					// and the two columns' first items are level - under no heading they started where the actions' heading
					// stood (2026-11-13)
					sizerLeft->Add(CreateCaptionedBlock(title.IsEmpty() ? wxString(m_popupWindow->GetSection().GetString(ibProtocol::ibSchema::ibSections::Title)) : title,
						block, ibProtocolPicture(block, ibProtocol::ibSchema::ibSections::Picture),
						block.GetString(ibProtocol::ibSchema::ibSections::Tooltip)), 0, wxEXPAND, FromDIP(5));
				}

				sizerMain->Add(sizerLeft, 0, 0, 0);

				// The actions one under another while they fit; a block that does not begins a column of its own, as long as there is room
				// across - a long section scrolled with half its page empty (2026-12-27).
				const wxSize room = m_popupWindow->GetClientSize() - FromDIP(wxSize(40, 20));
				const int gap = 50;
				wxBoxSizer* column = nullptr;
				int left = sizerLeft->CalcMin().x, width = 0, height = 0;   // what stands before the column, and the column
				for (wxBoxSizer* const block : actions) {
					const wxSize size = block->CalcMin();
					if (column == nullptr || (height + size.y > room.y && left + width + gap + size.x <= room.x)) {
						left += width + gap;
						width = height = 0;
						column = new wxBoxSizer(wxVERTICAL);
						sizerMain->Add(gap, 0, 0, wxEXPAND, FromDIP(5));
						sizerMain->Add(column, 0, 0, FromDIP(5));
					}
					column->Add(block, 0, wxEXPAND, FromDIP(5));
					width = wxMax(width, size.x);
					height += size.y;
				}

				// …and a margin round the page: the first heading stood 5 px off its corner
				wxBoxSizer* sizerPage = new wxBoxSizer(wxVERTICAL);
				sizerPage->Add(sizerMain, 1, wxALL, FromDIP(10));
				SetSizer(sizerPage);
				Layout();

				SetBackgroundColour(wxTHEME_COLOUR(WINDOW));
				SetForegroundColour(wxTHEME_COLOUR(CONTROL_TEXT_ALTERNATE));
			}

		private:

			// ONE CAPTIONED BLOCK of the page — a heading and the items under it. A declared group brings its picture
			// (beside the heading) and its tooltip (on it); the platform's have neither.
			wxBoxSizer* CreateCaptionedBlock(const wxString& caption, const ibProtocolNode& block,
				const wxBitmap& picture = wxNullBitmap, const wxString& tooltip = wxEmptyString) {

				wxBoxSizer* sizerBlock = new wxBoxSizer(wxVERTICAL);
				ibStaticText* st = new ibStaticText(this, wxID_ANY, caption, wxDefaultPosition, wxDefaultSize, 0);

				st->SetForegroundColour(wxTHEME_COLOUR(CONTROL_TEXT_ALTERNATE));
				st->Wrap(-1);
				// the size of the items under it, bold: a point smaller than they were, a heading read below its items
				st->SetFont([]{ wxFont f = *wxNORMAL_FONT; f.SetPointSize(f.GetPointSize() + 4); f.MakeBold(); return f; }());
				if (!tooltip.IsEmpty())
					st->SetToolTip(tooltip);

				if (picture.IsOk()) {
					wxBoxSizer* sizerHeading = new wxBoxSizer(wxHORIZONTAL);
					ibStaticBitmap* sb = new ibStaticBitmap(this, wxID_ANY, picture);
					if (!tooltip.IsEmpty())
						sb->SetToolTip(tooltip);
					sizerHeading->Add(sb, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(5));
					sizerHeading->Add(st, 0, wxALIGN_CENTER_VERTICAL | wxALL, FromDIP(5));
					sizerBlock->Add(sizerHeading, 0, wxEXPAND, 0);
				}
				else
					sizerBlock->Add(st, 0, wxALL | wxEXPAND, FromDIP(5));

				wxBoxSizer* sizerSpacer = new wxBoxSizer(wxHORIZONTAL);
				sizerSpacer->Add(20, 0, 0, wxEXPAND, FromDIP(5));

				// The schema's own command — the server opens the item, as the panel's link opened it.
				sizerSpacer->Add(new ibCommandLinks(this, block, [this](long long item, int type) { m_popupWindow->Open(item, type); }),
					1, wxEXPAND, FromDIP(5));
				sizerBlock->Add(sizerSpacer, 1, wxEXPAND, FromDIP(5));
				return sizerBlock;
			}

			ibPopupSubWindow* m_popupWindow;
		};

	public:

		const ibProtocolNode& GetSection() const { return m_currentButton->GetSection(); }

		// An item of the page opened — through the window (ibSubSystemWindow's Open), and the page put away once it has:
		// a click inside wxPopupTransientWindow doesn't dismiss it on every platform.
		// ⭐ AFTER THE CLICK, NOT INSIDE IT. The command can ask a question, and the question's modal loop runs this page's
		// fade and the deletes waiting for idle: the page faded out and was destroyed under its link's handler, which read
		// its freed members next (two dumps, 2026-12-03). Posted to the window, which outlives the page, the command runs
		// with nothing of the page on the stack, and the page is put away through its button, which holds it only while
		// it is open.
		void Open(long long item, int type) const {
			ibSubSystemButton* const button = m_currentButton;
			button->GetMainWindow()->CallAfter([button, item, type] {
				if (button->GetMainWindow()->Open(item, type))
					button->DismissPopupWindow();
			});
		}

		// ctors
		ibPopupSubWindow() : m_currentButton(nullptr) {}
		ibPopupSubWindow(wxWindow* parent, ibSubSystemButton* btn, const wxPoint& point, const wxSize& size, int style = wxBORDER_NONE | wxPU_CONTAINS_CONTROLS)
			: ibPopupWindow<wxPopupTransientWindow>(parent, style), m_currentButton(btn) {

			wxPopupTransientWindow::SetPosition(point);
			wxPopupTransientWindow::SetSize(size);
			wxPopupTransientWindow::SetBackgroundColour(StyleColour(ibStyleItem::DesktopBackground));

			wxBoxSizer* bSizer1 = new wxBoxSizer(wxHORIZONTAL);

			m_staticLine = new wxWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize);
			m_staticLine->SetBackgroundColour(StyleColour(ibStyleItem::DesktopBackground));
			m_staticLine->SetMinSize(wxSize(1, -1));
			bSizer1->Add(m_staticLine, 0, wxEXPAND | wxALL, 0);

			m_mainWindow = new ibScrolledSubWindow(this, wxID_ANY);
			// A form's own step (visualHostClient.cpp): three of 5 px a notch of the wheel moved the page by less than a row, and a
			// long section crept (2026-12-30).
			m_mainWindow->SetScrollRate(FromDIP(10), FromDIP(20));

			// The content surface inside the popup — the theme's content colour, as the editor / tree / lists (it was a
			// cream of its own until 2026-11-12).
			m_mainWindow->SetBackgroundColour(wxTHEME_COLOUR(WINDOW));

			bSizer1->Add(m_mainWindow, 1, wxEXPAND | wxALL, 0);

			SetSizer(bSizer1);
			Layout();

			// Fade animation. Start fully transparent — the timer ramps
			// alpha up to 255 on Popup and back to 0 on Dismiss, with
			// the actual base-class Dismiss deferred until the fade-out
			// finishes. Switching subsystem tabs cross-fades the popups
			// because the framework dismisses the previous one (its
			// fade-out runs in parallel with the new one's fade-in).
			m_fadeTimer.SetOwner(this, m_fadeTimerId);
			SetTransparent(0);
			Bind(wxEVT_TIMER, &ibPopupSubWindow::OnFadeTick, this, m_fadeTimerId);

			// ESCAPE PUTS THE PAGE AWAY. The keys come to it, and one it leaves alone is the application's: the form under the page was
			// closed (ibAppWorkspace::OnKeyEvent) and the page stayed.
			Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& event) {
				if (event.GetKeyCode() == WXK_ESCAPE)
					Dismiss();
				else
					event.Skip();
			});
		}

		// Implement base class pure virtuals.
		virtual void Popup(wxWindow* focus = nullptr) override {
			m_dismissPending = false;
			m_currentButton->SetPopupWindow(this);
			wxPopupTransientWindow::Popup(focus);
			StartFade(255);
		}

		virtual void Dismiss() override {
			if (m_dismissPending)
				return;   // already fading out; a second ask would restart the ramp
			m_currentButton->SetPopupWindow(nullptr);
			m_dismissPending = true;
			StartFade(0);
		}

	private:

		void StartFade(int target) {
			m_targetAlpha = target;
			if (!m_fadeTimer.IsRunning())
				m_fadeTimer.Start(15);  // ~60 FPS
		}

		void OnFadeTick(wxTimerEvent&) {
			constexpr int step = 48;  // ~5 ticks for full 0..255 transition
			if (m_currentAlpha < m_targetAlpha)
				m_currentAlpha = std::min(m_targetAlpha, m_currentAlpha + step);
			else
				m_currentAlpha = std::max(m_targetAlpha, m_currentAlpha - step);

			SetTransparent(m_currentAlpha);

			if (m_currentAlpha == m_targetAlpha) {
				m_fadeTimer.Stop();
				if (m_dismissPending && m_currentAlpha == 0) {
					wxPopupTransientWindow::Dismiss();
					Destroy();   // one window per opening, and nothing deleted them
				}
			}
		}

		static constexpr int m_fadeTimerId = wxID_HIGHEST + 4001;

		wxWindow*          m_staticLine    = nullptr;
		ibSubSystemButton* m_currentButton = nullptr;
		ibScrolledSubWindow* m_mainWindow  = nullptr;

		wxTimer m_fadeTimer;
		int     m_currentAlpha   = 0;
		int     m_targetAlpha    = 255;
		bool    m_dismissPending = false;
	};

	ibSubSystemButton* CreateSubMenu(const ibProtocolNode& section) {
		return m_arrayPageButton.emplace_back(
			new ibSubSystemButton(this, wxID_ANY, section.Clone()));
	}

public:

	// An item of a page opened — the window's call; true when it was.
	using Opener = std::function<bool(long long item, int type)>;

	ibSubSystemWindow() : ibWindow(), m_activeButton(nullptr) {}
	ibSubSystemWindow(wxWindow* parent,
		wxWindowID id,
		const ibProtocolNode& shown,
		Opener open,
		const wxPoint& pos = wxDefaultPosition,
		const wxSize& size = wxDefaultSize,
		long style = 0,
		const wxString& name = wxASCII_STR(wxPanelNameStr)) : ibWindow(parent, id, pos, size, style, name), m_activeButton(nullptr),
		m_open(std::move(open))
	{
		// The sections the server shows this person — only those they may use come; the pictures they name — each
		// section's, its blocks', their items' — asked of the server at once, not a call per link drawn.
		ibProtocolPictureReceive(shown);
		for (const ibProtocolNode& section : shown.FindChild(ibProtocol::ibSchema::ibSections::Sections).Children())
			CreateSubMenu(section);

		// The navigation ground — one tier between the chrome and the page's content (#DDE4E8 in the light). Was
		// ibAUI_DEFAULT_COLOUR (dark navy) lightened — read as a muddy mid-grey. Taken again when the look changes.
		ibWindow::SetBackgroundColour(StyleColour(ibStyleItem::Navigation));

		Bind(wxEVT_CONTEXT_MENU, &ibSubSystemWindow::OnContextMenu, this);
	}

	ibSectionsView GetView() const { return m_view; }

	// The column's width in a view: a square button's for pictures alone, the captions' for the other two.
	int GetViewWidth() const { return FromDIP(m_view == ibSectionsView::Pictures ? ms_picture_width : ms_text_width); }

protected:

	void OnSysColourChanged(wxSysColourChangedEvent& event) {
		ibWindow::SetBackgroundColour(StyleColour(ibStyleItem::Navigation));
		Refresh();
		event.Skip();
	}

	void OnEventSize(wxSizeEvent& event) {
		unsigned int text_height_total = 0;
		for (auto& staticText : m_arrayPageButton) {
			staticText->SetSize(0, text_height_total, event.m_size.x, ms_text_height);
			text_height_total += ms_text_height;
		}
		event.Skip();
	}

	// The panel's own menu — its three views, the one in force checked; another chosen is kept and drawn at once.
	void OnContextMenu(wxContextMenuEvent& WXUNUSED(event)) {
		const std::pair<ibSectionsView, wxString> views[] = {
			{ ibSectionsView::PicturesAndCaptions, _("Pictures and captions") },
			{ ibSectionsView::Pictures,            _("Pictures only") },
			{ ibSectionsView::Captions,            _("Captions only") },
		};
		ibMenu menu;
		for (const auto& [view, caption] : views)
			menu.AppendRadioItem(wxID_HIGHEST + 1 + static_cast<int>(view), caption)->Check(view == m_view);
		const int picked = GetPopupMenuSelectionFromUser(menu);
		for (const auto& [view, caption] : views) {
			if (picked == wxID_HIGHEST + 1 + static_cast<int>(view))
				SetView(view);
		}
	}

	void SetView(ibSectionsView view) {
		if (view == m_view)
			return;
		m_view = view;
		wxConfig::Get()->Write(kSectionsViewEntry, static_cast<long>(view));
		for (ibSubSystemButton* button : m_arrayPageButton)
			button->ApplyView();
		// The column takes the view's width: the pane is sized by the manager that docks it.
		if (ibAuiManager* const manager = ibAuiManager::GetManager(this)) {
			ibAuiPaneInfo& pane = manager->GetPane(this);
			pane.MinSize(GetViewWidth(), 25).BestSize(GetViewWidth(), -1);
			manager->Update();
		}
	}

	void OnEventButton(wxCommandEvent& event) {

		auto iterator = std::find(
			m_arrayPageButton.begin(), m_arrayPageButton.end(), event.GetEventObject());

		if (iterator != m_arrayPageButton.end())
			m_activeButton = *iterator;
		else
			m_activeButton = nullptr;

		if (event.GetExtraLong()) {

			const wxPoint& pos = GetScreenPosition();
			const wxSize& size = GetSize();

			const wxSize& main_size = wxGetTopLevelParent(this)->GetSize();

			ibPopupSubWindow* subWindow = new ibPopupSubWindow(this,
				m_activeButton,
				{ pos.x + size.x - 5, pos.y + 1 },
				{ main_size.x - size.x - 20, size.y - 5 }
			);

			subWindow->Popup();
		}

		event.Skip();
	}

public:

	bool Open(long long item, int type) const { return m_open && m_open(item, type); }

private:

	ibSubSystemButton* m_activeButton;
	Opener             m_open;
	ibSectionsView     m_view = KeptSectionsView();

	static const int ms_text_height = 35;
	static const int ms_text_width = 200;
	static const int ms_picture_width = 44;

	std::vector<ibSubSystemButton*> m_arrayPageButton;

	wxDECLARE_EVENT_TABLE();
};

wxBEGIN_EVENT_TABLE(ibSubSystemWindow::ibSubSystemButton, ibControl)
EVT_LEFT_UP(ibSubSystemWindow::ibSubSystemButton::OnLeftUp)
EVT_PAINT(ibSubSystemWindow::ibSubSystemButton::OnPaint)
EVT_SYS_COLOUR_CHANGED(ibSubSystemWindow::ibSubSystemButton::OnSysColourChanged)
wxEND_EVENT_TABLE()

wxBEGIN_EVENT_TABLE(ibSubSystemWindow, ibWindow)
EVT_BUTTON(wxID_ANY, ibSubSystemWindow::OnEventButton)
EVT_SIZE(ibSubSystemWindow::OnEventSize)
EVT_SYS_COLOUR_CHANGED(ibSubSystemWindow::OnSysColourChanged)
wxEND_EVENT_TABLE()

//////////////////////////////////////////////////////////////////////////////

void ibFrontendMainFrameWorkspace::CreateSubSystem()
{
	// The sections are the server's: asked of the schema when the application offers it (the frame's Schemas) — a
	// server that does not is not asked, and the window goes without the panel.
	bool offered = false;
	for (const ibProtocolNode& schema : GetCommunicator().GetFrame().GetList(ibProtocol::ibFrame::Schemas)) {
		if (schema.AsInt() == static_cast<long long>(ibProtocol::ibSchema::ibKind::Sections))
			offered = true;
	}
	if (!offered)
		return;

	ibProtocolNode params, shown;
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Sections));
	if (!Call(ibProtocol::ibMethod::Schema, params, shown))
		return;

	const bool hasInterface = !shown.FindChild(ibProtocol::ibSchema::ibSections::Sections).Children().empty();

	if (hasInterface) {

		ibAuiPaneInfo m_infoSection;
		m_infoSection.Name(wxT("section"));
		m_infoSection.Left();
		m_infoSection.CaptionVisible(false);
		m_infoSection.Movable(false);
		m_infoSection.Dockable(false);
		m_infoSection.Fixed();

		// A link opens its item through the schema's own command — Open {Item, Type}.
		ibSubSystemWindow* const panel = new ibSubSystemWindow(this, wxID_ANY, shown, [this](long long item, int type) {
				ibProtocolNode open, answer;
				open.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Sections))
					.SetValue(ibProtocol::ibSchema::Command, static_cast<int>(ibProtocol::ibSchema::ibCommand::Open));
				open.Child(ibProtocol::ibSchema::Args).SetValue(ibProtocol::ibSchema::ibSections::Item, item).SetValue(ibProtocol::ibSchema::ibSections::Type, type);
				return Call(ibProtocol::ibMethod::Schema, open, answer);
			});
		// As wide as the view kept on this machine draws it.
		m_infoSection.MinSize(panel->GetViewWidth(), 25);
		m_mgr.AddPane(panel, m_infoSection);
		m_mgr.Update();
	}
}

//////////////////////////////////////////////////////////////////////////////
