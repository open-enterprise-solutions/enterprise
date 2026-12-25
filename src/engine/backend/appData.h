#ifndef __APP_DATA_H__
#define __APP_DATA_H__

#include "backend/appDataCtorToken.h"

#include <atomic>
#include <concepts>   // std::derived_from — the session class CreateSession builds
#include <functional>
#include <iosfwd>     // std::istream / std::ostream - a backup read and written
#include <memory>
#include <string>
#include <type_traits>
#include <unordered_map>

#include "backend/backend_core.h"
// Session ownership is part of appData's public surface: CreateSession
// hands out an ibSessionHolder. Safe to include here — sessionHolder.h
// only forward-declares ibSession, so it does not pull session.h (which
// includes this header) back in.
#include "backend/session/sessionHolder.h"

#define appData				(ibApplicationInstance::Get())

#define appDataDestroy()	(ibApplicationInstance::DestroyAppDataEnv())

#define db_query  (ibApplicationInstance::GetDatabaseLayer())

// Queryable-source factory — the L4 query engine resolves a source namespace
// (Catalog / Document / a plugin / an external DB) to a queryable through it.
// POINTER (nullptr pre-appData / post-appData), like GetLockManager; null-check it.
#define query_sources (ibApplicationInstance::GetQueryableFactory())

// Audit + trace logger. One per process, lifetime managed by
// ibApplicationInstance. Resolves to nullptr before Init / after Destroy.
#define ibLog     (ibApplicationInstance::GetLogger())

// HOW THE PROCESS HOLDS ITS BASES — and nothing else. Whether a session designs the application or runs the
// application is the session's (ibSessionKind): a file base has its studio, its runtime, its jobs exactly as a
// server does. A number on disk (sys_session's appMode): never renumbered; 1, 2, 3 and 5 were the launcher (on the
// core alone since 2026-12-14), the studio, the runtime and the web runtime, and are not taken again.
enum ibRunMode {
	eUNKNOWN_MODE  = 0,   // nobody said — the default; a base is not opened with it (ibApplicationHost::Ensure throws)
	eSERVER_MODE   = 4,   // a server: holds bases for other people's clients, as its settings say (the application server)
	eFILE_MODE     = 6,   // a file base: holds its base itself, in its own process (fileserver, in a thin client or the web server)
	eSANDBOX_MODE  = 7,   // a sandbox: opens a base, runs, closes (codeRunner)
};

//////////////////////////////////////////////////////////////////
#define _app_start_default_flag 0x0000
#define _app_start_create_debug_server_flag 0x0080
//////////////////////////////////////////////////////////////////

class BACKEND_API ibDatabaseLayer;
class BACKEND_API ibSession;
class ibHelpService;  // defined in core/syntaxHelper/helpService.h

enum class ibSessionKind : int;   // defined in backend/session/session.h

// ibSessionSnapshot — cluster-wide sys_session snapshot — moved to
// backend/session/sessionSnapshot.h. Producer is ibSessionRegistry's
// JobRefreshSnapshot; consumers (studio Active Users dialog) read
// it through ibApplicationInstance::GetSessionRegistry()->GetClusterSnapshot().

#pragma region user
// ibUserInfo lives in backend/userInfo.h so ibSession can reach it
// without pulling all of appData.h. Carries the full record plus
// nested Brief projection for table-wide listings (replaces the
// historical ibApplicationDataShortUserInfo).
#include "backend/userInfo.h"
#pragma endregion

// ⭐ WHAT OPENING A BASE NEEDS — a shape rather than a growing argument list (Max, 2026-10-01): the opener
// fills what it knows and the rest keeps its default; a new field is one edit, not one per caller. A base's
// own settings are not here: they live in its folder, in infobase.conf (the connections to its DBMS), and the
// process's in backend.conf.
// THE TYPE SAYS HOW THE PROCESS HOLDS THE BASE — a file base (ibFileInstanceRequest) or a server
// (ibServerInstanceRequest). What each session works in is said when it is created (CreateSession).
struct BACKEND_API ibInstanceRequest {
	// The base's name in the journal; empty — its folder's (Firebird), its database's (PostgreSQL). A server's:
	// the base's group in server.conf.
	ibString  m_name;
	ibString  m_locale;      // empty — the process's

	// _app_start_* — read as the base's application is made, at its opening (the debug server comes up with it).
	int       m_loadMetadataFlags = _app_start_default_flag;
};

