#ifndef __IB_SETTINGS_DOWNLOAD_H__
#define __IB_SETTINGS_DOWNLOAD_H__

////////////////////////////////////////////////////////////////////////////
//	Description : A FILE WAITING TO BE TAKEN — one an assistant from outside
//	              made for a person, kept until their browser takes it by
//	              its link.
////////////////////////////////////////////////////////////////////////////
//
// ⭐ IT DOES NOT PASS THROUGH THE MODEL (Max, 2026-12-16: a report straight into Excel or Word — "cheaper for you and
// simpler for him"). An assistant on claude.ai has no machine of the person's to put a file on, and the bytes in its
// answer would be read as text, at the price of text. So they are kept here and the answer carries a link: the person
// clicks it, and the browser takes the file (ibClientHost::AnswerMcp, <address>/files/<id>).
//
// The settings storage's Download shelf (ibSettingsCategory::Download): one well-known object, a row a file under its
// id — sixteen random bytes, the link's only pass — and no user: whoever holds the link is the one it was given to. A
// day, then it is gone: asked for later, refused and removed; never asked for, swept away when the next one is kept.

#include "backend/backend.h"

// Kept for a day: `id` — what it is taken by. False — the base keeps no settings here, or the row did not land.
BACKEND_API bool ibSaveDownload(const ibString& fileName, const class ibMemoryBuffer& data, class ibGuid& id);
// Taken by its id while its day lasts. False — none such: never kept, or its day is over (then it is removed).
BACKEND_API bool ibRestoreDownload(const class ibGuid& id, ibString& fileName, class ibMemoryBuffer& data);

#endif
