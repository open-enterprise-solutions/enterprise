#include "appCluster.h"

#include <algorithm>
#include <filesystem>
#include <system_error>
#include <thread>

// WHAT THE CLUSTER IS ASKED by whoever steers it (core/server/clusterControl.h) — on the main thread, where its servers
// are, each verb answered by its Id. What takes long — a password verified, a base opened to be checked — runs on a thread
// of its own, and its end is taken on the timer.

#include "core/core_exception.h"
#include "core/crypto/passwordHash.h"
#include "core/diagnostics/journal.h"
#include "core/fileSystem.h"
#include "core/guid.h"
#include "core/localization/dictionary.h"   // _() — what whoever steers is told
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"
#include "core/server/listener.h"
#include "core/startProcess.h"

#include "clusterControlSocket.h"
#include "clusterWorker.h"

namespace {

// A login refused is answered after this: a password is not guessed at the speed of the machine.
constexpr std::chrono::seconds kLoginPause(1);
// Logins waiting their turn; past them one is told to come again.
constexpr std::size_t kLoginsAtMost = 16;
// How long a server may take to say its base's sessions.
constexpr std::chrono::seconds kSessionsWithin(10);
// The port changes this long after the answer: whoever asked has it by then.
constexpr std::chrono::milliseconds kListenerAfter(500);

// A task started on a thread of its own. The thread is let go: a cluster told to stop does not wait for a DBMS that does not
// answer.
template <class Result, class Task>
std::future<Result> StartTask(Task task)
{
	std::packaged_task<Result()> started(std::move(task));
	std::future<Result> ended = started.get_future();
	std::thread(std::move(started)).detach();
	return ended;
}

template <class Result>
bool HasEnded(const std::future<Result>& task)
{
	return task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

// THE BASE OPENED ONCE by a server of its own (appserver --check): why it does not open, empty — it does.
ibString CheckBase(const ibString& command)
{
	ibString output, said;
	if (ibRunProcess(command, output, said) == 0)
		return ibString();

	// Its journal's lines, read back by the journal: the last error is the reason, as a fallen server's is.
	ibString reason;
	for (std::size_t from = 0; from < said.length();) {
		std::size_t end = said.find(ibT('\n'), from);
		if (end == ibString::npos)
			end = said.length();
		ibJournalMark mark = ibJournalMark::Info;
		ibString source, message;
		if (ibTechJournal::Read(said.Mid(from, end - from), mark, source, message) && mark == ibJournalMark::Error)
			reason = message;
		from = end + 1;
	}
	return reason.IsEmpty() ? ibString(_("The server that checked the base ended and did not say why; its journal may.")) : reason;
}

const ibConfiguredInstance* FindBase(const std::vector<ibConfiguredInstance>& instances, const ibString& name)
{
	// A name is an address: two that differ by their letters' case alone would be one to a person.
	const auto found = std::find_if(instances.begin(), instances.end(),
		[&name](const ibConfiguredInstance& instance) { return instance.m_name.IsSameAs(name, false); });
	return found != instances.end() ? &*found : nullptr;
}

// Whether a base lives where it did and is entered as it was: only the number of its servers may differ.
bool IsSamePlace(const ibConfiguredInstance& one, const ibConfiguredInstance& other)
{
	return one.m_kind == other.m_kind && one.m_path == other.m_path && one.m_server == other.m_server
		&& one.m_port == other.m_port && one.m_database == other.m_database && one.m_user == other.m_user
		&& one.m_password == other.m_password;
}

void RemoveFolder(const ibString& folder)
{
	std::error_code refused;   // left behind: it stands in nobody's way
	std::filesystem::remove_all(ibPathOf(folder), refused);
}

} // namespace

void ibAppCluster::WriteInfo(ibDataNode& message) const
{
	ibClusterInfo info;
	info.m_host   = m_host;
	info.m_port   = m_port;
	info.m_folder = m_config->GetFolder();
	info.m_kinds  = m_kinds;
	info.m_bases  = m_config->ReadInstances();   // as written: a path left out is left out
	info.m_servers.reserve(m_workers.size());
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers)
		info.m_servers.push_back(worker->GetServer());
	for (const ibClusterAdministrator& administrator : m_config->ReadAdministrators())
		info.m_administrators.push_back(administrator.m_name);
	ibClusterControl::WriteInfo(message, info);
}

