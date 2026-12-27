#include "clusterControl.h"

#include <functional>
#include <memory>
#include <utility>

#include "core/core_exception.h"
#include "core/localization/dictionary.h"   // _()
#include "core/serialize/dataBuilder.h"
#include "core/serialize/provider/jsonProvider.h"

namespace {

// The list's own words.
constexpr const char* kFolder         = "Folder";
constexpr const char* kKinds          = "Kinds";
constexpr const char* kServers        = "Servers";
constexpr const char* kBases          = "Bases";
constexpr const char* kAdministrators = "Administrators";
constexpr const char* kSessions       = "Sessions";

// A server's…
constexpr const char* kState   = "State";
constexpr const char* kPid     = "Pid";
constexpr const char* kFalls   = "Falls";
constexpr const char* kCause   = "Cause";
constexpr const char* kSockets = "Sockets";
constexpr const char* kMemory  = "Memory";

// …a base's: server.conf's own…
constexpr const char* kKind       = "Kind";
constexpr const char* kName       = "Name";   // …a kind's
constexpr const char* kFile       = "File";
constexpr const char* kPath       = "Path";
constexpr const char* kServer     = "Server";
constexpr const char* kPort       = "DbPort";   // Port is the cluster's own
constexpr const char* kDatabase   = "Database";
constexpr const char* kUser       = "DbUser";   // User is the administrator's
constexpr const char* kPassword   = "DbPassword";
constexpr const char* kProcesses  = "Processes";
constexpr const char* kCreate     = "Create";

// …and a session's.
constexpr const char* kComputer = "Computer";
constexpr const char* kProgram  = "Program";
constexpr const char* kStarted  = "Started";
constexpr const char* kActivity = "Activity";

// A list under `name`, an item for each of `items`.
template <class T, class Write>
void WriteItems(ibDataNode& message, const char* name, const std::vector<T>& items, Write write)
{
	std::vector<ibDataValue> written;
	written.reserve(items.size());
	for (const T& item : items) {
		const std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
		write(*node, item);
		written.push_back(ibDataValue::Child(node));
	}
	message.SetField(name, ibDataValue::Array(std::move(written)));
}

// …and read; false: `name` is no list.
template <class T, class Read>
bool ReadItems(const ibDataNode& message, const char* name, std::vector<T>& items, Read read)
{
	items.clear();
	const auto list = message.FindField(name);
	if (!list || list->Kind() != ibDataKind::Array)
		return false;
	for (const ibDataValue& item : list->AsArray()) {
		if (item.Kind() != ibDataKind::Child || !item.AsChild())
			return false;
		T& one = items.emplace_back();
		read(*item.AsChild(), one);
	}
	return true;
}

void WriteWords(ibDataNode& message, const char* name, const std::vector<ibString>& words)
{
	std::vector<ibDataValue> written;
	for (const ibString& word : words)
		written.push_back(ibDataValue::String(word));
	message.SetField(name, ibDataValue::Array(std::move(written)));
}

std::vector<ibString> ReadWords(const ibDataNode& message, const char* name)
{
	std::vector<ibString> words;
	const auto list = message.FindField(name);
	if (list && list->Kind() == ibDataKind::Array)
		for (const ibDataValue& word : list->AsArray())
			words.push_back(word.AsString());
	return words;
}

// A base without its secrets, as the list says it and a request asks for it.
void WriteInstance(ibDataNode& node, const ibConfiguredInstance& base)
{
	node.SetValue(ibClusterControl::Base, base.m_name);
	node.SetValue(kKind, base.m_kind);
	node.SetValue(kPath, base.m_path);
	node.SetValue(kServer, base.m_server);
	node.SetValue(kPort, base.m_port);
	node.SetValue(kDatabase, base.m_database);
	node.SetValue(kUser, base.m_user);
	node.SetValue(kProcesses, static_cast<std::int32_t>(base.m_processes));
}

void ReadInstance(const ibDataNode& node, ibConfiguredInstance& base)
{
	base.m_name     = node.GetValue<ibString>(ibClusterControl::Base);
	base.m_kind     = node.GetValue<ibString>(kKind);
	base.m_path     = node.GetValue<ibString>(kPath);
	base.m_server   = node.GetValue<ibString>(kServer);
	base.m_port     = node.GetValue<ibString>(kPort);
	base.m_database = node.GetValue<ibString>(kDatabase);
	base.m_user     = node.GetValue<ibString>(kUser);
	const std::int32_t processes = node.GetValue<std::int32_t>(kProcesses);
	base.m_processes = processes > 1 ? static_cast<unsigned>(processes) : 1;
}

} // namespace

