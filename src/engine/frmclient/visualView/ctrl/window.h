#ifndef _FRMCLIENT_VIEW_WINDOW_BASE_H__
#define _FRMCLIENT_VIEW_WINDOW_BASE_H__

#include "control.h"

#include "deskgui/univ/ctrl/staticText.h"
#include "deskgui/univ/renderer.h"   // ibRenderer::GetTextTotalArea — how high a field is round its text

// A CONTROL THAT IS A WINDOW — the old desktop's ibValueWindow:its sizes, its look,
// its tooltip, whether it is enabled and shown are drawn from the frame (UpdateWindow, ApplyLook); its properties are
// the server's (ibValueFrame).
class ibValueWindow : public ibValueControl {
public:

	ibValueWindow(ibVisualHostClient& host, long long controlId) : ibValueControl(host, controlId) {}

	virtual int GetComponentType() const override { return COMPONENT_TYPE_WINDOW; }
};

// ⭐ A LINE OF A FORM IS ONE HEIGHT, WHATEVER STANDS IN IT — a widget no lower than a field of its font: a flag, a text, a
// switch in a row. Each as high as its own words, the lines of two columns side by side drifted apart where one had a
// flag and the other a field, and a flag's title stood off the fields' in its row by the pixel two halvings lost (Max,
// 2026-12-26). The field's height is the theme's: its text with the room round it, as a button takes it
// (ibButton::GetDefaultSize), and the field's border.
template <class W>
class ibLineWindow : public W {
public:

	using W::W;

protected:

	virtual wxSize DoGetBestClientSize() const override
	{
		wxSize best = W::DoGetBestClientSize();
		const wxRect border = this->GetRenderer()->GetBorderDimensions(wxBORDER_SUNKEN);   // ibTextCtrl::GetDefaultBorder
		const int field = this->GetRenderer()->GetTextTotalArea(wxRect(0, 0, 0, this->GetCharHeight())).height + border.y + border.height;
		best.y = wxMax(best.y, field - this->GetWindowBorderSize().y);
		return best;
	}
};

// …A TEXT IN ONE, in the middle of its line, as a field's words are; one that takes the height there is begins at its top.
class ibLineText : public ibLineWindow<ibStaticText> {
public:

	explicit ibLineText(wxWindow* parent) : ibLineWindow<ibStaticText>(parent, wxID_ANY, wxEmptyString) {}

	void SetStretch(const ibProtocolNode& state)
	{
		const bool down = (state.GetInt(ibProtocol::ibForm::ibState::Stretch) & wxVERTICAL) != 0;
		SetWindowStyleFlag((GetWindowStyleFlag() & ~wxALIGN_MASK) | (down ? 0 : wxALIGN_CENTRE_VERTICAL));
	}
};

#endif
