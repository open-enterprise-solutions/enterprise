#ifndef __SHEET_FORMAT_H__
#define __SHEET_FORMAT_H__

/////////////////////////////////////////////////////////////////////////////
// THE TABLE FORMATS OVER THE SESSION'S TEMPORARY STORAGE — the backend's half of
// the list that lives in the core (core/spreadsheet/sheetFormat.h). The formats
// themselves are here too, each registering into that list from its own file.
/////////////////////////////////////////////////////////////////////////////

#include "backend/backend.h"
#include "core/spreadsheet/sheetFormat.h"

// ⭐ THE SAME FORMATS OVER THE SESSION'S TEMPORARY STORAGE, BY ID — a file a thin client handed over, read into a
// document by the format the name it came under says; a document written into a file of it by the format the name it
// was made under says. Both whole: how it goes on paper with its sheet (ibSheetFormat::Read and Write over the
// document). The parts stream straight through: no file on disk.
BACKEND_API bool ibSheetFormatReadTempFile(const ibString& id, class ibSpreadsheetObject& document);
BACKEND_API bool ibSheetFormatWriteTempFile(const ibString& id, const class ibSpreadsheetObject& document);

#endif // !__SHEET_FORMAT_H__
