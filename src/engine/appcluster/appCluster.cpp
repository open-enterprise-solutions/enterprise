#include "appCluster.h"

#include <algorithm>
#include <string>

#include <wx/cmdline.h>

#include "core/diagnostics/crashGuard.h"   // ibCrashGuard::Install — the process's journal and dumps
#include "core/core_exception.h"                // ibCoreException — the listener refused, with the reason
#include "core/crypto/passwordHash.h"
#include "core/fileConfig.h"               // backend.conf's Locale
#include "core/fileSystem.h"               // ibBackendConfPath — the certificate the port speaks TLS over
#include "core/localization/locale.h"      // ibSetProcessLocale
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"
#include "core/server/listener.h"
#include "core/server/systemService.h"
#include "core/system.h"                   // ibReadPassword

#include "clusterControlSocket.h"
#include "clusterRoute.h"
#include "clusterWorker.h"

wxIMPLEMENT_APP_CONSOLE(ibAppCluster);

namespace {

// How often the servers' pipes are read: what they say comes in lines, and a port said is a client let through.
constexpr int kTimerMs = 200;
// …and how often their load is taken for the list.
constexpr std::chrono::seconds kLoadEvery(5);

} // namespace

ibAppCluster::ibAppCluster() = default;

// Out of line: the servers are only declared in the header.
ibAppCluster::~ibAppCluster() = default;

#if wxUSE_CMDLINE_PARSER

