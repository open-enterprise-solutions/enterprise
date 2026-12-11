#ifndef __FILE_REQUEST_H__
#define __FILE_REQUEST_H__

// A FILE PUT WHERE THE PERSON KEEPS IT — the bytes put into the session's temporary storage under `name`, and the
// client asked to take that file down (ibBackendDocFrame::Request, ibProtocol::ibRequest::ibKind::File with File: the
// desktop's save dialog, the browser's own save; answered Done). The engine's, beside the choices it asks through the
// same frame (choiceRequest.h): a script asks it (SaveFile), and so may anything the server makes for a person.

#include "core/fstring.h"                 // ibString
#include "core/memory/memoryBuffer.h"     // ibMemoryBuffer

#include "backend/backend.h"

// True: the file is where the person chose. False: they cancelled. No window to ask through — a background job, an
// HTTP service, a server session — is ibBackendFormException, as printing a sheet there is; the file not put into the
// storage is ibBackendRuntimeException. Both name the file.
BACKEND_API bool ibRequestSaveFile(const ibMemoryBuffer& bytes, const ibString& name);

#endif
