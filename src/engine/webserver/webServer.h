#ifndef __WEBSERVER_WEB_SERVER_H__
#define __WEBSERVER_WEB_SERVER_H__

// THE WEB SERVER — the bases' transport for browsers: it serves a site's files, and carries the protocol of a base's
// clients between a browser and the base. A PUBLICATION is a base under a name in the address — a file base, opened
// here and held as a server holds its bases (protocol/connectionFile.h: one base, a connection per browser), or a
// base of an application server, reached over its port (core/net/httpClient.h), over TLS when its address says oess://.
// Either way the browser sees the same
// door, the one an application server has — and the site's page beside it:
//
//   GET  /<publication>/          the page: the site's index.html, the same for every publication — the base is the
//                                 address's; the page's own files beside it (/<publication>/js/…)
//   WS   /<publication>/client    a connection: each text message one JSON-RPC request, answered by its response
//   POST /<publication>/client    one request, its response
//   *    /<publication>/<path>/…  what the base itself answers there — its web addresses (backend/served/
//                                 servedAddress.h): an HTTP service of its application, an assistant's channel. The
//                                 web server knows no kind: it asks the base for the list (protocol `addresses`, which
//                                 also tells it every change), mounts each path, and hands what comes there to the base
//                                 (`serve`) on threads of their own
//
// Started by hand it narrates in its console and stays until Ctrl+C; as a service of the system (`--install`, then the
// manager's `--service`) it serves the same way, every publication of web.conf opened as it starts.
//
// Its folder and web.conf are core/server/webConfig.h's.

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <wx/string.h>

#include "core/diagnostics/journal.h"

#include "core/net/httpServer.h"
#include "core/server/webConfig.h"

class ibProtocolFileBase;
class ibServedPublication;
class ibServeQueue;

// What the web server says goes through Print, not the journal macros: those compile to nothing in a release build,
// and this is what a person watching the console must always see.
template <typename... Args>
void ibWebServerSay(ibJournalMark mark, const ibString& format, const Args&... args)
{
	ibTechJournal::Print(mark, ibT("webserver"), format, args...);
}

class ibWebServer {
public:

	explicit ibWebServer(const ibWebConfig& config);
	~ibWebServer();

	// The whole life: open, serve until Ctrl+C / SIGTERM / the console closing, stop. The process's exit code.
	int Run();

private:

	// One publication: its file base opened, or its server's address read — and its routes given. False, the reason
	// said, when it cannot be served; the rest are.
	bool Publish(const ibWebPublication& publication);

	// The connections let go first — each browser's clients leave their base — and then the file bases.
	void Stop();

	// THE BASE'S ADDRESSES of a publication — asked for, listened to and mounted (ibServedPublication).
	void Serve(const ibWebPublication& publication, const ibProtocolFileBase* base);

	const ibWebConfig& m_config;
	ibHttpServer       m_http;

	// Every publication served, by name: the file base opened here for it, each the server of its browsers — none for
	// an application server's.
	std::map<ibString, std::unique_ptr<ibProtocolFileBase>> m_bases;

	// The requests to the bases' addresses — their threads, their count, their wait — and each publication's list.
	std::unique_ptr<ibServeQueue>                            m_serveQueue;
	std::map<ibString, std::shared_ptr<ibServedPublication>> m_served;
};

#endif
