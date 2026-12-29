#ifndef __CLIENT_HOST_H__
#define __CLIENT_HOST_H__

// THE CLIENTS OF ONE BASE — every client instance working with it through the protocol, by id, and the
// protocol's door into them. Beside the base's own instance, as ibApplicationHost holds the instances of the
// bases: one per base the process serves.
//
// The door is Call — the method, its parameters, the answer; no transport in it. A client in this same process (a
// file base's program, the assistant's MCP tool) calls it as it is, the nodes passing as they are; a transport (the
// port's packets — OES-RPC, the JSON-RPC envelope as a node: backend/rpc) hands them over as they are and is handed the
// answer back, the second Call. The work a request asks for is the client's session's, so it goes to that session's worker (ibSession::Submit)
// and the caller waits for it to SETTLE — done, or the person asked something (a request to the client is
// pending: the work goes on waiting for the response, which comes in by another call). Whatever the call, the
// response carries the client's frame as it stands after it.
//
// A round once a second takes down the instances that asked to go and those idle too long, and hands each
// session the forms' due idle handlers.

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <vector>
#include <thread>

#include "core/fstring.h"   // ibString
#include "core/guid.h"      // ibGuid — an assistant's grant

#include "backend/session/sessionHolder.h"   // ibSessionHolder — the session an assistant's grant works in

#include "core/serialize/dataBuilder.h"   // ibKeptNode — the frame a client was last answered

#include "frmserver/frmserver.h"

#include "protocol/protocol.h"   // ibProtocol::ibMethod — what a call is

class ibApplicationInstance;
class ibClientInstance;
class ibClientFrame;
class ibMcpServer;
class ibSession;
struct ibHttpRequest;
struct ibHttpResponse;
struct ibRpcRequest;
struct ibServedAddress;

class FRMSERVER_API ibClientHost {
public:

	// `route` — which of its base's servers this process is (appserver --route): the tokens it hands out end in it, so the
	// cluster carries a client that comes back to this one (ibSessionToken::WithRoute). 0 — the base's only one.
	explicit ibClientHost(ibApplicationInstance* applicationInstance, unsigned route = 0);
	~ibClientHost();

	// THE CALL — the method, its parameters, the answer into `result`; false with why it was refused in `refusal`
	// (what a client branches on) and the text in `error`.
	// `connection` — the transport's connection it came by, if it holds one (a WebSocket): the clients logged in
	// through it are its own and go when it closes (Disconnect); `address` — the computer it comes from, the one
	// the client's session is told. A client in this process passes neither.
	// The methods and their parameters: ibProtocol::ibMethod (protocol/protocol.h).
	// Every response's frame: Title, Status, ActiveTab (a tab's id), Tabs (NodeId — the tab's id, Title, Icon,
	// Locked), Request (a pending one: Id and the request), View (the active tab's view drawn: ibView::OnDraw) —
	// or, to a call naming the frame it holds (Since), the Patch to it (clientPatch.h); beside either the events,
	// Messages (Level, Text) and Clear, and the answer's number, Frame.
	bool Call(ibProtocol::ibMethod method, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const void* connection = nullptr, const ibString& address = ibString());

	// THE PORT'S CALL — one request as a packet in (OES-RPC 1.0, serialize/dataBuilder.h), its answer as a packet out
	// (empty for a notification, which wants none): the envelope read and written around the call above. Nothing is
	// parsed or encoded — the request is read where its bytes lie, the answer is the bytes it was written into, and a
	// client in this process takes them as they are (one more owner of them).
	ibMemoryBuffer Call(const ibMemoryBuffer& request, const void* connection = nullptr, const ibString& address = ibString());
	// …and as JSON-RPC text — an HTTP POST's: the same call, the envelope read from the text and written back as one.
	ibString Call(const ibString& request, const void* connection = nullptr, const ibString& address = ibString());

	// The connection closed: the clients connected through it are logged out.
	void Disconnect(const void* connection);

	// True when a client is connected through this connection — let in, or its login still to come (connect: its ticket
	// burns by the host's own limit) — its debugger, its assistant or its reads come on it (protocols 6, 7, 9), or a web
	// server listens on it to the base's addresses (`addresses`). The listener uses it to tell a socket that is only
	// holding a thread from one the host already keeps the time of.
	bool Connected(const void* connection) const;

	// HOW A CONNECTION IS TOLD SOMETHING — a transport that keeps its connection open (a WebSocket, a file base's
	// program) hands the host the way it sends a packet to it; Disconnect forgets it. A connection without one (an
	// HTTP request) is never told anything: it asks.
	void SetNotifier(const void* connection, std::function<void(const ibMemoryBuffer& packet)> notify);