void ibAppCluster::OnInitCmdLine(wxCmdLineParser& parser)
{
	parser.AddOption(wxT("d"),  wxT("dir"),       "Server folder: server.conf, server.key and a folder per base (default: server beside the executable)",
		wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("lc"), wxT("locale"),    "The platform's locale every server is started with",
		wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddOption(wxT("sa"), wxT("set-administrator"), "Add an administrator of the cluster, or give one another password, typed at the keyboard: who steers it from another machine (appcluster-console)",
		wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
	parser.AddSwitch(wxT("s"),  wxT("service"),   "Run under the system's service manager (Windows: installed by --install; elsewhere: a systemd unit's ExecStart)");
	parser.AddSwitch(wxT("i"),  wxT("install"),   "Install the cluster of the server folder as a service, started with the system (an administrator's)");
	parser.AddSwitch(wxT("u"),  wxT("uninstall"), "Remove the cluster's service, stopped first (an administrator's)");

	wxAppConsole::OnInitCmdLine(parser);
}

bool ibAppCluster::OnCmdLineParsed(wxCmdLineParser& parser)
{
	// wxCmdLineParser's own: it writes what it found into wx strings.
	wxString folder = ibServerConfig::DefaultFolder(), locale, administrator;
	parser.Found(wxT("dir"), &folder);
	parser.Found(wxT("locale"), &locale);
	m_folder = folder;
	m_locale = locale;
	m_mode = parser.Found(wxT("set-administrator"), &administrator) ? ibMode::SetAdministrator
		: parser.Found(wxT("install")) ? ibMode::Install
		: parser.Found(wxT("uninstall")) ? ibMode::Uninstall
		: parser.Found(wxT("service")) ? ibMode::Service
		: ibMode::Console;
	m_administrator = administrator;

	return wxAppConsole::OnCmdLineParsed(parser);
}

#endif

bool ibAppCluster::OnInit()
{
	// THE JOURNAL AND THE DUMPS — the first act, as every application of the platform does.
	ibCrashGuard::Install(ibT("appcluster"));

	if (!wxAppConsole::OnInit())
		return false;

	// What the cluster says, and every warning and error, is what its console shows — a service has none.
	if (m_mode != ibMode::Service)
		ibTechJournal::EchoToStderr();

	// What it answers whoever steers it speaks the language its servers do (--locale), else the platform's own here.
	ibSetProcessLocale(m_locale.IsEmpty() ? ibFileConfig(ibBackendConfPath()).Read(ibT("Locale")) : m_locale);

	ibString error;
	if (m_mode == ibMode::SetAdministrator) {
		std::fprintf(stderr, "Password for %s: ", m_administrator.ToUtf8().c_str());
		const ibString password = ibReadPassword();
		const ibServerConfig config(m_folder);
		bool done = false;
		if (password.IsEmpty())
			error = ibT("an administrator comes in from another machine: an empty password is none");
		else if (config.HasConf() || config.CreateConf(error))
			done = config.WriteAdministrator({ m_administrator, ibPasswordHash::Hash(password) }, error);
		if (done)
			ibAppClusterSay(ibJournalMark::Info, ibT("administrator '%s' written, for %s"), m_administrator, config.GetFolder());
		else
			ibAppClusterSay(ibJournalMark::Error, ibT("%s"), error);
		SetErrorExitCode(done ? 0 : 1);
		return false;
	}
	if (m_mode == ibMode::Install || m_mode == ibMode::Uninstall) {
		const bool done = m_mode == ibMode::Install
			? ibSystemService::Install(ibClusterControl::ServiceName, ibClusterControl::ServiceTitle,
				ibT("Runs the application servers, a process for each base"), m_folder, error)
			: ibSystemService::Uninstall(ibClusterControl::ServiceName, error);
		if (!done)
			ibAppClusterSay(ibJournalMark::Error, ibT("%s"), error);
		else if (m_mode == ibMode::Install)
			ibAppClusterSay(ibJournalMark::Info, ibT("installed as the service '%s', for %s"),
				ibClusterControl::ServiceName, m_folder);
		else
			ibAppClusterSay(ibJournalMark::Info, ibT("the service '%s' removed"), ibClusterControl::ServiceName);
		SetErrorExitCode(done ? 0 : 1);
		return false;
	}

	// Told to stop from here on — by the console, the system, or the service manager: each only asks, and the timer takes it
	// on the main thread, where the cluster stops (Stop).
	ibCrashGuard::InstallStopSignals();
	if (m_mode == ibMode::Service
		&& !ibSystemService::Connect(ibClusterControl::ServiceName, ibCrashGuard::MarkStopRequested, error))
		return Refuse(error);

	if (!Open(error))
		return Refuse(error);

	m_timer.Bind(wxEVT_TIMER, &ibAppCluster::OnTimer, this);
	m_timer.Start(kTimerMs);
	return true;
}

bool ibAppCluster::Open(ibString& error)
{
	m_config = std::make_unique<ibServerConfig>(m_folder);
	// A first start: a config with no base, for the console to add them.
	if (!m_config->HasConf() && !m_config->CreateConf(error))
		return false;

	// The installation's key made here at the first start, once — each server would otherwise make one of its own.
	if (!m_config->LoadKey(error))
		return false;

	// The Ids written before a server reads them: each base's folder is named by its Id. Here, once: the servers start
	// side by side and only read.
	std::vector<ibConfiguredInstance> instances = m_config->ReadInstances();
	m_config->AssignIds(instances);
	// Each base's servers, as many as its Processes, and its path on the port (Listen).
	for (const ibConfiguredInstance& instance : instances) {
		for (unsigned route = 1; route <= instance.m_processes; ++route)
			m_workers.push_back(std::make_unique<ibClusterWorker>(*this, ibClusterServer{ instance.m_name, route }));
	}

	// THE PORT THE CLIENTS COME IN BY — the config's: the one written, or the coordinator's own (ibPort::Clients), written
	// back at the first start. A port that is taken is refused, never moved off: the clients look for the cluster there.
	unsigned short port = 0;
	if (!m_config->ReadPort(port, error))
		return false;
	const bool written = port != 0;
	if (!written)
		port = ibPort::Clients.m_first;
	m_host = m_config->ReadHost();
	m_http = Listen(m_host, port, error);
	if (!m_http)
		return false;
	m_port = port;

	// THE TOKEN OF THIS START, for who steers it from this machine — once the port is this cluster's: a second one started
	// on the folder has been refused by now, and the first one's token stands.
	ibString token;
	if (!m_config->WriteClusterToken(token, error))
		return false;
	{
		std::lock_guard<std::mutex> lock(m_workersMutex);
		m_token = token;
	}
	if (!written)
		m_config->WritePort(m_port);

	// Each base's first server; its others once it serves (OnWorkerChanged) — what a base's first opening makes, it makes
	// alone.
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers) {
		if (worker->GetServer().m_route == 1)
			worker->Start();
		else
			m_held.push_back(worker.get());
	}

	AskKinds();

	ibAppClusterSay(ibJournalMark::Info, ibT("serving %s on port %u (%s): %u base(s), %u server(s)"),
		m_config->GetFolder(), static_cast<unsigned>(m_port),
		m_http->GetHttpsPort() != 0 ? ibT("oess://, TLS") : ibT("oes://, this machine only"),
		static_cast<unsigned>(instances.size()), static_cast<unsigned>(m_workers.size()));
	if (instances.empty())
		ibAppClusterSay(ibJournalMark::Info, ibT("%s names no base yet - appcluster-console adds one"), m_config->GetConfPath());
	return true;
}

std::unique_ptr<ibHttpServer> ibAppCluster::Listen(const ibString& host, unsigned short port, ibString& error)
{
	ibHttpServerOptions options;
	try {
		options = ibListenerOptions(host, port, ibTlsFiles::FromConf(ibBackendConfPath()));
	}
	catch (const ibCoreException& err) {
		error = err.GetErrorDescription();
		return nullptr;
	}

	std::unique_ptr<ibHttpServer> http = std::make_unique<ibHttpServer>();
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers) {
		if (worker->GetServer().m_route == 1)
			AddPath(*http, worker->GetServer().m_base);
	}

	// WHO STEERS THE CLUSTER (core/server/clusterControl.h) — let in at once with the token of this start, from this machine
	// alone; without one, by the login it sends first. One that says nothing is let go by the port itself, as any socket is.
	// What it sends is taken on the main thread, where the servers are.
	http->WebSocket(ibClusterControl::Path, [this](const std::shared_ptr<ibWebSocket>& socket)
		-> std::shared_ptr<ibWebSocketHandler> {
		const ibHttpRequest& request = socket->GetRequest();
		const std::string token = request.GetParameter(ibClusterControl::Token);
		const bool admitted = !token.empty();
		bool known = false;
		{
			std::lock_guard<std::mutex> lock(m_workersMutex);
			known = !m_token.IsEmpty() && ibString::FromUTF8(token.data(), token.size()) == m_token;
		}
		if (admitted && (!ibIsLoopback(request.m_address) || !known)) {
			ibAppClusterSay(ibJournalMark::Warning, ibT("a control socket from %s refused: not this machine, or not its token"),
				request.m_address);
			return nullptr;
		}
		const ibSteering steering = std::make_shared<ibClusterControlSocket>(socket, admitted,
			[this](const ibSteering& from, const ibString& text) {
				CallAfter([this, from, text] { Receive(from, text); });
			});
		CallAfter([this, steering] { m_steering.push_back(steering); });
		return steering;
	});

	std::string refused;
	if (!http->Start(options, 1, refused)) {
		error = ibString::Format(_("Port %u did not open - another program is probably holding it; another one is written as Port in %s (%s)."),
			static_cast<unsigned>(port), m_config->GetConfPath(), ibString::FromUTF8(refused.data(), refused.size()));
		return nullptr;
	}
	return http;
}