void ibAppCluster::SendInfo()
{
	std::erase_if(m_steering, [](const std::weak_ptr<ibClusterControlSocket>& steering) { return steering.expired(); });
	std::optional<ibDataNode> info;   // written for the first who looks
	for (const std::weak_ptr<ibClusterControlSocket>& one : m_steering) {
		const ibSteering steering = one.lock();
		if (!steering || !steering->IsAdmitted())
			continue;
		if (!info)
			WriteInfo(info.emplace());
		steering->Send(*info);
	}
}

void ibAppCluster::Receive(const ibSteering& from, const ibString& text)
{
	ibDataNode message;
	if (!ibClusterControl::ReadText(text, message)) {
		from->Close("not a message of the control's");
		return;
	}
	const ibString verb = message.GetValue<ibString>(ibClusterControl::Verb);
	const std::int32_t id = message.GetValue<std::int32_t>(ibClusterControl::Id);
	if (m_stopping) {
		from->Answer(id, _("The cluster is stopping."));   // the servers are going, whatever is asked
		return;
	}
	if (verb == ibClusterControl::Login) {
		Login(from, id, message);
		return;
	}
	if (!from->IsAdmitted()) {
		from->Close("a login is waited for");
		return;
	}
	if (verb != ibClusterControl::List && verb != ibClusterControl::Sessions)
		ibAppClusterSay(ibJournalMark::Info, ibT("%s asks: %s %s"), from->GetDescription(), verb,
			message.GetValue<ibString>(ibClusterControl::Base));

	if (verb == ibClusterControl::List) {
		from->Answer(id, ibString());
		if (m_kinds.empty() && !m_kindsResult.valid())
			AskKinds();   // the server asked at the start did not say them
		ibDataNode info;
		WriteInfo(info);
		from->Send(info);
	}
	else if (verb == ibClusterControl::StopCluster) {
		from->Answer(id, ibString());
		Stop();
	}
	else if (verb == ibClusterControl::RestartCluster) {
		from->Answer(id, ibString());
		Restart();
	}
	else if (verb == ibClusterControl::Start || verb == ibClusterControl::Stop || verb == ibClusterControl::Restart)
		ChangeServers(from, id, verb, message);
	else if (verb == ibClusterControl::AddBase || verb == ibClusterControl::ChangeBase || verb == ibClusterControl::CheckBase)
		ChangeBase(from, id, verb, message);
	else if (verb == ibClusterControl::DeleteBase)
		DeleteBase(from, id, message);
	else if (verb == ibClusterControl::Sessions)
		AskSessions(from, id, message);
	else if (verb == ibClusterControl::EndSession)
		EndSession(from, id, message);
	else if (verb == ibClusterControl::ChangeListener)
		ChangeListener(from, id, message);
	else if (verb == ibClusterControl::ChangeAdministrator)
		ChangeAdministrator(from, id, message);
	else if (verb == ibClusterControl::DeleteAdministrator)
		DeleteAdministrator(from, id, message);
	else
		from->Answer(id, ibString::Format(_("The cluster knows no '%s': its console is newer than it is."), verb));
}

//*******************************************************************************************
//*                                   Who is let in                                         *
//*******************************************************************************************

void ibAppCluster::Login(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	if (from->IsAdmitted()) {
		from->Answer(id, ibString());
		return;
	}
	if (m_logins.size() >= kLoginsAtMost) {
		from->Answer(id, _("The cluster is letting others in - come again in a moment."));
		from->Close("too many logins at once");
		return;
	}
	m_logins.push_back({ from, id, message.GetValue<ibString>(ibClusterControl::User),
		message.GetValue<ibString>(ibClusterControl::Password) });
}