// WHERE A BASE LIVES — a Firebird base in its folder, or a PostgreSQL one on the server named.
struct BACKEND_API ibInstanceStorage {
	// The base's folder — its journal and its infobase.conf, and a Firebird base's sys.fdb. A PostgreSQL base's may
	// be left empty — the user's local data, as before.
	ibString  m_directory;
	// A PostgreSQL base — on the server named; no server — the base is the folder's sys.fdb (Firebird).
	ibString  m_server;
	ibString  m_port;
	ibString  m_user;        // the DBMS's
	ibString  m_password;
	ibString  m_database;
};

// A FILE BASE — the process holds it itself, and its opener says where it lives.
struct BACKEND_API ibFileInstanceRequest : ibInstanceRequest, ibInstanceStorage {
	// A base not made yet is made — its tables, its settings file: the studio's opening. Otherwise a base with
	// nothing in it is refused. A server makes none.
	bool      m_create = false;
};

// A SERVER — started from its settings: it reads where the base lives itself, from the base's group (m_name) in
// server.conf of its folder. Nobody hands it a DBMS.
struct BACKEND_API ibServerInstanceRequest : ibInstanceRequest {
	ibString  m_folder;      // the server folder — server.conf and server.key in it
};

// ONE BASE. A process holds one (every host of today) or several (the application server); the set and what belongs
// to the process rather than to a base live in ibApplicationHost (appHost.h). docs/private/multi-base-process.md
class BACKEND_API ibApplicationInstance {

	// host — the process that holds it (ibApplicationHost): the top of the chain session → registry →
	// base → host.
	ibApplicationInstance(class ibApplicationHost* host, ibRunMode runMode);

	// Opening a base held as `runMode` says: its database — a Firebird folder or a PostgreSQL server, as `storage`
	// says — and then the road below. `create` — a base not made yet is made.
	static ibApplicationInstance* Open(ibRunMode runMode, const ibInstanceRequest& request,
		const ibInstanceStorage& storage, bool create);
	// The one road a base comes up by once its database is open, a file base and a server base alike (the
	// pool, the tables, the locale, the journal, the jobs): the base it now is, or null — refused or thrown, it
	// is closed again. `folder` keeps its infobase.conf; `request` says the locale.
	static ibApplicationInstance* Open(std::unique_ptr<ibApplicationInstance> opening,
		std::shared_ptr<class ibDatabaseLayer> db, const ibString& folder, const ibInstanceRequest& request, bool create);

	// Its teardown, in order — run by its owner while it is still listed (ibApplicationHost::Close), before it
	// is freed. Idempotent: the destructor runs it again over the empty shell.
	void Close();
	friend class ibApplicationHost;

public:

	class ibApplicationHost* GetHost() const { return m_host; }

	virtual ~ibApplicationInstance();

	// THE CURRENT BASE — THROUGH THE SESSION: the base of the session this thread works for (ibSession::Current),
	// else the base the thread is bound to (ibApplicationInstanceScope — the thread that opened it, a base's own
	// service thread). There is no global one. Null while the process holds no base. A thread that has neither:
	// an exception — or null when it is not `required` (a destructor, a teardown path: they must not throw).
	static ibApplicationInstance* Get(bool required = true);


	///////////////////////////////////////////////////////////////////////////
	static bool CreateAppDataEnv(ibRunMode runMode = ibRunMode::eUNKNOWN_MODE);
	///////////////////////////////////////////////////////////////////////////

	// Open a base and ADD it to the process's set — answering the base itself, or null when it did not open (a
	// base that fails half-way closes itself, never the others). A host that opens once holds a set of one.
	// The request's type is the run mode: a file base, a server.
	static ibApplicationInstance* CreateAppDataEnv(const ibFileInstanceRequest& request);
	static ibApplicationInstance* CreateAppDataEnv(const ibServerInstanceRequest& request);

	static bool SetLocaleAppDataEnv(const ibString& strLocale = ibT(""));

	// Every base this process holds, newest first, and the process with them.
	static bool DestroyAppDataEnv();
	// …or one of them — the process and the other bases stay.
	static bool DestroyAppDataEnv(ibApplicationInstance* applicationInstance);
	///////////////////////////////////////////////////////////////////////////

	// ------------------------------------------------------------------
	// Phased startup — split of Connect(). Apps compose:
	//
	//   CreateSession()     → holder in hand, row visible in sys_session,
	//                         registry policies fire (StudioExclusive).
	//   holder->Open(u, p)  → Attach with creds (+ dialog fallback).
	//   new Frame(std::move(holder))  → the window takes ownership.
	//   frame->Show()       → runtime start + the window's own AllowRun.
	//
	// A failed Open keeps the row visible (user sees "login in progress"
	// in admin) until the holder is dropped — and dropping it is what
	// removes the row. Retry loops call Open again on the same holder.
	// ------------------------------------------------------------------

