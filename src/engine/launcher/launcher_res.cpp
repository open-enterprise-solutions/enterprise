#include "launcher.h"

#include "core/graphics/picture.h"      // ibPicture — the launcher's pictures, drawn here
#include "core/picturePredefined.h"     // g_picApplicationCLSID — the studio opens the application
#include "core/pictureRegistry.h"       // ibPictureRegistry — the core's drawing of it
#include "deskgui/artProvider.h"        // ibStockArtProvider::BundleOf — a drawing at 1x, 2x and 4x
#include "launcherWelcome_png.h"        // s_launcherWelcome_png — the empty list's illustration

#include <wx/image.h>     // wxImage, wxPNGHandler — the illustration read
#include <wx/mstream.h>   // wxMemoryInputStream — from the program's own bytes

// The launcher's pictures (see launcher.h), on the 16 grid in the platform's manner (docs/private/ui-palette.md
// § Pictures): flat silhouettes in a strong hue of the palette - green for what starts or adds, red for what takes away,
// blue for a way out and the web, the slate for a tool - and white marks, so they stand on the dark ground as on the
// light one. Drawn for the launcher (2026-12-03); the studio keeps the core's application, the picture it opens with. The
// empty list's illustration is the design's PNG (WelcomeBundle).

// a start: the run triangle, its corners rounded
static const wxString s_launcherWorkspace_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><path d='M4.5 2.7 C4.5 1.9 5.4 1.4 6.1 1.9 L13.3 7.1 C13.9 7.5 13.9 8.5 13.3 8.9 L6.1 14.1 C5.4 14.6 4.5 14.1 4.5 13.3 Z' fill='#2f9e44'/></svg>");

// the web client: a globe, its meridian and parallels white
static const wxString s_launcherWeb_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><circle cx='8' cy='8' r='7' fill='#1c6fd1'/><ellipse cx='8' cy='8' rx='2.8' ry='6.3' fill='none' stroke='#ffffff' stroke-width='1.1'/><path d='M1.5 8 H14.5 M2.6 4.6 H13.4 M2.6 11.4 H13.4' fill='none' stroke='#ffffff' stroke-width='1.1'/></svg>");

// a base added: the green disc, a white plus
static const wxString s_launcherAdd_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><circle cx='8' cy='8' r='7' fill='#2f9e44'/><path d='M8 4.6 V11.4 M4.6 8 H11.4' stroke='#ffffff' stroke-width='1.8' stroke-linecap='round'/></svg>");

// a base edited: a pencil, the slate's body, its point the orange's face, a white band at the eraser
static const wxString s_launcherEdit_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><path d='M11 2.1 C11.5 1.6 12.3 1.6 12.8 2.1 L13.9 3.2 C14.4 3.7 14.4 4.5 13.9 5 L5.6 13.3 L2.6 10.4 Z' fill='#5a7b95'/><path d='M2.6 10.4 L5.6 13.3 L1.7 14.3 Z' fill='#ffc078'/><path d='M9.9 3.2 L12.8 6.1' stroke='#ffffff' stroke-width='1.1'/></svg>");

// a base deleted: a red bin, its lid and handle, two white slats
static const wxString s_launcherDelete_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><path d='M6 3.2 V2.3 C6 1.9 6.3 1.5 6.8 1.5 H9.2 C9.7 1.5 10 1.9 10 2.3 V3.2' fill='none' stroke='#e03131' stroke-width='1.3'/><rect x='2.2' y='3' width='11.6' height='2' rx='1' fill='#e03131'/><path d='M3.4 6 H12.6 L11.8 13.7 C11.7 14.3 11.2 14.7 10.6 14.7 H5.4 C4.8 14.7 4.3 14.3 4.2 13.7 Z' fill='#e03131'/><path d='M6.5 8 V12.5 M9.5 8 V12.5' stroke='#ffffff' stroke-width='1.2' stroke-linecap='round'/></svg>");

// the launcher left: a door's leaf, open in its frame, an arrow going out
static const wxString s_launcherExit_svg = wxT("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16' viewBox='0 0 16 16'><path d='M9.2 5 V2.2 H2.6 V13.8 H9.2 V11' fill='none' stroke='#74c0fc' stroke-width='1.4' stroke-linejoin='round' stroke-linecap='round'/><path d='M2.6 2.2 L7.6 3.4 V15.2 L2.6 13.8 Z' fill='#1c6fd1'/><circle cx='6.2' cy='9.2' r='0.8' fill='#ffffff'/><path d='M9.6 8 H15 M12.6 5.6 L15 8 L12.6 10.4' fill='none' stroke='#1c6fd1' stroke-width='1.8' stroke-linecap='round' stroke-linejoin='round'/></svg>");

// THE WELCOME: the design's own picture, a PNG at twice the size it is drawn (launcherWelcome_png.h, made from
// resources/welcome@2x.png) - the retina's pixels as they are, the plain screen's scaled down from them once.
static wxBitmapBundle WelcomeBundle()
{
	if (wxImage::FindHandler(wxBITMAP_TYPE_PNG) == nullptr)
		wxImage::AddHandler(new wxPNGHandler());
	wxMemoryInputStream stream(s_launcherWelcome_png, sizeof(s_launcherWelcome_png));
	const wxImage twice(stream, wxBITMAP_TYPE_PNG);
	if (!twice.IsOk())
		return wxBitmapBundle();
	wxVector<wxBitmap> bitmaps;
	bitmaps.push_back(wxBitmap(twice.Scale(twice.GetWidth() / 2, twice.GetHeight() / 2, wxIMAGE_QUALITY_HIGH)));
	bitmaps.push_back(wxBitmap(twice));
	return wxBitmapBundle::FromBitmaps(bitmaps);
}

wxBitmapBundle ibGetLauncherPicture(ibLauncherPicture which, const wxSize& size)
{
	const auto drawn = [&size](const wxString& svg) { return ibStockArtProvider::BundleOf(ibPicture::FromSvg(svg), size); };
	switch (which) {
		case ibLauncherPicture::Workspace: return drawn(s_launcherWorkspace_svg);
		case ibLauncherPicture::Studio:    return ibStockArtProvider::BundleOf(ibPictureRegistry::GetPicture(g_picApplicationCLSID), size);
		case ibLauncherPicture::Web:       return drawn(s_launcherWeb_svg);
		case ibLauncherPicture::Add:       return drawn(s_launcherAdd_svg);
		case ibLauncherPicture::Edit:      return drawn(s_launcherEdit_svg);
		case ibLauncherPicture::Delete:    return drawn(s_launcherDelete_svg);
		case ibLauncherPicture::Exit:      return drawn(s_launcherExit_svg);
		case ibLauncherPicture::Welcome:   return WelcomeBundle();   // its own size, whatever is asked
	}
	return wxBitmapBundle();
}
