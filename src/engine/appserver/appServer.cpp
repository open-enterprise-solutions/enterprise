#include "appServer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include "backend/appHost.h"
#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/session/sessionSnapshot.h"

#include "core/diagnostics/crashGuard.h"   // the stop, one fact: who asks, the serving loop that reads it
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"    // the base's sessions, as the cluster is told them

#include "frmserver/client/clientHost.h"

namespace {

// THE BASE THE CLUSTER ASKS ABOUT, while it is served — file-wide: the thread that hears the cluster outlives the server
// that started it.
std::mutex             s_servedMutex;
ibApplicationInstance* s_served = nullptr;

void SetServed(ibApplicationInstance* applicationInstance)
{
	std::lock_guard<std::mutex> lock(s_servedMutex);
	s_served = applicationInstance;
}

// Who works in the base — in every server of it, as the registry last read them — in one line to the cluster. The servers'
// own sessions are not among them: a server is ended as a server is.
void SaySessions(const ibSessionRegistry& registry)
{
	const ibSessionSnapshot snapshot = registry.GetClusterSnapshot();
	std::vector<ibClusterSession> sessions;
	sessions.reserve(snapshot.GetSessionCount());
	for (unsigned int idx = 0; idx < snapshot.GetSessionCount(); ++idx) {
		if (snapshot.IsServer(idx))
			continue;
		ibClusterSession& session = sessions.emplace_back();
		session.m_id       = snapshot.GetSession(idx);
		session.m_user     = snapshot.GetUserName(idx);
		session.m_computer = snapshot.GetComputerName(idx);
		session.m_program  = snapshot.GetProgram(idx);
		session.m_started  = snapshot.GetStartedDate(idx);
		session.m_activity = snapshot.GetActivity(idx);
	}
	ibDataNode message;
	ibClusterControl::WriteSessions(message, sessions);
	std::printf("%s %s\n", ibWorkerPipe::Sessions, ibClusterControl::WriteText(message).ToUtf8().c_str());
	std::fflush(stdout);
}

// What the cluster asked of the base served (ibWorkerPipe): its sessions, or one of them ended. The registry ends it as it
// does for the studio's list of users: its own process takes the word at its next sweep.
void Answer(const std::string& line)
{
	const std::string end = std::string(ibWorkerPipe::EndSession) + " ";
	std::lock_guard<std::mutex> lock(s_servedMutex);
	ibSessionRegistry* const registry = s_served != nullptr ? ibApplicationInstance::GetSessionRegistry(s_served) : nullptr;
	if (registry == nullptr)
		return;
	const ibApplicationInstanceScope working(s_served);   // this thread hears the cluster and works for no base of its own
	if (line == ibWorkerPipe::Sessions)
		SaySessions(*registry);
	else if (line.compare(0, end.size(), end) == 0) {
		const ibString session = ibString::FromUTF8(line.data() + end.size(), line.size() - end.size());
		if (!registry->Kick(session))
			ibAppServerSay(ibJournalMark::Warning, ibT("the session %s was not told to end: its row was not written"), session);
	}
}

// THE CLUSTER'S WORD — a server the cluster started (--worker) is told to stop on its stdin, and stops when its stdin
// closes too: the cluster gone, nobody would ever stop it. The thread is left to the process: it waits in a read.
void ListenToCluster()
{
	std::thread([] {
		std::string line;
		while (std::getline(std::cin, line)) {
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line == ibWorkerPipe::Stop)
				break;
			try {
				Answer(line);
			}
			catch (const std::exception& err) {
				ibAppServerSay(ibJournalMark::Warning, ibT("the cluster is not answered: %s"), ibString::FromUTF8(err.what()));
			}
		}
		ibCrashGuard::MarkStopRequested();
	}).detach();
}

} // namespace

ibAppServer::ibAppServer(ibServerConfig& config, const ibString& locale, const ibString& workerBase, unsigned route) :
	m_config(config), m_locale(locale), m_workerBase(workerBase), m_route(route)
{
}

// Out of line: the client host is only declared in the header.
ibAppServer::~ibAppServer() = default;

bool ibAppServer::ReadInstance(ibConfiguredInstance& instance)
{
	// A SERVER OF ONE BASE, for the cluster: the clients come in by the cluster's port, and the cluster hands each to the
	// server of its base. Nothing else starts one.
	if (m_workerBase.IsEmpty()) {
		ibAppServerSay(ibJournalMark::Error, ibT("a server serves one base for the application cluster - run appcluster, "
			"which starts one for each base of %s"), m_config.GetConfPath());
		return false;
	}

	if (!m_config.HasConf()) {
		ibAppServerSay(ibJournalMark::Error, ibT("no config at %s - nothing to serve"), m_config.GetConfPath());
		return false;
	}

	ibString keyError;
	if (!m_config.LoadKey(keyError)) {
		ibAppServerSay(ibJournalMark::Error, ibT("%s - nothing is served"), keyError);
		return false;
	}

	// Its base as the cluster left the config: the Id and the assistant's port written before it was started.
	std::vector<ibConfiguredInstance> instances = m_config.ReadInstances();
	m_config.AssignIds(instances);
	const auto base = std::find_if(instances.begin(), instances.end(),
		[this](const ibConfiguredInstance& instance) { return instance.m_name == m_workerBase; });
	if (base == instances.end()) {
		ibAppServerSay(ibJournalMark::Error, ibT("the config %s has no base '%s' - nothing to serve"),
			m_config.GetConfPath(), m_workerBase);
		return false;
	}
	instance = *base;
	return true;
}