	// Phase 1: registry session — anonymous Connect (no creds yet).
	// Row inserted in sys_session immediately so admin / policies see
	// "someone is logging in". StudioExclusivePolicy (etc.) fire
	// here before any auth.
	//
	// Returns OWNERSHIP, not a pointer. Nothing in this codebase hands out
	// a bare live session: whoever calls this holds the session's life in
	// its hands until it moves the holder into a real owner (a frame), and
	// an empty holder is the failure case (policy veto, duplicate id).
	// `kind` — what the session is (the server's own login, the studio's window…); Unknown unless said.
	ibSessionHolder CreateSession(ibSessionKind kind = ibSessionKind{});

	// Typed overload of CreateSession. The caller (enterprise/mainApp.cpp,
	// designer/mainApp.cpp, web code) picks the concrete derived session
	// class (ibGUISession on desktop, ibWebClientSession per web tab, …).
	// Template bodies live in backend/session/sessionRegistry.h (callers
	// that instantiate the typed overload include it) so the registry's
	// CreateSessionOfKind is visible at instantiation.
	// Flow:
	//   1. m_sessionRegistry->CreateSessionOfKind runs
	//      EnsureStartedForCreateSession + Connect(req) under a factory
	//      that builds SessionT instead of the plain base, of the kind said.
	//   2. The holder comes back to the caller, which moves it into the
	//      window it builds. An empty holder means Connect failed.
	template<std::derived_from<ibSession> SessionT>
	ibSessionHolder CreateSession(ibSessionKind kind = ibSessionKind{});

	// A visitor's session — a wes tab (WebClient), a client of the protocol (Workspace, Studio). Caller
	// supplies the kind, independent of process run mode, the guid it already knows the visitor by (used as
	// sys_session.session PK + the registry's session id — one identifier across cookie / SessionManager /
	// sys_session row) and the listener address ("host:port", surfaced in admin UI).
	// Server() is auto-populated by the registry — it tracks the most
	// recent WebServer-kind session in the process and attaches subsequent
	// non-server sessions to it. Single-session apps never register a
	// WebServer session so their Server() stays null.
	template<std::derived_from<ibSession> SessionT>
	ibSessionHolder CreateSession(ibSessionKind kind,
	                              const ibString& presetGuid,
	                              const ibString& address);

private:
	// Register the session-lifecycle event listeners that drive
	// metadata + per-session runtime bring-up/teardown. Called once
	// from the ctor — listeners stay live for the appData's lifetime.
	void WireSessionEvents();
public:

	// Returns the connection the current thread should use for
	// database work. Resolution order:
	//   1. Thread-local active-TX connection (pool-tracked) — while a
	//      transaction is open, every db_query access on this thread
	//      must land on the same conn.
	//   2. Thread-local current connection set by the innermost live
	//      ibConnectionScope on this thread.
	//   3. Process-wide m_db — the legacy single shared connection
	//      held directly by ibApplicationInstance. Unchanged fallback
	//      for code that hasn't been migrated to ibConnectionScope.
	//
	// This is what the `db_query` macro expands to. Defined out-of-
	// line in appData.cpp; the TL slots themselves live on
	// ibConnectionPool (see connectionPool.h).
	static std::shared_ptr<ibDatabaseLayer> GetDatabaseLayer();

	// The L4 query-engine source factory (query/queryableFactory.h) — OWNED by appData,
	// mirroring GetLockManager (nullptr pre-appData / post-appData; no static of its own).
	// Its descriptor CONTENTS are registered on metadata open and dropped on close; the
	// factory object lives with appData. Reached via the `query_sources` macro. Present
	// even with no metadata (external sources still resolve).
	static class ibQueryableFactory* GetQueryableFactory() { return GetQueryableFactory(Get()); }
	static class ibQueryableFactory* GetQueryableFactory(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_queryableFactory.get() : nullptr;
	}

	// Process-wide connection pool — the sole owner of every live
	// ibDatabaseLayer. Pool holds the master (opened at Init) as
	// m_source and lazily clones up to maxSize on demand. Init/
	// Shutdown are driven by CreateFile/Server AppDataEnv and
	// DestroyAppDataEnv respectively. Borrowed pointer — lifetime
	// tied to ibApplicationInstance; never null while the base is alive.
	static class ibConnectionPool* GetConnectionPool() { return GetConnectionPool(Get()); }
	static class ibConnectionPool* GetConnectionPool(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_connectionPool.get() : nullptr;
	}

#pragma region execute
	// RunApplication overloads spawn any OES bin (enterprise / studio /
	// appserver / codeRunner / webserver). Connection flags are
	// emitted in unified `--flag=value` form which every bin's parser
	// accepts.
	// useManifest=true starts the web server (ibStartWebServer): it
	// publishes this file base, and `page` is given its address - the caller
	// opens it, a browser being a window's (the engine opens none).
	// Returns pid.
	long RunApplication(const ibString& strAppName,
		bool searchDebug = true,
		bool useManifest = false,
		ibString* page = nullptr) const;
	long RunApplication(const ibString& strAppName,
		const ibString& strUserName,
		const ibString& strUserPassword,
		bool searchDebug = true,
		bool useManifest = false,
		ibString* page = nullptr) const;
#pragma endregion