void ibAppCluster::AddPath(ibHttpServer& http, const ibString& base)
{
	// EVERY SOCKET CARRIED ON to a server of the base as they are when it opens (ibClusterRoute), on this machine, as it was
	// asked for (the path and its query), in the clear: TLS ends here, at the port. A server not serving — starting, fallen —
	// is not reached: the client is told so and comes again (the communicator logs in anew). A base deleted has no servers,
	// and its path is no path.
	ibIoThreads& io = http.GetIoThreads();
	http.WebSocket("/" + base.ToUtf8() + "/client", [this, &io, base](const std::shared_ptr<ibWebSocket>& socket)
		-> std::shared_ptr<ibWebSocketHandler> {
		std::vector<ibClusterWorker*> workers = WorkersOf(base);
		if (workers.empty())
			return nullptr;
		return std::make_shared<ibClusterRoute>(io, std::move(workers), socket);
	});
}

void ibAppCluster::Close()
{
	// The port first — no client comes in any more, and those carried are let go, whoever steers among them; the servers
	// then, a server still running stops itself as this process's pipes close.
	for (const std::unique_ptr<ibHttpServer>* http : { &m_http, &m_formerHttp }) {
		if (*http)
			(*http)->Stop();
	}
	m_http.reset();
	m_formerHttp.reset();
	m_nextHost.reset();
	m_steering.clear();
	m_held.clear();
	m_workers.clear();
	m_retired.clear();
	ibAppClusterSay(ibJournalMark::Info, ibT("stopped"));
}

