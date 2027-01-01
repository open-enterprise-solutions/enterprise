#ifndef __FRMCLIENT_COMMUNICATOR_H__
#define __FRMCLIENT_COMMUNICATOR_H__

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "frmclient/frmclient.h"   // FRMCLIENT_API
#include "protocol/connection.h"
#include "protocol/protocolNode.h"

// THE COMMUNICATOR — the client's side of the protocol, one for the workspace and the studio, for a file
// base and a server alike (the connection says which; both carry the same packets). It writes each call's envelope
// (OES-RPC) with the client and the frame it holds named in it, reads the answer back, and keeps the frame it was
// answered: a frame sent whole is kept as it is, a patch is applied to the one kept, and (protocol 2) each tab's view
// is kept the way the server keeps it, so a tab's patch is applied to its own view (docs/public/client-protocol.md,
// The frame). What it keeps is what the person sees — the main window draws it; the events of an answer (Messages,
// Clear) are not kept, they are read from the answer.
//
// What it keeps and hands out is the wire's tree, read through ibProtocolNode.
//
// One call at a time: a second waits for the first. The frame is read between calls.
class FRMCLIENT_API ibCommunicator {
public:

	explicit ibCommunicator(std::unique_ptr<ibProtocolConnection> connection);
	// Logged out, when it holds a client.
	~ibCommunicator();

	// connect {Mode, Protocol} (protocol 11) — the client made, its session anonymous: its id and the protocol both speak
	// taken, and the answer given back as it came: the names the login window offers (Users), the application's own logo and
	// icon. A connection the server closed (a socket nobody connected on in its time, or one a client went with) is opened
	// again first: a connect is where a client begins.
	bool Connect(ibProtocol::ibLogin::ibMode mode, ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error);
	// login {Client, User, Password} — the person let into the client connect made, once: the token when the server
	// offers one, and the first frame; the answer given back as it came, for its events (a start may say something, or
	// ask). Refused, the client is gone with it, and nothing of it is kept: the next try connects again.
	// `schemas` — those the client would read right after it (Read): answered beside the frame, each with its Schema; one
	// the person may not read is left out, and the client asks for it.
	bool Login(const ibString& user, const ibString& password, ibProtocolNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const std::vector<ibProtocol::ibSchema::ibKind>& schemas = {});
	void Logout();

	// Any other call, the client and the frame held named for it (Client, Since). An answer that is a frame (it
	// carries its number, Frame) is taken into the one kept; the answer is given back as it came — the events of a
	// frame are read from it, and so are a fetch's rows, a schema's tree, a file's part.
	bool Call(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& result,
		ibProtocol::ibRefusal& refusal, ibString& error);
	// A FILE OF THIS MACHINE, IN PARTS — put to the server, which answers the id it is called by (upload), and taken from it (download).
	// False with why; with no refusal — a file of this machine that could not be read or written, said by wx's log.
	bool Upload(const ibString& path, ibString& file, ibProtocol::ibRefusal& refusal, ibString& error);
	// …an empty one of that name, for the server to write into.
	bool MakeFile(const ibString& name, ibString& file, ibProtocol::ibRefusal& refusal, ibString& error);
	bool Download(const ibString& file, const ibString& path, ibProtocol::ibRefusal& refusal, ibString& error);

	// ⭐ frame {} BESIDE THE WINDOW — what the server said changed (Listen), on a thread of the caller's: the session may be at
	// work that goes on and on (an assistant's edits, one after another), and a window that waited its turn for the frame
	// stood through all of it (2026-12-26). The answer is given back and NOT taken: the frame kept is the window's (Take).
	bool Frame(ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error);
	// …taken into the one kept, on the window's thread — unless a call answered since brought a later one.
	void Take(const ibProtocolNode& answer);
	// ⭐ A STATE EVENT LEFT FOR THE NEXT CALL — an event's params (ibProtocol::ibEvent::IsStateEvent): kept, the latest of its kind per
	// control in place of the one before, and carried by the next call, whatever it is, as Pending, in the order done.
	void Hold(const ibProtocolNode& event);

	// WHAT THE SERVER SAYS UNASKED of this client — its frame changed by itself (`changed {Client}`): `changed` is
	// called on the connection's thread, never the window's, and the client asks for its frame. Empty — told nothing.
	void Listen(std::function<void()> changed);

	// ⭐ THE DEBUGGER, ON A CONNECTION OF ITS OWN (protocol 6) — a second one opened to the same place
	// (ibProtocolConnection::OpenChannel) and bound to this client by the key debug {Channel} asks for on this one; `told`
	// is handed the params of each `debug` notification of this client, on that connection's thread. Asked right after
	// the login: the key is asked on this connection, and a call in flight would hold it up. False with why — a server
	// below 6, a client with no debugger. Empty `told` — that connection closed, nothing more told.
	bool ListenDebug(std::function<void(const ibProtocolNode& news)> told, ibProtocol::ibRefusal& refusal, ibString& error);
	// debug {Command, …} on that connection — answered at once, beside this one's calls, never with a frame. False — none
	// is bound, or refused.
	bool Debug(const ibProtocolNode& params, ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error);

