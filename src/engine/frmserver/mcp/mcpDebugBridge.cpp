////////////////////////////////////////////////////////////////////////////
//	Description : the assistant's bridge onto a debugging session
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpDebugBridge.h"

#include "backend/debugger/debugClient.h"
#include "backend/session/session.h"
#include "frmserver/client/clientHost.h"
#include "frmserver/mcp/mcpServer.h"
#include "core/memory/memoryStream.h"   // ibWriterMemory / ibReaderMemory - the node on the wire

#include <algorithm>
#include <chrono>

std::mutex ibMcpDebugBridge::s_oneQuestion;

ibMcpDebugBridge* ibMcpDebug()
{
	ibMcpServer* const server = ibClientHost::GetMcpServer(ibSession::Current());
	return server != nullptr ? server->GetDebugBridge() : nullptr;
}

ibMcpDebugBridge::ibMcpDebugBridge(ibMcpServer* owner)
	: m_owner(owner)
{
}

ibMcpDebugBridge::~ibMcpDebugBridge()
{
	// The list that owns this object is what destroys it, so by the time we are
	// here we are already out of the fan-out. Only its server needs telling: the server detaches this before it goes.
	if (m_owner->GetDebugBridge() == this)
		m_owner->SetDebugBridge(nullptr);
}

bool ibMcpDebugBridge::Attach()
{
	if (debugClient == nullptr)
		return false;

	debugClient->AddBridge(this);
	m_attached = true;
	m_owner->SetDebugBridge(this);
	return true;
}

void ibMcpDebugBridge::Detach()
{
	// RemoveBridge DESTROYS this object — the adapter owns what it holds. Nothing
	// may touch a member after the call, which is why it is the last statement.
	if (!m_attached || debugClient == nullptr)
		return;

	m_attached = false;
	debugClient->RemoveBridge(this);
}

ibMcpDebugBridge::Stop ibMcpDebugBridge::GetStop() const
{
	Stop answer;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		answer = m_stop;
	}

	// ⭐⭐ "IS ANYTHING RUNNING" IS ASKED OF THE CLIENT, WHICH HOLDS THE CONNECTIONS — it is not this
	// bridge's fact to remember. The rest of a Stop genuinely is: where the runtime halted, its stack,
	// its locals, all of which exist only as the standing consequence of an event. Connectedness is
	// different — the debug client keeps the list, and a list is the answer.
	//
	// 🛑 REMEMBERED, IT WAS ONE BIT FOR A SET. `OnSessionEnd` wipes the whole Stop, and it arrives
	// once per runtime that goes: with two applications attached, closing either one told everything
	// reading this bridge that nothing was running. `debug_sessions` — which counts the live
	// connections — went on answering "1 attached, ready" in the same breath, and `compose_run`
	// refused with "no application is running" against an application that was running perfectly
	// well (measured 2026-09-07 with two clients on one base).
	//
	// 🛑 AND A RUNTIME IS ONE THAT ANSWERED. IsConnected is a socket in the slot, which a scanner holds while
	// it dials a port nobody listens on — about four seconds a try on Windows — so the runtime just stopped
	// was still "connected" seconds after its process had gone (2026-10-21).
	//
	// 🛑 …AND ONE THIS STUDIO IS ATTACHED TO, as the Debug menu counts them (ibDebuggerClient::HasConnections). A
	// connection that dropped comes back a SCANNER - the runtime seen, verified, and not attached - and its read loop
	// reads no frame (debugClient.cpp, EntryClient): the code went out, the runtime ran it and answered, and the
	// answer was dropped, so every code_run "did not answer in time" against an application that was answering
	// (2026-12-17, after a report's answer of 121 MB closed the socket). Counted as attached, it is the one state in
	// which a caller is told to wait instead of being told to attach.
	answer.m_connected = false;

	if (debugClient != nullptr) {
		debugClient->ForEachConnection([&answer](const auto& connection) {
			if (connection.GetConnectionType() == ConnectionType::ConnectionType_Debugger && connection.IsVerifiedConnection())
				answer.m_connected = true;
		});
	}

	return answer;
}