int ibAppServer::Check(bool create)
{
	ibConfiguredInstance instance;
	const bool opens = ReadInstance(instance) && Open(instance, create);
	Stop();
	return opens ? 0 : 1;
}

int ibAppServer::Run()
{
	ibConfiguredInstance instance;
	if (!ReadInstance(instance))
		return 1;

	// Told to stop from here on — while the base is still being opened too: what is open is then closed in order
	// instead of the process being cut off with its base in hand.
	ibCrashGuard::InstallStopSignals();
	ListenToCluster();

	// A base that did not open has said why already: its own line is the cause the cluster shows.
	if (ibCrashGuard::IsStopRequested() || !Open(instance, false)) {
		ibApplicationInstance::DestroyAppDataEnv();
		return 1;
	}

	// THE BASE'S CLIENTS — the protocol served for it (frmserver), each person's assistant among it.
	ibApplicationInstance* const applicationInstance = m_sessions.back()->GetApplicationInstance();
	m_clientHosts[instance.m_name] = std::make_unique<ibClientHost>(applicationInstance, m_route);

	// THE PORT THE CLUSTER HANDS THE CLIENTS TO — on this machine alone, the first free one of the servers' own
	// (ibPort::Workers), said to the cluster once it serves.
	std::map<ibString, ibClientHost*> hosts;
	for (const auto& entry : m_clientHosts)
		hosts[entry.first] = entry.second.get();
	unsigned short port = 0;
	ibString refusal;
	if (!m_clientListener.Start(ibPort::Workers, port, std::move(hosts), refusal)) {
		ibAppServerSay(ibJournalMark::Error, ibT("the clients' port did not open: %s - nothing is served"), refusal);
		Stop();
		return 1;
	}
	SetServed(applicationInstance);   // before it is said: the cluster may ask of the base at once
	std::printf("%s %u\n", ibWorkerPipe::Serving, static_cast<unsigned>(port));
	std::fflush(stdout);

	ibAppServerSay(ibJournalMark::Info, ibT("serving '%s' (route %u) for the cluster on 127.0.0.1:%u"), m_workerBase,
		m_route, static_cast<unsigned>(port));

	while (!ibCrashGuard::IsStopRequested())
		std::this_thread::sleep_for(std::chrono::milliseconds(250));

	ibAppServerSay(ibJournalMark::Info, ibT("stopping"));
	Stop();
	ibAppServerSay(ibJournalMark::Info, ibT("stopped"));
	return 0;
}

bool ibAppServer::Open(const ibConfiguredInstance& instance, bool create)
{
	// THE THREAD COMES BACK AS IT WAS. Opening leaves it working for the base — right for a window's thread; wrong
	// for this one, which opens every base and works for none: the next base would be asked through this one.
	const ibApplicationInstanceScope opening(nullptr);

	ibString error;
	ibApplicationInstance* applicationInstance = nullptr;
	try {
		// By its name in the server folder — where it lives the base's group says, and the opening reads it.
		ibServerInstanceRequest request;
		request.m_folder = m_config.GetFolder();
		request.m_name   = instance.m_name;
		request.m_locale = m_locale;
		request.m_create = create;
		applicationInstance = ibApplicationInstance::CreateAppDataEnv(request);
	}
	catch (const ibCoreException& err) {
		error = err.GetErrorDescription();
	}
	if (applicationInstance == nullptr) {
		ibAppServerSay(ibJournalMark::Error, ibT("base '%s' did not open: %s"), instance.m_name,
			error.IsEmpty() ? ibString(ibT("no reason given")) : error);
		return false;
	}

	// THE SERVER'S OWN SESSION IN THE BASE — made by the base in hand, of kind Service: while it lives the base admits
	// other application servers and no client process (ibServiceExclusivePolicy). NOBODY IS LET INTO IT (Max, 2026-12-27:
	// "it runs anonymously, and may hold several bases"): it holds the base and does nothing in it, so it is no account's
	// — it was an account's of the base, named beside it in server.conf, and read as a person sitting there.
	ibSessionHolder session;
	try {
		session = applicationInstance->CreateSession(ibSessionKind::Service);
	}
	catch (const ibCoreException& err) {
		error = err.GetErrorDescription();
	}
	if (!session) {
		ibAppServerSay(ibJournalMark::Error, ibT("base '%s' did not take the server - it is closed again: %s"),
			instance.m_name, error.IsEmpty() ? ibString(ibT("no reason given")) : error);
		ibApplicationInstance::DestroyAppDataEnv(applicationInstance);
		return false;
	}

	m_sessions.push_back(std::move(session));
	ibAppServerSay(ibJournalMark::Info, ibT("base '%s' is open: %s"), instance.m_name,
		applicationInstance->GetDatabaseDescription());
	return true;
}

void ibAppServer::Stop()
{
	SetServed(nullptr);
	// The port first — no client comes in any more, and those connected are let go; then each base's host: its clients,
	// while the base is still open: every client's session is torn down on its own worker.
	m_clientListener.Stop();
	m_clientHosts.clear();

	while (!m_sessions.empty()) {
		ibSessionHolder session = std::move(m_sessions.back());
		m_sessions.pop_back();
		ibApplicationInstanceScope working(session->GetApplicationInstance());
		session.Reset();
	}

	// Every base, newest first, and the process with them.
	ibApplicationInstance::DestroyAppDataEnv();
}