	// THE CLIENT'S FRAME CHANGED BY ITSELF — work it did not call settled (a report composed in the background, a
	// debugger stopping): its connection is sent a notification, `changed {Client}`, and the client asks for its frame.
	// A client whose connection has no notifier is not told.
	void NotifyChanged(const ibClientInstance* instance);
	// …and THE CLIENT'S DEBUGGER SAID SOMETHING (protocol 6) — a stop, the stack, a value asked for: sent as it is, `debug
	// {Client, Event, …}`, to the connection its debugger listens on (ibProtocol::ibDebug). None listening — not told.
	void NotifyDebug(const ibClientInstance* instance, const ibDataNode& event);
	// …and THE CLIENT'S ASSISTANT SERVER SAID SOMETHING UNASKED (protocol 7): sent as it is, `mcp {Client, Message}`, to the
	// connection its transport listens on (ibProtocol::ibMcp). None listening — not told.
	void NotifyMcp(const ibClientInstance* instance, const ibString& message);

	// THE BASE'S WEB ADDRESSES CHANGED (backend/served/servedAddressRegistry.h): every connection that asked for them
	// (protocol `addresses`) is sent `addresses {Addresses}`, the whole list.
	void NotifyAddresses(const std::vector<ibServedAddress>& addresses);

	// The host serving this base — what a door outside the library (an MCP tool) reaches the clients by.
	static ibClientHost* Find(const ibApplicationInstance* applicationInstance);
	// THE PERSON'S MCP SERVER — one per client, so what an assistant holds (the settings, the conversation, what it was told)
	// is that person's and several work side by side; made when first asked for, and it goes before the client does. None —
	// the session is no client's of this process.
	static ibMcpServer* GetMcpServer(const ibSession* session);
	// …ASKED AT ITS WEB ADDRESS (the kind MCP, backend/served/servedKind.h): the client whose session owns the entry, the
	// token presented, its MCP server asked as the client's own transport asks it. What goes wrong is a status.
	// THE BASE'S OWN ADDRESS (a kept entry, the administrator's) is an assistant's from outside, signed in: what lies under
	// it is the base's authorization server's (backend/served/oauthServer.h), and a call to it is answered by the MCP
	// server of the session its grant works in. `prefix` — the address up to the entry's path and the path itself.
	static ibHttpResponse AnswerMcp(const ibServedAddress& address, const ibHttpRequest& request, const ibString& prefix);
	// THE FRAME THAT PERSON WAS LAST SENT, whole, as it went to them, into `state`. False — the session is no client's of
	// this process, or its client was answered no frame yet.
	static bool CaptureFrame(const ibSession* session, ibDataNode& state);

private:

	// A SECOND CONNECTION OF A CLIENT'S (protocol 6) — the key drawn for it: its SHA-256 until Listen takes it, under m_mutex
	// with hasKey; then the connection. Atomic: a call reads it without m_mutex.
	struct Channel {
		bool                     hasKey = false;
		unsigned char            digest[32] = {};
		std::atomic<const void*> connection{ nullptr };
	};