void ibMcpDebugBridge::Running()
{
	std::lock_guard<std::mutex> lock(m_mutex);

	// The stack and locals belonged to a moment that has passed. Keeping them
	// would let a reader take the previous stop for the current one, which is the
	// worst possible answer: plausible and wrong.
	m_stop.m_stopped = false;
	m_stop.m_stack.clear();
	m_stop.m_locals.clear();
	m_stop.m_watches.clear();
	m_stop.m_module.Clear();
	m_stop.m_fileName.Clear();
	m_stop.m_line = 0;
}

bool ibMcpDebugBridge::Evaluate(const ibString& expression, ibString& answer, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);   // see the member: one question on the wire
	answer.Clear();

	if (debugClient == nullptr)
		return false;

	ibString module;
	ibString fileName;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_stop.m_stopped)
			return false;
		module = m_stop.m_module;
		fileName = m_stop.m_fileName;
		m_pending = Pending::Value;
		m_answer.Clear();
	}

	// The same road a tooltip travels when a developer hovers a variable: ask the
	// runtime, and the value comes back as an event. Nothing here is special-cased
	// for the assistant — it is hovering, by another name.
	debugClient->EvaluateToolTip(fileName, module, expression);

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived)
		answer = m_answer;

	m_pending = Pending::None;
	return arrived;
}

bool ibMcpDebugBridge::Sandbox(const ibString& code, bool& ran, ibString& answer, ibString& json,
	std::vector<ibString>& printed, long long& microseconds, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	ran = false;
	microseconds = 0;
	answer.Clear();
	json.Clear();
	printed.clear();

	if (debugClient == nullptr)
		return false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_stop.m_stopped)
			return false;       // the runtime has to be parked: that is where the session is
		m_pending = Pending::Sandbox;
		m_answer.Clear();
		m_sandboxJson.Clear();
		m_sandboxPrinted.clear();
		m_sandboxRan = false;
		m_sandboxMicroseconds = 0;
	}

	debugClient->RunSandbox(code);

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived) {
		ran = m_sandboxRan;
		answer = m_answer;
		json = m_sandboxJson;
		microseconds = m_sandboxMicroseconds;
	}

	// HANDED OVER EITHER WAY. A run that timed out still printed whatever it printed before it
	// stopped, and those lines are the only account of how far it got.
	printed = m_sandboxPrinted;

	m_pending = Pending::None;
	return arrived;
}

bool ibMcpDebugBridge::Screenshot(const ibString& reason, const ibString& area, const ibString& format,
	bool& allowed, ibMemoryBuffer& png, ibString& focus, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	allowed = false;
	png.SetDataLen(0);
	focus.Clear();

	if (debugClient == nullptr)
		return false;

	// ⚠ NO STOP REQUIRED, and that is the difference from everything else here. A parked runtime
	// is needed to read a stack or evaluate in a session; a window can draw itself while the
	// application is running, which is precisely when somebody is looking at the wrong list.
	if (!GetStop().m_connected)
		return false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		m_pending = Pending::Picture;
		m_picture.SetDataLen(0);
		m_pictureAllowed = false;
		m_pictureFocus.Clear();
	}

	debugClient->RequestScreenshot(reason, area, format);

	// ⭐ THE DEADLINE IS LONG BECAUSE A PERSON IS IN IT. What is being waited for is not a machine
	// answering but somebody reading a question and deciding — a three-second timeout would report
	// "no answer" while they were still looking at it.
	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived) {
		allowed = m_pictureAllowed;
		focus = m_pictureFocus;
		if (m_picture.GetDataLen() > 0)
			png.AppendData(m_picture.GetData(), m_picture.GetDataLen());
	}

	m_pending = Pending::None;
	return arrived;
}