	ibRunMode GetAppMode() const { return m_runMode; }

	// THE STUDIO'S WORK, OR THE WORKSPACE'S — asked of the session doing it, not of the process: a studio and a
	// workspace live in one application server side by side. A session nobody sits at and a thread
	// without a session go by the process's own session (appData.cpp).
	bool StudioMode() const;
	bool WorkspaceMode() const;
	// What the process itself is: the application server.
	bool ServiceMode() const;

	inline ibString GetRunModeDescr(const ibRunMode& mode) const {
		switch (mode)
		{
		case eUNKNOWN_MODE:
			return ibEmptyString;
		case eSERVER_MODE:
			return _("Application server");
		case eFILE_MODE:
			return _("File base");
		case eSANDBOX_MODE:
			return _("Sandbox");
		}
		return ibEmptyString;
	}

	inline ibString GetRunModeDescr() const { return GetRunModeDescr(m_runMode); }

	// The credential check — the search a login is: looks up the user, verifies the password (PBKDF2, re-hashed when
	// below policy via NeedsRehash), fills `outInfo` on success and journals the answer; it does NOT touch any session.
	// An empty name is open access only when the user list was read and is empty, on every host (outInfo stays
	// empty). False is the name or the password and nothing else: a list or a user that could not be read raises, its
	// reason said. A session is let in by ibSessionRegistry::Attach, which asks this.
	bool AuthenticateUser(const ibString& strUserName,
	                      const ibString& strUserPassword,
	                      ibUserInfo& outInfo);

	// Process-wide single-user (monopoly) mode — true when any session
	// currently holds it. Facade over ibSessionRegistry; out-of-line so
	// this header doesn't have to pull sessionRegistry.h.
	bool SingleUserMode() const;

	// User-identity accessors — read from the current thread's `ibSession`
	// (per-cookie on web, main user session on desktop). Without an active
	// ibSessionScope the readers see an empty/unauthenticated state — used
	// only by pre-auth bootstrap and standalone tools (codeRunner).
	const ibString& GetUserName()     const;
	const ibString& GetUserPassword() const;
	const ibUserInfo& GetUserInfo() const;

	const ibString& GetComputerName() const { return m_strComputer; }

	// The base's name, as its opening request gave it (ibInstanceRequest::m_name) — else the directory of a
	// file base or the name of a server one. Read by the journal.
	const ibString& GetInstanceName() const { return m_strInstance; }
	const ibString& GetFile() const { return m_strFile; } // a Firebird base's folder (VCS working copy root)
	// The base's lock file, every process of the base holding it (ibLockFile): `sys.locks` in the file base's folder,
	// else in the server base's own (m_strDirLocal), else — a base with no folder, a test's — a file of this process
	// in the system's temporary folder.
	ibString ResolveLockFile() const;

	// The base's locale where it names one, else the PROCESS's (ibApplicationHost).
	ibString GetLocale() const;
	// The words its threads speak (core/localization/dictionary.h): null — the process's.
	const ibDictionary* GetDictionary() const { return m_dictionary; }
	// ⭐ THE BASE'S FORMAT (sys_format): the number its stored shapes answer to, read as it opens and as it reads a
	// publication. An older one than this platform writes (kBaseFormatVersion) is the base's to keep until an update of
	// its application brings it up (UpgradeFormat): what is read and written in it meanwhile is read and written in its
	// format, so the platform that wrote it opens it still.
	unsigned int GetFormatVersion() const { return m_formatVersion; }

#pragma region session

	// Cluster-wide sys_session snapshot — readers go through
	// ibApplicationInstance::GetSessionRegistry()->GetClusterSnapshot()
	// directly (the accessor returns nullptr pre-appData / post-appData;
	// callers MUST null-check). Snapshot type ibSessionSnapshot lives
	// in backend/session/sessionSnapshot.h.

	// Plugins are loaded once for the PROCESS (ibApplicationHost); asked here so its readers need not know that.
	class ibPluginManager* GetPluginManager() const;

#pragma endregion

