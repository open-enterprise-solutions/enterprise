#ifndef _FRMCLIENT_BACKEND_APP_DATA_H__
#define _FRMCLIENT_BACKEND_APP_DATA_H__

// THE APPLICATION INSTANCE — the engine's (backend/appData.h): the server's. What the copied code reaches through it,
// the client reaches through its session (frmclient/backend/session/session.h).
#include "frmclient/frmclient.h"
#include "frmclient/backend/session/session.h"

class ibMetaData;

// THE APPLICATION'S DATA as the copied windows ask it — it holds no application of its own: what an active one would
// answer is the server's (a window is handed what it needs, or asks).
class FRMCLIENT_API ibApplicationData {
public:
	// The studio — the frame logged in as one (ibProtocol::ibLogin::ibMode::Studio): the studio is.
	bool StudioMode() const;

	// A client of the same base started beside this one, on this computer — `strAppName` the binary next to this one,
	// given the base this one opened (the fields below; `--debug` when `searchDebug`). Its pid; 0 — not started.
	// `useManifest` — the web server (ibStartWebServer) publishing this base, its page opened in the browser. ⚠ The
	// debugger's search for it is the caller's.
	long RunApplication(const ibString& strAppName, bool searchDebug = true, bool useManifest = false) const;

	// The file base's folder this client opened (the engine's: a Firebird base's — the VCS working copy root); empty: a
	// base on a server, or on a DBMS.
	const ibString& GetFile() const { return m_strFile; }

private:

	// THE BASE THIS CLIENT OPENED — the engine's appData's fields: what the program read from its command line
	// (ibAppClient, frmclient/app.h) or had the person pick (appstudio/mainApp.cpp), and who the login let in
	// (ibFrontendMainFrame::Show — a launch carries them). And the assistant's server, whose port for this run is below.
	friend class ibAppClient;
	friend class ibAppStudio;
	friend class ibAppWorkspace;
	friend class ibFrontendMainFrame;
	friend class ibMcpServer;

	// APPLICATION SERVER ENTRY — oes://server[:port]/<base>, or oess:// over TLS; the authorities it trusts, a PEM file
	// (empty — the platform's store)
	ibString m_strAddress;
	ibString m_strTrusted;

	// FILE ENTRY
	ibString m_strFile;

	// SERVER ENTRY — a file base on a DBMS server (PostgreSQL)
	ibString m_strServer;
	ibString m_strPort;
	ibString m_strDatabase;
	ibString m_strUser;
	ibString m_strPassword;

	// IB ENTRY
	ibString m_strIBUser;
	ibString m_strIBPassword;

	//LOCALE
	ibString m_strLocale;

	// THE ASSISTANT'S PORT FOR THIS RUN (--mcp-port); 0 — as its settings say (ibMcpServer::GetSettings)
	unsigned short m_mcpPort = 0;
};

// THE APPLICATION INSTANCE as the copied windows reach the base's parts through it — the server's: asked of their
// schemas.
class FRMCLIENT_API ibApplicationInstance {
public:
	// The person's assistant access (frmclient/backend/mcp/mcpServer.h) — none when they may not ask for it.
	static class ibMcpServer* GetMcpServer();
	// …as its schema's answer already at hand shows it (a menu item's) — received from it, not asked again.
	static class ibMcpServer* GetMcpServer(const class ibProtocolNode& shown);
	// …and its port closed, the window going. Nothing is asked of the server for it.
	static void StopMcpServer();
};

// ⭐ ONE, frmclient.dll's — every binary of the client reaches the same. An inline variable in this header was one per
// binary on Windows: what the program read from its command line (ibAppClient, compiled into the program) went into
// the program's, who the login let in (ibFrontendMainFrame, in the DLL) into the DLL's, and the debug run (the
// program's RunApplication) asked for the login again (2026-12-18).
extern FRMCLIENT_API ibApplicationData s_appData;
inline ibApplicationData* const appData = &s_appData;

inline const ibMetaData* const activeMetaData = nullptr;

#endif
