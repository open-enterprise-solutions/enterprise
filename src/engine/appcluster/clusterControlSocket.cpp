#include "clusterControlSocket.h"

#include "core/net/webSocketFrame.h"   // ibWebSocketClose
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"

namespace {

// The longest login: a name and a password, not a flood.
constexpr std::size_t kLoginChars = 4096;

} // namespace

ibClusterControlSocket::ibClusterControlSocket(std::shared_ptr<ibWebSocket> socket, bool admitted, ibReceived received) :
	m_socket(std::move(socket)), m_received(std::move(received)), m_admitted(admitted)
{
}

void ibClusterControlSocket::OnMessage(const ibString& text)
{
	if (!IsAdmitted()) {
		if (m_asked || text.length() > kLoginChars) {
			m_socket->Close(ibWebSocketClose::Policy, "a login is waited for, one and no more");
			return;
		}
		m_asked = true;
	}
	m_received(shared_from_this(), text);
}

void ibClusterControlSocket::OnBinary(std::string)
{
	m_socket->Close(ibWebSocketClose::Unsupported, "the control speaks text");
}

void ibClusterControlSocket::OnClose()
{
}

void ibClusterControlSocket::Admit(const ibString& user)
{
	m_user = user;
	m_admitted.store(true);
}

ibString ibClusterControlSocket::GetDescription() const
{
	const ibString& address = m_socket->GetRequest().m_address;
	if (!IsAdmitted())
		return address;
	return m_user.IsEmpty() ? ibString::Format(ibT("this machine (%s)"), address)
		: ibString::Format(ibT("administrator '%s' (%s)"), m_user, address);
}

void ibClusterControlSocket::Send(const ibDataNode& message)
{
	m_socket->Send(ibClusterControl::WriteText(message));
}

void ibClusterControlSocket::Answer(std::int32_t id, const ibString& error)
{
	ibDataNode message;
	if (!error.IsEmpty())
		message.SetValue(ibClusterControl::Error, error);
	Answer(id, message);
}

void ibClusterControlSocket::Answer(std::int32_t id, ibDataNode& message)
{
	message.SetValue(ibClusterControl::Answer, id);
	Send(message);
}

void ibClusterControlSocket::Close(const std::string& reason)
{
	m_socket->Close(ibWebSocketClose::Policy, reason);
}