	// The user's roles, each carrying WHAT IT IS: the id and how to combine it
	// (ibRoleCompositionMode). Both travel together in the sys_user row, so nothing here resolves
	// anything — the membership already says how it is to be compared.
	const std::vector<ibUserInfo::ibUserRole>& GetUserRoleArray() const;

#pragma region language

	ibString GetUserLanguageCode() const;

#pragma endregion

	// Process-level force-exit machinery (m_forceExit, ForceExit,
	// IsForceExit, SetProcessExitHook) was removed — force-exit is now
	// per-session. ibSession::Close(true) sets the session's flag and
	// closes its window without asking; each kind knows what its window
	// is (desktop main frame, web tab, nothing at all on headless). The
	// interpreter loop checks the session's flag, not a global one.
	//
	// wes-specific concern: when the wes process needs to shut down on
	// signal (Ctrl+C, console close), main.cpp wires that path
	// directly — no longer through this class.

	// User-record DB I/O lives on ibUserInfo as static factories
	// (see backend/userInfo.h). ibApplicationInstance is no longer the
	// gateway to sys_user — call sites use ibUserInfo::Read /
	// ibUserInfo::Save directly.

#pragma region database

	bool LoadDatabase(const ibString& strFullPath);
	bool SaveDatabase(const ibString& strFullPath);

	// The same, over a stream — a file of the session's temporary storage, which a client uploaded or takes down
	// (ibTempFileReader / ibTempFileWriter). The stream is the caller's to close.
	bool LoadDatabase(std::istream& stream);
	bool SaveDatabase(std::ostream& stream);

	bool ClearDatabase();

#pragma endregion 

	ibString GetDatabaseDescription() const;

private:

	// Buffer-level user-table export / import. Per-record serialization
	// lives on ibUserInfo (Serialize / Deserialize); these methods just
	// drive the iteration over the sys_user table.
	bool LoadUserInfoFromBuffer(ibMemoryBuffer& buffer);
	bool SaveUserInfoToBuffer(ibMemoryBuffer& buffer) const;

	static bool TableAlreadyCreated();
	// sys_format — the base's stamp (ibFormatStamp, core/build.h): the number its stored shapes answer to
	// (kBaseFormatVersion), the platform that made it and the one that brought it there. A new base is born with it; an
	// existing one is read as it opens and kept as it is (ReadFormat), and brought up by an update of its application
	// (UpgradeFormat). See docs/private/format-freeze.md.
	static void CreateTableFormat(const class ibFormatStamp& created);
	static void CreateTableUser();
	static void CreateTableSession();
#ifdef OES_TESTING
	friend struct FormatSchemaAccess; // the base format test makes and opens sys_format as the opening does
	friend struct JobSchemaAccess;    // the job runtime test writes job settings into a base it made
	friend struct FileSchemaAccess;   // the file request test keeps a session's files in a base it made
	friend struct SettingsSchemaAccess;   // the full-text search test keeps its mode in a base it made itself
#endif
	// sys_job — the shared last-run clock for scheduled jobs and their settings (active / schedule).
	static void CreateTableJob();
	// sys_settings — one row per saved setting, addressed by category + object + name + user. See
	// backend/settings/settingsStorage.h.
	static void CreateTableSettings();
	// sys_file — the sessions' temporary files, in parts. See backend/temp/tempStorage.h.
	static void CreateTableFile();
	// sys_bytecode_cache — the compiled modules, keyed by the application's digest. See byteCodeCache.h.
	static void CreateTableBytecodeCache();

	static bool ClearTableUser();

private:

	class ibApplicationHost* const m_host;

	ibRunMode m_runMode;
	ibString m_strComputer;

	// The name a person calls this base by — written before every journal line about it. Declared before the
	// subsystems below so it dies after them: they still write lines while they are destroyed, and those lines
	// ask for it.
	ibString m_strInstance;

	// The words of the locale the base names (sys_settings, Regional — no user), read once as it opens; null —
	// it names none, and its threads speak the process's language. The set is the process's (ibDictionary
	// keeps one per language), so nothing here dies with the base.
	const ibDictionary* m_dictionary = nullptr;

	// The base's format — GetFormatVersion.
	std::atomic<unsigned int> m_formatVersion{ 0 };