const char* ibClusterControl::Word(ibClusterState state)
{
	switch (state) {
	case ibClusterState::Starting:   return "starting";
	case ibClusterState::Serving:    return "serving";
	case ibClusterState::Stopping:   return "stopping";
	case ibClusterState::Restarting: return "restarting";
	case ibClusterState::Fallen:     return "fallen";
	case ibClusterState::Stopped:    return "stopped";
	}
	return "stopped";
}

ibClusterState ibClusterControl::StateOf(const ibString& word)
{
	for (const ibClusterState state : { ibClusterState::Starting, ibClusterState::Serving, ibClusterState::Stopping,
			ibClusterState::Restarting, ibClusterState::Fallen }) {
		if (word == Word(state))
			return state;
	}
	return ibClusterState::Stopped;
}

ibString ibClusterControl::GetStateText(const ibClusterServer& server)
{
	switch (server.m_state) {
	case ibClusterState::Starting:   return ibString::Format(_("starting, process %ld"), server.m_pid);
	case ibClusterState::Serving:    return ibString::Format(_("serving, process %ld"), server.m_pid);
	case ibClusterState::Stopping:   return _("stopping");
	case ibClusterState::Restarting: return _("restarting");
	case ibClusterState::Fallen:     return ibString::Format(_("fallen (%u), started again soon"), server.m_falls);
	case ibClusterState::Stopped:    return _("stopped");
	}
	return ibString();
}

ibString ibClusterControl::WriteText(const ibDataNode& message)
{
	ibJsonProvider json;
	json.SetCompact(true);
	ibString text;
	json.Write(message, text);
	return text;
}

bool ibClusterControl::ReadText(const ibString& text, ibDataNode& message)
{
	try {
		return ibJsonProvider().Read(text, message);
	}
	catch (const ibCoreException&) {
		return false;   // what came is no message of ours, whoever sent it
	}
}

void ibClusterControl::WriteInfo(ibDataNode& message, const ibClusterInfo& info)
{
	message.SetValue(Host, info.m_host);
	message.SetValue(Port, static_cast<std::int32_t>(info.m_port));
	message.SetValue(kFolder, info.m_folder);
	WriteKinds(message, info.m_kinds);
	WriteWords(message, kAdministrators, info.m_administrators);
	WriteItems(message, kBases, info.m_bases, WriteInstance);
	WriteItems(message, kServers, info.m_servers, [](ibDataNode& node, const ibClusterServer& server) {
		WriteServer(node, server);
		node.SetValue(kState, ibString(Word(server.m_state)));
		node.SetValue(kPid, static_cast<std::int32_t>(server.m_pid));
		node.SetValue(kFalls, static_cast<std::int32_t>(server.m_falls));
		node.SetValue(kCause, server.m_cause);
		node.SetValue(kSockets, static_cast<std::int32_t>(server.m_sockets));
		node.SetValue(kMemory, server.m_memory);
	});
}