	// ⭐ THE ASSISTANT'S MCP, ON A CONNECTION OF ITS OWN (protocol 7) — the same road: opened and bound by the key mcp
	// {Channel} asks for; `told` is handed the params of each `mcp` notification of this client. False with why — a server
	// below 7, a person whose roles do not give the assistant. Empty `told` — that connection closed.
	bool ListenMcp(std::function<void(const ibProtocolNode& news)> told, ibProtocol::ibRefusal& refusal, ibString& error);
	// mcp {Command, …} on that connection, beside this one's calls, never with a frame — a tool working holds only this.
	// That connection gone is opened again first. A call it took with it is NOT sent again, as it may have been carried
	// out: false, and the next call finds the connection open.
	bool Mcp(const ibProtocolNode& params, ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error);

	// ⭐ A VIEW'S READS, ON A CONNECTION OF THEIR OWN (protocol 9) — fetch {…} beside this one's calls: a list's rows or a
	// sheet's part read on a thread never hold the window's call up (2026-12-03: the window stood 1,27 s behind a report's
	// sheet). Opened and bound on first use, opened again when gone; the held events carried as any call carries them
	// (CarryPending) — the answer's current row is the cursor's. Never with a frame. A call it lost is not sent again.
	bool Fetch(const ibProtocolNode& params, ibProtocolNode& result, ibProtocol::ibRefusal& refusal, ibString& error);

	// Let in — the login drew its first frame; a client connect made and nobody logged into has none.
	bool            IsLoggedIn() const { return m_number != 0; }
	const ibString& GetClient() const { return m_client; }

	// The frame drawn now, and its number — the last answer's.
	const ibProtocolNode& GetFrame() const { return m_frame; }
	long long             GetFrameNumber() const { return m_number; }

private:

	bool CallLocked(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& result,
		ibProtocol::ibRefusal& refusal, ibString& error);
	// The held events, into a call's params as Pending — taken once (CallLocked, Fetch).
	void CarryPending(ibProtocolNode& named);
	// The socket dropped and the server offered to resume: open it again, login {Token} under a new id, and send
	// `sent` again under the id it already carries. False — the session is gone, or this connection cannot return.
	bool Resume(const ibMemoryBuffer& sent, ibProtocolNode& answer, ibProtocol::ibRefusal& refusal, ibString& error);
	// The answer's frame, whole or as a patch, taken into the one kept; an answer that is no frame leaves it. A whole one
	// is copied out of the answer as it lies — what it carries beside the frame stays in it.
	void TakeLocked(const ibProtocolNode& answer);
	// The server told that this client goes, whatever it answers, and nothing of it kept.
	void LogoutLocked();
	// The client is gone (logged out, or its session is): nothing of it is kept.
	void Forget();
	// A CONNECTION OF ITS OWN (protocol 6) — the client it is bound for, its calls' ids, and who is told what comes on it.
	// A lock of its own: what goes on it does not wait for this connection's call. Taken after m_mutex, never before it.
	struct Channel {
		std::mutex                                      mutex;
		// The one opening it, the others waiting to find it open (Fetch) — taken before m_mutex, never after it.
		std::mutex                                      binding;
		ibString                                        client;
		long long                                       lastId = 0;
		std::function<void(const ibProtocolNode& news)> told;
		std::unique_ptr<ibProtocolConnection>           connection;

		void Drop();    // the connection let go, nothing more told of it
		void Close();   // …and whom it was for, forgotten
	};
	// Each `notification` of this client told, on a connection opened and bound for it (BindChannel). Empty `told` — closed.
	bool ListenChannel(Channel& channel, ibProtocol::ibMethod method, const char* notification,
		std::function<void(const ibProtocolNode& news)> told, ibProtocol::ibRefusal& refusal, ibString& error);
	// A connection of its own opened and bound by the key `method {Channel}` asks for on this one — the server's
	// BindChannel's other end; `listen` told what comes on it before it is bound (none — nothing). Takes this one's lock,
	// then the channel's: never called under the channel's.
	bool BindChannel(Channel& channel, ibProtocol::ibMethod method,
		std::function<void(const ibProtocolNode& said)> listen, ibProtocol::ibRefusal& refusal, ibString& error);
	// `method` {…} on that connection, under its lock.
	bool ChannelCallLocked(Channel& channel, ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& result,
		ibProtocol::ibRefusal& refusal, ibString& error);

	std::unique_ptr<ibProtocolConnection> m_connection;
	std::mutex                            m_mutex;
	// Never put back to 0. A dropped socket is the same communicator, and the next call's id is newer than every
	// id already used, including across the login {Token} that brings the session back.
	long long                             m_lastId = 0;

	ibString       m_client;
	ibString       m_token;    // the bearer, kept here. The server stores only its hash.
	bool           m_resume = false;   // the server listed `resume` — a dropped socket is asked for again
	ibProtocol::ibLogin::ibMode m_mode = ibProtocol::ibLogin::ibMode::Workspace;
	long long      m_number = 0;
	ibProtocolNode m_frame;
	// (protocol 2) the view last answered for each tab NOT active now, by the tab's id — what a patch to that tab is
	// applied to when it becomes active; the active tab's is the frame's own View. Each its own bytes, copied out of
	// the frame as they lay.
	std::map<long long, ibProtocolNode> m_views;

	// (protocol 3) the state events held for the next call, in the order done (Hold). A lock of their own: Hold is the
	// window's, and must not wait for a fetch's exchange.
	std::mutex                  m_pendingMutex;
	std::vector<ibProtocolNode> m_pending;

	// (protocol 6, 7, 9) THE DEBUGGER'S CONNECTION (ListenDebug), THE ASSISTANT'S (ListenMcp) AND THE VIEWS' READS' (Fetch).
	// Last: they go before the connection they were opened beside.
	Channel m_debug;
	Channel m_mcp;
	Channel m_fetch;
};

#endif
