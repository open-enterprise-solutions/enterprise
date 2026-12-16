#ifndef __SETTINGS_PRINT_H__
#define __SETTINGS_PRINT_H__

/////////////////////////////////////////////////////////////////////////////
// HOW A PERSON PRINTS A SHEET, kept under the name its document gives (SpreadsheetDocument.PrintParametersKey) — a
// row of the settings storage's Print shelf, the person's: its print parameters: the paper, its turn, the margins and
// the scale, as ibPrintParametersMemory writes it.
//
// ⭐ RESTORED WHEN THE NAME IS SET, KEPT WHEN A PERSON PRINTED in the print window — the client says so: the Print
// request's answer, a sheet's Print event. So what a script sets BEFORE the name is a default, and what it sets after
// it goes over what was kept.
//
// ⭐ THE ADDRESS IS THE NAME'S DIGEST AS A GUID: the storage addresses an object by a guid, a script names it by a text,
// and the same text has to come back to the same row in every process.
/////////////////////////////////////////////////////////////////////////////

#include "backend/backend.h"

// The description kept under the document's key, into the document — false: no key, or nothing kept under it yet; the
// document stays as it was.
BACKEND_API bool ibRestorePrintSettings(class ibSpreadsheetObject& document);

// The document's description kept under its key — false: no key, or the write did not land.
BACKEND_API bool ibSavePrintSettings(const class ibSpreadsheetObject& document);

#endif // __SETTINGS_PRINT_H__