void ibAppCluster::TakeLogin()
{
	if (HasEnded(m_loginResult)) {
		const bool verified = m_loginResult.get();
		const ibLogin login = std::move(m_logins.front());
		m_logins.pop_front();
		if (const ibSteering from = login.m_from.lock()) {
			if (verified) {
				from->Admit(login.m_user);
				ibAppClusterSay(ibJournalMark::Info, ibT("%s let in"), from->GetDescription());
				from->Answer(login.m_id, ibString());
				ibDataNode info;
				WriteInfo(info);
				from->Send(info);
			}
			else {
				ibAppClusterSay(ibJournalMark::Warning, ibT("a login as '%s' from %s refused"), login.m_user, from->GetDescription());
				from->Answer(login.m_id, _("The cluster has no such administrator, or the password is another. Its administrators are added from its own machine: by its console there, or by appcluster --set-administrator=<name>."));
				from->Close("not let in");
			}
		}
	}

	if (m_loginResult.valid() || m_logins.empty())
		return;
	const ibLogin& next = m_logins.front();
	const std::vector<ibClusterAdministrator> administrators = m_config->ReadAdministrators();
	const auto administrator = std::find_if(administrators.begin(), administrators.end(),
		[&next](const ibClusterAdministrator& one) { return one.m_name == next.m_user; });
	const ibString hash = administrator != administrators.end() ? administrator->m_password : ibString();
	m_loginResult = StartTask<bool>([password = next.m_password, hash]() {
		// A name nobody has costs what a password does: how long the answer takes does not tell which of them it was.
		const bool verified = hash.IsEmpty() ? (ibPasswordHash::Hash(password), false) : ibPasswordHash::Verify(password, hash);
		if (!verified)
			std::this_thread::sleep_for(kLoginPause);
		return verified;
	});
}

void ibAppCluster::ChangeAdministrator(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	const ibString password = message.GetValue<ibString>(ibClusterControl::Password);
	ibString error;
	if (password.IsEmpty())
		error = _("An administrator comes in from another machine: an empty password is none.");
	else
		m_config->WriteAdministrator({ message.GetValue<ibString>(ibClusterControl::User), ibPasswordHash::Hash(password) }, error);
	from->Answer(id, error);
	SendInfo();
}

void ibAppCluster::DeleteAdministrator(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	ibString error;
	m_config->DeleteAdministrator(message.GetValue<ibString>(ibClusterControl::User), error);
	from->Answer(id, error);
	SendInfo();
}

//*******************************************************************************************
//*                                     The servers                                         *
//*******************************************************************************************

void ibAppCluster::ChangeServers(const ibSteering& from, std::int32_t id, const ibString& verb, const ibDataNode& message)
{
	ibClusterServer named;
	ibClusterControl::ReadServer(message, named);
	const bool one = message.Has(ibClusterControl::Route);   // left out — every server of the base
	// Started or restarted, its base's servers are counted again first: server.conf may say another Processes now.
	if (verb != ibClusterControl::Stop)
		ApplyProcesses(named.m_base);

	std::vector<ibClusterWorker*> workers;
	for (const std::unique_ptr<ibClusterWorker>& worker : m_workers) {
		const ibClusterServer& server = worker->GetServer();
		if (server.m_base == named.m_base && (!one || server.m_route == named.m_route))
			workers.push_back(worker.get());
	}
	if (workers.empty()) {
		from->Answer(id, one ? ibString::Format(_("The cluster has no such server: '%s' #%u."), named.m_base, named.m_route)
			: ibString::Format(_("The cluster has no base '%s'."), named.m_base));
		return;
	}
	for (ibClusterWorker* const worker : workers) {
		std::erase(m_held, worker);   // held no more: whoever steers decides it
		if (verb == ibClusterControl::Start)
			worker->Start();
		else if (verb == ibClusterControl::Stop)
			worker->Stop();
		else
			worker->Restart();
	}
	from->Answer(id, ibString());
}

//*******************************************************************************************
//*                                      The bases                                          *
//*******************************************************************************************

void ibAppCluster::AskKinds()
{
	m_kindsResult = StartTask<ibString>([command = ibClusterWorker::GetCommand(*this, m_config->GetFolder(), ibT("--kinds"))]() {
		ibString said, errors;
		ibRunProcess(command, said, errors);
		return said;
	});
}

