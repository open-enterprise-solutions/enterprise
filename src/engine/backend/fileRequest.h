#ifndef __FILE_REQUEST_H__
#define __FILE_REQUEST_H__

// A FILE PUT WHERE THE PERSON KEEPS IT — the bytes put into the session's temporary storage under `name`, and the
// client asked to take that file down (ibBackendDocFrame::Request, ibProtocol::ibRequest::ibKind::File with File: the
// desktop's save dialog, the browser's own save; answered Done). The engine's, beside the choices it asks through the
// same frame (choiceRequest.h): a script asks it (SaveFile), and so may anything the server makes for a person.

#include "core/fstring.h"                 // ibString
#include "core/memory/memoryBuffer.h"     // ibMemoryBuffer

#include "backend/backend.h"

// SAVE: true - the file is where the person chose. False: they cancelled. No window to ask through — a background job, an
// HTTP service, a server session — is ibBackendFormException, as printing a sheet there is; the file not put into the
// storage is ibBackendRuntimeException. Both name the file.
BACKEND_API bool ibRequestSaveFile(const ibMemoryBuffer& bytes, const ibString& name);

// …AND LOAD, ITS PAIR: a file of the person's brought up. The client asks them which one (the desktop's open dialog, the browser's
// own), puts it into the session's temporary storage and answers its id there; read, it is kept there no longer. `filter` says what
// may be chosen - a mask (`*.png;*.jpg`), or titles with their masks by turns (`Pictures|*.png;*.jpg|All files|*.*`), or nothing.
// True: `bytes` and `name` are the file's. False: they cancelled. No window - ibBackendFormException, as above.
BACKEND_API bool ibRequestLoadFile(const ibString& filter, ibMemoryBuffer& bytes, ibString& name);

#endif
