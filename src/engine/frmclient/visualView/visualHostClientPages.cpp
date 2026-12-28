#include "visualHostClientPages.h"

#include <wx/dcclient.h>
#include <wx/sizer.h>

#include "deskgui/univ/colourScheme.h"
#include "deskgui/univ/theme.h"

wxBEGIN_EVENT_TABLE(ibVisualHostPagesBar, ibWindow)
	EVT_PAINT(ibVisualHostPagesBar::OnPaint)
	EVT_SIZE(ibVisualHostPagesBar::OnSize)
	EVT_MOTION(ibVisualHostPagesBar::OnMotion)
	EVT_LEAVE_WINDOW(ibVisualHostPagesBar::OnLeaveWindow)
	EVT_LEFT_DOWN(ibVisualHostPagesBar::OnLeftDown)
wxEND_EVENT_TABLE()

ibVisualHostPagesBar::ibVisualHostPagesBar(wxWindow* parent, std::function<void(long long page)> picked)
	: ibWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE, wxT("visualHostPages")),
	m_picked(std::move(picked))
{
	Hide();
}

void ibVisualHostPagesBar::SetPages(const std::vector<ibPage>& pages, long long selected)
{
	if (m_pageArray == pages && m_selected == selected)
		return;
	m_pageArray = pages;
	m_selected = selected;
	m_hovered = wxNOT_FOUND;
	InvalidateBestSize();
	Show(!m_pageArray.empty());
	Refresh();
}

std::vector<wxRect> ibVisualHostPagesBar::CalcPageRects(int width) const
{
	// Measured bold, as the one on show is drawn: picked, a title moves none after it.
	const wxFont bold = GetFont().Bold();
	const int margin = FromDIP(8), gap = FromDIP(18), height = GetCharHeight() + FromDIP(10);
	std::vector<wxRect> rects;
	int x = margin, y = 0;
	for (const ibPage& page : m_pageArray) {
		int extent = 0;
		GetTextExtent(page.m_title, &extent, nullptr, nullptr, nullptr, &bold);
		if (x > margin && x + extent + margin > width) {
			x = margin;
			y += height;
		}
		rects.emplace_back(x, y, extent, height);
		x += extent + gap;
	}
	return rects;
}

wxSize ibVisualHostPagesBar::DoGetBestClientSize() const
{
	const std::vector<wxRect> rects = CalcPageRects(wxMax(GetClientSize().x, FromDIP(100)));
	return wxSize(0, rects.empty() ? 0 : rects.back().GetBottom() + 1);
}

int ibVisualHostPagesBar::FindPage(const wxPoint& point) const
{
	const std::vector<wxRect> rects = CalcPageRects(GetClientSize().x);
	for (size_t idx = 0; idx < rects.size(); idx++) {
		if (rects[idx].Contains(point))
			return m_pageArray[idx].m_enabled && m_pageArray[idx].m_page != m_selected ? static_cast<int>(idx) : wxNOT_FOUND;
	}
	return wxNOT_FOUND;
}

void ibVisualHostPagesBar::SetHovered(int idx)
{
	if (m_hovered == idx)
		return;
	m_hovered = idx;
	SetCursor(idx != wxNOT_FOUND ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
	Refresh();
}

void ibVisualHostPagesBar::OnPaint(wxPaintEvent& WXUNUSED(event))
{
	ibThemePaintDC dc(this);
	const wxRect client = GetClientRect();
	dc.SetPen(*wxTRANSPARENT_PEN);
	dc.SetBrush(wxTHEME_COLOUR(WINDOW));
	dc.DrawRectangle(client);
	dc.SetPen(wxTHEME_COLOUR(SHADOW_IN));
	dc.DrawLine(client.x, client.GetBottom(), client.GetRight() + 1, client.GetBottom());

	const std::vector<wxRect> rects = CalcPageRects(client.width);
	for (size_t idx = 0; idx < rects.size(); idx++) {
		const ibPage& page = m_pageArray[idx];
		const bool selected = page.m_page == m_selected;
		dc.SetFont(selected ? GetFont().Bold() : GetFont());
		dc.SetTextForeground(!page.m_enabled ? wxTHEME_COLOUR(CONTROL_TEXT_DISABLED)
			: static_cast<int>(idx) == m_hovered ? wxTHEME_COLOUR(HYPERLINK) : wxTHEME_COLOUR(CONTROL_TEXT));
		dc.DrawText(page.m_title, rects[idx].x, rects[idx].y + FromDIP(4));
		if (selected) {
			dc.SetPen(*wxTRANSPARENT_PEN);
			dc.SetBrush(wxTHEME_COLOUR(HIGHLIGHT));
			dc.DrawRectangle(rects[idx].x, rects[idx].GetBottom() - FromDIP(2), rects[idx].width, FromDIP(2));
		}
	}
}

void ibVisualHostPagesBar::OnSize(wxSizeEvent& event)
{
	event.Skip();
	// Another width may want another number of lines: laid out again once this layout is done.
	InvalidateBestSize();
	if (IsShown() && GetBestSize().y != GetSize().y)
		CallAfter([this]() { GetParent()->Layout(); });
}

void ibVisualHostPagesBar::OnMotion(wxMouseEvent& event)
{
	SetHovered(FindPage(event.GetPosition()));
}

void ibVisualHostPagesBar::OnLeaveWindow(wxMouseEvent& WXUNUSED(event))
{
	SetHovered(wxNOT_FOUND);
}

void ibVisualHostPagesBar::OnLeftDown(wxMouseEvent& event)
{
	const int idx = FindPage(event.GetPosition());
	if (idx != wxNOT_FOUND)
		m_picked(m_pageArray[idx].m_page);
}
