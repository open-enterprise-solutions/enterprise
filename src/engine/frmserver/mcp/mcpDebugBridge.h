#ifndef __IB_MCP_DEBUG_BRIDGE_H__
#define __IB_MCP_DEBUG_BRIDGE_H__

#include "frmserver/frmserver.h"
#include "backend/debugger/debugClientBridge.h"
#include "core/debugger/debugDefs.h"
#include "core/serialize/dataBuilder.h"   // a composition travels as a node, both ways
#include "backend/job/jobRunByteCode.h"      // …and a job request/state travels as itself

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

// THE ASSISTANT'S OWN BRIDGE ONTO A DEBUGGING SESSION SOMEBODY ELSE IS DRIVING.
//
// The IDE installs its bridge and paints its windows from it. This one is the
// same interface, added as an OBSERVER, so a developer opens a module, runs the
// application and stops on a breakpoint exactly as before — and the assistant
// sees the same stop, the same stack and the same locals, without taking
// anything away from the windows.
//
// WHY IT HOLDS STATE. The debugger speaks in EVENTS and a tool answers a
// QUESTION. "Where are we stopped" has no event; it is the standing consequence
// of the last OnEnterLoop, and something has to remember it between the moment
// it arrives and the moment it is asked for. So this is the memory of the last
// stop: where, which stack, which locals — replaced wholesale each time the
// runtime stops, and cleared when it runs on.
//
// WHY IT ALSO WAITS. Reading a value is a round trip: ask, and the answer comes
// back later through OnSetToolTip on another thread. A tool that returned
// immediately would answer "asked" instead of the value, so the request waits on
// the reply with a deadline — and says plainly when the deadline is what it got.
class FRMSERVER_API ibMcpDebugBridge : public ibDebuggerClientBridge {
public:

	struct Frame {
		ibString     m_module;
		unsigned int m_line = 0;
	};

	struct Local {
		ibString m_name;
		ibString m_value;
		ibString m_type;
		bool     m_hasAttributes = false;
	};

	// Everything known about the current stop, taken under one lock so a reader
	// never sees a stack from one stop beside locals from the next.
	struct Stop {
		bool               m_connected = false;
		bool               m_stopped = false;
		// TWO ANSWERS TO "WHERE", and they are not interchangeable. m_module is the
		// ADDRESS the runtime answers to — a guid, what an evaluation is sent
		// against. m_where is what a person reads, filled in from the top of the
		// stack: "Document.GoodsIssue.ObjectModule.Posting(...)".
		ibString           m_module;
		ibString           m_where;
		ibString           m_fileName;
		unsigned int       m_line = 0;
		std::vector<Frame> m_stack;
		std::vector<Local> m_locals;
		std::vector<Local> m_watches;      // what is watched (AddExpression), as this stop worked it out — m_name the
		                                   // expression
		ibString           m_message;      // last message the runtime sent up
	};

	// ONE LINE THE RUN PRINTED, with the level it printed at. Kept as data rather than as a
	// sentence: "did the posting complain" is a filter, and a filter over prose is a guess.
	struct Printed {
		ibString    m_text;
		MessageType m_level = MessageType_Normal;
	};

	// `owner` — the assistant server that attached it: what it announces is said to that person's assistant.
	explicit ibMcpDebugBridge(class ibMcpServer* owner);
	~ibMcpDebugBridge() override;

	// ⭐ THE RUN'S OUTPUT BUFFER — everything the application said since this was last emptied.
	// It is the assistant's copy: the person already has these lines in the application's own
	// window and does not want them in the studio, so nothing is announced as it arrives and the
	// buffer is read when there is a reason to.
	std::vector<Printed> TakeOutput(bool clear);

	// Installs itself as an observer on the debug client, if there is one. Safe
	// to call when the process has no debugger at all — answers false.
	bool Attach();
	void Detach();

	Stop GetStop() const;

	// Ask the runtime for the value of an expression and WAIT for the answer.
	// Returns false on timeout, with `answer` left empty — a deadline is a fact
	// worth reporting, not a value worth inventing.
	bool Evaluate(const ibString& expression, ibString& answer, int timeoutMs = 3000);

	// THE SAME QUESTION, ASKED FOR STRUCTURE. Evaluate answers what a value LOOKS
	// like; this answers what it IS MADE OF — the members with their own values
	// and types, which is what a reference or a record set has instead of a
	// printable form. Same road the watch window uses.
	bool Unfold(const ibString& expression, std::vector<Local>& members, int timeoutMs = 3000);

	// ⭐ A WATCH — an expression kept, as a row of the watch window is: the runtime works it out again at every stop, and
	// what it answered is read with the stop (Stop::m_watches). Added while the runtime runs, it answers at the next stop;
	// the debug client keeps it for a runtime attached later. The debug client's own verbs.
	void AddExpression(const ibString& expression);
	void RemoveExpression(const ibString& expression);