void ibMcpDebugBridge::OnScreenshot(const ibMemoryBuffer& png, const ibString& focus)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Picture)
			return;             // nobody is waiting — a late answer to a request that timed out

		// EMPTY MEANS THEY SAID NO. It is an answer, and it must not read as a failed transfer:
		// the difference decides whether asking again is reasonable or is pestering somebody who
		// has already declined.
		m_pictureAllowed = png.GetDataLen() > 0;
		m_pictureFocus = focus;

		m_picture.SetDataLen(0);
		if (png.GetDataLen() > 0)
			m_picture.AppendData(png.GetData(), png.GetDataLen());

		m_pending = Pending::None;
	}
	m_answered.notify_all();
}

// ⭐⭐ PUTTING DATA IN — one round trip per request, and the three share everything but the sending.
// What is waited for is the far end ACCEPTING: a fill that runs for an hour answers this at once and
// is watched afterwards, which is the whole point of it not blocking anybody.
//
// ⚠ NO STOP REQUIRED, as with the screenshot and unlike the sandbox: what is asked for is a
// background job in a session of its own, and a running application can start one at any moment.
// Connected is the whole precondition.
bool ibMcpDebugBridge::SendJob(unsigned int which, const ibString& token,
	const ibJobRunRequest& request, ibJobRunByteCodeState& state, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	state = ibJobRunByteCodeState();

	if (debugClient == nullptr || !GetStop().m_connected)
		return false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		m_pending   = Pending::Fill;
		m_jobWhich  = which;
		m_job       = ibJobRunByteCodeState();
	}

	if (which == (unsigned int)CommandId_JobStart)
		debugClient->StartJob(request);
	else if (which == (unsigned int)CommandId_JobStatus)
		debugClient->AskJobStatus(token);
	else
		debugClient->CancelJob(token);

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived)
		state = m_job;

	m_pending = Pending::None;
	return arrived;
}

bool ibMcpDebugBridge::StartJob(const ibJobRunRequest& request, ibJobRunByteCodeState& state,
	int timeoutMs)
{
	return SendJob((unsigned int)CommandId_JobStart, ibEmptyString, request, state, timeoutMs);
}

bool ibMcpDebugBridge::JobStatus(const ibString& token, ibJobRunByteCodeState& state, int timeoutMs)
{
	return SendJob((unsigned int)CommandId_JobStatus, token, ibJobRunRequest(), state, timeoutMs);
}

bool ibMcpDebugBridge::JobCancel(const ibString& token, ibJobRunByteCodeState& state, int timeoutMs)
{
	return SendJob((unsigned int)CommandId_JobCancel, token, ibJobRunRequest(), state, timeoutMs);
}

void ibMcpDebugBridge::OnJobState(unsigned int which, const ibJobRunByteCodeState& state)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Fill)
			return;             // nobody is waiting — a late answer to a request that timed out

		// ⚠ AND IT MUST BE AN ANSWER TO *THIS* REQUEST. Two assistants on one application, or one
		// that timed out and asked again, would otherwise let a status reply satisfy a wait for a
		// start — and the caller would read somebody else's run as their own.
		if (m_jobWhich != which)
			return;

		m_job = state;
		// …and what a measured run measured, read again in detail (GetProfile).
		if (state.m_profile)
			m_profile = std::make_shared<const ibProfileData>(*state.m_profile);

		m_pending = Pending::None;
	}
	m_answered.notify_all();
}

// ⭐⭐ RUNNING A REPORT WHERE THE DATA IS. The node goes out in the INTERNAL BINARY format, not as
// JSON: this pair of tools exists to compare EXACT figures, and a decimal that leaves through a
// double comes back as nearly itself.
//
// ⚠ NO STOP REQUIRED — what happens over there is a rented read on a connection of its own, so the
// person at that application keeps working while it runs. The deadline is long for the same reason
// the screenshot's is: what is being waited for is work, not a lookup.
bool ibMcpDebugBridge::Compose(const ibDataNode& request, ibDataNode& result, bool& answered,
	ibString& refusal, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	answered = false;
	refusal.Clear();

	if (debugClient == nullptr || !GetStop().m_connected)
		return false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);

		m_pending         = Pending::Composition;
		m_composeAnswered = false;
		m_composeRefusal.Clear();
		m_composed.SetDataLen(0);
	}

	ibWriterMemory payload;
	ibBinaryProvider().Write(request, payload);
	debugClient->RequestCompose(payload.buffer());

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived) {
		answered = m_composeAnswered;
		refusal  = m_composeRefusal;
		if (answered && m_composed.GetDataLen() > 0) {
			ibReaderMemory reader(m_composed);
			ibBinaryProvider().Read(reader, result);
		}
	}

	m_pending = Pending::None;
	return arrived;
}