void ibAppCluster::TakeKinds()
{
	if (!HasEnded(m_kindsResult))
		return;
	ibDataNode message;
	if (!ibClusterControl::ReadText(m_kindsResult.get(), message) || !ibClusterControl::ReadKinds(message, m_kinds))
		ibAppClusterSay(ibJournalMark::Warning, ibT("the application server did not say the kinds of a base it opens - none can be added"));
	SendInfo();
}

void ibAppCluster::ChangeBase(const ibSteering& from, std::int32_t id, const ibString& verb, const ibDataNode& message)
{
	if (m_baseCheck) {
		from->Answer(id, _("Another base is being checked - ask again in a moment."));
		return;
	}

	ibClusterBaseRequest request;
	ibClusterControl::ReadBase(message, request);
	const std::vector<ibConfiguredInstance> instances = m_config->ReadInstances();
	const ibConfiguredInstance* const known = FindBase(instances, request.m_base.m_name);
	if (known != nullptr && verb == ibClusterControl::AddBase) {
		from->Answer(id, ibString::Format(_("The cluster has a base '%s' already."), known->m_name));
		return;
	}
	if (known == nullptr && verb == ibClusterControl::ChangeBase) {
		from->Answer(id, ibString::Format(_("The cluster has no base '%s'."), request.m_base.m_name));
		return;
	}

	// What it does not say of a base it knows stays: its folder's name, and the password nobody typed.
	ibConfiguredInstance base = request.m_base;
	base.m_id = ibGuid(ibGuid::newGuid()).str();
	base.m_password.Clear();
	if (known != nullptr) {
		base.m_name = known->m_name;
		if (ibGuid(known->m_id).isValid())
			base.m_id = known->m_id;
		if (!request.m_password)
			base.m_password = known->m_password;
	}
	const auto kind = std::find_if(m_kinds.begin(), m_kinds.end(),
		[&base](const ibClusterKind& one) { return one.m_kind == base.m_kind; });
	if (kind == m_kinds.end()) {
		from->Answer(id, ibString::Format(_("The cluster opens no base of the kind '%s'."), base.m_kind));
		return;
	}
	if (!kind->m_file && (base.m_server.IsEmpty() || base.m_database.IsEmpty())) {
		from->Answer(id, _("A base on a database server is named by the server and the database."));
		return;
	}
	if (kind->m_file) {   // no server of a DBMS, whatever stood there before
		base.m_server.Clear();
		base.m_port.Clear();
		base.m_database.Clear();
		base.m_user.Clear();
		base.m_password.Clear();
		request.m_password.reset();
	}
	ibString error;
	if (!ibServerConfig::CheckInstance(base, error)) {
		from->Answer(id, error);
		return;
	}

	// Nothing but the number of its servers: there is nothing to open.
	if (verb == ibClusterControl::ChangeBase && !request.m_password && IsSamePlace(base, *known)) {
		if (m_config->WriteInstance(base, error))
			ApplyProcesses(base.m_name);
		from->Answer(id, error);
		SendInfo();
		return;
	}

	// THE CHECK, IN A FOLDER OF ITS OWN — this base alone in a config, under this installation's key: the cluster's own
	// config never holds what may not open, whatever happens meanwhile.
	const ibString folder = m_config->GetFolder() + ibFILE_SEP_PATH + ibT("check");
	RemoveFolder(folder);
	ibServerConfig draft(folder);
	ibConfiguredInstance checked = base;
	checked.m_processes = 1;
	if (checked.m_path.IsEmpty())
		checked.m_path = m_config->GetFolder() + ibFILE_SEP_PATH + base.m_id;
	bool drafted = draft.CreateConf(error);
	if (drafted) {
		std::error_code refused;
		const ibString key = ibFILE_SEP_PATH + ibString(ibT("server.key"));
		std::filesystem::copy_file(ibPathOf(m_config->GetFolder() + key), ibPathOf(folder + key), refused);
		drafted = draft.LoadKey(error) && draft.WriteInstance(checked, error)
			&& (!request.m_password || request.m_password->IsEmpty()
				|| draft.SealSecret(base.m_name, ibT("Password"), *request.m_password, error));
	}
	const std::vector<ibConfiguredInstance> written = draft.ReadInstances();
	if (!drafted || written.empty()) {
		RemoveFolder(folder);
		from->Answer(id, error);
		return;
	}
	base.m_password = written.front().m_password;

	const bool create = request.m_create && verb != ibClusterControl::CheckBase;
	m_baseCheck = std::make_unique<ibBaseCheck>();
	m_baseCheck->m_from = from;
	m_baseCheck->m_id   = id;
	m_baseCheck->m_verb = verb;
	m_baseCheck->m_base = base;
	if (create && !ibDirExists(checked.m_path))
		m_baseCheck->m_newFolder = checked.m_path;
	m_baseCheck->m_result = StartTask<ibString>([command = ibClusterWorker::GetCommand(*this, folder,
			ibString::Format(create ? ibT("--check=\"%s\" --create") : ibT("--check=\"%s\""), base.m_name))]() {
		return CheckBase(command);
	});
}

