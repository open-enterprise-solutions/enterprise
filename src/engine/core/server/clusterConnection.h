#ifndef __CORE_SERVER_CLUSTER_CONNECTION_H__
#define __CORE_SERVER_CLUSTER_CONNECTION_H__

// WHOEVER STEERS A CLUSTER, CONNECTED TO IT — the control socket (clusterControl.h) opened, let in, its list held as the
// cluster said it last and its verbs answered: the tray's and the console's alike.
//
// IT LIVES ON ITS OWNER'S THREAD, a window's: every call is made there and every handler is called there — what the
// socket says on an I/O thread is brought over by `post` (wx's CallAfter), so nothing here is locked and a handler may
// draw. A handler is never called after the connection has gone.

#include <cstdint>
#include <functional>
#include <memory>

#include "core/core.h"
#include "core/fstring.h"
#include "core/net/ioThreads.h"
#include "core/server/clusterControl.h"

class ibTlsContext;

struct ibClusterConnectionState;   // clusterConnection.cpp

class CORE_API ibClusterConnection {
public:

	using ibTask     = std::function<void()>;
	using ibPost     = std::function<void(ibTask task)>;
	// A verb's answer: `error` empty — done; what else it answers with is in `answer`.
	using ibAnswered = std::function<void(const ibDataNode& answer, const ibString& error)>;

	// `changed` — the list came, or came again; or the connection has gone (GetReason).
	ibClusterConnection(ibIoThreads& io, ibPost post, ibTask changed);
	~ibClusterConnection();

	ibClusterConnection(const ibClusterConnection&) = delete;
	ibClusterConnection& operator=(const ibClusterConnection&) = delete;

	// THE CLUSTER OF A FOLDER OF THIS MACHINE — its port and its token read there as they are now. False, with why, when
	// they say it is not started.
	bool Open(const ibServerConfig& config, ibString& error);
	// …and one reached by its address, as an administrator of it. `host` as an address writes it, an IPv6 one in its
	// brackets; `tls` — whom the client trusts there, null — in the clear.
	void Open(const ibString& host, std::uint16_t port, std::shared_ptr<const ibTlsContext> tls, const ibString& user,
		const ibString& password);
	void Close();

	// Let in, and its list come.
	bool                 IsOpen() const;
	// Never asked for, or gone: neither open nor on its way to be.
	bool                 IsClosed() const;
	// The administrator was not let in: asked again with the same words, the cluster would answer the same.
	bool                 IsRefused() const;
	// Why it is not open: the last try's, kept while it is tried again. Empty — open, or none has ended yet since Close.
	const ibString&      GetReason() const;
	const ibClusterInfo& GetInfo() const;

	// A VERB (ibClusterControl) sent with what `message` holds for it. A connection gone before the answer came answers
	// with why it went.
	void Ask(const char* verb, ibDataNode& message, ibAnswered answered = nullptr);

private:

	std::shared_ptr<ibClusterConnectionState> m_state;
};

#endif
