#ifndef __CORE_FONT_FACE_H__
#define __CORE_FONT_FACE_H__

////////////////////////////////////////////////////////////////////////////
// ibFontFace — ONE FACE A FONT FILE HOLDS: where it is, what it is called and how it looks, read off the file's own
// tables; the rest of the file is read only by whoever draws in it.
////////////////////////////////////////////////////////////////////////////
//
// ⭐⭐ THE FACES A SHEET MAY NAME, ON EVERY ROAD THAT DRAWS IT AWAY FROM A SCREEN. A cell's font is a face's name
// (ibFont::m_faceName); a screen finds that name among what its machine has. A PDF written on the server
// (backend/sheetFormat/sheetFormatPdf.cpp) and a page the web server sends to a browser (webserver/webServer.cpp)
// find it here: the program's folder `fonts/`, and for the PDF the system's folders after it (core/system.h). One
// reading of a folder for both, so a face put into `fonts/` is drawn by the browser and written into the PDF alike.
//
// ⚠ ONLY WHAT EVERY ROAD CAN DRAW: TrueType outlines (glyf — not CFF, which the PDF's library does not embed) whose
// licence lets them be embedded (OS/2 fsType: not restricted, not bitmaps only). A face left out here is left out
// everywhere, rather than shown in the browser and missing from the PDF of the same sheet.
//
////////////////////////////////////////////////////////////////////////////

#include "core/core.h"
#include "core/fstring.h"

#include <vector>

struct ibFontFace {
	ibString m_path;
	int      m_index = 0;        // which of a collection's (.ttc) faces; a font file holds one, 0
	ibString m_family;           // the name table's family (1), as written — what a sheet names a font by, in any case
	ibString m_typographic;      // …and the typographic family (16), where a face's weight is not in its family's name
	int      m_weight = 400;     // OS/2, 100 to 900
	bool     m_italic = false;
};

// The faces the font files (.ttf, .otf, .ttc) in `folder` and the folders below it hold, appended to `faces` — a
// collection's each by its number in it. A folder that is not there adds none.
CORE_API void ibReadFontFaces(const ibString& folder, std::vector<ibFontFace>& faces);

#endif // !__CORE_FONT_FACE_H__