	struct Client {
		std::shared_ptr<ibClientInstance> instance;
		// The connection it was connected through. Null when the door had none, or after a thin client's
		// socket has dropped. Atomic: Disconnect and a token login write it under m_mutex, and a call reads
		// it under the client's own lock.
		std::atomic<const void*>          connection{ nullptr };
		// Set at connect when the door had no connection, and never changed after. A null connection is also
		// a thin client in the middle of a drop, so the two are not the same fact.
		bool                              connectionless = false;
		// The work that has not settled yet — waiting for the person's response to a request. The next call
		// that settles the client waits for it too: a response lets it go on.
		std::shared_future<void>          unsettled;
		// The last pass over its forms' idle handlers: the next one goes when it has ended (RoundBody, the round's thread alone).
		std::future<void>                 idleHandlers;
		// Set while a call is being answered and its frame is not drawn yet: the answer carries what changed, so the
		// work's own changes are not told (NotifyChanged) as well — the client would ask for an empty frame. Cleared
		// on the worker right before the frame is drawn, so a change made after the draw is still told.
		std::atomic<bool>                 answering{ false };
		// Set while a change of its frame is to be told and is not yet (NotifyChanged): the changes of one piece of work
		// are told once. Cleared as it is told, or by a frame drawn meanwhile.
		std::atomic<bool>                 changed{ false };
		// One call of a client at a time: a call that leaves its work waiting for a response has returned by
		// then, so the call carrying the response gets in.
		std::mutex                        lock;
		// The last call this client answered, and only when it opted in (`dedupe`). The id, a digest of the
		// method and the params, and the answer written back, including a refusal. One slot for this client.
		// A login by token does not replace it. Under `lock`. `replyPending` is set by the call that owns the
		// slot and cleared only by that call; `pendingId` is that call's id.
		bool                              dedupe = false;
		bool                              hasReply = false;
		ibDataValue                       replyId;
		unsigned char                     replyDigest[32] = {};
		ibKeptNode                        reply;
		bool                              replyPending = false;
		ibDataValue                       pendingId;
		std::condition_variable           replyWait;
		// The last frame answered — its number and itself, as sent: a call naming that number (Since) is answered
		// with the patch from it. The frame but its view, the view by the tab it is of beside it. Written under `lock` and
		// m_mutex both: the client's own call reads them under the first, CaptureFrame — while such a call still waits —
		// under the second.
		std::int32_t                        frame = 0;
		ibKeptNode                          sent;
		// The version of the protocol it speaks (the older of its and ours) — and, from 2, the view it was last sent
		// for each tab: a tab's view is patched from its own (Run). In 1 the last frame's alone.
		std::int32_t                        protocol = 1;
		std::map<std::int32_t, ibKeptNode>  views;
		// …and the two together: the last frame with the view of `tab` in it, or, never sent that one, with its own.
		ibDataNode GetLastFrame(std::int32_t tab) const;
		// SHA-256 of the bearer token. The token itself is not kept. Under m_mutex, with hasToken.
		bool                              hasToken = false;
		unsigned char                     tokenDigest[32] = {};
		// THE DEBUGGER'S CONNECTION (protocol 6) — what `debug` news goes to, and what may ask the debugger beside the login one.
		Channel                           debugChannel;
		// THE ASSISTANT'S (protocol 7) — what `mcp` news goes to and its messages come by, and the person's server they are
		// answered by: made under mcpMutex when first asked for (GetMcpServer).
		Channel                           mcpChannel;
		std::mutex                        mcpMutex;
		std::unique_ptr<ibMcpServer>      mcpServer;
		// …AT A WEB ADDRESS (protocol 7, Register): SHA-256 of the token a request there presents. The entry itself is the
		// registry's, owned by the client's session. Under m_mutex, with hasMcpToken.
		bool                              hasMcpToken = false;
		unsigned char                     mcpTokenDigest[32] = {};
		// THE VIEWS' READS' (protocol 9) — what may read beside the login one (Fetch): a list's rows, a report's part.
		Channel                           fetchChannel;
		// Armed when a thin client's connection has dropped: the moment the session ends if nobody returns.
		// 0 — a connection is attached, or this client never had one (an HTTP call, `connectionless`). Stored before
		// `connection` is cleared, so a call never observes a null connection together with a zero deadline.
		std::atomic<std::int64_t>         resumeDeadlineMs{ 0 };
	};

	// AN ASSISTANT FROM OUTSIDE, signed in at the base's own address (OAuth) — what a client is to a person's assistant,
	// with no person: the session its grant works in (ibSessionKind::Assistant, under the account it signed in as, made
	// at its first call) and the MCP server that answers in it. Ended when idle; ended with its grant when its session
	// is told to go (an administrator's kick) — the assistant signs in again.
	struct Assistant {
		ibGuid                       grant;
		ibSessionHolder              session;
		std::unique_ptr<ibMcpServer> server;
		std::atomic<std::int64_t>    usedMs{ 0 };
	};

	// THE CALL IN ITS ENVELOPE — what both of the port's doors read their request into and write their answer from: the
	// answer as a node, its result filled where it lies; none for a notification. `size` — how long the request was.
	std::optional<ibDataNode> Call(const ibRpcRequest& request, const void* connection, const ibString& address,
		std::int64_t read, std::size_t size);