	// ⭐⭐ CODE, NOT AN EXPRESSION — run in the stopped runtime and then UNDONE. The far end wraps it
	// in a transaction it always rolls back, so the base the person is using is not changed by an
	// experiment run inside their own session. Longer by default than an evaluation: this may write
	// documents, post them and read them back, which is work rather than a lookup.
	//
	// `microseconds` comes back with the rest: how long the code itself took, timed in the process
	// that ran it. Measuring from this side would be measuring the socket and the wait.
	bool Sandbox(const ibString& code, bool& ran, ibString& answer, ibString& json,
		std::vector<ibString>& printed, long long& microseconds, int timeoutMs = 30000);

	// ⭐⭐ PUTTING DATA IN, over there. What comes back for all three requests is the state of one
	// run — starting one, asking after one and stopping one are the same question about the same
	// thing, so they answer in the same shape.
	//
	// ⚠ `accepted` false is a REFUSAL and not a failure of the wire: the far end considered the
	// request and said no, in `refusal`. A false RETURN is the other thing — no answer arrived
	// before the deadline, and nothing is known.
	// ⚠ THE SHAPE IS THE RUNTIME'S OWN (job/jobRunByteCode.h) rather than a copy of it here: two
	// declarations of one answer drift, and the drift is invisible because every field is a string.
	//
	// ⚠ NEITHER OF THESE NEEDS A STOP, which is what separates them from Sandbox above. A job runs
	// in a session of its own; a running application starts one whenever asked. That is also why it
	// cannot be stepped through — nobody is parked, so there is no frame.
	//
	// The wait is for the far end to ACCEPT the request, not for the run to finish: a run that takes
	// an hour answers this in milliseconds and is then watched with JobStatus.
	bool StartJob(const struct ibJobRunRequest& request, struct ibJobRunByteCodeState& state,
		int timeoutMs = 15000);
	bool JobStatus(const ibString& token, struct ibJobRunByteCodeState& state, int timeoutMs = 10000);
	bool JobCancel(const ibString& token, struct ibJobRunByteCodeState& state, int timeoutMs = 10000);

	// ⭐⭐ RUN A COMPOSITION over there and read what it answered. `request` carries the whole SCHEMA
	// with its settings and parameters — so a caller may run a report that exists nowhere — and
	// `result` comes back as the tables. `answered` false means the far end refused and said why in
	// `refusal`; a false RETURN is the other thing, that nothing arrived in time.
	//
	// ⚠ NO STOP REQUIRED. What happens over there is a rented read on a connection of its own, so
	// nobody's window waits for it. The deadline is long because a report is work, not a lookup.
	bool Compose(const ibDataNode& request, ibDataNode& result, bool& answered, ibString& refusal,
		int timeoutMs = 120000);

	// ⭐ THE PERSON'S MEASUREMENT of every session over there (ibRuntimeProfiler) — the one the studio's Debug menu
	// starts, so either side may begin it and either may end it. Starting answers false only when no runtime is
	// attached. Stopping waits for what it measured — `measured` false when none was running. A false RETURN is nothing
	// arrived in time.
	bool StartProfile();
	bool StopProfile(ibProfileData& profile, bool& measured, int timeoutMs = 15000);
	// …and the measurement last heard, read again in detail (profile_read): the last stop's, whoever made it, or a
	// measured run's (code_run {profile}) last asked after — none: nothing heard yet.
	std::shared_ptr<const ibProfileData> GetProfile() const;

	// ⭐⭐ ASK THE RUNNING APPLICATION FOR A PICTURE OF ITS WINDOW, and wait for the answer. `reason`
	// is shown to the PERSON at that window, who decides — this is the one verb here whose outcome
	// belongs to somebody else, and `allowed` comes back false when they say no.
	//
	// ⚠ IT DOES NOT NEED A STOP. Everything else on this bridge speaks to a parked runtime; a window
	// draws itself while the application runs, which is exactly the moment somebody is looking at
	// the wrong list. Longer default than an evaluation: a person has to read the question first.
	bool Screenshot(const ibString& reason, const ibString& area, const ibString& format, bool& allowed,
		ibMemoryBuffer& bytes, ibString& focus, int timeoutMs = 60000);

	// Forgets the stop. Called when the runtime is told to continue, so a stale
	// stack cannot be read back as the current one.
	void Running();