int ibAppCluster::OnExit()
{
	m_timer.Stop();
	Close();

	const int code = wxAppConsole::OnExit();
	ibSystemService::Disconnect(code);
	ibCrashGuard::MarkStopped();
	return code;
}

void ibAppCluster::Stop()
{
	if (m_stopping)
		return;
	m_stopping = true;
	ibAppClusterSay(ibJournalMark::Info, ibT("stopping"));
	// The token goes first: nothing more is taken from whoever steers, the next start writes its own, and one cut off while
	// its servers close leaves none behind to say it is running.
	ibString error;
	if (!m_config->RemoveClusterToken(error))
		ibAppClusterSay(ibJournalMark::Warning, ibT("%s"), error);
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers)
		worker->Stop();
	OnWorkerChanged();
}

void ibAppCluster::Restart()
{
	m_restarting = true;
	Stop();
}

void ibAppCluster::OnWorkerChanged()
{
	SendInfo();

	if (!m_stopping) {
		// The servers held till their base's first serves — taken out of the hold before they are started: a start tells
		// this again.
		std::vector<ibClusterWorker*> ready;
		std::erase_if(m_held, [this, &ready](ibClusterWorker* held) {
			const bool first = std::any_of(m_workers.begin(), m_workers.end(),
				[held](const std::unique_ptr<ibClusterWorker>& worker) {
					const ibClusterServer& server = worker->GetServer();
					return server.m_base == held->GetServer().m_base && server.m_route == 1
						&& server.m_state == ibClusterState::Serving;
				});
			if (first)
				ready.push_back(held);
			return first;
		});
		for (ibClusterWorker* const worker : ready)
			worker->Start();
		return;
	}
	for (const std::vector<std::unique_ptr<ibClusterWorker>>* list : { &m_workers, &m_retired }) {
		for (const std::unique_ptr<ibClusterWorker>& worker : *list) {
			if (worker->GetServer().m_state != ibClusterState::Stopped)
				return;
		}
	}
	if (!m_restarting) {
		ExitMainLoop();
		return;
	}
	// Not here: a server is saying it has stopped, and it goes with the rest.
	CallAfter([this] {
		if (!m_restarting)
			return;   // told to stop for good meanwhile, or started already
		Close();
		m_restarting = m_stopping = false;
		ibString error;
		if (!Open(error)) {
			Refuse(error);
			ExitMainLoop();
		}
	});
}

