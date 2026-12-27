#include "clusterConnection.h"

#include <map>
#include <string>
#include <utility>

#include "core/fileSystem.h"                 // ibBackendConfPath
#include "core/localization/dictionary.h"    // _()
#include "core/net/httpClient.h"
#include "core/serialize/dataBuilder.h"
#include "core/server/listener.h"            // ibTlsFiles — whether this machine's cluster speaks TLS
#include "core/server/serverConfig.h"

struct ibClusterConnectionState : std::enable_shared_from_this<ibClusterConnectionState> {

	ibClusterConnectionState(ibIoThreads& io, ibClusterConnection::ibPost post, ibClusterConnection::ibTask changed) :
		m_io(io), m_post(std::move(post)), m_changed(std::move(changed))
	{
	}

	// The socket opened anew at `target` of the cluster.
	void Connect(const std::string& host, std::uint16_t port, std::shared_ptr<const ibTlsContext> tls, const std::string& target)
	{
		Close(ibString());
		m_refused = false;

		// The handlers run on the socket's strand: they carry only what brings the word to the owner's thread. There it is
		// taken while the connection lives and this socket is still its own.
		const std::weak_ptr<ibClusterConnectionState> state = weak_from_this();
		const unsigned number = m_number;
		m_socket = std::make_unique<ibWebSocketClient>(m_io, nullptr,
			[post = m_post, state, number](const ibString& text) {
				post([state, number, text] {
					const std::shared_ptr<ibClusterConnectionState> open = state.lock();
					if (open && open->m_number == number)
						open->Receive(text);
				});
			},
			[](std::string) {},
			[post = m_post, state, number](const std::string& reason) {
				const ibString why = ibString::FromUTF8(reason.data(), reason.size());
				post([state, number, why] {
					const std::shared_ptr<ibClusterConnectionState> open = state.lock();
					if (open && open->m_number == number)
						open->Drop(why.IsEmpty() ? ibString(_("the cluster closed the connection")) : why);
				});
			});
		if (tls)
			m_socket->Secure(std::move(tls));
		m_socket->Open(host, port, target);
	}

	// The socket let go, and every verb not answered told why.
	void Close(const ibString& reason)
	{
		++m_number;
		m_socket.reset();
		m_open = false;
		m_info = ibClusterInfo();
		std::map<std::int32_t, ibClusterConnection::ibAnswered> asked;
		asked.swap(m_asked);
		for (const auto& [id, answered] : asked)
			if (answered)
				answered(ibDataNode(), reason);
	}

	// …by the cluster, or by the line.
	void Drop(const ibString& reason)
	{
		m_reason = reason;
		Close(reason);
		m_changed();
	}

	void Ask(const char* verb, ibDataNode& message, ibClusterConnection::ibAnswered answered)
	{
		if (!m_socket) {
			if (answered)
				answered(ibDataNode(), m_reason.IsEmpty() ? ibString(_("the cluster is not reached")) : m_reason);
			return;
		}
		const std::int32_t id = ++m_lastId;
		message.SetValue(ibClusterControl::Verb, ibString(verb));
		message.SetValue(ibClusterControl::Id, id);
		m_asked.emplace(id, std::move(answered));
		m_socket->Send(ibClusterControl::WriteText(message));
	}

	// What the cluster said: an answer, or its list.
	void Receive(const ibString& text)
	{
		ibDataNode message;
		if (!ibClusterControl::ReadText(text, message)) {
			Drop(_("what answers there is not an application cluster"));
			return;
		}
		if (message.Has(ibClusterControl::Answer)) {
			const auto asked = m_asked.find(message.GetValue<std::int32_t>(ibClusterControl::Answer));
			if (asked == m_asked.end())
				return;
			const ibClusterConnection::ibAnswered answered = std::move(asked->second);
			m_asked.erase(asked);
			if (answered)
				answered(message, message.GetValue<ibString>(ibClusterControl::Error));
			return;
		}
		ibClusterInfo info;
		if (!ibClusterControl::ReadInfo(message, info)) {
			Drop(_("what answers there is not an application cluster"));
			return;
		}
		m_info = std::move(info);
		m_open = true;
		m_reason.Clear();
		m_changed();
	}