bool ibMcpDebugBridge::StartProfile()
{
	if (debugClient == nullptr || !GetStop().m_connected)
		return false;
	debugClient->StartProfile();
	return true;
}

bool ibMcpDebugBridge::StopProfile(ibProfileData& profile, bool& measured, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	measured = false;

	if (debugClient == nullptr || !GetStop().m_connected)
		return false;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_pending  = Pending::Profile;
		m_profiled = false;
	}

	debugClient->StopProfile();

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived && m_profiled) {
		measured = true;
		profile  = *m_profile;
	}

	m_pending = Pending::None;
	return arrived;
}

std::shared_ptr<const ibProfileData> ibMcpDebugBridge::GetProfile() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_profile;
}

// Kept whoever stopped it — the person's own stop too, read again by profile_read.
void ibMcpDebugBridge::OnProfile(bool measured, const ibProfileData& profile)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (measured)
			m_profile = std::make_shared<const ibProfileData>(profile);
		if (m_pending != Pending::Profile)
			return;             // nobody here asked — the person's stop, or a late answer

		m_profiled = measured;
		m_pending  = Pending::None;
	}
	m_answered.notify_all();
}

void ibMcpDebugBridge::OnComposed(bool answered, const ibString& refusal, const ibMemoryBuffer& result)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Composition)
			return;             // nobody is waiting — a late answer to a request that timed out

		m_composeAnswered = answered;
		m_composeRefusal  = refusal;

		m_composed.SetDataLen(0);
		if (result.GetDataLen() > 0)
			m_composed.AppendData(result.GetData(), result.GetDataLen());

		m_pending = Pending::None;
	}
	m_answered.notify_all();
}

bool ibMcpDebugBridge::Unfold(const ibString& expression, std::vector<Local>& members, int timeoutMs)
{
	const std::lock_guard<std::mutex> one(s_oneQuestion);
	members.clear();

	if (debugClient == nullptr)
		return false;

	// ⭐ THROUGH THE WATCH CHANNEL, which it could not use until 2026-08-31.
	//
	// A watch is registered as (expression, id), and THE ID IS A wxTreeItemId — a raw pointer to
	// the row in the requester's own window. It travels to the runtime and comes back, and every
	// listener used to render every answer by dereferencing it. Sound while exactly one thing can
	// ask; a crash the moment two can, because a number chosen here arrives at the IDE's watch
	// window as an address it never handed out. It took the studio down — 0x41, from an id of 1 —
	// and this asked nothing at all for a day rather than risk it again.
	//
	// What changed is that the QUESTION NOW CARRIES WHO ASKED (ibDebuggerClientBridge::GetBridgeId,
	// written into the packet and echoed back with the answer), so an answer reaches the bridge
	// that asked and nobody else. The id stops being a shared namespace and becomes what it always
	// meant: a handle in the asker's own world. Ours is a counter, and no one else ever sees it.
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_stop.m_stopped)
			return false;
		m_pending = Pending::Members;
		m_members.clear();
	}

	// Registered, then expanded — two commands because the runtime answers them as two events, and
	// it is the SECOND that carries the parts (the first is the value itself).
	const unsigned long long id = m_nextWatchId++;

	debugClient->AddExpression(expression, id, GetBridgeId());
	debugClient->ExpandExpression(expression, id, GetBridgeId());

	std::unique_lock<std::mutex> lock(m_mutex);
	const bool arrived = m_answered.wait_for(lock,
		std::chrono::milliseconds(timeoutMs),
		[this]() { return m_pending == Pending::None; });

	if (arrived)
		members = m_members;

	m_pending = Pending::None;
	lock.unlock();

	// 🛑 AND LET GO AGAIN. Registered to be asked once, it stayed: worked out at every stop after this one and sent to
	// every runtime attached later (the debug client keeps its watches for them), a question nobody asked any more.
	debugClient->RemoveExpression(id);
	return arrived;
}

