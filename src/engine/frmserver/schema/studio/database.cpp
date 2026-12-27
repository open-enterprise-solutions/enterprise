#include "database.h"

#include "backend/appData.h"
#include "backend/backend_mainFrame.h"   // ibBackendDocFrame — the person asked and told
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/temp/tempStorage.h"
#include "frmserver/client/clientFrame.h"   // ibClientFrame::CloseAll — the open tabs, closed before a clear
#include "core/core_exception.h"   // ibCoreException — a restore refused on the way
#include "core/fileKind.h"
#include "core/serialize/dataBuilder.h"
#include "protocol/protocol.h"   // ibStyle - a message's buttons and picture, and the one pressed

#include <istream>
#include <ostream>

namespace {

// The question about a data file, as File → Open asks it (ibClientFrame::OpenChosenFile) — the desktop's file dialog
// over the data files.
ibDataNode FileRequest(const ibString& caption)
{
	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::File));
	request.SetValue(ibProtocol::ibRequest::ibFile::Caption, caption);
	ibDataNode& item = request.AddChild(0, 0);
	item.SetValue(ibProtocol::ibRequest::ibFile::Title, ibString(_("Data files")));
	item.SetValue(ibProtocol::ibRequest::ibFile::Mask, ibFileMask(ibFileKind::Save));
	return request;
}

// A FILE OF THE PERSON'S, picked and uploaded: its id in the session's temporary storage. False — cancelled.
bool RequestFile(ibBackendDocFrame* frame, const ibString& caption, ibString& file)
{
	ibDataNode response;
	if (!frame->Request(FileRequest(caption), response))
		return false;
	file = response.GetValue<ibString>(ibProtocol::ibRequest::ibFile::File);
	return !file.IsEmpty();
}

// …a file of the session's taken down to the place the person chose for it (RequestPlace). False — not taken down.
bool RequestFile(ibBackendDocFrame* frame, const ibString& caption, const ibString& file, const ibString& place)
{
	ibDataNode request = FileRequest(caption);
	request.SetValue(ibProtocol::ibRequest::ibFile::File, file);
	request.SetValue(ibProtocol::ibRequest::ibFile::Place, place);
	ibDataNode response;
	return frame->Request(request, response) && response.GetValue<bool>(ibProtocol::ibRequest::ibFile::Done);
}

// THE PLACE a file still to be made goes to, offered under `name` — asked before it is made: the client's id for it.
// False — cancelled.
bool RequestPlace(ibBackendDocFrame* frame, const ibString& caption, const ibString& name, ibString& place)
{
	ibDataNode request = FileRequest(caption);
	request.SetValue(ibProtocol::ibRequest::ibFile::Name, name);
	ibDataNode response;
	if (!frame->Request(request, response))
		return false;
	place = response.GetValue<ibString>(ibProtocol::ibRequest::ibFile::Place);
	return !place.IsEmpty();
}

}

bool ibSchemaDatabase::AccessRight(const ibSession& session) const
{
	const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
	return metaData != nullptr && metaData->AccessRight_DataAdministration();
}

void ibSchemaDatabase::Build(const ibSession& /*session*/, const ibDataNode& /*args*/,
	ibDataNode& /*result*/) const
{
}