void ibAppCluster::TakeBaseCheck()
{
	if (!m_baseCheck || !HasEnded(m_baseCheck->m_result))
		return;
	const std::unique_ptr<ibBaseCheck> check = std::move(m_baseCheck);
	const ibConfiguredInstance& base = check->m_base;
	RemoveFolder(m_config->GetFolder() + ibFILE_SEP_PATH + ibT("check"));

	ibString error = check->m_result.get();
	if (!error.IsEmpty()) {
		ibAppClusterSay(ibJournalMark::Warning, ibT("base '%s' does not open: %s"), base.m_name, error);
		// What the check began to make there is no base.
		if (!check->m_newFolder.IsEmpty())
			RemoveFolder(check->m_newFolder);
	}
	else if (check->m_verb != ibClusterControl::CheckBase && m_config->WriteInstance(base, error)) {
		ApplyProcesses(base.m_name);
		// Its servers opened it where it was: each comes up again where it is. Those just added are coming up already.
		if (check->m_verb == ibClusterControl::ChangeBase) {
			for (ibClusterWorker* const worker : WorkersOf(base.m_name)) {
				if (worker->GetServer().m_state == ibClusterState::Serving || worker->GetServer().m_state == ibClusterState::Fallen)
					worker->Restart();
			}
		}
	}
	if (const ibSteering from = check->m_from.lock())
		from->Answer(check->m_id, error);
	SendInfo();
}

void ibAppCluster::DeleteBase(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	const ibString name = message.GetValue<ibString>(ibClusterControl::Base);
	const std::vector<ibConfiguredInstance> instances = m_config->ReadInstances();
	ibString error;
	if (std::none_of(instances.begin(), instances.end(), [&name](const ibConfiguredInstance& one) { return one.m_name == name; }))
		error = ibString::Format(_("The cluster has no base '%s'."), name);
	else if (m_config->DeleteInstance(name, error))
		RetireWorkers(name, 0);   // its servers stop; its data stay where they are
	from->Answer(id, error);
	SendInfo();
}

//*******************************************************************************************
//*                                     The sessions                                        *
//*******************************************************************************************

void ibAppCluster::AskSessions(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	// Any server of the base knows them all: it reads the base's own table of them.
	const ibString base = message.GetValue<ibString>(ibClusterControl::Base);
	for (ibClusterWorker* const worker : WorkersOf(base)) {
		if (worker->Ask(ibWorkerPipe::Sessions)) {
			m_sessionsRequests.push_back({ from, id, base, std::chrono::steady_clock::now() + kSessionsWithin });
			return;
		}
	}
	from->Answer(id, ibString::Format(_("No server of the base '%s' serves now."), base));
}

void ibAppCluster::OnSessions(const ibClusterServer& server, const ibString& text)
{
	std::vector<ibSessionsRequest> asked;
	std::erase_if(m_sessionsRequests, [&](const ibSessionsRequest& one) {
		if (one.m_base != server.m_base)
			return false;
		asked.push_back(one);
		return true;
	});
	for (const ibSessionsRequest& one : asked) {
		const ibSteering from = one.m_from.lock();
		ibDataNode message;
		if (!from)
			continue;
		if (ibClusterControl::ReadText(text, message))
			from->Answer(one.m_id, message);
		else
			from->Answer(one.m_id, _("The base's server did not say its sessions."));
	}
}

