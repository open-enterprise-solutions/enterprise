////////////////////////////////////////////////////////////////////////////
//	Description : who is using this installation now
////////////////////////////////////////////////////////////////////////////
//
// WHO IS HERE is a moment: the sessions connected right now, from which
// machine, in which program. It answers "why is the schema locked",
// "who else is in the studio", and after a failure, "was anybody else even
// running". WHO EXISTS sounds alike and is a table instead, changed by an
// administrator: the accounts, user_list's, in mcpToolUsers.cpp.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"
#include "backend/session/session.h"          // Current() — the one session we must not kick
#include "backend/session/sessionRegistry.h"
#include "backend/session/sessionSnapshot.h"

namespace {

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgSession()
{
	static const ibArg s_a(ibT("session"), ibArg::Kind::Text,
		ibMcpText("Which one - the `session` handle from session_list or lock_list."), /*required*/ true);
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// session_list
//---------------------------------------------------------------------------
class ibMcpToolSessionList : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("session_list"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking at who is connected");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Who is connected right now: the user, the machine, the program they are "
			"in, and when they started. Ask before anything that needs the installation to "
			"itself - applying a schema, taking the studio exclusively - and after a "
			"failure, to know whether anyone else was running at all.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (appData == nullptr) {
			refusal = ibMcpText("The application is not up.");
			return false;
		}

		ibSessionRegistry* registry = appData->GetSessionRegistry();
		if (registry == nullptr) {
			refusal = ibMcpText("There is no session registry in this process.");
			return false;
		}

		const ibSessionSnapshot snapshot = registry->GetClusterSnapshot();

		std::vector<ibDataValue> sessions;
		for (unsigned int index = 0; index < snapshot.GetSessionCount(); ++index) {
			if (snapshot.IsServer(index))
				continue;

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("user"), snapshot.GetUserName(index));
			entry->SetValue(ibT("computer"), snapshot.GetComputerName(index));
			entry->SetValue(ibT("program"), snapshot.GetProgram(index));

			// A client, a job, a request — the label is already worked out for the
			// studio's own Active Users list.
			entry->SetValue(ibT("side"), snapshot.GetSessionKindDescr(index));
			entry->SetValue(ibT("started"), snapshot.GetStartedDate(index));

			// ⭐ AND THE HANDLE THAT ADDRESSES IT. Without this the list could be read and
			// nothing in it could be acted on — session_kick needs a name for one row, and
			// lock_list reports the same value, so "who is holding this" and "are they still
			// here" join up on one field rather than on a guess about the user's name.
			entry->SetValue(ibT("session"), snapshot.GetSession(index));

			sessions.push_back(ibDataValue::Child(entry));
		}

		result.AddField(ibT("count"), ibDataValue::Int((std::int64_t)sessions.size()));
		result.AddField(ibT("sessions"), ibDataValue::Array(sessions));