	// Subsystem ownership — order below is THE teardown contract.
	// C++ destroys members in reverse declaration order, so the last
	// field declared dies first; Close() calls the business-level hooks
	// (Stop / UnloadAll / OnDestroy / Shutdown) and then releases the
	// fields itself in that same order, each one null before it dies.
	//
	// Destruction order (top of stack = destroyed first):
	//   1. m_activeMetaData   — OnDestroy already ran above; the base
	//                            lets its reference go BEFORE pool /
	//                            registry, and the polymorphic dtor
	//                            (Storage→Application→File→Base) runs
	//                            with the LAST holder: here, for the
	//                            sessions let theirs go as they left.
	//   2. m_sessionRegistry  — Stop() already drained workers; dtor
	//                            cleans up the session vector. Session
	//                            destructors may still want pool.
	//   3. m_logger           — own SQLite handle, no external deps;
	//                            placed here so its writer thread joins
	//                            while everything below is still alive
	//                            for the rare audit-on-shutdown row.
	//   4. m_lockManager      — no external deps.
	//   5. m_connectionPool   — last to die. Holds the master DB layer
	//                            that every other subsystem might want
	//                            during their own destruction.
	//
	// Declared in REVERSE of the above (first declared = last destroyed):

	// Connection pool — the sole owner of every ibDatabaseLayer in
	// the process. Master (opened at Init) plus lazy clones up to
	// maxSize. `db_query` / GetDatabaseLayer resolve through the
	// pool; ibApplicationInstance keeps no direct DB handle of its own.
	std::unique_ptr<class ibConnectionPool> m_connectionPool;

	// Long-held pessimistic lock coordinator (the base's lock file, ResolveLockFile). No
	// external dependencies on teardown.
	std::unique_ptr<class ibLockManager> m_lockManager;

	// L4 query-engine source factory (descriptors of how to create queryables).
	// No external deps on teardown; its descriptor contents follow the metadata
	// open/close lifecycle, the object itself lives with appData.
	std::unique_ptr<class ibQueryableFactory> m_queryableFactory;

	// Audit + trace logger. Owns its own SQLite handle (not the pool's).
	// Built after the DB + connection pool are live; declared here so
	// it's destroyed before the registry — its writer thread joins in
	// the dtor and rare "log on close" rows still land before flush.
	std::unique_ptr<class ibLogger> m_logger;

	// Session manager (registry). Owned here — created in ctor, destroyed
	// in dtor. Single coordinator pattern: appData owns the registry,
	// the connection pool, the lock manager — everything of this base
	// lives only for the duration of the base. No subsystem
	// has its own static `Instance()`; readers go through the static
	// accessors below, which return nullptr pre-appData and post-appData
	// (no AV, no hidden assert in Release).
	std::unique_ptr<class ibSessionRegistry> m_sessionRegistry;

	// Scheduled + background work. Declared AFTER the registry on purpose:
	// destruction runs in reverse declaration order, and the manager holds
	// session holders whose release goes through the registry — so it must
	// die while the registry is still up. Its own Stop() waits for in-flight
	// runs first, so no worker is left holding a session being dropped.
	std::unique_ptr<class ibJobManager> m_jobManager;

	// Saved settings (sys_settings). No external deps on teardown — every call
	// opens its own builder — so its position among the others is free; it stands
	// here because it is read at the same moments jobs are: while a base is open.
	std::unique_ptr<class ibSettingsStorage> m_settingsStorage;

	// The sessions' temporary files (sys_file). Its own connection, taken from the pool above and given
	// back when the pool shuts down — the lock manager's arrangement, for the lock manager's reason.
	std::unique_ptr<class ibTempStorage> m_tempStorage;

	// What the base answers on a web server (sys_settings, Web — no user — and the sessions' own). Reads and writes
	// through the settings storage and the lock manager above, so it dies before them.
	std::unique_ptr<class ibServedAddressRegistry> m_servedAddressRegistry;

	// …and who signs in at its assistant address (sys_settings, Web — no user): through the same storage and locks.
	std::unique_ptr<class ibOAuthServer> m_oauthServer;

	// The debugger — the base's, not an application's: an update replaces the active application while sessions
	// still work in the one before, and the debugger serves both (it checks a studio against the active one). Made
	// with the active application (CreateActiveMetaData), gone before it (Close).
	std::unique_ptr<class ibDebuggerServer> m_debugServer;

