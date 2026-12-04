#ifndef _DESKGUI_UNIV_BUTTON_STYLE_H_
#define _DESKGUI_UNIV_BUTTON_STYLE_H_

#include <wx/colour.h>

// ⭐ A BUTTON'S STYLE, AS VARIANTS — what a button is and how big, named in one call (ibButton::SetButtonStyle), and
// the theme draws it (ibRenderer::DrawButtonFace): the way a web kit composes a button from a variant and a size
// (class-variance-authority) rather than from colours set on it by hand. A window that wants a button of its own asks
// for a variant here; the colours, the corners and the states stay the theme's, light and dark alike.

// What the button is.
enum class ibButtonVariant : unsigned char {
	Standard,   // a form's button: the theme's face in the window's frame, its corners rounded - every button that names none
	Tile,       // a raised plate: rounded, a shade off the ground under it, its own rim, the accent's rim when focused,
	            // a hand over it - a launcher's choice of where to go
};

// How big it is: its height, the air round its content and its label's size.
enum class ibButtonSize : unsigned char {
	Regular,    // the control row's height (ibButton::GetDefaultSize)
	Large,      // a tall target: the label two points over the window's font, the content inset at both ends
};

// Where its picture and label stand.
enum class ibButtonAlign : unsigned char {
	Centre,     // in the middle - a command
	Start,      // at the leading edge - a list of places to go, read down its left side
};

struct ibButtonStyle {
	ibButtonVariant m_variant = ibButtonVariant::Standard;
	ibButtonSize m_size = ibButtonSize::Regular;
	ibButtonAlign m_align = ibButtonAlign::Centre;
	bool m_chevron = false;   // a ">" at the trailing edge: the button leads on, to another window or program

	bool operator==(const ibButtonStyle&) const = default;
};

// What the theme is handed to draw a button's face (ibRenderer::DrawButtonFace): its variant, the ground it stands on
// (it shows at the rounded corners), its face colour in its state, and how far the mouse's hover has come in - 0 to 1,
// moving over a few frames, so the rim's colour changes as a transition rather than a jump.
struct ibButtonPaint {
	ibButtonVariant m_variant = ibButtonVariant::Standard;
	wxColour m_ground;
	wxColour m_face;
	double m_hover = 0.0;
};

#endif // _DESKGUI_UNIV_BUTTON_STYLE_H_
