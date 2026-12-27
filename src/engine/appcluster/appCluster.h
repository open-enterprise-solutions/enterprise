#ifndef __APP_CLUSTER_H__
#define __APP_CLUSTER_H__

// THE APPLICATION CLUSTER — the server folder served by server processes, as many for each base as its Processes says
// (appserver --worker=<base> --route=<n>): it reads the folder's config, starts the servers, holds the port the clients
// come in by and carries each client's socket on to a server of its base — the one its session lives in, else the least
// busy (ibClusterRoute) — and starts a server again when it falls. It runs no session and no code of a base, so
// there is nothing in it to fall: a server that falls takes only its own clients with it (docs/private/appcluster.md). It
// links the core alone, and of wx the base: it has no window. Started by hand it
// narrates in its console; as a service of the system (--service, core/server/systemService.h) it has none. What it
// holds is shown and steered by its tray (appcluster-tray) and its console (appcluster-console), over the control socket
// (core/server/clusterControl.h).
//
// ITS BASES COME AND GO WHILE IT SERVES, as the console asks: a base is kept only once a server has opened it
// (appserver --check), so what does not open never stands in the config; one deleted goes with its servers, and its data
// stay. The cluster starts with none, too.

#include <chrono>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include <wx/app.h>
#include <wx/timer.h>

#include "core/net/httpServer.h"
#include "core/server/serverConfig.h"

class ibClusterControlSocket;
class ibClusterWorker;
class ibDataNode;
struct ibClusterKind;
struct ibClusterServer;

// What the cluster says goes through Print, as the application server's does (ibAppServerSay): a person watching it must
// always see it.
template <typename... Args>
void ibAppClusterSay(ibJournalMark mark, const ibString& format, const Args&... args)
{
	ibTechJournal::Print(mark, ibT("appcluster"), format, args...);
}

class ibAppCluster : public wxAppConsole {
public:

	ibAppCluster();
	virtual ~ibAppCluster();

	virtual bool OnInit() override;
	virtual int  OnExit() override;

#if wxUSE_CMDLINE_PARSER
	virtual void OnInitCmdLine(wxCmdLineParser& parser) override;
	virtual bool OnCmdLineParsed(wxCmdLineParser& parser) override;
#endif

	// What a server is started with: the folder's config, and the platform's locale given to the cluster, passed on
	// (appserver --locale).
	const ibServerConfig& GetConfig() const { return *m_config; }
	const ibString&       GetLocale() const { return m_locale; }

	// Every server told to stop; the cluster goes once the last of them has gone…
	void Stop();
	// …or starts again, in the same process: its config and its port as they are now, its servers started anew.
	void Restart();

	// A server's state changed: whoever steers is told the list again; a base's first server serving, its others held are
	// started — and, the cluster stopping, it goes with the last server.
	void OnWorkerChanged();
	// A server answered with its base's sessions (ibWorkerPipe): `text`, for whoever asked.
	void OnSessions(const ibClusterServer& server, const ibString& text);

private:

	using ibSteering = std::shared_ptr<ibClusterControlSocket>;   // whoever steers, its socket open

	// What this start is for: the cluster, by hand or under the service manager — its service installed or removed — or
	// an administrator of it written, the password typed at the keyboard.
	enum class ibMode { Console, Service, Install, Uninstall, SetAdministrator };

	// A LOGIN WAITING ITS TURN — verified one at a time, on a thread of its own: a password's hash is dear on purpose.
	struct ibLogin {
		std::weak_ptr<ibClusterControlSocket> m_from;
		std::int32_t                          m_id = 0;
		ibString                              m_user;
		ibString                              m_password;
	};
	// A BASE BEING CHECKED — a server opens it once from a folder of its own (`check` in the server folder: a config with
	// this base alone), and what it asked for is done when it has.
	struct ibBaseCheck {
		std::weak_ptr<ibClusterControlSocket> m_from;
		std::int32_t                          m_id = 0;
		ibString                              m_verb;
		ibConfiguredInstance                  m_base;        // as it will be written: its secret sealed
		ibString                              m_newFolder;   // its folder, when the check was to make it
		std::future<ibString>                 m_result;      // why it does not open; empty — it does
	};
	// The sessions of a base asked of its server.
	struct ibSessionsRequest {
		std::weak_ptr<ibClusterControlSocket> m_from;
		std::int32_t                          m_id = 0;
		ibString                              m_base;
		std::chrono::steady_clock::time_point m_until;
	};

	// THE CLUSTER ITSELF — its folder's config read, its port opened, its servers started; false, with why. And closed again,
	// its servers gone: the port, whoever steers, the token.
	bool Open(ibString& error);
	void Close();
	// Said to the journal — and so to the console, or the service's exit code — and the start refused.
	bool Refuse(const ibString& reason);

