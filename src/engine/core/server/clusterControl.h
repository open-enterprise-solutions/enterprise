#ifndef __CORE_SERVER_CLUSTER_CONTROL_H__
#define __CORE_SERVER_CLUSTER_CONTROL_H__

// THE CLUSTER'S CONTROL — what the application cluster (appcluster) and whoever steers it say to each other: its tray
// (appcluster-tray) and its console (appcluster-console, the bases added and taken away). One WebSocket at /cluster on
// the cluster's port, JSON (ibJsonProvider), written and read here alone (clusterConnection.h carries it for both).
//
// WHO IS LET IN — two ways:
//   · from this machine, with the token the cluster writes into the server folder at every start (cluster.token — whoever
//     may read the folder may steer its servers): /cluster?token=…;
//   · from anywhere the port is reached, as an ADMINISTRATOR of the cluster (administrators.conf in the folder): the socket
//     opens and its first message is a login. A cluster with no administrator lets nobody in this way.
//
// The cluster sends its list — the port, the bases, their servers — when it is asked for it (`list`) or somebody has logged
// in, and again whenever it changes; whoever steers sends verbs. The first word is theirs, the token's holder's too: a socket
// that opens and says nothing is let go by the port (httpServer.cpp). A verb with an Id is answered by it, once: done, or why not.
//
//   → { "Id": 1, "Verb": "login", "User": "Ivan", "Password": "…" }
//   ← { "Answer": 1 }                                                  or { "Answer": 1, "Error": "…" }
//   ← { "Port": 7373, "Kinds": [ { "Kind": "postgresql", "Name": "PostgreSQL" }, … ], "Bases": [ { "Base": "trade", "Kind": "postgresql", … }, … ],
//       "Servers": [ { "Base": "trade", "Route": 1, "State": "serving", "Pid": 4120, "Falls": 0, "Cause": "…" }, … ] }
//   → { "Id": 2, "Verb": "restart", "Base": "trade", "Route": 2 }
//
// A base runs as many servers as server.conf's Processes says, numbered from 1 — the route (ibSessionToken::WithRoute). A
// verb for a server names both; the Route left out, it is for every server of the base. No secret is ever sent back:
// a base's password goes to the cluster and stays there, sealed.
//
// The tray starts the cluster too, when the socket finds none: the service of that name, if one is installed — the
// program beside it otherwise. Stopped, it is the same either way: the verb.

#include <cstdint>
#include <optional>
#include <vector>

#include "core/core.h"
#include "core/fstring.h"
#include "core/server/serverConfig.h"   // ibConfiguredInstance — a base as server.conf names it

class ibDataNode;

// ONE SERVER'S STATE — as the cluster holds it (ibClusterWorker) and the tray and the console show it.
enum class ibClusterState {
	Starting,     // started, its port not said yet
	Serving,      // its port said: the clients of its base are carried to it
	Stopping,     // told to stop
	Restarting,   // told to stop, to be started again once it has gone
	Fallen,       // gone untold — to be started again
	Stopped
};

// ONE SERVER, as the list says it.
struct ibClusterServer {
	ibString       m_base;
	unsigned       m_route = 1;   // which of the base's servers
	ibClusterState m_state = ibClusterState::Stopped;
	long           m_pid = 0;
	unsigned       m_falls = 0;
	ibString       m_cause;       // why it fell: the last error it said before it did — empty again once it is started
	unsigned       m_sockets = 0; // the clients' sockets carried to it
	std::int64_t   m_memory = 0;  // what its process holds, in bytes; 0 — not known
};

// ONE SESSION OF A BASE, as one of its servers says it — whichever of them it lives in.
struct ibClusterSession {
	ibString m_id;
	ibString m_user;
	ibString m_computer;
	ibString m_program;
	ibString m_started;
	ibString m_activity;
};

// A KIND OF A BASE its servers open — one for each driver registered in them (backend/databaseLayer/databaseDriver.h): said
// by a server asked for them (appserver --kinds), so nobody else keeps a list.
struct ibClusterKind {
	ibString m_kind;           // server.conf's Kind
	ibString m_name;           // the DBMS as a person knows it
	bool     m_file = false;   // a file base: no server of a DBMS is named for it
};

// THE CLUSTER, as it says itself.
struct ibClusterInfo {
	ibString                          m_host;             // the address it listens on, as server.conf says it
	std::uint16_t                     m_port = 0;
	ibString                          m_folder;           // its server folder, on its own machine
	std::vector<ibClusterKind>        m_kinds;            // the kinds of a base it opens
	std::vector<ibConfiguredInstance> m_bases;            // its bases, their secrets left out
	std::vector<ibClusterServer>      m_servers;
	std::vector<ibString>             m_administrators;   // their names
};