	ibIoThreads&                                             m_io;
	ibClusterConnection::ibPost                              m_post;
	ibClusterConnection::ibTask                              m_changed;
	std::unique_ptr<ibWebSocketClient>                       m_socket;
	unsigned                                                 m_number = 0;   // which socket a word on its way is of
	bool                                                     m_open = false;
	bool                                                     m_refused = false;
	ibString                                                 m_reason;
	ibClusterInfo                                            m_info;
	std::int32_t                                             m_lastId = 0;
	std::map<std::int32_t, ibClusterConnection::ibAnswered>  m_asked;
};

ibClusterConnection::ibClusterConnection(ibIoThreads& io, ibPost post, ibTask changed) :
	m_state(std::make_shared<ibClusterConnectionState>(io, std::move(post), std::move(changed)))
{
}

// Let go without a word: whoever would hear why is going with it - from inside one of its own handlers too.
ibClusterConnection::~ibClusterConnection()
{
	m_state->m_asked.clear();
	m_state->m_changed = [] {};
	m_state->Close(ibString());
}

bool ibClusterConnection::Open(const ibServerConfig& config, ibString& error)
{
	m_state->Close(_("the connection to the cluster is closed"));

	unsigned short port = 0;
	ibString token;
	if (!config.ReadPort(port, error) || !config.ReadClusterToken(token, error)) {
		m_state->m_reason = error;
		return false;
	}
	if (port == 0) {
		m_state->m_reason = error = ibString::Format(_("%s names no port - the cluster has never started"), config.GetConfPath());
		return false;
	}

	// THE CLUSTER'S PORT SPEAKS TLS when backend.conf names a certificate (core/server/listener.h). It is not checked:
	// this is the machine's own address, where nobody else holds the port, and the token lets in, not the name on a
	// certificate.
	std::shared_ptr<const ibTlsContext> tls;
	if (ibTlsFiles::FromConf(ibBackendConfPath()).IsNamed()) {
		std::string refused;
		if (ibTlsClientContext(std::string(), std::string(), std::string(), /*verify*/ false, tls, refused)
			!= ibHttpClientError::None) {
			m_state->m_reason = error = ibString::FromUTF8(refused.data(), refused.size());
			return false;
		}
	}
	m_state->Connect("127.0.0.1", port, std::move(tls),
		std::string(ibClusterControl::Path) + "?" + ibClusterControl::Token + "=" + token.ToUtf8());
	ibDataNode list;
	m_state->Ask(ibClusterControl::List, list, nullptr);
	return true;
}

void ibClusterConnection::Open(const ibString& host, std::uint16_t port, std::shared_ptr<const ibTlsContext> tls,
	const ibString& user, const ibString& password)
{
	// A resolver takes an IPv6 literal without the brackets an address wraps it in.
	std::string name = host.ToUtf8();
	if (name.size() > 2 && name.front() == '[' && name.back() == ']')
		name = name.substr(1, name.size() - 2);
	m_state->Connect(name, port, std::move(tls), ibClusterControl::Path);

	ibDataNode login;
	login.SetValue(ibClusterControl::User, user);
	login.SetValue(ibClusterControl::Password, password);
	ibClusterConnectionState* const state = m_state.get();   // the answer is called while it lives
	state->Ask(ibClusterControl::Login, login, [state](const ibDataNode&, const ibString& error) {
		if (error.IsEmpty() || !state->m_socket)
			return;   // let in: the list follows; or the line was lost, which is said there
		state->m_refused = true;
		state->Drop(error);
	});
}

void ibClusterConnection::Close()
{
	m_state->Close(_("the connection to the cluster is closed"));
	m_state->m_reason.Clear();
	m_state->m_refused = false;
}

bool ibClusterConnection::IsOpen() const
{
	return m_state->m_open;
}

bool ibClusterConnection::IsClosed() const
{
	return m_state->m_socket == nullptr;
}

bool ibClusterConnection::IsRefused() const
{
	return m_state->m_refused;
}

const ibString& ibClusterConnection::GetReason() const
{
	return m_state->m_reason;
}

const ibClusterInfo& ibClusterConnection::GetInfo() const
{
	return m_state->m_info;
}

void ibClusterConnection::Ask(const char* verb, ibDataNode& message, ibAnswered answered)
{
	m_state->Ask(verb, message, std::move(answered));
}