	// THE PORT EVERYONE COMES IN BY, opened at `host`:`port` — each base's path on it, and the control's. Null, with why.
	// Its transport is the listener's (core/server/listener.h): TLS over the certificate backend.conf names, else plain on
	// this machine's own address only.
	std::unique_ptr<ibHttpServer> Listen(const ibString& host, unsigned short port, ibString& error);
	// A base's path on it: its clients' sockets, each carried to a server of the base as they are when it opens.
	void AddPath(ibHttpServer& http, const ibString& base);
	// The kinds of a base its servers open, asked of one (appserver --kinds): what they are is the drivers' to say.
	void AskKinds();

	// THE LIST (ibClusterInfo) as it is now — for one who steers, and for all of them.
	void WriteInfo(ibDataNode& message) const;
	void SendInfo();

	// A VERB (ibClusterControl) of whoever steers — each answered, now or once it is done (appClusterControl.cpp).
	void Receive(const ibSteering& from, const ibString& text);
	void Login(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void ChangeServers(const ibSteering& from, std::int32_t id, const ibString& verb, const ibDataNode& message);
	void ChangeBase(const ibSteering& from, std::int32_t id, const ibString& verb, const ibDataNode& message);
	void DeleteBase(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void AskSessions(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void EndSession(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void ChangeListener(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void ChangeAdministrator(const ibSteering& from, std::int32_t id, const ibDataNode& message);
	void DeleteAdministrator(const ibSteering& from, std::int32_t id, const ibDataNode& message);

	// What was begun and has ended meanwhile, taken on the timer: the kinds of a base its servers open, a login verified, a
	// base checked, a port changed.
	void TakeKinds();
	void TakeLogin();
	void TakeBaseCheck();
	void TakeListener();
	// …and the sessions no server has answered with in time.
	void RefuseSessionsRequests();

	// THE BASE'S SERVERS COUNTED AGAIN — server.conf's Processes of `base`, read now, as one of them is started or
	// restarted and as the base is added or changed: servers added (the first started, the others once it serves, as at the
	// start), or the last ones stopped and taken out of the list. A base the config does not name keeps what it has.
	void ApplyProcesses(const ibString& base);
	// The servers of `base` past its first `count` stopped and taken out of the list — their sessions go with them.
	void RetireWorkers(const ibString& base, unsigned count);

	// The servers of `base` a client's socket may be carried to — asked by the port's threads as a socket opens.
	std::vector<ibClusterWorker*> WorkersOf(const ibString& base);

	// The servers' pipes read — what they said — and an ask to stop taken, a few times a second.
	void OnTimer(wxTimerEvent& event);

	ibMode                                        m_mode = ibMode::Console;
	ibString                                      m_folder;
	ibString                                      m_locale;
	std::unique_ptr<ibServerConfig>               m_config;
	std::vector<std::unique_ptr<ibClusterWorker>> m_workers;
	std::mutex                                    m_workersMutex;   // the list changed while the port serves (WorkersOf), and
	                                                                // the token said once it does (Listen)
	std::vector<std::unique_ptr<ibClusterWorker>> m_retired;   // taken out of the list: sockets carried to them may
	                                                           // still count on them, so they live till the cluster goes
	std::vector<ibClusterWorker*>                 m_held;    // a base's others, not started till its first serves

	std::unique_ptr<ibHttpServer>                 m_http;
	ibString                                      m_host;         // where it listens
	unsigned short                                m_port = 0;
	std::unique_ptr<ibHttpServer>                 m_formerHttp;   // the port left for another: closed in a moment
	std::optional<ibString>                       m_nextHost;     // another address of the same port, taken in a moment
	std::chrono::steady_clock::time_point         m_listenerTime;  // …that moment: the answer has gone by then

	ibString                                      m_token;        // what a tray opens the control socket with
	std::vector<std::weak_ptr<ibClusterControlSocket>> m_steering;   // told the list on every change
	std::vector<ibClusterKind>                    m_kinds;        // the kinds of a base its servers open, once a server said them
	std::future<ibString>                         m_kindsResult;
	std::deque<ibLogin>                           m_logins;       // the first is being verified while m_loginResult is valid
	std::future<bool>                             m_loginResult;
	std::unique_ptr<ibBaseCheck>                  m_baseCheck;
	std::vector<ibSessionsRequest>                m_sessionsRequests;
	std::chrono::steady_clock::time_point         m_loadTime;     // when the servers' load was taken for the list

	ibString                                      m_administrator;   // ibMode::SetAdministrator: whose password
	wxTimer                                       m_timer;
	bool                                          m_stopping = false;
	bool                                          m_restarting = false;   // stopping, to start again
};

wxDECLARE_APP(ibAppCluster);

#endif