void ibMcpDebugBridge::AddExpression(const ibString& expression)
{
	if (debugClient == nullptr)
		return;

	unsigned long long id = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& watched : m_watched) {
			if (watched.second == expression)
				return;   // one row an expression, as the window keeps it
		}
		id = m_nextWatchId++;
		m_watched.emplace(id, expression);
	}
	debugClient->AddExpression(expression, id, GetBridgeId());
}

void ibMcpDebugBridge::RemoveExpression(const ibString& expression)
{
	if (debugClient == nullptr)
		return;

	unsigned long long id = 0;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		const auto found = std::find_if(m_watched.begin(), m_watched.end(),
			[&expression](const auto& watched) { return watched.second == expression; });
		if (found == m_watched.end())
			return;
		id = found->first;
		m_watched.erase(found);
		std::erase_if(m_stop.m_watches, [&expression](const Local& watch) { return watch.m_name == expression; });
	}
	debugClient->RemoveExpression(id);
}

void ibMcpDebugBridge::Announce(const ibString& text) const
{
	// WHAT HAPPENED, NOT WHAT WAS ASKED: a runtime connected, stopped, failed. The note's road wakes
	// the assistant as a message's does and hands the line over in `chat_take`'s `observed`; a
	// message's would put it in the person's mouth — in their window, in the history, and as "the
	// person wrote to you" on the assistant's next call.
	m_owner->Note(text);
}

//---------------------------------------------------------------------------
// events
//---------------------------------------------------------------------------

void ibMcpDebugBridge::OnSessionStart()
{
	Announce(ibT("debugger: a runtime connected"));
}

void ibMcpDebugBridge::OnSessionEnd()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		// ⚠ THE STOP IS DROPPED, AND THAT IS RIGHT WHICHEVER RUNTIME LEFT: a stack and its locals
		// belong to one halted process, and keeping them past its going would let a reader take a
		// dead frame for a live one. Whether anything is still attached is NOT settled here — see
		// GetStop, which asks the client rather than this bit, because one bit cannot speak for a
		// set and this event arrives once per member of it.
		m_stop = Stop();
	}
	Announce(ibT("debugger: the runtime disconnected"));
}

void ibMcpDebugBridge::OnEnterLoop(const ibDebugLineData& data)
{
	ibString where;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stop.m_stopped = true;
		// The module arrives as its guid — the only thing stable enough to send.
		// A reader wants the name, and the stack that follows carries it, so the
		// guid is kept as the address and the name is filled in from the stack.
		m_stop.m_module = data.m_moduleName;
		m_stop.m_fileName = data.m_fileName;
		m_stop.m_line = data.m_line;

		// The stack, the locals and the watches arrive as their own events, right
		// behind this one. Clearing here means a reader that asks in between gets
		// "stopped, nothing yet" rather than the previous stop's frames.
		m_stop.m_stack.clear();
		m_stop.m_locals.clear();
		m_stop.m_watches.clear();

		where = data.m_moduleName;
	}

	// THE WAKE-UP. Without it, stopping on a breakpoint is a state nobody is told
	// about, and the assistant would have to poll to find out it had happened.
	Announce(ibString::Format(ibT("debugger: stopped at %s line %u"),
		where, data.m_line));
}

void ibMcpDebugBridge::OnLeaveLoop(const ibDebugLineData& data)
{
	Running();
}

