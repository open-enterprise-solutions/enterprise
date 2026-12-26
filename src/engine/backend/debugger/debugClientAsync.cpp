#include "debugClient.h"

#include "backend/session/session.h"   // whose worker a reply is handed to

#include <algorithm>

// ONE EVENT, EVERY BRIDGE. Nothing here decides who cares about what; a bridge
// that is not interested simply does nothing with it.
//
// Written as one macro rather than eleven copies of the same three lines because
// the fan-out is the SAME in every case, and a hand-copied fan-out is where the
// twelfth event quietly reaches only half the list.
//
// ⚠ IT RUNS AFTER THE HOP, not before it: CallAfter defers ONE call, and the list is walked here, on
// the delivery thread. So a listener that RemoveBridge destroyed while a reply was in flight is
// simply not in the list — where deferring per listener would have had to capture a pointer to one.
// …and walked under the list's lock, so one taken out on another thread goes after the walk, not under it.
#define IB_DEBUG_FANOUT(call)                                                   \
	do {                                                                        \
		std::lock_guard<std::recursive_mutex> lock(m_bridgesMutex);             \
		for (const std::unique_ptr<ibDebuggerClientBridge>& bridge : m_debugBridges) \
			if (bridge) bridge->call;                                           \
	} while (false)

void ibDebuggerClient::ibDebuggerClientAdapter::AddBridge(ibDebuggerClientBridge* bridge)
{
	if (bridge == nullptr)
		return;

	std::lock_guard<std::recursive_mutex> lock(m_bridgesMutex);

	// Adding the same bridge twice would deliver every event twice, which reads
	// downstream as the runtime having stopped twice.
	const auto found = std::find_if(m_debugBridges.begin(), m_debugBridges.end(),
		[bridge](const std::unique_ptr<ibDebuggerClientBridge>& held) {
			return held.get() == bridge;
		});

	if (found == m_debugBridges.end())
		m_debugBridges.emplace_back(bridge);
}

// ⭐ WHOSE WORKER, TAKEN AT BIRTH. The debug client — and so this — is built from the registry's
// first-connect notification, which is a session being connected: it exists and it is the current
// one. Later there is no such moment, because replies arrive on the socket thread, where nothing is
// bound at all.
ibDebuggerClient::ibDebuggerClientAdapter::ibDebuggerClientAdapter()
{
	ibSession* const current = ibSession::Current();
	m_session = ibSessionWatch(current);
	m_bound   = current != nullptr;
}

// ⭐⭐ THE ONE PLACE A REPLY CHANGES THREADS. It arrives on the socket's thread and says "later"; the
// session's WORKER decides what later means: the task takes its turn in the session's queue and runs on
// whatever thread of the pool holds the session (ibWorkerPool). A session with no pool runs it where it
// stands and the future is fulfilled before Submit returns (session.h).
//
// ⚠ NOTHING HERE ASKS WHICH THREAD IT IS ON, and nothing here is entitled to: the pool is the only one
// that can answer that.
//
// ⚠ AND IT DOES NOT CARE HOW MANY LISTENERS THERE ARE. One hop, then the fan-out. Deferring per listener
// would submit to the same pool twice for one event, since every bridge in a process belongs to the same
// session.
//
// ⚠ THE FUTURE IS DROPPED ON PURPOSE. This is a notification, not a call anybody waits on; holding the
// future would park the socket's thread until the session is free, which is the opposite of deferring.
void ibDebuggerClient::ibDebuggerClientAdapter::Defer(std::function<void()> call)
{
	if (!call)
		return;

	// No session bound yet — nothing has installed a listener — so there is no other thread to hand
	// this to, and running it here is the only honest answer.
	if (!m_bound) {
		call();
		return;
	}
	// …and a session that has GONE took its listeners with it: the reply has nobody left to reach,
	// and running it here would hand the windows of a closed session to the socket thread.
	// Not waited for — so what the reply throws is said here, nobody holding its future.
	if (const std::shared_ptr<ibSession> session = m_session.Share())
		session->Submit([call = std::move(call)]() {
			try {
				call();
			}
			catch (const std::exception& err) {
				ibJournalWarning(ibT("debugger"), ibT("a debugger's reply ended with an exception: %s"), ibString::FromUTF8(err.what()));
			}
			catch (...) {
				ibJournalWarning(ibT("debugger"), ibT("a debugger's reply ended with an exception"));
			}
		});
}

void ibDebuggerClient::ibDebuggerClientAdapter::RemoveBridge(ibDebuggerClientBridge* bridge)
{
	// Erasing destroys it — the list owns what it holds.
	std::lock_guard<std::recursive_mutex> lock(m_bridgesMutex);
	std::erase_if(m_debugBridges,
		[bridge](const std::unique_ptr<ibDebuggerClientBridge>& held) {
			return held.get() == bridge;
		});
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSessionStart()
{
	IB_DEBUG_FANOUT(OnSessionStart());
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSessionEnd()
{
	IB_DEBUG_FANOUT(OnSessionEnd());
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnEnterLoop(const ibDebugLineData& data)
{
	IB_DEBUG_FANOUT(OnEnterLoop(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnLeaveLoop(const ibDebugLineData& data)
{
	IB_DEBUG_FANOUT(OnLeaveLoop(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnAutoComplete(const ibDebugAutoCompleteData& data)
{
	IB_DEBUG_FANOUT(OnAutoComplete(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnMessageFromServer(const ibDebugLineData& data, const ibString& message)
{
	IB_DEBUG_FANOUT(OnMessageFromServer(data, message));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSetToolTip(const ibDebugExpressionData& data, const ibString& strResult)
{
	IB_DEBUG_FANOUT(OnSetToolTip(data, strResult));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSetStack(const ibStackData& data)
{
	IB_DEBUG_FANOUT(OnSetStack(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnFrameCaptured(bool captured, const ibString& refusal,
	const ibMemoryBuffer& state)
{
	IB_DEBUG_FANOUT(OnFrameCaptured(captured, refusal, state));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnEvalMessage(const ibString& message, MessageType type)
{
	IB_DEBUG_FANOUT(OnEvalMessage(message, type));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSandboxResult(bool ran, const ibString& answer,
	const ibString& json, long long microseconds)
{
	IB_DEBUG_FANOUT(OnSandboxResult(ran, answer, json, microseconds));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnJobState(unsigned int which,
	const ibJobRunByteCodeState& state)
{
	IB_DEBUG_FANOUT(OnJobState(which, state));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnComposed(bool answered, const ibString& refusal,
	const ibMemoryBuffer& result)
{
	IB_DEBUG_FANOUT(OnComposed(answered, refusal, result));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnProfile(bool measured, const ibProfileData& profile)
{
	IB_DEBUG_FANOUT(OnProfile(measured, profile));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSetLocalVariable(const ibLocalWindowData& data)
{
	IB_DEBUG_FANOUT(OnSetLocalVariable(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSetVariable(const ibWatchWindowData& data)
{
	IB_DEBUG_FANOUT(OnSetVariable(data));
}

void ibDebuggerClient::ibDebuggerClientAdapter::OnSetExpanded(const ibWatchWindowData& data)
{
	IB_DEBUG_FANOUT(OnSetExpanded(data));
}

#undef IB_DEBUG_FANOUT