	std::shared_ptr<Client> FindClient(const ibString& id) const;
	std::shared_ptr<Client> FindClient(const ibSession* session) const;
	std::shared_ptr<Client> FindByDigest(const unsigned char* digest) const;
	void                    RemoveClient(const ibString& id);
	// login {Token} and no User — the same client, no frame drawn.
	bool                    ResumeByToken(const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const void* connection);
	// The password login's bearer: drawn, hashed into sys_session, digest kept, plaintext put on `result` once.
	bool                    RememberToken(Client& client, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error);
	// debug {Command} — the client's debugger, answered at once (ibProtocol::ibDebug): Channel and Listen bind its
	// connection here, the rest are its frame's debugger's (ibClientDebugger::Command).
	bool                    Debug(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const void* connection);
	// mcp {Command} — the person's assistant server (ibProtocol::ibMcp): Channel and Listen bind its connection here, a
	// Message is its server's, in the client's session.
	bool                    Mcp(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const void* connection);
	// fetch {…} — a view's read (ibProtocol::ibFetch), beside the client's calls: Channel and Listen bind its connection
	// here; a read, by the client's own connection or that one, what it carried done first, on the client's session.
	bool                    Fetch(Client& client, const ibDataNode& params, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error, const void* connection);
	// A channel's key drawn for who holds the client, onto `result`, and the key presented on the connection it binds.
	bool                    DrawChannelKey(Channel& channel, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error);
	bool                    BindChannel(Channel& channel, const ibString& given, const void* connection,
		ibProtocol::ibRefusal& refusal, ibString& error);
	// The client's assistant server, made when first asked for. …and stopped: a client's server goes before its session does.
	ibMcpServer*            GetMcpServer(Client& client);
	static void             StopMcpServer(Client& client);
	// The assistant a grant works through, made at its first call: the account read as the base has it now, a session of
	// its own with it installed and brought up, its MCP server. None — the account is gone, or no session was let in.
	std::shared_ptr<Assistant> GetAssistant(const ibGuid& grant, const ibGuid& user, const ibString& address);
	// …and ended: its MCP server stopped in its session, then the session; its grant withdrawn when `withdrawn`.
	void                    RemoveAssistant(const ibString& id, bool withdrawn);
	// `changed {Client}` to the client's connection, once its session is free (NotifyChanged) — on the session's worker.
	void                    SendChanged(Client& client);
	// News to a client's second connection — the id and the notifier taken under the lock, sent outside it.
	void                    NotifyChannel(const ibClientInstance* instance, Channel Client::* channel, const char* method,
		const ibDataNode& params);

	// The work on the client's session worker, waited for until it settles; then the frame drawn into `result` —
	// numbered, and the patch from the frame of number `since` when that is the last one the client was answered; an
	// event's `call` — a field's text it committed is in the patch where the server shows another (KeepCommitted).
	bool Run(Client& client, std::function<void(ibClientFrame*)> work, std::int32_t since, ibDataNode& result,
		ibProtocol::ibRefusal& refusal, ibString& error, const ibDataNode& call = ibDataNode());
	void Settle(Client& client);
	// The frame: what it is (`state`, what a patch is made of) and what happened since the last answer (`events`:
	// the messages, a clear) — drawn apart.
	static void DrawFrame(ibClientFrame* frame, ibDataNode& state, ibDataNode& events);
	// ⭐ WHAT IS KEPT OF A CLIENT AND WAS NOT ANSWERED ANEW FOR A WHILE IS PACKED (ibKeptNode) — the last frame, the view of a tab
	// nobody works in, the last answer: the round's (RoundBody), and skipped while a call of the client is being answered.
	// Its next call unpacks what it needs, a tenth of a millisecond.
	void PackFrames(Client& client);

	void RoundBody();

	// protocol `addresses` — the list onto `result`, and the connection subscribed to it.
	bool Addresses(const void* connection, ibDataNode& result, ibProtocol::ibRefusal& refusal, ibString& error);
	// protocol `serve` — the request handed to its entry's kind, the answer onto `result`.
	bool Serve(const ibDataNode& params, const ibString& address, ibDataNode& result, ibProtocol::ibRefusal& refusal,
		ibString& error);

	ibApplicationInstance* m_applicationInstance;
	unsigned               m_route;

	mutable std::mutex                            m_mutex;
	std::map<ibString, std::shared_ptr<Client>>    m_clients;
	// The assistants signed in at the base's own address, by their grant's id; under m_mutex. Made one at a time
	// (m_assistantMaking): a grant's first calls come together, and its session is one.
	std::map<ibString, std::shared_ptr<Assistant>> m_assistants;
	std::mutex                                      m_assistantMaking;
	// How each connection is told something (SetNotifier), under m_mutex.
	std::map<const void*, std::function<void(const ibMemoryBuffer& packet)>> m_notifiers;
	// The connections that asked for the web addresses (`addresses`), under m_mutex; Disconnect forgets one. The
	// registry is listened to from the first of them until the host goes.
	std::set<const void*>   m_addressConnections;
	std::uint64_t           m_addressListening = 0;

	std::mutex              m_roundMutex;
	std::condition_variable m_roundSignal;
	bool                    m_stop = false;
	// The clients whose frame changed by itself, for the round to put the telling behind their sessions' work; under m_roundMutex.
	std::vector<std::shared_ptr<Client>> m_changedClients;
	std::thread             m_round;
};

#endif