		// The snapshot is refreshed on a timer rather than read live, so a session
		// that started a moment ago may not be in it yet. Saying so is cheaper than
		// letting an empty list be read as an empty installation.
		if (sessions.empty())
			result.SetValue(ibT("note"),
				ibMcpText("Nobody listed. The snapshot refreshes every few seconds, so a session "
				  "started just now may not have reached it."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolSessionList);

//---------------------------------------------------------------------------
// session_kick
//---------------------------------------------------------------------------
//
// ⭐ THE REGISTRY ALREADY DOES IT. ibSessionRegistry::Kick writes into
// sys_session.signal, and the OWNING PROCESS picks it up on its next check
// (~3 seconds) and tears that session down. That is why it works across
// machines and why it is not immediate — and both facts belong in the answer,
// because a caller that reads "kicked" and immediately re-reads the session
// list will still see the row and conclude that nothing happened.
//
// ⚠ AND IT IS A REQUEST, NOT A KILL. The signal is honoured by the owner; a
// process that is wedged hard enough not to poll will not notice it. Saying
// "asked" rather than "done" is the difference between a report and a promise.
//
class ibMcpToolSessionKick : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("session_kick"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("disconnecting a session");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Ask a session to disconnect - the handle comes from session_list. Used "
			"before something that needs the installation to itself, and to free a lock whose "
			"holder has walked away (lock_list names the session). It is a SIGNAL: the process "
			"that owns the session acts on it within a few seconds, so the row does not vanish "
			"the instant this returns, and a runtime stopped at a breakpoint does not act on it until it runs "
			"on - app_stop ends an application started from here. Refuses to disconnect the session this "
			"server is running in.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgSession() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (appData == nullptr) {
			refusal = ibMcpText("The application is not up.");
			return false;
		}

		ibSessionRegistry* registry = appData->GetSessionRegistry();
		if (registry == nullptr) {
			refusal = ibMcpText("There is no session registry in this process.");
			return false;
		}

		const ibString wanted = ArgSession().Text(params);
		if (wanted.IsEmpty()) {
			refusal = ibMcpText("No session named. session_list lists them with their handles.");
			return false;
		}

		// ⚠ NOT THE ONE WE ARE STANDING IN. This server runs inside the developer's own session;
		// kicking it would tear down the thing answering the call, and the caller would see a
		// dropped connection rather than a result. A refusal that says which session it was is
		// more useful than a silent guard.
		if (ibSession* self = ibSession::Current()) {
			if (self->Identity().m_guid.str().IsSameAs(wanted, false)) {
				refusal = ibMcpText("That is the session this assistant is running in - disconnecting it "
					"would end this conversation. Kick another one, or close the studio.");
				return false;
			}
		}

		// WHO IT IS, read BEFORE the signal — afterwards the row may be gone, and a report that
		// can only say a guid is a report nobody can check.
		ibString user, computer;
		bool found = false;

		const ibSessionSnapshot snapshot = registry->GetClusterSnapshot();
		for (unsigned int index = 0; index < snapshot.GetSessionCount(); ++index) {
			if (!snapshot.IsServer(index) && snapshot.GetSession(index).IsSameAs(wanted, false)) {
				user = snapshot.GetUserName(index);
				computer = snapshot.GetComputerName(index);
				found = true;
				break;
			}
		}

		// A handle nobody answers to is refused rather than signalled into nowhere: the UPDATE
		// would touch no row and report success, which reads as "done".
		if (!found) {
			refusal = ibMcpText("No session with that handle is connected. The list refreshes every few "
				"seconds, so it may have left already.");
			return false;
		}

		if (!registry->Kick(wanted)) {
			refusal = ibMcpText("The disconnect could not be written to the session table.");
			return false;
		}

		result.SetValue(ibT("session"), wanted);
		result.SetValue(ibT("user"), user);
		result.SetValue(ibT("computer"), computer);

		// ⭐ "ASKED", NOT "DONE" — see the note above the class. The word is the whole report.
		result.SetValue(ibT("asked"), ibString(ibT("disconnect")));
		result.SetValue(ibT("note"),
			ibMcpText("The owning process acts on this within a few seconds. Read session_list again "
			  "to see it gone."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolSessionKick);

//---------------------------------------------------------------------------
// session_reload
//---------------------------------------------------------------------------
//
// ⭐ THE SIBLING OF KICK, AND NOT THE SAME VERB. The registry declares them
// together and means different things by them: Kick is a SOLE-ROW kill, Reload
// is a PROCESS-WIDE eviction — every web-client session that process owns is
// torn down so the clients log in again. The guid argument names WHICH PROCESS
// to poke, not which session dies, and any row belonging to it will do.
//
// Two doors rather than one verb with a flag, because a caller choosing between
// them is choosing between "this person" and "everyone on that server", and a
// flag would let that be a typo.
//
class ibMcpToolSessionReload : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("session_reload"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("asking a server to re-login its clients");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Ask the process owning a session to evict ALL its web clients, so they log in "
			"again and pick up the current application. Use after applying a change that web "
			"clients must see; use session_kick when the target is one person. The handle names "
			"the PROCESS through any of its sessions - it is not the session that ends. Like a "
			"kick this is a signal, acted on within a few seconds.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgSession() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (appData == nullptr) {
			refusal = ibMcpText("The application is not up.");
			return false;
		}

		ibSessionRegistry* registry = appData->GetSessionRegistry();
		if (registry == nullptr) {
			refusal = ibMcpText("There is no session registry in this process.");
			return false;
		}

		const ibString wanted = ArgSession().Text(params);
		if (wanted.IsEmpty()) {
			refusal = ibMcpText("No session named. session_list lists them with their handles.");
			return false;
		}

		if (!registry->Reload(wanted)) {
			refusal = ibMcpText("The reload could not be written to the session table.");
			return false;
		}

		result.SetValue(ibT("session"), wanted);
		result.SetValue(ibT("asked"), ibString(ibT("reload")));
		result.SetValue(ibT("note"),
			ibMcpText("Every web client of that process will be asked to log in again, within a few "
			  "seconds."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolSessionReload);
