////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : the place a picture of a form is drawn in
////////////////////////////////////////////////////////////////////////////

#include "pictureArea.h"

#include <cstring>        // std::memcmp - the same picture set again

#include <wx/image.h>

#include "deskgui/univ/theme.h"             // ibThemeEngine — a border's colour is the theme's
#include "deskgui/univ/colourScheme.h"      // wxTHEME_COLOUR
#include "frmclient/win/picture.h"          // ibProtocolImage

ibPictureArea::ibPictureArea(wxWindow* parent)
	: ibControl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE)
{
	Bind(wxEVT_PAINT, &ibPictureArea::OnPaint, this);
}

void ibPictureArea::SetPicture(const ibPicture& picture)
{
	const ibMemoryBuffer& bytes = picture.GetData();
	const ibMemoryBuffer& held = m_picture.GetData();
	if (bytes.GetDataLen() == held.GetDataLen()
		&& (bytes.IsEmpty() || std::memcmp(bytes.GetData(), held.GetData(), bytes.GetDataLen()) == 0))
		return;
	m_picture = picture;
	m_fitted = wxBitmap();
	const ibSize size = picture.GetSize();
	m_size = wxSize(size.m_width, size.m_height);
	InvalidateBestSize();
	Refresh();
}

void ibPictureArea::OnPaint(wxPaintEvent& WXUNUSED(event))
{
	ibThemePaintDC dc(this);
	const wxSize place = GetClientSize();
	if (place.x <= 0 || place.y <= 0)
		return;
	if (m_size.x <= 0 || m_size.y <= 0) {
		if (m_hasFrame) {
			dc.SetPen(wxPen(wxTHEME_COLOUR(SHADOW_IN)));
			dc.SetBrush(*wxTRANSPARENT_BRUSH);
			dc.DrawRectangle(wxRect(place));
		}
		return;
	}
	double scale = wxMin(static_cast<double>(place.x) / m_size.x, static_cast<double>(place.y) / m_size.y);
	if (!m_canEnlarge)
		scale = wxMin(scale, 1.0);
	const wxSize fitted(wxMax(1, wxRound(m_size.x * scale)), wxMax(1, wxRound(m_size.y * scale)));
	if (!m_fitted.IsOk() || m_fitted.GetSize() != fitted) {
		const wxImage image = ibProtocolImage(m_picture.Scale(ibSize(fitted.x, fitted.y)).GetData());
		m_fitted = image.IsOk() ? wxBitmap(image) : wxBitmap();
	}
	if (m_fitted.IsOk())
		dc.DrawBitmap(m_fitted, (place.x - fitted.x) / 2, (place.y - fitted.y) / 2, true);
}
