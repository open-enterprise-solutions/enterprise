#ifndef _FRMCLIENT_VIEW_PICTUREAREA_H__
#define _FRMCLIENT_VIEW_PICTUREAREA_H__

#include <wx/bitmap.h>

#include "core/graphics/picture.h"
#include "deskgui/univ/ctrl/control.h"

// ⭐ A PICTURE'S PLACE — a file's of a field, a decoration's of a static: the picture fitted into it whole, its sides kept, in the
// middle; drawn by the core at the size asked, made anew only for another.
class ibPictureArea : public ibControl {
public:

	explicit ibPictureArea(wxWindow* parent);

	// None - an empty place.
	void SetPicture(const ibPicture& picture);

	// Whether a picture smaller than its place grows to it: a photo stays as large as it is, a sign fills what it is given.
	void EnableEnlarge(bool enable = true) { m_canEnlarge = enable; }
	// Whether the place is told by a frame while there is no picture in it: where one is to be put, as the browser's.
	void EnableFrame(bool enable = true) { m_hasFrame = enable; }

protected:

	// The picture's own.
	virtual wxSize DoGetBestClientSize() const override { return m_size; }

private:

	void OnPaint(wxPaintEvent& event);

	ibPicture m_picture;
	wxSize    m_size;                // the picture's own
	wxBitmap  m_fitted;
	bool      m_canEnlarge = false;
	bool      m_hasFrame = false;
};

#endif