bool ibClusterControl::ReadInfo(const ibDataNode& message, ibClusterInfo& info)
{
	info.m_host           = message.GetValue<ibString>(Host);
	info.m_port           = static_cast<std::uint16_t>(message.GetValue<std::int32_t>(Port));
	info.m_folder         = message.GetValue<ibString>(kFolder);
	info.m_administrators = ReadWords(message, kAdministrators);
	return ReadKinds(message, info.m_kinds) && ReadItems(message, kBases, info.m_bases, ReadInstance)
		&& ReadItems(message, kServers, info.m_servers, [](const ibDataNode& node, ibClusterServer& server) {
			ReadServer(node, server);
			server.m_state   = StateOf(node.GetValue<ibString>(kState));
			server.m_pid     = node.GetValue<std::int32_t>(kPid);
			server.m_falls   = static_cast<unsigned>(node.GetValue<std::int32_t>(kFalls));
			server.m_cause   = node.GetValue<ibString>(kCause);
			server.m_sockets = static_cast<unsigned>(node.GetValue<std::int32_t>(kSockets));
			server.m_memory  = node.GetValue<std::int64_t>(kMemory);
		});
}

void ibClusterControl::WriteKinds(ibDataNode& message, const std::vector<ibClusterKind>& kinds)
{
	WriteItems(message, kKinds, kinds, [](ibDataNode& node, const ibClusterKind& kind) {
		node.SetValue(kKind, kind.m_kind);
		node.SetValue(kName, kind.m_name);
		node.SetValue(kFile, kind.m_file);
	});
}

bool ibClusterControl::ReadKinds(const ibDataNode& message, std::vector<ibClusterKind>& kinds)
{
	return ReadItems(message, kKinds, kinds, [](const ibDataNode& node, ibClusterKind& kind) {
		kind.m_kind = node.GetValue<ibString>(kKind);
		kind.m_name = node.GetValue<ibString>(kName);
		kind.m_file = node.GetValue<bool>(kFile);
	});
}

void ibClusterControl::WriteServer(ibDataNode& message, const ibClusterServer& server)
{
	message.SetValue(Base, server.m_base);
	message.SetValue(Route, static_cast<std::int32_t>(server.m_route));
}

void ibClusterControl::ReadServer(const ibDataNode& message, ibClusterServer& server)
{
	server.m_base  = message.GetValue<ibString>(Base);
	server.m_route = static_cast<unsigned>(message.GetValue<std::int32_t>(Route));
}

void ibClusterControl::WriteBase(ibDataNode& message, const ibClusterBaseRequest& request)
{
	WriteInstance(message, request.m_base);
	if (request.m_password)
		message.SetValue(kPassword, *request.m_password);
	message.SetValue(kCreate, request.m_create);
}

void ibClusterControl::ReadBase(const ibDataNode& message, ibClusterBaseRequest& request)
{
	ReadInstance(message, request.m_base);
	request.m_password.reset();
	if (message.Has(kPassword))
		request.m_password = message.GetValue<ibString>(kPassword);
	request.m_create = message.GetValue<bool>(kCreate);
}

void ibClusterControl::WriteSessions(ibDataNode& message, const std::vector<ibClusterSession>& sessions)
{
	WriteItems(message, kSessions, sessions, [](ibDataNode& node, const ibClusterSession& session) {
		node.SetValue(Session, session.m_id);
		node.SetValue(User, session.m_user);
		node.SetValue(kComputer, session.m_computer);
		node.SetValue(kProgram, session.m_program);
		node.SetValue(kStarted, session.m_started);
		node.SetValue(kActivity, session.m_activity);
	});
}

void ibClusterControl::ReadSessions(const ibDataNode& message, std::vector<ibClusterSession>& sessions)
{
	ReadItems(message, kSessions, sessions, [](const ibDataNode& node, ibClusterSession& session) {
		session.m_id       = node.GetValue<ibString>(Session);
		session.m_user     = node.GetValue<ibString>(User);
		session.m_computer = node.GetValue<ibString>(kComputer);
		session.m_program  = node.GetValue<ibString>(kProgram);
		session.m_started  = node.GetValue<ibString>(kStarted);
		session.m_activity = node.GetValue<ibString>(kActivity);
	});
}