void ibMcpDebugBridge::OnAutoComplete(const ibDebugAutoCompleteData& data)
{
	// Completion in the debuggee's own scope is answered elsewhere; nothing here
	// needs it, and pretending to keep it would be state nobody reads.
}

void ibMcpDebugBridge::OnMessageFromServer(const ibDebugLineData& data, const ibString& message)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_stop.m_message = message;

		// (⛔ AN ORDINARY MESSAGE IS NOT A SANDBOX'S OUTPUT. What a sandbox prints comes up the EVAL
		//  channel — OnEvalMessage below — because evaluated code is silent to the window by
		//  design. Collecting here would gather whatever the application happened to say at the
		//  same moment and call it the run's result.)
	}
	// READ BY BOTH OF US. This road ends in the studio's output pane, where the person is; the
	// assistant is told as well because it is usually the one that asked for the run.
	Announce(ibT("the run reported a failure: ") + message);
}

void ibMcpDebugBridge::OnSetToolTip(const ibDebugExpressionData& data, const ibString& resultStr)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Value)
			return;             // nobody asked — a tooltip the developer hovered
		m_answer = resultStr;
		m_pending = Pending::None;
	}
	m_answered.notify_all();
}

// ⭐⭐ WHAT EVALUATED CODE PRINTED. This is the sandbox's own voice: a block returns no value of
// its own, so printing is how it hands anything back, and `Message(JSONString(x))` carries a
// whole structure through here. Kept while a run is pending, so the answer to THAT run is what it
// printed and not whatever else was said meanwhile.
void ibMcpDebugBridge::OnEvalMessage(const ibString& message, MessageType type)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);

		// DURING A SANDBOX THE LINES ARE ITS OWN OUTPUT, and they are handed back with its result —
		// in the order they were printed, which is how a long experiment narrates itself.
		if (m_pending == Pending::Sandbox) {
			m_sandboxPrinted.push_back(message);
			return;
		}
	}

	// ⭐⭐ AND OUTSIDE ONE, THIS IS THE RUN'S OUTPUT BUFFER, KEPT — not announced. Everything not
	// arriving inside a sandbox used to fall on the floor, so a `Message` from a posting handler —
	// the ordinary way an application reports what it did — reached nobody at all.
	//
	// ⚠ KEPT RATHER THAN SAID, and that is the whole design (Max, 2026-09-04: *"this is you reading
	// the output buffer; I do not need it — I read only the errors, when I press the button myself.
	// The buffer you can show yourself"*). A line per message would wake somebody for every
	// "posted 12 documents"; a buffer is read when there is a reason to read it, and what is worth
	// repeating to the person is then a decision rather than a reflex.
	std::lock_guard<std::mutex> lock(m_mutex);

	Printed line;
	line.m_text  = message;
	line.m_level = type;
	m_output.push_back(line);

	// A window, not a history: a long run would otherwise grow this without bound, and what matters
	// is what it said RECENTLY. Oldest out first, in one block so the trimming is not per-line work.
	if (m_output.size() > 500)
		m_output.erase(m_output.begin(), m_output.begin() + 100);
}

std::vector<ibMcpDebugBridge::Printed> ibMcpDebugBridge::TakeOutput(bool clear)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	std::vector<Printed> out = m_output;
	if (clear)
		m_output.clear();

	return out;
}

void ibMcpDebugBridge::OnSandboxResult(bool ran, const ibString& answer, const ibString& json,
	long long microseconds)
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Sandbox)
			return;             // nobody is waiting — a late answer to a request that timed out
		m_sandboxRan = ran;
		m_answer = answer;
		m_sandboxJson = json;
		m_sandboxMicroseconds = microseconds;
		m_pending = Pending::None;
	}
	m_answered.notify_all();
}