void ibAppCluster::ApplyProcesses(const ibString& base)
{
	if (m_stopping)
		return;   // written meanwhile: its servers come with the cluster's next start
	const std::vector<ibConfiguredInstance> instances = m_config->ReadInstances();
	const auto instance = std::find_if(instances.begin(), instances.end(),
		[&base](const ibConfiguredInstance& one) { return one.m_name == base; });
	if (instance == instances.end())
		return;   // gone from the config by hand: its servers stay as they are until the cluster starts again
	const unsigned processes = instance->m_processes;
	const auto ofBase = [&base](const std::unique_ptr<ibClusterWorker>& worker) {
		return worker->GetServer().m_base == base;
	};
	const unsigned count = static_cast<unsigned>(std::count_if(m_workers.begin(), m_workers.end(), ofBase));
	if (processes == count)
		return;
	ibAppClusterSay(ibJournalMark::Info, ibT("base '%s': %u server(s), %u before (Processes in %s)"), base, processes,
		count, m_config->GetConfPath());

	if (processes < count)
		RetireWorkers(base, processes);
	else {
		ibClusterWorker* first = nullptr;
		{
			// After the base's last one, the list kept in order; held, as at the start, till the base's first serves.
			std::lock_guard<std::mutex> lock(m_workersMutex);
			auto at = count == 0 ? m_workers.end() : std::find_if(m_workers.rbegin(), m_workers.rend(), ofBase).base();
			for (unsigned route = count + 1; route <= processes; ++route) {
				at = m_workers.insert(at, std::make_unique<ibClusterWorker>(*this, ibClusterServer{ base, route }));
				if (route == 1)
					first = at->get();
				else
					m_held.push_back(at->get());
				++at;
			}
		}
		// A base the cluster did not hold: its path on the port, and its first server.
		if (first != nullptr) {
			AddPath(*m_http, base);
			first->Start();
		}
	}
	OnWorkerChanged();
}

void ibAppCluster::RetireWorkers(const ibString& base, unsigned count)
{
	std::vector<std::unique_ptr<ibClusterWorker>> taken;
	{
		std::lock_guard<std::mutex> lock(m_workersMutex);
		for (auto worker = m_workers.begin(); worker != m_workers.end();) {
			const ibClusterServer& server = (*worker)->GetServer();
			if (server.m_base == base && server.m_route > count) {
				taken.push_back(std::move(*worker));
				worker = m_workers.erase(worker);
			}
			else
				++worker;
		}
	}
	for (std::unique_ptr<ibClusterWorker>& worker : taken) {
		std::erase(m_held, worker.get());
		m_retired.emplace_back(std::move(worker))->Stop();
	}
}

std::vector<ibClusterWorker*> ibAppCluster::WorkersOf(const ibString& base)
{
	std::lock_guard<std::mutex> lock(m_workersMutex);
	std::vector<ibClusterWorker*> workers;
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers) {
		if (worker->GetServer().m_base == base)
			workers.push_back(worker.get());
	}
	return workers;
}

bool ibAppCluster::Refuse(const ibString& reason)
{
	ibAppClusterSay(ibJournalMark::Error, ibT("%s - nothing is served"), reason);
	SetErrorExitCode(1);
	ibSystemService::Disconnect(1);
	return false;
}

void ibAppCluster::OnTimer(wxTimerEvent&)
{
	if (ibCrashGuard::IsStopRequested()) {
		if (m_restarting) {   // for good: its servers are going already
			m_restarting = false;
			OnWorkerChanged();
		}
		Stop();
	}
	// The retired ones too, while they go: a pipe nobody reads fills, and the server writing to it waits.
	for (const std::vector<std::unique_ptr<ibClusterWorker>>* list : { &m_workers, &m_retired }) {
		for (const std::unique_ptr<ibClusterWorker>& worker : *list)
			worker->ReadPipes();
	}

	TakeKinds();
	TakeLogin();
	TakeBaseCheck();
	TakeListener();
	RefuseSessionsRequests();

	// What the servers carry and hold, for the list — while anybody looks.
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	if (m_steering.empty() || now - m_loadTime < kLoadEvery)
		return;
	m_loadTime = now;
	bool changed = false;
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers)
		changed = worker->UpdateLoad() || changed;
	if (changed)
		SendInfo();
}