	// ⭐ THE ACTIVE APPLICATION — held FOR THE SESSIONS STILL TO COME (Max, 2026-10-06: *"the active metadata
	// holds for new sessions"*). A session let in takes its own reference to it (ibSession::GetMetaData, +1) and
	// works in that one for its whole life, so an update that puts another one here leaves every working session
	// in the application it came in with; the old one goes with the last of them. A shared_ptr, swapped under the
	// process's lock (ReplaceActiveMetaData).
	// The application's — `ibMetaDataApplication`, loaded and run as the base opens (CreateActiveMetaData),
	// before anybody comes in. A studio's session works in an application of its own, held by it alone
	// (ibSession::AcquireMetaData). nullptr in codeRunner (no DB-backed metadata). Declared last so
	// reverse-order destruction lets it go first — OnDestroy ran already in the dtor above.
	std::shared_ptr<class ibMetaDataApplicationBase> m_activeMetaData;

public:
	// Static accessor — returns nullptr when no appData is alive.
	// Mirrors GetConnectionPool's shape. Callers MUST null-check; the
	// signature documents the precondition that this can come up empty.
	// Hot path: backend code that already has an `appData` pointer in
	// scope can short-circuit to `appData->m_sessionRegistry.get()`
	// through the private field — but the public surface is one entry.
	//
	// ⭐ EVERY ACCESSOR HAS TWO FORMS — the CURRENT base's (through the session: Get) and the base NAMED as an
	// argument, for a subsystem that knows its owner and must not ask which base is current: the registry,
	// the job manager, the MCP server, the metadata and the debugger it owns (multi-base-process.md).
	static class ibSessionRegistry* GetSessionRegistry() { return GetSessionRegistry(Get()); }
	static class ibSessionRegistry* GetSessionRegistry(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_sessionRegistry.get() : nullptr;
	}

	// Returns nullptr when no appData is alive. Replaces the historical
	// `ibLockManager::Instance()` Meyers singleton — same nullable shape
	// as the other subsystem accessors.
	static class ibLockManager* GetLockManager() { return GetLockManager(Get()); }
	static class ibLockManager* GetLockManager(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_lockManager.get() : nullptr;
	}

	// Syntax-helper corpus service — the PROCESS's (ibApplicationHost). Null
	// before the locale is settled (the service is constructed there) and
	// after DestroyAppDataEnv. Callers MUST null-check.
	static class ibHelpService* GetHelpService();

	// Active application metadata accessor — the application this thread works in: its session's own, else the
	// one its scope holds, else the base's active one (held for the sessions to come). nullptr in codeRunner;
	// nullptr while the base is still opening. The legacy `activeMetaData` macro
	// redirects to `appEnv::ActiveMetaData()` which calls this. Whoever works in it holds `shared_from_this()`.
	static class ibMetaDataApplicationBase* GetActiveMetaData() { return GetActiveMetaData(Get()); }
	static class ibMetaDataApplicationBase* GetActiveMetaData(const ibApplicationInstance* applicationInstance);

	// The active application replaced — the base reads what the database now publishes, as its own (the studio's
	// apply asks it to, and the session manager's sweep when another process of the base published; the studio's
	// copy is the studio's), and says which it read to the base's other processes. The sessions working in the old
	// one keep it; it goes with the last of them. False when the database's copy could not be read: the old one stays.
	bool ReplaceActiveMetaData();

	// Fabric — the application the base runs, put in m_activeMetaData, loaded and run: the base's opening
	// makes it, before any session is let in. Returns false if OnInitialize or the run failed.
	// Replaces the historical `ibMetaDataApplicationBase::Initialize` static.
	static bool CreateActiveMetaData(ibApplicationInstance* applicationInstance, int flags);
	// (Its tear-down is the base's own Close: OnDestroy, then the base's reference let go — the last holder closes it.)

	// The base's stamp as its row says it (sys_format), nothing written — read as it opens, as it reads a publication and
	// as a session is added to it (a newer platform's refused by ibFormatStamp::Check).
	static class ibFormatStamp ReadFormat();
	// The base brought up to the format this platform writes (sys_format) — by an update of its application, the one act
	// that changes what the base is: inside its transaction, before its structure is changed. Never as the base opens.
	// Returns the format the base was in.
	static unsigned int UpgradeFormat();

	// Audit + trace logger. Created during CreateFile/Server AppDataEnv
	// once the DB is open + the connection pool is initialised; destroyed
	// at the top of ~ibApplicationInstance before the registry stops, so
	// teardown writes still find a live sink. Returns nullptr if logger
	// initialisation failed (disk full, no write permission on log dir);
	// callers must null-check.
	static class ibLogger* GetLogger() { return GetLogger(Get()); }
	static class ibLogger* GetLogger(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_logger.get() : nullptr;
	}

	// (The technology journal is deliberately NOT here. It lives ABOVE application data — opened by
	// ibCrashGuard::Install, before a database is chosen or a session made — and `ibJournalInfo(...)` is
	// declared in backend_core.h, so every file already has it. An accessor here would be a
	// middleman that adds nothing and suggests an ownership that does not exist.
	// See backend/diagnostics/journal.h.)