void ibMcpDebugBridge::OnSetStack(const ibStackData& stackData)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	m_stop.m_stack.clear();
	for (const ibStackData::ibStackRow& row : stackData.m_stackData) {
		Frame frame;
		frame.m_module = row.m_fullName;
		frame.m_line = row.m_moduleLine;
		m_stop.m_stack.push_back(frame);
	}

	// THE TOP FRAME NAMES WHERE WE ARE, in words. Kept BESIDE the module rather
	// than over it: the module field is the ADDRESS the runtime answers to, and
	// an expression is evaluated against it — overwriting it with the readable
	// name would make the stop legible and the evaluation broken.
	if (!m_stop.m_stack.empty())
		m_stop.m_where = m_stop.m_stack.front().m_module;
}

void ibMcpDebugBridge::OnSetLocalVariable(const ibLocalWindowData& watchData)
{
	std::lock_guard<std::mutex> lock(m_mutex);

	m_stop.m_locals.clear();
	for (const ibLocalWindowData::ibLocalWindowItem& item : watchData.m_listExpression) {
		Local local;
		local.m_name = item.m_name;
		local.m_value = item.m_value;
		local.m_type = item.m_type;

		// WHETHER IT CAN BE OPENED FURTHER is half the answer. A value that says
		// "Catalog.Goods" and nothing else is a dead end unless the reader knows it
		// may be asked to unfold.
		local.m_hasAttributes = item.m_hasAttributes;
		m_stop.m_locals.push_back(local);
	}
}

void ibMcpDebugBridge::OnSetVariable(const ibWatchWindowData& watchData)
{
	if (!(watchData.GetBridgeId() == GetBridgeId()))
		return;   // another listener's — see RecordMembers

	// ⭐ A WATCH'S ANSWER — the stop's (every stop works the watches out again) or the first, when it was added at a stop:
	// kept with the stop, as the window keeps its row. Any other row is a question being waited on.
	bool asked = false;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const ibWatchWindowData::ibWatchWindowItem& item : watchData.m_listExpression) {
			if (m_watched.find(item.m_item) == m_watched.end()) {
				asked = true;
				continue;
			}
			if (!m_stop.m_stopped)
				continue;   // added while running: nothing to work it out in yet

			Local watch;
			watch.m_name = item.m_name;
			watch.m_value = item.m_value;
			watch.m_type = item.m_type;
			watch.m_hasAttributes = item.m_hasAttributes;
			const auto found = std::find_if(m_stop.m_watches.begin(), m_stop.m_watches.end(),
				[&watch](const Local& known) { return known.m_name == watch.m_name; });
			if (found != m_stop.m_watches.end())
				*found = watch;
			else
				m_stop.m_watches.push_back(watch);
		}
	}

	// A question's: recorded only when somebody is waiting for structure — the expansion that follows usually says
	// more, and overwrites it.
	if (asked)
		RecordMembers(watchData, false);
}

void ibMcpDebugBridge::OnSetExpanded(const ibWatchWindowData& watchData)
{
	// The parts of a value. THIS is the answer that makes a reference useful:
	// "Catalog.Goods" as text says nothing, its attributes say what it holds.
	RecordMembers(watchData, true);
}

void ibMcpDebugBridge::RecordMembers(const ibWatchWindowData& watchData, bool complete)
{
	// ⭐ IS THIS OUR ANSWER — asked of the packet, not of our own mood. Every bridge on the session
	// is handed every answer, and "we happen to be waiting" is not the same question: the
	// developer's watch answering while we wait would be taken for ours. The asker's identity rode
	// out with the question and comes back stamped on the answer.
	if (!(watchData.GetBridgeId() == GetBridgeId()))
		return;

	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_pending != Pending::Members)
			return;             // an answer to a question we are no longer waiting on

		m_members.clear();
		for (const ibWatchWindowData::ibWatchWindowItem& item : watchData.m_listExpression) {
			Local member;
			member.m_name = item.m_name;
			member.m_value = item.m_value;
			member.m_type = item.m_type;
			member.m_hasAttributes = item.m_hasAttributes;
			m_members.push_back(member);
		}

		// The first answer is the value itself; the waiter is released by the
		// expansion, which is the one that carries the parts.
		if (!complete)
			return;

		m_pending = Pending::None;
	}
	m_answered.notify_all();
}