// A BASE TO BE ADDED, CHANGED OR CHECKED, as whoever steers says it.
struct ibClusterBaseRequest {
	ibConfiguredInstance    m_base;             // its secret empty: it is the one below
	std::optional<ibString> m_password;         // the DBMS user's, as typed; none — the one the cluster keeps stays
	bool                    m_create = false;   // the database, and the base in it, made when there is none
};

namespace ibClusterControl {

	inline constexpr const char* Path      = "/cluster";
	inline constexpr const char* TokenFile = "cluster.token";
	inline constexpr const char* Token     = "token";   // the parameter of the path's query

	// The cluster as a service of the system (Windows' service manager): its name, and what the list of services shows.
	inline constexpr const wchar_t* ServiceName  = L"appcluster";
	inline constexpr const wchar_t* ServiceTitle = L"OES Application Cluster";

	// The verbs — for the cluster…
	inline constexpr const char* Verb                 = "Verb";
	inline constexpr const char* Login                = "login";                  // User, Password: an administrator let in
	inline constexpr const char* List                 = "list";                   // the list, sent again as it is now
	inline constexpr const char* StopCluster          = "stop-cluster";
	inline constexpr const char* RestartCluster       = "restart-cluster";        // stopped, and started by what its folder says now
	inline constexpr const char* ChangeListener       = "change-listener";        // Host, Port: where the clients come in
	inline constexpr const char* ChangeAdministrator  = "change-administrator";   // User, Password: added, or another password
	inline constexpr const char* DeleteAdministrator  = "delete-administrator";   // User
	// …for a server of a base (Base, Route), or for every one of it, the Route left out…
	inline constexpr const char* Start                = "start";
	inline constexpr const char* Stop                 = "stop";
	inline constexpr const char* Restart              = "restart";
	// …and for a base: added, changed or checked as WriteBase says it, the rest by its Base.
	inline constexpr const char* AddBase              = "add-base";
	inline constexpr const char* ChangeBase           = "change-base";
	inline constexpr const char* CheckBase            = "check-base";             // opened once and let go: nothing is kept
	inline constexpr const char* DeleteBase           = "delete-base";            // out of the cluster: its data stay
	inline constexpr const char* Sessions             = "sessions";               // answered with them
	inline constexpr const char* EndSession           = "end-session";            // Session

	// What a verb takes.
	inline constexpr const char* Id       = "Id";
	inline constexpr const char* User     = "User";
	inline constexpr const char* Password = "Password";
	inline constexpr const char* Host     = "Host";
	inline constexpr const char* Port     = "Port";
	inline constexpr const char* Base     = "Base";
	inline constexpr const char* Route    = "Route";
	inline constexpr const char* Session  = "Session";

	// An answer: the Id of the verb it is to, and why it was not done; no Error — done.
	inline constexpr const char* Answer   = "Answer";
	inline constexpr const char* Error    = "Error";

	// A state as its word — and back: a word not one of them is Stopped.
	CORE_API const char*    Word(ibClusterState state);
	CORE_API ibClusterState StateOf(const ibString& word);
	// …and in a person's words, what a server does now with it.
	CORE_API ibString       GetStateText(const ibClusterServer& server);

	// A message as it goes, one line — and read. False: not a message.
	CORE_API ibString WriteText(const ibDataNode& message);
	CORE_API bool     ReadText(const ibString& text, ibDataNode& message);

	// THE LIST — written by the cluster. False: not the list.
	CORE_API void WriteInfo(ibDataNode& message, const ibClusterInfo& info);
	CORE_API bool ReadInfo(const ibDataNode& message, ibClusterInfo& info);

	// THE KINDS alone — a server's word to the cluster that asked for them, and a part of the list.
	CORE_API void WriteKinds(ibDataNode& message, const std::vector<ibClusterKind>& kinds);
	CORE_API bool ReadKinds(const ibDataNode& message, std::vector<ibClusterKind>& kinds);

	// A SERVER A VERB IS FOR — its base and its route.
	CORE_API void WriteServer(ibDataNode& message, const ibClusterServer& server);
	CORE_API void ReadServer(const ibDataNode& message, ibClusterServer& server);

	// A BASE as it is asked to be.
	CORE_API void WriteBase(ibDataNode& message, const ibClusterBaseRequest& request);
	CORE_API void ReadBase(const ibDataNode& message, ibClusterBaseRequest& request);

	// A BASE'S SESSIONS — said by its server to the cluster (ibWorkerPipe) and by the cluster in its answer.
	CORE_API void WriteSessions(ibDataNode& message, const std::vector<ibClusterSession>& sessions);
	CORE_API void ReadSessions(const ibDataNode& message, std::vector<ibClusterSession>& sessions);
}

#endif
