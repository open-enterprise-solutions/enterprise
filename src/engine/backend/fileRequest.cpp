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

bool ibRequestLoadFile(const ibString& filter, ibMemoryBuffer& bytes, ibString& name)
{
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr)
		ibBackendFormException::Error(_("asking the person for a file"));

	// A File request that names no file asks for one of the person's.
	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::File));
	request.SetValue(ibProtocol::ibRequest::ibFile::Caption, ibString(_("Open file")));
	for (ibString rest = filter; !rest.IsEmpty();) {
		const ibString first = rest.BeforeFirst(ibT('|'));
		rest = rest.AfterFirst(ibT('|'));
		// A mask alone, with no title before it, goes under one of ours.
		const ibString mask = rest.IsEmpty() ? first : rest.BeforeFirst(ibT('|'));
		ibDataNode& offered = request.AddChild(0, 0);
		offered.SetValue(ibProtocol::ibRequest::ibFile::Title, rest.IsEmpty() ? ibString(_("Files")) : first);
		offered.SetValue(ibProtocol::ibRequest::ibFile::Mask, mask);
		rest = rest.AfterFirst(ibT('|'));
	}

	// Cancelled, or not brought up — answered with no File.
	ibDataNode response;
	const ibString id = frame->Request(request, response) ? response.GetValue<ibString>(ibProtocol::ibRequest::ibFile::File) : ibString();
	if (id.IsEmpty())
		return false;

	const ibTempFile file(id);
	if (!file.IsOpened())
		ibBackendRuntimeException::Error(_("LoadFile: the file chosen did not come into the session's temporary storage"));
	name = file.GetName();
	bytes = ibMemoryBuffer();
	ibMemoryBuffer part;
	for (int index = 0; file.ReadPart(index, part); ++index)
		bytes.AppendData(part.GetData(), part.GetDataLen());

	const ibSession* const session = frame->GetSession();
	if (ibTempStorage* const storage = session != nullptr ? ibApplicationInstance::GetTempStorage(session->GetApplicationInstance()) : nullptr)
		storage->Clear(session->Identity().m_guid, id);
	return true;
}
