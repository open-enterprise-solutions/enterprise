#include "fileRequest.h"

#include "backend/appData.h"                 // ibApplicationInstance::GetTempStorage — the session's temporary storage
#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"
#include "backend/session/session.h"
#include "backend/temp/tempStorage.h"
#include "core/serialize/dataBuilder.h"
#include "protocol/protocol.h"               // ibProtocol::ibRequest::ibKind::File

bool ibRequestSaveFile(const ibMemoryBuffer& bytes, const ibString& name)
{
	// A FILE NOBODY CAN BE ASKED ABOUT IS A REFUSAL, not "cancelled": a script told False would take it for the person's
	// answer and go on as if they had said no.
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		ibBackendFormException::Error(ibString::Format(_("saving the file '%s' where the person keeps it"), name));

	// THE FILE FIRST, THEN THE QUESTION — the server cannot write where the person chose, so the client takes the
	// session's file down (the studio's Save database file goes the same way).
	ibSession* const session = frame->GetSession();
	ibTempStorage* const storage = session != nullptr
		? ibApplicationInstance::GetTempStorage(session->GetApplicationInstance()) : nullptr;
	const ibString id = storage != nullptr ? storage->Create(session->Identity().m_guid, name) : ibString();
	ibTempFile file;
	if (id.IsEmpty() || !file.Create(id) || !file.Write(bytes.GetData(), bytes.GetDataLen()))
		ibBackendRuntimeException::Error(_("SaveFile: the file '%s' could not be put into the session's temporary storage"), name);

	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::File));
	request.SetValue(ibProtocol::ibRequest::ibFile::Caption, ibString(_("Save file")));
	request.SetValue(ibProtocol::ibRequest::ibFile::File, id);
	request.SetValue(ibProtocol::ibRequest::ibFile::Name, name);

	// Cancelled, or not taken down — answered with no Done.
	ibDataNode response;
	return frame->Request(request, response) && response.GetValue<bool>(ibProtocol::ibRequest::ibFile::Done);
}