void ibAppCluster::RefuseSessionsRequests()
{
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
	std::erase_if(m_sessionsRequests, [now](const ibSessionsRequest& one) {
		if (now < one.m_until)
			return false;
		if (const ibSteering from = one.m_from.lock())
			from->Answer(one.m_id, _("The base's server did not say its sessions."));
		return true;
	});
}

void ibAppCluster::EndSession(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	const ibString base = message.GetValue<ibString>(ibClusterControl::Base);
	const ibGuid session(message.GetValue<ibString>(ibClusterControl::Session));
	ibString error;
	if (!session.isValid())
		error = _("No such session.");
	else {
		const std::string line = std::string(ibWorkerPipe::EndSession) + " " + session.str().ToUtf8();
		const std::vector<ibClusterWorker*> workers = WorkersOf(base);
		if (std::none_of(workers.begin(), workers.end(), [&line](ibClusterWorker* worker) { return worker->Ask(line); }))
			error = ibString::Format(_("No server of the base '%s' serves now."), base);
	}
	from->Answer(id, error);
}

//*******************************************************************************************
//*                                       The port                                          *
//*******************************************************************************************

void ibAppCluster::ChangeListener(const ibSteering& from, std::int32_t id, const ibDataNode& message)
{
	const ibString host = message.GetValue<ibString>(ibClusterControl::Host).TrimAll();
	const std::int32_t port = message.GetValue<std::int32_t>(ibClusterControl::Port);
	ibString error;
	if (m_formerHttp || m_nextHost)
		error = _("The port is being changed already - ask again in a moment.");
	else if (port <= 0 || port > 65535)
		error = ibString::Format(_("'%d' is not a port."), port);
	else if (port != m_port) {
		// ANOTHER PORT is opened beside this one first: one that does not open changes nothing.
		std::unique_ptr<ibHttpServer> http = Listen(host, static_cast<unsigned short>(port), error);
		if (http && m_config->WriteHost(host, error)) {
			m_config->WritePort(static_cast<unsigned short>(port));
			m_formerHttp = std::move(m_http);
			m_http = std::move(http);
			m_host = host;
			m_port = static_cast<unsigned short>(port);
			m_listenerTime = std::chrono::steady_clock::now() + kListenerAfter;
		}
		else if (http)
			http->Stop();
	}
	else if (host != m_host) {
		// THE SAME PORT AT ANOTHER ADDRESS opens only once this one is closed: what can be known of it beforehand — a
		// certificate wanted and not there — is asked now, and an address that does not open gives this one back (TakeListener).
		try {
			ibListenerOptions(host, m_port, ibTlsFiles::FromConf(ibBackendConfPath()));
			m_nextHost = host;
			m_listenerTime = std::chrono::steady_clock::now() + kListenerAfter;
		}
		catch (const ibCoreException& err) {
			error = err.GetErrorDescription();
		}
	}
	from->Answer(id, error);
	SendInfo();
}

void ibAppCluster::TakeListener()
{
	if ((!m_formerHttp && !m_nextHost) || std::chrono::steady_clock::now() < m_listenerTime)
		return;
	if (m_formerHttp) {
		m_formerHttp->Stop();
		m_formerHttp.reset();
	}
	if (m_nextHost) {
		const ibString host = std::move(*m_nextHost);
		m_nextHost.reset();
		ibString error;
		m_http->Stop();
		std::unique_ptr<ibHttpServer> http = Listen(host, m_port, error);
		if (http && m_config->WriteHost(host, error))
			m_host = host;
		else {
			ibAppClusterSay(ibJournalMark::Error, ibT("the cluster does not listen on '%s': %s - it stays on '%s'"), host, error, m_host);
			if (http)
				http->Stop();
			http = Listen(m_host, m_port, error);
		}
		if (!http) {
			ibAppClusterSay(ibJournalMark::Error, ibT("%s - the cluster stops"), error);
			Stop();
			return;
		}
		m_http = std::move(http);
	}
	ibAppClusterSay(ibJournalMark::Info, ibT("listening on '%s', port %u"), m_host, static_cast<unsigned>(m_port));
}
