#ifndef __CLUSTER_CONTROL_SOCKET_H__
#define __CLUSTER_CONTROL_SOCKET_H__

// ONE SOCKET THE CLUSTER IS STEERED BY (core/server/clusterControl.h) — a tray's or a console's. It opens let in, by the
// token of this start, or not yet: its first message then is a login, a short one, and nothing else of it is read till
// the cluster lets it in. What it sends is handed on; what it is answered goes by the Id of the verb.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>

#include "core/fstring.h"
#include "core/net/httpServer.h"

class ibDataNode;

class ibClusterControlSocket : public ibWebSocketHandler, public std::enable_shared_from_this<ibClusterControlSocket> {
public:

	// Called on the port's threads.
	using ibReceived = std::function<void(const std::shared_ptr<ibClusterControlSocket>& from, const ibString& text)>;

	ibClusterControlSocket(std::shared_ptr<ibWebSocket> socket, bool admitted, ibReceived received);

	virtual void OnMessage(const ibString& text) override;
	virtual void OnBinary(std::string data) override;
	virtual void OnClose() override;

	bool IsAdmitted() const { return m_admitted.load(); }
	// Let in as the administrator `user`.
	void Admit(const ibString& user);
	// Who it is, for the journal: the administrator, or the machine's own; and where from.
	ibString GetDescription() const;

	void Send(const ibDataNode& message);
	// THE VERB'S ANSWER — `error` empty: done; `message` — with what else it is answered.
	void Answer(std::int32_t id, const ibString& error);
	void Answer(std::int32_t id, ibDataNode& message);
	void Close(const std::string& reason);

private:

	std::shared_ptr<ibWebSocket>          m_socket;
	ibReceived                            m_received;
	std::atomic<bool>                     m_admitted;
	bool                                  m_asked = false;   // its login taken: read on the socket's strand alone
	ibString                              m_user;            // the main thread's
};

#endif