std::function<void()> ibSchemaDatabase::Command(const ibSession& session, std::int32_t command,
	const ibDataNode& /*args*/, ibProtocol::ibRefusal& refusal, ibString& error) const
{
	namespace style = ibProtocol::ibRequest::ibMessage::ibStyle;
	ibApplicationInstance* const applicationInstance = session.GetApplicationInstance();
	if (applicationInstance == nullptr) {
		refusal = ibProtocol::ibRefusal::NoSession;
		error = ibT("the session has no base");
		return nullptr;
	}

	// ⚠ A RESTORE DOES NOT CLOSE THE TABS FIRST, as the desktop's did: it ends the session that asked for it after. Nobody
	// else worked in the base while it was replaced (ibSingleUserScope), and whoever came in since came into the restored
	// one; closed with the rest, the server's own session left its base unheld (2026-12-27).
	switch (static_cast<ibProtocol::ibSchema::ibCommand>(command)) {
	case ibProtocol::ibSchema::ibCommand::Load:
		return [applicationInstance]() {
			ibBackendDocFrame* const frame = ibSession::CurrentFrame();
			ibString id;
			if (frame == nullptr || !RequestFile(frame, _("Open database file"), id))
				return;     // the user changed idea...

			ibString failure;
			try {
				const ibTempFile file(id);
				ibTempFileReader reader(file);
				std::istream stream(&reader);
				if (file.IsOpened() && applicationInstance->LoadDatabase(stream)) {
					frame->ShowModalMessage(_("Loading of tasks completed successful. Restart the program!"),
						ibString(), style::OK | style::Centre);
					if (ibSession* const asking = ibSession::Current())
						asking->Close(true);
					return;
				}
				failure = _("Error when trying to load database from a file!") + ibT("\n\n") + BackendErrorChain();
			}
			catch (const ibCoreException& e) {
				failure = _("Loading the database failed.") + ibT("\n\n") + BackendErrorChain(e.GetErrorDescription());
			}
			catch (const std::exception& e) {
				failure = _("Loading the database failed with an internal error.") + ibT("\n\n")
					+ BackendErrorChain(ibString::FromUTF8(e.what()));
			}
			frame->ShowModalMessage(failure, _("Error"), style::OK | style::Centre | style::IconError);
		};
	case ibProtocol::ibSchema::ibCommand::Save: {
		// THE PLACE IS ASKED FIRST, then the dump is written into a file of the session's and taken down there: the server
		// cannot write where the person chose. Dumped first and asked after, the person sat through the dump unasked and
		// took it for a hang (Max, 2026-12-17), and a dump cancelled then had been made for nothing.
		ibTempStorage* const storage = ibApplicationInstance::GetTempStorage(applicationInstance);
		const ibString name = ibT("database.") + ibFileExtension(ibFileKind::Save);
		const ibString id = storage != nullptr ? storage->Create(session.Identity().m_guid, name) : ibString();
		if (id.IsEmpty()) {
			refusal = ibProtocol::ibRefusal::Failed;
			error = ibT("no file to dump the base into");
			return nullptr;
		}
		return [applicationInstance, id, name]() {
			ibBackendDocFrame* const frame = ibSession::CurrentFrame();
			ibString place;
			if (frame == nullptr || !RequestPlace(frame, _("Save database file"), name, place))
				return;     // the user changed idea...
			// …and REFUSED IN WORDS while others are in the base: the unload takes it alone (ibSingleUserScope), as the load.
			ibString failure;
			try {
				ibTempFile file;
				if (file.Create(id, true)) {
					ibTempFileWriter writer(file);
					std::ostream stream(&writer);
					if (applicationInstance->SaveDatabase(stream) && writer.Finish()) {
						if (RequestFile(frame, _("Save database file"), id, place))
							frame->ShowModalMessage(_("Data upload completed successfully!"), ibString(), style::OK | style::Centre);
						return;
					}
				}
				failure = _("Error when trying to upload data to a file!") + ibT("\n\n") + BackendErrorChain();
			}
			catch (const ibCoreException& e) {
				failure = _("Error when trying to upload data to a file!") + ibT("\n\n") + BackendErrorChain(e.GetErrorDescription());
			}
			frame->ShowModalMessage(failure, _("Error"), style::OK | style::Centre | style::IconError);
		};
	}
	case ibProtocol::ibSchema::ibCommand::Clear:
		return [applicationInstance]() {
			ibBackendDocFrame* const frame = ibSession::CurrentFrame();
			if (frame == nullptr || frame->ShowModalMessage(_("Are you sure you want to clear the database?"),
				ibString(), style::YesNo | style::Centre | style::IconQuestion) != style::Yes)
				return;
			// …the open tabs closed first, as the desktop's Clear closed its windows: the frame's Close All, each tab by the
			// road its cross takes (a modified one asks) — one kept, nothing cleared.
			ibClientFrame* const client = ibClientFrame::GetFrame();
			if (client != nullptr && !client->CloseAll())
				return;
			// …refused in words while others are in the base: the clear takes it alone (ibSingleUserScope).
			ibString failure;
			try {
				if (applicationInstance->ClearDatabase()) {
					frame->ShowModalMessage(_("Database cleared successfully!"), ibString(), style::OK | style::Centre);
					return;
				}
				failure = _("Error when trying to clear database!") + ibT("\n\n") + BackendErrorChain();
			}
			catch (const ibCoreException& e) {
				failure = _("Error when trying to clear database!") + ibT("\n\n") + BackendErrorChain(e.GetErrorDescription());
			}
			frame->ShowModalMessage(failure, _("Error"), style::OK | style::Centre | style::IconError);
		};
	default:
		break;
	}

	refusal = ibProtocol::ibRefusal::NotFound;
	error = ibString::Format(ibT("the base has no command %d"), command);
	return nullptr;
}
