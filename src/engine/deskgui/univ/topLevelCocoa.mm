// The theme's top-level window on Cocoa (topLevel.cpp): what only the native window can be told.

#include "wx/wxprec.h"

#include "wx/osx/private.h"

#include "deskgui/univ/renderer.h"   // wxTOPLEVEL_BUTTON_* - the button a double click is (ibOSXGetTitleBarDoubleClick)

// A TITLE BAR THE SYSTEM HAS AND NOBODY SEES. The window is made without one, the theme painting its own
// (GetNativeStyle) - and a window without one is not what the Mac's buttons ask of it: miniaturize: and zoom: did
// nothing, and there was no full screen (2026-11-15, Max's brother: "the buttons do not do what a Mac user expects").
// The system's given back as the window's style has it - titled, closable, miniaturizable, resizable - under the
// content (full size), the bar clear, its title and its three buttons hidden: the theme's are painted where they stood.
// Moved by the theme's title bar alone (OnMouseMotion), the system not dragging it as well
void ibOSXSetTitleBarHidden(wxWindow* window)
{
    NSWindow* const native = window->MacGetTopLevelWindowRef();
    const long style = window->GetWindowStyleFlag();
    if ( native == nil || !(style & wxCAPTION) )
        return;

    NSWindowStyleMask mask = ([native styleMask] & ~(NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable |
        NSWindowStyleMaskResizable)) | NSWindowStyleMaskTitled | NSWindowStyleMaskFullSizeContentView;
    if ( style & wxCLOSE_BOX )
        mask |= NSWindowStyleMaskClosable;
    if ( style & wxMINIMIZE_BOX )
        mask |= NSWindowStyleMaskMiniaturizable;
    if ( style & (wxMAXIMIZE_BOX | wxRESIZE_BORDER) )
        mask |= NSWindowStyleMaskResizable;
    [native setStyleMask:mask];

    [native setTitlebarAppearsTransparent:YES];
    [native setTitleVisibility:NSWindowTitleHidden];
    for ( const NSWindowButton button : { NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton } )
        [[native standardWindowButton:button] setHidden:YES];
    [native setMovable:NO];
}

// THE TITLE BAR'S BUTTON A DOUBLE CLICK IS, as the person set it (System Settings → Desktop & Dock, "Double-click a
// window's title bar to"): Zoom and Fill the maximize or restore, whichever the window has - the window zoomed to its
// screen's visible frame and back (Fill, macOS 15, is a tile of the same frame - zoom: gives it and takes it back) -
// Minimize the iconize, Do nothing none. Never full screen: that is the green button's (2026-12-03: the double click
// went through the green button and took the whole screen, the menu bar and the Dock gone). The setting unset is Zoom;
// the older switch, Minimize or not, before it
long ibOSXGetTitleBarDoubleClick()
{
    const long zoom = wxTOPLEVEL_BUTTON_MAXIMIZE | wxTOPLEVEL_BUTTON_RESTORE;
    NSUserDefaults* const defaults = [NSUserDefaults standardUserDefaults];
    NSString* const action = [defaults stringForKey:@"AppleActionOnDoubleClick"];
    if ( action == nil )
        return [defaults boolForKey:@"AppleMiniaturizeOnDoubleClick"] ? wxTOPLEVEL_BUTTON_ICONIZE : zoom;
    if ( [action isEqualToString:@"Minimize"] )
        return wxTOPLEVEL_BUTTON_ICONIZE;
    if ( [action isEqualToString:@"None"] )
        return 0;
    return zoom;
}