	// Job manager — the schedule and the sessions behind scheduled /
	// background work. Same nullptr-before-and-after contract as the
	// accessors above. See backend/job/jobManager.h and docs/private/job-manager.md.
	static class ibJobManager* GetJobManager() { return GetJobManager(Get()); }
	static class ibJobManager* GetJobManager(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_jobManager.get() : nullptr;
	}

	// Saved settings — the two doors a caller wants are Save / Restore on the
	// storage itself. Same nullptr-before-and-after contract as the accessors
	// above. See backend/settings/settingsStorage.h.
	static class ibSettingsStorage* GetSettingsStorage() { return GetSettingsStorage(Get()); }
	static class ibSettingsStorage* GetSettingsStorage(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_settingsStorage.get() : nullptr;
	}

	// The addresses the base answers on a web server. Same nullptr-before-and-after contract.
	// See backend/served/servedAddressRegistry.h.
	static class ibServedAddressRegistry* GetServedAddressRegistry() { return GetServedAddressRegistry(Get()); }
	static class ibServedAddressRegistry* GetServedAddressRegistry(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_servedAddressRegistry.get() : nullptr;
	}

	// The authorization server of its assistant address. Same nullptr-before-and-after contract.
	// See backend/served/oauthServer.h.
	static class ibOAuthServer* GetOAuthServer(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_oauthServer.get() : nullptr;
	}

	// The sessions' temporary files. Same nullptr-before-and-after contract. See backend/temp/tempStorage.h.
	static class ibTempStorage* GetTempStorage(const ibApplicationInstance* applicationInstance) {
		return applicationInstance != nullptr ? applicationInstance->m_tempStorage.get() : nullptr;
	}

private:

	// …the replacement itself — the one handed in put in m_activeMetaData, the one before let go; the public
	// ReplaceActiveMetaData() hands in what it read from the database, a test — an application made in memory.
	void ReplaceActiveMetaData(std::shared_ptr<class ibMetaDataApplicationBase> metaData);
#ifdef OES_TESTING
	friend struct ActiveMetaDataAccess;
#endif

	// Build the absolute path for the .olg directory:
	//   - a Firebird base   → <m_strFile>/oeslog
	//   - a PostgreSQL base → <m_strDirLocal>/oeslog when the opener named the base's folder,
	//                         else <wxStandardPaths::GetUserLocalDataDir>/OES/<server>_<db>/logs
	// Called from the opening once the base's fields are set.
	ibString ResolveLogDir() const;

	// Stand up m_logger using ResolveLogDir(). Failures are swallowed — the
	// process must keep running even if the log dir is not writable.
	void CreateLogger();

	bool m_connected_to_db = false;

	// The flags the base was opened with (ibInstanceRequest) — its application was made by them, and with the
	// debug server up every session let in is debuggable.
	int  m_loadMetadataFlags = _app_start_default_flag;

	// A FIREBIRD BASE — its folder
	ibString m_strFile;

	// A POSTGRESQL BASE — the server named; none — the base is Firebird (ibInstanceStorage says the same)
	ibString m_strServer;
	ibString m_strPort;
	ibString m_strDatabase;

	ibString m_strUser;
	ibString m_strPassword;

	// A PostgreSQL base's own folder on this machine, when its opener keeps one (ibInstanceRequest::m_directory).
	ibString m_strDirLocal;
};

///////////////////////////////////////////////////////////////////////////////
// sys_format — the base's format, one row: what its stored shapes answer to and who wrote it (UpgradeFormat).
#define format_table			ibT("sys_format")
#define user_table				ibT("sys_user")
#define session_table			ibT("sys_session")
#define sequence_table			ibT("sys_sequence")
#define bytecode_cache_table	ibT("sys_bytecode_cache")
// sys_job — one row per scheduled job, holding the LAST RUN as every process on
// this base sees it. Without it each process keeps its own clock and a job runs
// once per process per interval instead of once per interval.
#define job_table				ibT("sys_job")
// sys_settings — one row per saved setting: a packed runtime value under an
// address of category + object + name + user. What a person arranged survives
// the form that arranged it. See backend/settings/settingsStorage.h.
#define settings_table			ibT("sys_settings")
// sys_file — the sessions' temporary files: one row per PART of a file (its header first), owned by a
// session and gone with it. See backend/temp/tempStorage.h.
#define file_table				ibT("sys_file")
// The full-text index (backend/fullTextSearch/fullTextIndex.h): the dictionary of the words it holds, one row per
// word, record and attribute, and one row per metaobject the index was built for.
#define search_word_table		ibT("sys_search_word")
#define search_entry_table		ibT("sys_search_entry")
#define search_state_table		ibT("sys_search_state")
///////////////////////////////////////////////////////////////////////////////

#endif