	// ibDebuggerClientBridge
	void OnSessionStart() override;
	void OnSessionEnd() override;
	void OnEnterLoop(const ibDebugLineData& data) override;
	void OnLeaveLoop(const ibDebugLineData& data) override;
	void OnAutoComplete(const ibDebugAutoCompleteData& data) override;
	void OnMessageFromServer(const ibDebugLineData& data, const ibString& message) override;
	void OnSetToolTip(const ibDebugExpressionData& data, const ibString& resultStr) override;
	void OnSetStack(const ibStackData& stackData) override;
	void OnSetLocalVariable(const ibLocalWindowData& watchData) override;
	void OnSetVariable(const ibWatchWindowData& watchData) override;
	void OnSetExpanded(const ibWatchWindowData& watchData) override;
	void OnEvalMessage(const ibString& message, MessageType type) override;
	void OnScreenshot(const ibMemoryBuffer& png, const ibString& focus) override;
	void OnSandboxResult(bool ran, const ibString& answer, const ibString& json, long long microseconds) override;
	void OnJobState(unsigned int which, const struct ibJobRunByteCodeState& state) override;
	void OnComposed(bool answered, const ibString& refusal, const ibMemoryBuffer& result) override;
	void OnProfile(bool measured, const ibProfileData& profile) override;

private:

	// Tells the assistant's window that the runtime has stopped. The wake-up road
	// already exists — this is the same one a chat message travels.
	void Announce(const ibString& text) const;

	// The one round trip the three job requests share — they differ only in which command goes out,
	// so the sending is the only thing that branches. A start carries `request`; status and cancel
	// carry `token`.
	bool SendJob(unsigned int which, const ibString& token, const struct ibJobRunRequest& request,
		struct ibJobRunByteCodeState& state, int timeoutMs);

	// Both watch events carry the same shape; `complete` says whether this one
	// ends the wait.
	void RecordMembers(const ibWatchWindowData& watchData, bool complete);

	class ibMcpServer* const m_owner;

	mutable std::mutex      m_mutex;
	Stop                    m_stop;
	bool                    m_attached = false;

	// ⭐ ONE QUESTION ON THE WIRE AT A TIME — taken by every asking verb for its whole round trip, before
	// m_mutex and never by an answer. The pending slot below holds ONE question, and nothing kept a second
	// asker out of it: two MCP calls at once (two code_status polls, 2026-10-01) both set it, the first answer
	// woke both, and one of them went away with the other's run. ONE IN THE PROCESS, not one a bridge: the debug
	// client is the process's, an answer carries no asker and reaches every bridge, so two studios' assistants
	// asking at once would each take the other's.
	static std::mutex       s_oneQuestion;

	// The pending question: one at a time, which is all a stopped runtime can
	// meaningfully answer anyway. Two kinds because the runtime answers them
	// through two different events, and mixing them would let a tooltip satisfy
	// a request for structure.
	enum class Pending { None, Value, Members, Sandbox, Picture, Fill, Composition, Profile };

	std::condition_variable m_answered;
	Pending                 m_pending = Pending::None;
	ibString                m_answer;
	bool                    m_sandboxRan = false;   // …and whether the sandbox got as far as running
	ibString                m_sandboxJson;          // …and its result AS A VALUE, when it could travel
	long long            m_sandboxMicroseconds = 0;  // …and how long it took, measured where it ran
	std::vector<ibString>   m_sandboxPrinted;       // …and every line it printed while it ran

	// What the RUN printed outside any sandbox — the application talking, kept for whoever asked
	// for the run. Trimmed from the front; see OnEvalMessage.
	std::vector<Printed>    m_output;

	// The state of the filling run last asked about — see FillState. `m_fillWhich` is the request it
	// belongs to, so an answer to somebody else's fill cannot satisfy this wait.
	ibJobRunByteCodeState   m_job;
	unsigned int            m_jobWhich = 0;

	// The composition last asked for: the tables still serialised, or the reason there are none.
	ibMemoryBuffer          m_composed;
	bool                    m_composeAnswered = false;
	ibString                m_composeRefusal;

	// The measurement last heard (GetProfile), and whether the stop asked for was of one running.
	std::shared_ptr<const ibProfileData> m_profile;
	bool                    m_profiled = false;

	// The picture asked for, and whether its owner allowed it at all — empty bytes with allowed
	// true would be a broken transfer, which is a different answer from "they said no".
	ibMemoryBuffer          m_picture;
	bool                    m_pictureAllowed = false;
	ibString                m_pictureFocus;   // …and what had the focus when it was taken
	std::vector<Local>      m_members;
	unsigned long long      m_nextWatchId = 1;
	std::map<unsigned long long, ibString> m_watched;   // the watches, by the number each was registered under
};

// The bridge of the session this is asked in — each studio's assistant has its own. Null when no
// transport is listening, and for an application's person, who debugs nothing.
FRMSERVER_API ibMcpDebugBridge* ibMcpDebug();

#endif
