#ifndef __CORE_WEB_CONFIG_H__
#define __CORE_WEB_CONFIG_H__

// THE WEB FOLDER — what the web server serves (webserver/webServer.h). Read by it, and written by the studio as it publishes its base
// (appstudio/win/dlg/webAddress.h): the comments a person wrote stay.
//
//   <web folder>/                   web beside the program, unless --dir names another
//     web.conf
//     web.run                       who serves the folder now (WriteRunFile): written once the port is open, taken away as the server goes
//     www/                          the site's files, unless Root names another folder: served as they are
//     www.wpk                       …packed (a zip), what a release ships — read when there is no such folder. The
//                                   build packs src/engine/webserver/www, the site's source, into it
//
//   ; web.conf
//   Host=127.0.0.1                  where browsers reach it: empty — every interface (HTTP there only sends a
//                                   browser on to HTTPS)
//   HttpPort=8080                   left out — 8080 (ibPort::Web); empty — no HTTP; 0 — the system chooses
//   HttpsPort=443                   left out — 443 when a Certificate is named (ibPort::WebSecure), else none; empty —
//                                   no HTTPS; it speaks over Certificate and PrivateKey (PEM)
//   Certificate=
//   PrivateKey=
//   Root=www                        the site's files — a folder: a site being written names its source here, and an
//                                   edit is served at the next request, with no build
//   Origins=                        the pages of other sites that may open a socket here, comma-separated
//   Workers=                        the threads that call the bases; empty — four per core, 32 at least
//   ServiceWorkers=8                the threads a base's addresses are served on — a request waits there, not on Workers
//   ServiceCalls=64                 the requests to addresses at once, waiting ones counted; past it — 503, Retry-After
//   ServiceWait=60                  seconds a request to an address waits for the base's answer; past it — 504
//   [trade]                         a publication: the base at /trade/client
//   Kind=firebird                   firebird — a file base, opened by the web server from its Directory
//   Directory=bases/trade
//   Locale=                         the platform's locale for the base; empty — as the base says
//   Debug=false                     true — the engine's debug server comes up, as enterprise's --debug
//   [remote]
//   Kind=server                     server — a base of an application server, at its Address
//   Address=oes://appserver:7373/trade   oess:// — over TLS, the server's certificate checked against its name
//   Trusted=                        oess://: the authorities trusted, a PEM file; empty — the system's store
//
// Every path is relative to the web folder.

#include <cstdint>
#include <optional>
#include <vector>

#include "core/core.h"
#include "core/fstring.h"
#include "core/net/ports.h"

// A base as web.conf names it.
struct ibWebPublication {
	ibString m_name;        // the path's first segment — the group of web.conf
	ibString m_kind;        // lower-cased: firebird, server
	ibString m_directory;   // firebird: the base's folder
	ibString m_locale;
	bool     m_debug = false;
	ibString m_address;     // server: oes://server[:port]/<base>, or oess://
	ibString m_trusted;     // server, oess://: a PEM file of the authorities trusted; empty — the system's store
};

// WHO SERVES THE WEB FOLDER NOW — its process, the site's address (`http://127.0.0.1:8080/`; a publication's is its name after it) and the
// publications that did open.
struct ibWebRun {
	long                  m_pid = 0;
	ibString              m_url;
	std::vector<ibString> m_names;
};

// WHAT IS SERVED — web.conf; the web server lays its command line over it.
struct CORE_API ibWebConfig {
	ibString                      m_folder;
	ibString                      m_host = ibT("127.0.0.1");
	std::optional<std::uint16_t>  m_httpPort = ibPort::Web.m_first;
	std::optional<std::uint16_t>  m_httpsPort;
	ibString                      m_certificate;   // paths
	ibString                      m_privateKey;
	ibString                      m_root;
	std::vector<ibString>         m_origins;
	long                          m_workers = 0;
	long                          m_serviceWorkers = 8;    // the base's addresses: their own threads,
	long                          m_serviceCalls = 64;     // …how many at once,
	long                          m_serviceWait = 60;      // …and how long one waits, in seconds
	std::vector<ibWebPublication> m_publications;
	ibString                      m_manifest;   // a file the page's address is written to once the port is open: the
	                                            // last publication's - the command line's goes last (--manifest)
	long                          m_owner = 0;  // the process this server goes with, 0 - none: a studio's debug run (--owner)

	// Where a web server started without --dir keeps them — `web` in the program folder.
	static ibString DefaultFolder();

	// web.conf in `folder`, when there is one; false with why in `error` — a port that is not one, a publication of
	// no kind the web server knows. No file is no error: nothing is published.
	bool Read(const ibString& folder, ibString& error);

	// The publication of the same base as `publication`, whatever it is named; null — it is not published.
	const ibWebPublication* FindPublication(const ibWebPublication& publication) const;

	// A name that stands in an address as it is written: letters, digits and . _ ~ - ; false, with the reason for a person.
	static bool CheckName(const ibString& name, ibString& error);
	// The publication written under its name: its group made, or changed key by key, the rest of the file as it was. False,
	// with the reason, when the file cannot be written.
	bool WritePublication(const ibWebPublication& publication, ibString& error) const;
	// …and its group taken out.
	bool DeletePublication(const ibString& name, ibString& error) const;
	bool WriteHttpPort(std::uint16_t port, ibString& error) const;

	// web.run. The server goes when the file is gone: it has no window to be told by, and the id alone may be another process's by then.
	bool WriteRunFile(const ibWebRun& run) const;
	// False — nobody serves it: no file, or the one who wrote it has ended.
	bool ReadRunFile(ibWebRun& run) const;
	bool HasRunFile() const;
	bool RemoveRunFile() const;

private:

	ibString GetConfPath() const;
	ibString GetRunPath() const;
};

#endif
