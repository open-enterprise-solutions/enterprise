////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko, wxFormBuider
//	Description : app info
////////////////////////////////////////////////////////////////////////////

#include "backend/appData.h"
#include "backend/appHost.h"
#include "core/launchTicket.h"
#include "core/build.h"                // kBaseFormatVersion, ibFormatStamp — the base's sys_format and its archive's

#include <thread>
#include <chrono>
#include <algorithm>
#include <cstdlib>   // getenv — the person's own folder
#include <fstream>   // infobase.conf — written for a new base
#include <sstream>
#include <utility>   // std::exchange — the active application handed over

#include "core/diagnostics/crashGuard.h"   // CurrentPidPortable — a base with no folder keeps its locks by its process
#include "core/fileConfig.h"              // infobase.conf — a base's own settings
#include "core/fileSystem.h"
#include "core/memory/memoryPool.h"   // Drain — the pool's free list handed back at teardown
#include "core/system.h"              // ibHostName — the computer a session is on

#include "backend/session/session.h"
#include "backend/session/sessionRegistry.h"
#include "backend/session/serviceExclusivePolicy.h"   // CanOpen — a base another process holds is refused at open
#include "backend/logger/logger.h"
#include "backend/logger/loggerSweep.h"
#include "backend/lock/lockManager.h"
#include "backend/job/jobManager.h"           // ibJobManager (owned via GetJobManager)
#include "backend/job/platformJobs.h"         // the engine's own jobs, declared when a database opens
#include "backend/settings/settingsStorage.h" // ibSettingsStorage (owned via GetSettingsStorage)
#include "backend/temp/tempStorage.h"         // ibTempStorage (owned via GetTempStorage)
#include "backend/served/oauthServer.h"           // ibOAuthServer (owned via GetOAuthServer)
#include "backend/served/servedAddressRegistry.h" // ibServedAddressRegistry (owned via GetServedAddressRegistry)
#include "backend/debugger/debugServer.h"     // ibDebuggerServer — the base's (m_debugServer)
#include "core/server/serverConfig.h"      // a server reads where its base lives itself

#include "backend/backend_exception.h"        // ibBackendException — a build with no driver says so
#include "backend/utils/passwordHash.hpp"

#include "backend/moduleManager/moduleManager.h"

// databases. The driver headers are INCLUDED UNDER THE SAME GUARD as the code using them,
// and that is load-bearing on MSVC rather than tidiness: these classes are BACKEND_API, i.e.
// __declspec(dllexport) while backend.dll is being built, and an exported class is
// instantiated in FULL by every translation unit that merely sees its definition. So an
// unguarded #include makes this object file demand the driver's whole vtable, constructor and
// destructor even when every use of it is compiled out — which is exactly how a build with
// OES_USE_POSTGRESQL=OFF failed to link (CI, 2026-08-02). SQLite is always embedded, so it
// needs no guard.
#ifdef OES_USE_FIREBIRD
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#include "backend/databaseLayer/firebird/firebirdMaintenanceScheduler.h"   // registered by the startup sequence, not by Open
#endif
#ifdef OES_USE_POSTGRESQL
#include "backend/databaseLayer/postgres/postgresDatabaseLayer.h"
#endif
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/databaseLayer/connectionPool.h"

#include "backend/query/queryableFactory.h"   // ibQueryableFactory (owned via GetQueryableFactory)

// GetDatabaseLayer — trivial delegate. The actual priority chain
// lives inside ibConnectionPool (TX > scope TL > primary). Kept here
// so the db_query macro's target stays stable; legacy call sites
// continue to see ibApplicationInstance::GetDatabaseLayer as the entry
// point even as the pool grows more responsibilities.
std::shared_ptr<ibDatabaseLayer> ibApplicationInstance::GetDatabaseLayer()
{
	return ibConnectionPool::GetDatabaseLayer();
}

// This person's own folder for this program, where wxStandardPaths::GetUserLocalDataDir put it: %LOCALAPPDATA%\<program>
// on Windows, ~/Library/Application Support/<program> on macOS, ~/.<program> elsewhere — the program being the binary's
// name without its extension, as wxApp named itself. Empty when the system has no such folder to say.
static ibString UserLocalDataFolder()
{
	const ibString program = ibTextOf(ibPathOf(ibExecutablePath()).stem());
#ifdef __IBMSW__
	const wchar_t* const root = _wgetenv(L"LOCALAPPDATA");
	return root != nullptr ? ibString(root) + ibFILE_SEP_PATH + program : ibString();
#else
	const char* const home = std::getenv("HOME");
	if (home == nullptr)
		return ibString();
#	ifdef __IBOSX__
	return ibString::FromUTF8(home) + ibT("/Library/Application Support/") + program;
#	else
	return ibString::FromUTF8(home) + ibT("/.") + program;
#	endif
#endif
}

ibString ibApplicationInstance::ResolveLockFile() const
{
	const ibString sep(ibFILE_SEP_PATH);
	if (m_strServer.IsEmpty() && !m_strFile.IsEmpty())
		return m_strFile + sep + ibT("sys.locks");     // beside sys.fdb: every client of the folder opens the same
	if (!m_strServer.IsEmpty() && !m_strDirLocal.IsEmpty())
		return m_strDirLocal + sep + ibT("sys.locks");   // the cluster's folder of the base: every worker of it
	// No folder: nobody else can open this base's locks, so a file of this process's own — one for the base, named by
	// the process and the base's place in it.
	std::error_code error;
	const ibString name = ibString::Format(ibT("oes-%d-%llu.locks"), static_cast<int>(ibCrashGuard::CurrentPidPortable()),
		static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(this)));
	return ibTextOf(std::filesystem::temp_directory_path(error) / ibPathOf(name));
}

ibString ibApplicationInstance::ResolveLogDir() const
{
	const ibString sep(ibFILE_SEP_PATH);
	if (m_strServer.IsEmpty() && !m_strFile.IsEmpty()) {
		// Lives next to sys.fdb — admins see logs alongside the base.
		return m_strFile + sep + ibT("oeslog");
	}
	if (!m_strServer.IsEmpty()) {
		// A server keeps each base in a folder of its own — the journal lives there, beside nothing else
		// (a file base's folder holds the database as well).
		if (!m_strDirLocal.IsEmpty())
			return m_strDirLocal + sep + ibT("oeslog");

		// Per-user persistent location. %TEMP% would be wiped by
		// Windows disk cleanup; %LOCALAPPDATA% survives reboots and
		// "temp-file cleanup". Until compute-server arrives
		// this is the only place a client's journal lives.
		//
		// ⚠ KEYED BY THE SERVER AND THE BASE. The base's name alone collided: two bases called the same on
		// two servers — which one process of several bases may hold at once — wrote one journal.
		const auto sanitised = [](ibString tag) {
			// Path separators in db names would break Mkdir.
			tag.Replace(ibT("\\"), ibT("_"));
			tag.Replace(ibT("/"),  ibT("_"));
			tag.Replace(ibT(":"),  ibT("_"));
			return tag;
		};
		ibString name = m_strDatabase;
		if (name.IsEmpty()) name = m_strServer;
		if (name.IsEmpty()) name = ibT("default");
		const ibString tag = (!m_strServer.IsEmpty() && !m_strDatabase.IsEmpty())
			? sanitised(m_strServer + ibT("_") + m_strDatabase)
			: sanitised(name);

		const ibString root = UserLocalDataFolder() + sep + ibT("OES") + sep;

		return root + tag + sep + ibT("logs");
	}
	return ibEmptyString;
}

void ibApplicationInstance::CreateLogger()
{
	const ibString dir = ResolveLogDir();
	if (dir.IsEmpty()) return;
	try {
		m_logger = std::make_unique<ibLogger>(dir);
	} catch (...) {
		// Best-effort — logger init must not break appData bring-up.
		m_logger.reset();
	}
	// Retention — kick off the daily-sweep thread. Default 90 days.
	// StartDailySweep also runs RunOnce once immediately on entry, so
	// .olg files older than the cutoff are removed before the first
	// 24h tick. Thread is joined inside ~ibLogger.
	if (m_logger) {
		const int retentionDays = 90;
		m_logger->StartDailySweep(retentionDays);
	}
}

//sandbox
#include "metadataApplication.h"

// ibSessionSnapshot moved to backend/session/sessionSnapshot.{h,cpp}
// — implementation lives next to ibSessionRegistry that produces it.

namespace {

// Short label for session.opened / session.closed audit rows. Mirrors
// ibSessionKind values; kept local to appData.cpp because the only
// consumer is the listener wiring below.
ibString DescribeSessionKind(ibSessionKind k) {
	switch (k) {
	case ibSessionKind::Service:       return ibT("Service");
	case ibSessionKind::BackgroundJob: return ibT("BackgroundJob");
	case ibSessionKind::ScheduledJob:  return ibT("ScheduledJob");
	case ibSessionKind::SystemJob:     return ibT("SystemJob");
	case ibSessionKind::Workspace:     return ibT("Workspace");
	case ibSessionKind::Studio:        return ibT("Studio");
	case ibSessionKind::HttpService:   return ibT("HttpService");
	case ibSessionKind::Assistant:     return ibT("Assistant");
	case ibSessionKind::Unknown:       return ibT("Unknown");
	}
	return ibT("Unknown");
}

}   // namespace

///////////////////////////////////////////////////////////////////////////////
//								ibApplicationInstance
///////////////////////////////////////////////////////////////////////////////

ibApplicationInstance* ibApplicationInstance::Get(bool required)
{
	// ⭐⭐ THROUGH THE SESSION (Max, 2026-09-30: `appData = GetSession()->GetAppData()`, `activeMetaData =
	// … ->GetMetaData()`). There is no global current base and no global current application: `appData`
	// and `activeMetaData` are those of the session this thread works for — session → its registry → base.
	if (ibSession* const session = ibSession::Current())
		if (ibApplicationInstance* const applicationInstance = session->GetApplicationInstance())
			return applicationInstance;

	// …a thread with NO session: the base it is bound to — the one it opened (ibApplicationInstanceScope).
	// Thread-local, never global.
	if (ibApplicationInstance* const applicationInstance = ibApplicationInstanceScope::Current())
		return applicationInstance;

	// …and neither: before the first base opens and after the last one closes, nothing. Otherwise this
	// thread named no base, and that is said, not guessed — handing it "the only one" or "the first one" is
	// how a line of one base would land in another.
	if (!required || ibApplicationHost::IsEmpty())
		return nullptr;
	std::wostringstream thread;
	thread << std::this_thread::get_id();
	ibBackendException::Error(_("Thread %s works for no base: it has no session and no base bound to it."),
		ibString(thread.str()));
	return nullptr;
}

ibHelpService* ibApplicationInstance::GetHelpService()
{
	ibApplicationHost* const host = ibApplicationHost::Get();
	return host != nullptr ? host->GetHelpService() : nullptr;
}

ibString ibApplicationInstance::GetLocale() const
{
	if (m_dictionary != nullptr)
		return m_dictionary->GetLanguage();
	ibApplicationHost* const host = ibApplicationHost::Get();
	return host != nullptr ? host->GetLocale() : ibString();
}

ibPluginManager* ibApplicationInstance::GetPluginManager() const
{
	ibApplicationHost* const host = ibApplicationHost::Get();
	return host != nullptr ? host->GetPluginManager() : nullptr;
}

///////////////////////////////////////////////////////////////////////////////

// (The worker pool is the process's — ibApplicationHost, sized by its run mode there.)

// Pick the connection-pool idle floor based on run mode. Sets two
// things at once: how many conns get pre-warmed at Init (so first
// requests don't pay the Open cost), and the floor below which idle
// shrinking won't go.
//
// Baseline = 2 for GUI: one for the session manager's persistent
// write connection (the registry checks it out at Start and never
// returns it), one for the script thread's actual
// UI work. Server modes scale higher because tab counts amplify both
// concurrency and burst rate; pool grows past minIdle up to maxSize
// under load and shrinks back here on idle timeout.
static std::size_t PickConnectionMinIdle(ibRunMode runMode)
{
	switch (runMode) {
	case eSERVER_MODE: return 4;
	default:           return 2;   // a file base / a sandbox
	}
}

// A NEW BASE GETS ITS OWN SETTINGS FILE — infobase.conf in its folder, every key written with its default, so a
// person finds them where the base is and changes them there. Written when the base is created; one that is there
// is never touched. (A note above each key, not after it: an INI value runs to the end of its line.)
static void WriteInfobaseConf(const ibString& folder)
{
	const ibString path = folder + ibFILE_SEP_PATH + ibT("infobase.conf");
	if (folder.IsEmpty() || ibFileExists(path))
		return;
	std::ofstream file(ibPathOf(path));
	file << "; This base's own settings - read when the base is opened.\n"
		"; Connections - connections to its DBMS at most; 0 - the default (backend.conf, else 32).\n"
		"Connections = 0\n";
	file.close();
	if (!file) {
		ibTechJournal::Print(ibJournalMark::Warning, ibT("appdata"),
			ibT("%s cannot be written - the base runs on the defaults"), path);
	}
}

// HOW MANY CONNECTIONS TO ITS DBMS THIS BASE MAY HOLD — the base's own word, infobase.conf in its folder
// (Connections), over the process's default (backend.conf). A base's connections are its own: a PostgreSQL
// base and an MS SQL one are two worlds, so the number lives with each base. A value that cannot be used is
// said, not quietly replaced. Two at least: the registry holds one for its writes, a session needs another.
static std::size_t ReadInfobaseConnections(const ibString& folder, std::size_t byDefault)
{
	const ibString path = folder + ibFILE_SEP_PATH + ibT("infobase.conf");
	if (folder.IsEmpty() || !ibFileExists(path))
		return byDefault;

	return ibApplicationHost::ReadCount(ibFileConfig(path), path, ibT("Connections"), 2, byDefault);
}

// ⭐ ASKED OF THE SESSION DOING THE WORK. A person's session says what it works in, whatever process hosts it — a
// studio and a workspace live in one application server side by side, and a file base has its studio and its
// workspace as a server does.
//
// ⭐⭐ A SESSION NOBODY SITS AT IS IN THE MODE OF THE PERSON IT WORKS FOR. A report's read is rented
// (ibJobTenancy::Tenant) — a job's session hosted by the person's (Server()), reading in their application, their
// language and under their rights, and so in their mode.
//
// ⭐⭐ …AND WITH NOBODY TO ANSWER FOR, A JOB, AN HTTP SERVICE OR AN ASSISTANT FROM OUTSIDE RUNS THE APPLICATION. Each
// has a runtime of its own: the studio is the one kind without (ibValueModuleRuntimeManager::AttachRuntime). The
// first two went by the process's own session instead, and in a file base that is the STUDIO's whenever a studio is
// let in: a report on somebody's page drew its references as the studio writes them,
// `ChartOfCalculationTypesRef.Accruals.Bonus` over a column, and a job's every system function answered nothing
// (Max, 2026-12-08).
//
// What is neither — the server's own login, a thread nobody bound — goes by the process's own session in the base
// (the registry's fallback).
bool ibApplicationInstance::StudioMode() const
{
	if (const ibSession* const session = ibSession::Current()) {
		if (session->GetKind() == ibSessionKind::Studio)
			return true;
		if (session->GetKind() == ibSessionKind::Workspace)
			return false;
		if (const std::shared_ptr<ibSession> host = session->Server()) {
			if (host->GetKind() == ibSessionKind::Studio)
				return true;
			if (host->GetKind() == ibSessionKind::Workspace)
				return false;
		}
		if (IsJobSessionKind(session->GetKind()) || session->GetKind() == ibSessionKind::HttpService
			|| session->GetKind() == ibSessionKind::Assistant)
			return false;
	}
	const ibSession* const own = m_sessionRegistry != nullptr ? m_sessionRegistry->GetFallback() : nullptr;
	return own != nullptr && own->GetKind() == ibSessionKind::Studio;
}

// The same sessions asked, in the same order, as StudioMode.
bool ibApplicationInstance::WorkspaceMode() const
{
	if (const ibSession* const session = ibSession::Current()) {
		if (session->GetKind() == ibSessionKind::Workspace)
			return true;
		if (session->GetKind() == ibSessionKind::Studio)
			return false;
		if (const std::shared_ptr<ibSession> host = session->Server()) {
			if (host->GetKind() == ibSessionKind::Workspace)
				return true;
			if (host->GetKind() == ibSessionKind::Studio)
				return false;
		}
		if (IsJobSessionKind(session->GetKind()) || session->GetKind() == ibSessionKind::HttpService
			|| session->GetKind() == ibSessionKind::Assistant)
			return true;
	}
	const ibSession* const own = m_sessionRegistry != nullptr ? m_sessionRegistry->GetFallback() : nullptr;
	return (own == nullptr || own->GetKind() != ibSessionKind::Studio) && GetActiveMetaData(this) != nullptr;
}

bool ibApplicationInstance::ServiceMode() const
{
	return m_runMode == ibRunMode::eSERVER_MODE;
}

ibApplicationInstance::ibApplicationInstance(ibApplicationHost* host, ibRunMode runMode) :
	m_host(host),
	m_runMode(runMode),
	m_strComputer(ibHostName()),
	// `unique_ptr(new X(...))` rather than `make_unique` — every
	// subsystem ctor takes an `ib::AppDataCtorToken` and `make_unique`
	// isn't a friend of the token. Direct `new X(...)` works because
	// this TU is `ibApplicationInstance`'s and can mint the token.
	//
	// Init order matches the declaration order in appData.h —
	// connectionPool first, activeMetaData last. See the ownership
	// block in the header for the destruction contract that this
	// order encodes.
	//
	// Every token is minted with `this`: the base that makes a subsystem is its owner, and the token says so.
	m_connectionPool(std::unique_ptr<ibConnectionPool>(new ibConnectionPool(ib::AppDataCtorToken{ this }))),
	m_lockManager(std::unique_ptr<ibLockManager>(new ibLockManager(ib::AppDataCtorToken{ this }))),
	m_queryableFactory(std::unique_ptr<ibQueryableFactory>(new ibQueryableFactory(ib::AppDataCtorToken{ this }))),
	m_sessionRegistry(std::unique_ptr<ibSessionRegistry>(new ibSessionRegistry(ib::AppDataCtorToken{ this }))),
	m_jobManager(std::unique_ptr<ibJobManager>(new ibJobManager(ib::AppDataCtorToken{ this }))),
	m_settingsStorage(std::unique_ptr<ibSettingsStorage>(new ibSettingsStorage(ib::AppDataCtorToken{ this }))),
	m_tempStorage(std::unique_ptr<ibTempStorage>(new ibTempStorage(ib::AppDataCtorToken{ this }))),
	m_servedAddressRegistry(std::unique_ptr<ibServedAddressRegistry>(new ibServedAddressRegistry(ib::AppDataCtorToken{ this }))),
	m_oauthServer(std::unique_ptr<ibOAuthServer>(new ibOAuthServer(ib::AppDataCtorToken{ this })))
{
	// (Plugins are the PROCESS's — loaded once by ibApplicationHost, not per base.)

	// Wire session-lifecycle event listeners — drives metadata load on
	// first auth + per-session runtime bring-up + last-auth-out cleanup.
	WireSessionEvents();
}

// Fabric — replaces ibMetaDataApplicationBase::Initialize. The application the base runs, put in
// `m_activeMetaData` for the sessions to come — each takes its own reference — loaded and run. On the application
// data NAMED: the opening passes the base it opens rather than let the thread resolve one.
bool ibApplicationInstance::CreateActiveMetaData(ibApplicationInstance* applicationInstance, int flags)
{
	if (applicationInstance == nullptr)
		return false;
	if (applicationInstance->m_activeMetaData)
		return false;   // already initialised — caller passes a fresh appData

	// The metadata subclass ctors are gated on ib::AppDataCtorToken — this TU is ibApplicationInstance's, so it can
	// mint the token; nobody outside can.
	const std::shared_ptr<ibMetaDataApplicationBase> metaData =
		ibMetaData::MakeShared<ibMetaDataApplication>(ib::AppDataCtorToken{ applicationInstance });

	// In place BEFORE it initialises — its loading asks for `activeMetaData`; the opening thread works in it through
	// a scope meanwhile. The debugger with it: the base's, it stays when an update replaces this one.
	{
		std::lock_guard<std::mutex> lk(ibApplicationHost::s_mutex);
		applicationInstance->m_activeMetaData = metaData;
	}
	applicationInstance->m_debugServer.reset(new ibDebuggerServer(applicationInstance));
	const ibApplicationInstanceScope initialising(applicationInstance);
	return metaData->OnInitialize(flags) && metaData->RunDatabase();
}

ibMetaDataApplicationBase* ibApplicationInstance::GetActiveMetaData(const ibApplicationInstance* applicationInstance)
{
	if (applicationInstance == nullptr)
		return nullptr;
	// The session's own, through its reference…
	if (const ibSession* const session = ibSession::Current())
		if (ibMetaDataApplicationBase* const metaData = session->GetMetaData())
			if (metaData->GetApplicationInstance() == applicationInstance)
				return metaData;
	// …a thread working for the base without a session: the one its scope holds for the length of the work…
	if (ibMetaDataApplicationBase* const metaData = ibApplicationInstanceScope::GetMetaData())
		if (metaData->GetApplicationInstance() == applicationInstance)
			return metaData;
	// …and a thread that said neither — a session being let in or already gone, the thread that opened the base:
	// the base's active one, read under the lock. Whoever works in it beyond this line holds `shared_from_this()`.
	std::lock_guard<std::mutex> lk(ibApplicationHost::s_mutex);
	return applicationInstance->m_activeMetaData.get();
}

namespace {

// THE ROW — a shared row of sys_settings, no user, one well-known object: the digest of the application the base
// publishes (ibMetaData::GetApplicationMD5), as the process that read it from the database wrote it.
ibSettingsKey PublishedKey()
{
	return ibSettingsKey(ibSettingsCategory::Application, ibGuid(ibT("6170706c-6963-6174-696f-6e0000000001")));
}

// …and what it says: empty — nothing was published since the row exists.
ibString PublishedDigest(ibSettingsStorage& storage)
{
	ibDataNode row;
	ibString digest;
	if (storage.Restore(PublishedKey(), row))
		row.GetValue(ibT("md5"), digest);
	return digest;
}

} // namespace

bool ibApplicationInstance::ReplaceActiveMetaData()
{
	// ⭐ THE BASE READS ITS OWN, made with its own token — for no session, whatever thread asks: the studio's apply
	// asks on its own, and what the studio reads there is the studio's (its compile cache with it). Read as the
	// apply's copy is read, the mirror of the database (loadApplicationFlag).
	//
	// …and the base's format with it, read first: an update is what brings it up (UpgradeFormat), and this is the door
	// every process of the base takes after one. Held as it is read — a newer platform's too, and the base admits nobody
	// of this one after it (ibSessionRegistry::Add) — and a newer one refused here as at the opening, the application
	// before kept.
	const ibFormatStamp format = ReadFormat();
	m_formatVersion = format.GetVersion();
	format.Check(kBaseFormatVersion);
	const std::shared_ptr<ibMetaDataApplication> metaData =
		ibMetaData::MakeShared<ibMetaDataApplication>(ib::AppDataCtorToken{ this });
	if (!metaData->LoadDatabase(onlyLoadFlag) || !metaData->RunDatabase(ibRuntimeRequest(loadApplicationFlag)))
		return false;
	const ibString digest = metaData->GetApplicationMD5();
	ReplaceActiveMetaData(metaData);

	// ⭐ …AND THE BASE'S OTHER PROCESSES HEAR OF IT — when what it read is not what the row says: the apply that
	// published it says so; a process that read it because the row told it (its session manager's sweep) has nothing to
	// add. Nothing is remembered beside the row: put in place, the application is the active one, and a read that failed
	// left the active one as it was — the next sweep reads the publication again. What is written is what was READ,
	// never what was meant: a later publication read here is said as it is.
	if (m_settingsStorage != nullptr && PublishedDigest(*m_settingsStorage) != digest) {
		ibDataNode row;
		row.SetValue(ibT("md5"), digest);
		if (!m_settingsStorage->Save(PublishedKey(), row))
			ibJournalWarning(ibT("metadata"), ibT("the application %s was not announced to the base's other processes: "
				"they take it when they open the base again"), digest);
	}
	return true;
}

void ibApplicationInstance::ReplaceActiveMetaData(std::shared_ptr<ibMetaDataApplicationBase> metaData)
{
	const ibString digest = metaData->GetApplicationMD5();
	std::shared_ptr<ibMetaDataApplicationBase> previous;
	{
		std::lock_guard<std::mutex> lk(ibApplicationHost::s_mutex);
		previous = ibMetaDataApplicationBase::Replace(m_activeMetaData, std::move(metaData));
	}

	// …and the base lets the old one go. The sessions working in it hold it, each by its own reference, and the
	// last of them closes it (ibMetaData::MakeShared) — or the end of this call does, when nobody works in it.
	ibJournalInfo(ibT("metadata"), ibT("the active application is now %s; the one before stays with %ld holder(s)"),
		digest, previous != nullptr ? previous.use_count() - 1 : 0L);
}

void ibApplicationInstance::WireSessionEvents()
{
	auto* registry = m_sessionRegistry.get();
	if (registry == nullptr) return;

	// ⚠ EVERY LISTENER HERE WORKS ON ITS OWN BASE — `this`, its members — and never through `appData`,
	// `activeMetaData` or `ibLog`: those answer the base of the thread that fires the listener, and with
	// several bases in the process the registry thread of one base must not be asked which base it is.
	//
	// (The application is up already — loaded and run as the base opened (Open), before anybody was let in.)

	// Every authenticated session (including the first) gets per-session
	// bring-up: thread binding, root mm allocation + compile, runtime start
	// for runtime-enabled modes.
	registry->OnAuthenticated([this](ibSession* s) {
		if (s == nullptr) return;
		// session.opened goes through Audit BEFORE we bind so the row
		// already has session_id resolved from the freshly-attached
		// ibSession::Current() once BindSessionToThread runs below.
		try {
			if (m_logger) {
				m_logger->Audit(ibT("session"), ibT("opened"),
				             ibString::Format(ibT("kind=%s id=%s"),
				                              DescribeSessionKind(s->GetKind()),
				                              s->GetId()));
			}
		} catch (...) {}
		ibSession::BindSessionToThread(s, std::this_thread::get_id());
		// ⭐ THE PROCESS'S OWN SESSION IN THIS BASE — the application server's login. Not a job's and not a
		// visitor's, which are let in through this same door and used to take what follows by being FIRST: the
		// job manager starts with the base, before anybody logs in, so a scheduled job due at start made its run-as
		// user what every unbound thread answered with, and a job under a user with settings of their own re-pointed
		// the running MCP server at that user's token (census, 2026-10-01).
		// …and the studio's in a FILE base: a base has one studio, and it has its person's MCP settings.
		// ⭐ A WORKSPACE'S NEVER: A FILE BASE IS A SERVER WITH ONE BASE, and its connections a cluster with one server
		// (2026-10-31). It was taken here for the process's own, true of the one client a desktop process holds —
		// and under a web server every visitor was: ten at once wrote the one MCP server's settings below, the strings
		// were freed twice, and the process fell somewhere else entirely.
		const bool ownSession = s->GetKind() == ibSessionKind::Service
			|| (m_runMode == ibRunMode::eFILE_MODE && s->GetKind() == ibSessionKind::Studio);
		auto* registry = m_sessionRegistry.get();
		if (ownSession && registry && registry->GetFallback() == nullptr) {
			// What an UNBOUND thread resolves to (ibSession::Current — one rule everywhere). On the desktop
			// this IS the window's session, the answer the old "hand back the lone map entry" gave.
			registry->SetFallback(s);
		}
		if (s->GetMetaData() != nullptr) {
			// Root mm is allocated by ibSession::EnsureRoot (called by the registry before this listener) for
			// runtime sessions; the Studio has no root mm (it uses the lightweight studio manager in the
			// compile cache). The session's application comes to it run: the active one ran as the base opened,
			// a replacement arrives run (ReplaceActiveMetaData), a studio's own ran as it was made
			// (ibSession::AcquireMetaData).
			// CompileRoot folds compile + AttachRuntime.
			// No-op when there's no root mm (Studio). AttachRuntime self-gates by
			// session kind, so no explicit runMode check needed here.
			s->CompileRoot();
		}
	});

	// Per-session teardown — runs on the thread that releases the session's
	// holder (ibSession::Teardown), the mirror of the bring-up above, while
	// the session is in Stopping state; only a session nobody released is
	// taken down by the registry (ProcessRemove). UnbindSession (by pointer,
	// not thread id) erases bindings regardless of which thread originally
	// pinned them.
	// A SESSION GONE TAKES ITS WEB ADDRESSES WITH IT — those it registered for itself (an assistant's channel); the
	// administrator's stay. And every sweep reads the base's kept ones again: another server of the base may have
	// changed them.
	registry->OnDisconnect([this](ibSession* s) {
		if (s != nullptr && m_servedAddressRegistry)
			m_servedAddressRegistry->OnSessionEnd(s->Identity().m_guid);
	});
	// ⭐ THE SESSION MANAGER HEARS A PUBLICATION, AND THE BASE TAKES IT — what the base publishes is read again on every
	// sweep, as its web addresses are, and as every session is added: another process of the base may have published
	// an application. Heard once, and not the active one, the base reads it and puts it in place (ReplaceActiveMetaData)
	// — on the registry's one thread, so two coming in at once never read it twice, and every connection waits for it:
	// its Add answers only after these listeners (OnConnectCreate), and it takes its application later still. The
	// heartbeat waits that read too, once a publication. Whoever works stays in the one they came in with, whoever
	// comes in works in the published one. Working for the base and for no session: what is run as the application runs
	// (a scheduled job's run-as user) is not a visitor's. Whatever it meets is said and kept here: a connection is not
	// refused for it, it works in the one before until a sweep reads the publication.
	const auto hearPublication = [this]() {
		if (!m_settingsStorage)
			return;
		try {
			const ibApplicationInstanceScope working(this);
			const ibString digest = PublishedDigest(*m_settingsStorage);
			{
				std::lock_guard<std::mutex> lk(ibApplicationHost::s_mutex);
				if (digest.IsEmpty() || m_activeMetaData == nullptr || m_activeMetaData->GetApplicationMD5() == digest)
					return;
			}
			if (!ReplaceActiveMetaData())
				ibJournalWarning(ibT("metadata"), ibT("the application %s the base publishes could not be read: the "
					"sessions to come work in the one before until the next sweep reads it"), digest);
		}
		catch (const ibCoreException& err) {
			ibJournalWarning(ibT("metadata"), ibT("what the base publishes could not be read again: %s"), err.GetErrorDescription());
		}
		catch (const std::exception& err) {
			ibJournalWarning(ibT("metadata"), ibT("what the base publishes could not be read again: %s"), ibString::FromUTF8(err.what()));
		}
	};
	registry->OnSweep(hearPublication);
	registry->OnConnectCreate([hearPublication](ibSession*) { hearPublication(); });
	registry->OnSweep([this]() {
		if (!m_servedAddressRegistry)
			return;
		try {
			// The registry thread is labelled with its base, not bound to it: the read is the base's, so it binds.
			const ibApplicationInstanceScope working(this);
			m_servedAddressRegistry->Refresh();
		}
		catch (const ibCoreException& err) {
			ibJournalWarning(ibT("web"), ibT("the base's web addresses could not be read again: %s"), err.GetErrorDescription());
		}
	});

	registry->OnDisconnect([this](ibSession* s) {
		if (s == nullptr) return;
		// Capture session.closed BEFORE UnbindSession + DestroyRoot —
		// ibSession::Current() still resolves to `s` so the audit row
		// carries the right session_id / user_name. After UnbindSession
		// the user identity is gone.
		try {
			if (m_logger) {
				m_logger->Audit(ibT("session"), ibT("closed"),
				             ibString::Format(ibT("kind=%s id=%s"),
				                              DescribeSessionKind(s->GetKind()),
				                              s->GetId()));
			}
		} catch (...) {}
		if (auto* mm = s->GetManagerModule())
			mm->DetachRuntime(s);
		s->DestroyRoot();
		ibSession::UnbindSession(s);
		auto* registry = m_sessionRegistry.get();
		if (registry && registry->GetFallback() == s)
			registry->ClearFallback();
	});
}

ibApplicationInstance::~ibApplicationInstance()
{
	// Closed already by its owner (ibApplicationHost::Close) — then every step finds its field gone.
	Close();
}

void ibApplicationInstance::Close()
{
	// Business-action sequence — every subsystem with a pre-dtor hook
	// (Stop / UnloadAll / OnDestroy / Shutdown) gets it called here in
	// the order that matches the declaration-order destruction below.
	//
	// The fields are then released in reverse declaration order — the
	// order was chosen (see appData.h ownership block) so that every
	// field's dtor finds its dependencies still alive — explicitly, at
	// the end of this body, so each one reads null before it dies.
	//
	// 0. JOBS FIRST — everything this process started on its own goes down before
	//    anything it depends on. Stop() ends the tick, waits out every scheduled
	//    run and cancels every background run, so by the time the metadata, the
	//    registry and the connection pool come down below, nothing of ours is
	//    still executing against them.
	//
	//    This ordering is the whole reason the subsystems underneath need no
	//    "is it still there?" guards: a job cannot be mid-Services-API-call while
	//    the driver is freed, because it is already finished. History — an earlier
	//    shape let a detached maintenance worker outlive the pool shutdown and
	//    dereference the freed interface (EIP=0xdddddddd in
	//    WaitForServiceCompletion, 2026-05-26 and -05-29); that thread is gone,
	//    and this order is what keeps its replacement honest.
	if (m_jobManager) m_jobManager->Stop();

	// 1. Stop the registry — submits Remove@Urgent for every session
	//    still in m_own, drains the queue, joins the worker. sys_session
	//    DELETEs + OnDisconnect listeners fire before pool dies. Right after
	//    what runs on the sessions — a job's session is cancelled by its
	//    manager, not by the registry — and before the metadata goes.
	if (m_sessionRegistry) m_sessionRegistry->Stop();

	// ⚠ EACH FIELD NULL BEFORE IT DIES — reset(), not the default unwinding. The closing thread works for
	// this base (ibApplicationHost::Close), and what a field's destructor asks — a connection holder its
	// pool, the pool the current session, the session its registry — is answered down the chain through
	// THESE pointers. A unique_ptr left to its own destructor keeps pointing at what it has deleted: the
	// chain read the freed registry and every process crashed on exit (2026-10-01). Each field is emptied
	// first, so a question asked after it is gone reads "none" — emptied UNDER THE PROCESS'S LOCK, which
	// HasRegistry / HasPool read the fields under from any thread, and deleted outside it, where its own
	// destructor may ask them.
	const auto release = [](auto& field) {
		std::remove_reference_t<decltype(field)> gone;
		{
			std::lock_guard<std::mutex> lk(ibApplicationHost::s_mutex);
			gone = std::move(field);
		}
	};

	// The debugger first — it checks a studio against the application below, and its thread goes before it.
	release(m_debugServer);

	// 2. activeMetaData — OnDestroy may save state, close compile
	//    caches, run cascading detach; those paths still want db_query.
	//    …and the base lets its reference go while the pool still stands: every session is gone by now, so the
	//    base is its last holder, and it closes as every last holder's does (ibMetaData::MakeShared).
	if (m_activeMetaData) m_activeMetaData->OnDestroy();
	release(m_activeMetaData);

	// (Plugins are the process's: they are unloaded by ibApplicationHost once
	//  every base is gone, not by each base.)

	// 3. Pool — close master + clones, invalidate outstanding hand-outs.
	//    Runs AFTER the registry's Stop so any session-bound DB work
	//    has already completed.
	if (m_connectionPool) m_connectionPool->Shutdown();

	// 4. The rest of the fields, in reverse declaration order: m_tempStorage → m_settingsStorage →
	//    m_jobManager → m_sessionRegistry → m_logger → m_queryableFactory → m_lockManager →
	//    m_connectionPool (m_activeMetaData, declared last, went first). (The job manager's own dtor calls
	//    Stop() again; it is idempotent, so the explicit step above only fixes the ORDER.)
	release(m_oauthServer);
	release(m_servedAddressRegistry);
	release(m_tempStorage);
	release(m_settingsStorage);
	release(m_jobManager);
	release(m_sessionRegistry);
	release(m_logger);
	release(m_queryableFactory);
	release(m_lockManager);
	release(m_connectionPool);

	// Nothing reports "what survived" from inside the teardown: the live-object report sits in
	// DestroyAppDataEnv, past the delete, where everything this base owned has had its chance to go.
	// (Measured 2026-07-30: reporting before the fields were released printed 510 live property objects
	// that their release then destroyed to zero.)
}


// ---------------------------------------------------------------------------
// User-identity accessors — route through the current thread's ibSession
// (per-cookie on web, main user session on desktop). Without an active
// ibSessionScope (pre-auth bootstrap, standalone coderunner) we return a
// shared empty sentinel — readers see an unauthenticated state, callers
// that depend on a real user must arrange a session scope first.
// ---------------------------------------------------------------------------

const ibUserInfo& ibApplicationInstance::GetUserInfo() const
{
	if (auto* ctx = ibSession::Current())
		return ctx->GetUserInfo();
	static const ibUserInfo s_empty;
	return s_empty;
}

bool ibApplicationInstance::SingleUserMode() const
{
	// Process-wide query through the registry — answers "is anyone in
	// single-user mode right now?". Cluster-aware variant adds the
	// sys_session.singleUser snapshot in a follow-up.
	return m_sessionRegistry != nullptr && m_sessionRegistry->HasSingleUserSession();
}

const ibString& ibApplicationInstance::GetUserName() const
{
	return GetUserInfo().m_strUserName;
}

const ibString& ibApplicationInstance::GetUserPassword() const
{
	// Historical quirk: GetUserPassword returned fullName — kept for
	// source compat with call sites that still use the alias.
	return GetUserInfo().m_strUserFullName;
}

const std::vector<ibUserInfo::ibUserRole>&
ibApplicationInstance::GetUserRoleArray() const
{
	return GetUserInfo().m_roleArray;
}

ibString ibApplicationInstance::GetUserLanguageCode() const
{
	return GetUserInfo().m_strLanguageCode;
}

///////////////////////////////////////////////////////////////////////////////

// ⭐ OPENING ADDS A BASE — to the process's set (ibApplicationHost), and a host that opens once holds a set
// of one. It used to REPLACE: every Create began by destroying the instance there was, which is exactly what
// a process of several bases cannot do. Every host of today opens once and destroys on exit, so for them
// nothing changes.
bool ibApplicationInstance::CreateAppDataEnv(ibRunMode runMode)
{
	ibApplicationInstance* const applicationInstance = ibApplicationHost::Adopt(
		std::unique_ptr<ibApplicationInstance>(new ibApplicationInstance(ibApplicationHost::Ensure(runMode), runMode)));
	ibApplicationHost::SetThreadInstance(applicationInstance);   // the thread that opens a base works for it
	return SetLocaleAppDataEnv();
}

#define sys_db ibT("sys.fdb")

// THE REQUEST'S TYPE IS THE RUN MODE — a file base holds its base itself, a server holds it for its clients. Only a
// file base makes a base not made yet (the studio's opening); a server never does.
ibApplicationInstance* ibApplicationInstance::CreateAppDataEnv(const ibFileInstanceRequest& request)
{
	return Open(ibRunMode::eFILE_MODE, request, request, request.m_create);
}

// A SERVER IS STARTED FROM ITS SETTINGS — it reads where the base lives itself, from the base's group in server.conf:
// its Kind, its folder, the DBMS, and the DBMS's password sealed with the installation's key.
ibApplicationInstance* ibApplicationInstance::CreateAppDataEnv(const ibServerInstanceRequest& request)
{
	ibServerConfig config(request.m_folder);
	if (!config.HasConf())
		ibBackendException::Error(ibT("no config at %s"), config.GetConfPath());
	ibString error;
	if (!config.LoadKey(error))
		ibBackendException::Error(ibT("%s"), error);

	std::vector<ibConfiguredInstance> instances = config.ReadInstances();
	config.AssignIds(instances);   // its folder is named by its Id
	const auto base = std::find_if(instances.begin(), instances.end(),
		[&request](const ibConfiguredInstance& instance) { return instance.m_name == request.m_name; });
	if (base == instances.end())
		ibBackendException::Error(ibT("the config %s has no base '%s'"), config.GetConfPath(), request.m_name);

	ibInstanceStorage storage;
	storage.m_directory = base->m_path;
	if (base->m_kind == ibT("postgresql")) {
		storage.m_server   = base->m_server;
		storage.m_port     = base->m_port;
		storage.m_user     = base->m_user;
		storage.m_database = base->m_database;
		ibString password;
		if (!config.OpenSecret(base->m_name, ibT("Password"), base->m_password, password, error))
			ibBackendException::Error(ibT("%s"), error);
		storage.m_password = password;
	}
	else if (base->m_kind != ibT("firebird"))
		ibBackendException::Error(ibT("unknown Kind '%s' - expected firebird or postgresql"), base->m_kind);
	return Open(ibRunMode::eSERVER_MODE, request, storage, false);
}

ibApplicationInstance* ibApplicationInstance::Open(ibRunMode runMode, const ibInstanceRequest& request,
	const ibInstanceStorage& storage, bool create)
{
	// WHERE THE BASE LIVES — the folder's sys.fdb (Firebird), or a PostgreSQL server when one is named.
	if (storage.m_server.IsEmpty()) {
#ifndef OES_USE_FIREBIRD
		// ⭐⭐ A BUILD WITHOUT THE DRIVER MUST SAY SO — this used to be a bare `return false`.
		//
		// A base in a folder IS a Firebird base (sys.fdb), so with the driver left out there is nothing to
		// open. But the caller reports what it is GIVEN, and it was given nothing: no exception, no
		// error chain, no code. The startup dialog then said "the failure carried no description" —
		// which is true and useless, because the reason is not a runtime failure at all. It is a
		// property OF THE BUILD, known before the program ran.
		//
		// It cost a day. Release binaries were shipped for months with every OES_USE_* macro dropped
		// (the Release ItemDefinitionGroups had lost `%(PreprocessorDefinitions)`, so nothing was
		// inherited from ApplicationDefs.props) — and the only symptom anyone could see was an
		// infobase that would not open, with no reason given, in Release but never in Debug.
		ibBackendException::Error(
			_("This build has no Firebird driver (OES_USE_FIREBIRD is not defined), and a base kept in a folder is a Firebird one."));
		return nullptr;
#else
		// The process first — it refuses a base it has no room for before the database is touched.
		ibApplicationHost* const host = ibApplicationHost::Ensure(runMode);

		// ⭐ NO FILE, NO BASE — asked before the driver is. Given a path with nothing at it the driver CREATES the
		// database there (that is how a base is made), so an opening that makes nothing — a server, which only opens
		// what its settings name — left an empty sys.fdb behind and refused it without a word, at every start
		// (2026-10-06). Whether to create is this opening's word, said once.
		const ibString database = storage.m_directory + ibFILE_SEP_PATH + sys_db;
		if (!create && !ibFileExists(database))
			ibBackendException::Error(_("There is no base in %s (no %s), and this opening does not create one."),
				storage.m_directory, sys_db);

		std::shared_ptr<ibDatabaseLayerFirebird> db(new ibDatabaseLayerFirebird());
		if (!db->Open(database))
			return nullptr;

		std::unique_ptr<ibApplicationInstance> opening(new ibApplicationInstance(host, runMode));
		opening->m_strFile = storage.m_directory;
		const std::filesystem::path folder = ibPathOf(storage.m_directory).lexically_normal();   // "base/" and "base" alike
		const ibString last = ibTextOf(folder.has_filename() ? folder.filename() : folder.parent_path().filename());
		opening->m_strInstance = !request.m_name.IsEmpty() ? request.m_name
			: last.IsEmpty() ? storage.m_directory : last;

		ibApplicationInstance* const applicationInstance = Open(std::move(opening), db, storage.m_directory, request, create);

		// …and the Firebird driver's OWN maintenance, declared by the startup sequence like the platform's jobs and
		// one layer deeper: it used to declare itself from inside ibDatabaseLayerFirebird::Open — before this object
		// existed, before the pool was up, before sys_job was created. WHETHER this base is ours to maintain is the
		// driver's answer; WHEN to act on it is this sequence's.
		if (applicationInstance != nullptr && db->IsLocalMaintenanceEligible())
			ibFirebirdMaintenanceJob::Register(applicationInstance);
		return applicationInstance;
#endif
	}

#ifndef OES_USE_POSTGRESQL
	// The PostgreSQL base — same silence, same reason, same cure as the Firebird one above.
	// A build missing this driver would otherwise refuse every server connection with no cause
	// given, and the search would go to the network and the credentials, where nothing is wrong.
	ibBackendException::Error(
		_("This build has no PostgreSQL driver (OES_USE_POSTGRESQL is not defined), and a base on a database server is a PostgreSQL one."));
	return nullptr;
#else
	// The process first — see the Firebird base above.
	ibApplicationHost* const host = ibApplicationHost::Ensure(runMode);

	std::shared_ptr<ibDatabaseLayerPostgres> db(new ibDatabaseLayerPostgres());
	if (!db->Open(storage.m_server, storage.m_port, storage.m_database, storage.m_user, storage.m_password))
		return nullptr;

	std::unique_ptr<ibApplicationInstance> opening(new ibApplicationInstance(host, runMode));
	opening->m_strServer   = storage.m_server;
	opening->m_strPort     = storage.m_port;
	opening->m_strUser     = storage.m_user;
	opening->m_strPassword = storage.m_password;
	opening->m_strDatabase = storage.m_database;
	opening->m_strDirLocal = storage.m_directory;
	opening->m_strInstance = !request.m_name.IsEmpty() ? request.m_name : storage.m_database;

	// A PostgreSQL base has no directory of its own: its settings and its journal are kept in its local folder.
	return Open(std::move(opening), db, storage.m_directory, request, create);
#endif
}

// THE LOCALE THE BASE NAMES — a shared row of sys_settings (Regional, a fixed object, no user): which language its
// words come out in belongs to the base, not to the process, since one process holds several bases. Empty — it
// names none.
static ibString ReadLocale(const ibApplicationInstance* applicationInstance)
{
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage(applicationInstance);
	ibDataNode row;
	ibString locale;
	if (storage != nullptr && storage->Restore(ibSettingsKey(ibSettingsCategory::Regional, ibGuid(ibT("72656769-6f6e-616c-0000-000000000002"))), row))
		row.GetValue(ibT("locale"), locale);
	if (!locale.IsEmpty())
		ibJournalInfo(ibT("session.locale"), ibT("the base names the locale %s"), locale);
	return locale;
}

// ⭐ THE ONE ROAD A BASE COMES UP BY, once its database is open — a file base and a server base alike: listed in
// the process, the opening thread working for it, then its pool, its tables, its locale, its journal and its jobs.
// A base that does not come up — refused or thrown — is closed again, alone, and the thread gets back what it had.
ibApplicationInstance* ibApplicationInstance::Open(std::unique_ptr<ibApplicationInstance> opening,
	std::shared_ptr<ibDatabaseLayer> db, const ibString& folder, const ibInstanceRequest& request, bool create)
{
	const ibRunMode runMode = opening->m_runMode;
	ibApplicationInstance* const applicationInstance = ibApplicationHost::Adopt(std::move(opening));

	// THE THREAD THAT OPENS A BASE WORKS FOR IT — while it comes up (the pool, the tables, the journal and the
	// platform's jobs reach it through `db_query` and the accessors, and there is no session yet) and afterwards:
	// the host goes on to log into it from this thread.
	ibApplicationInstance* const previous = ibApplicationInstanceScope::Current();
	ibApplicationHost::SetThreadInstance(applicationInstance);
	// ⚠ …AND NOT THROUGH ANOTHER BASE'S SESSION. A login leaves its session bound to the thread that made it
	// (NotifyAuthenticated), and a session outranks the base a thread is bound to — so the application server,
	// opening its second base on the thread that had logged into the first, brought the second one up IN THE FIRST
	// (2026-10-01, "serving 2 of 2: trade1, trade1"). The bring-up puts that binding aside and gives it back.
	const ibSessionScope bringingUp(nullptr);
	const auto refuse = [&]() -> ibApplicationInstance* {
		ibApplicationHost::Close(applicationInstance);
		ibApplicationHost::SetThreadInstance(previous);
		return nullptr;
	};

	try {
		// ⭐ THE APPLICATION SAYS WHAT IT IS, into the journal that has been waiting for it since
		// the process began. The journal's own banner can only greet — the binary, the build, the
		// machine — because at that moment nothing has been decided yet. WHICH base, opened HOW,
		// under WHICH run mode is the first fact worth knowing about a session, and this is the
		// first moment it exists.
		ibJournalInfo(ibT("appdata"), ibT("connected: %s (run mode %d)"),
			applicationInstance->GetDatabaseDescription(), static_cast<int>(runMode));

		// The pool is the single owner of every connection of the base.
		// `db` is the master — the pool holds it as m_source for Clone()
		// and also as the first idle entry so the earliest Checkout hands
		// it out directly. Size — the base's infobase.conf, else the
		// process's default (backend.conf, 32 unless said). minIdle picked
		// per runMode (server pre-warms; GUI doesn't), never above the size.
		// Beyond minIdle clones grow lazily and shrink on idle timeout.
		const std::size_t connections = ReadInfobaseConnections(folder, applicationInstance->m_host->GetDefaultConnections());
		applicationInstance->m_connectionPool->Init(db, connections,
			std::min(PickConnectionMinIdle(runMode), connections));

		// ⭐ HELD BY ANOTHER PROCESS? Asked before this one writes anything into the base — its tables, its jobs,
		// its sweep of sys_session — and refused out loud (ibServiceExclusivePolicy::CanOpen). It used to be
		// asked only at the first session, after the bring-up below had written into a base somebody held.
		ibString heldBy;
		if (TableAlreadyCreated() && !ibServiceExclusivePolicy::CanOpen(runMode, heldBy))
			ibBackendException::Error(ibT("%s"), heldBy);

		// ⭐ A NEW BASE GETS EVERY TABLE, AND ONLY A NEW ONE. An existing base is not healed table by table: what an
		// earlier engine shaped otherwise is brought over by its format's steps, when its application is next updated
		// (UpgradeFormat).
		if (create && !TableAlreadyCreated()) {
			CreateTableFormat(ibFormatStamp(kBaseFormatVersion));   // sys_format — born in the format this platform writes
			CreateTableSession();
			CreateTableUser();
			CreateTableJob();             // sys_job — the shared last-run clock and the jobs' settings
			CreateTableSettings();         // sys_settings — what people saved on their forms and their lists
			CreateTableFile();             // sys_file — the sessions' temporary files
			CreateTableBytecodeCache();    // sys_bytecode_cache — the compiled modules
			// The application's own — what the database publishes, what a studio saves, its sequence: read at the
			// end of this opening.
			ibMetaDataApplicationStorage::CreateApplicationTable();
			ibMetaDataApplicationStorage::CreateApplicationSaveTable();
			ibMetaDataApplicationStorage::CreateApplicationSequence();
			WriteInfobaseConf(folder);   // a new base — its own settings file, with the defaults
		}
		// A base with no tables is not opened empty — and says so: a bare refusal left its caller nothing to report
		// ("did not open: no reason given").
		else if (!TableAlreadyCreated())
			ibBackendException::Error(_("The base %s is empty (it has no system tables), and this opening does not create them."),
				applicationInstance->GetDatabaseDescription());

		// ⭐ THE BASE'S FORMAT before anything of it is read (sys_format) — a newer platform's refused in words, an older
		// one's kept as it is: OPENING A BASE WRITES NOTHING INTO IT, so the platform that wrote it opens it still. Only an
		// update of its application brings it up (UpgradeFormat).
		const ibFormatStamp format = ReadFormat();
		format.Check(kBaseFormatVersion);
		applicationInstance->m_formatVersion = format.GetVersion();

		if (!SetLocaleAppDataEnv(request.m_locale))
			return refuse();
		applicationInstance->m_dictionary = ibDictionary::ForLanguage(ReadLocale(applicationInstance));
		// What the base answers on a web server — its administrator's entries, a shared row beside the locale's.
		applicationInstance->m_servedAddressRegistry->Load();

		// Audit + trace logger — built after pool + tables so the
		// first Audit row (session.opened) can fire on the next
		// Authenticate.
		applicationInstance->CreateLogger();

		// ⚠⚠ DECLARED AFTER ITS TABLE EXISTS, and that is the whole point of the position.
		//
		// The platform's own scheduled work is declared HERE, not by each host: a database is
		// open, so the jobs have something to be about, and every host that opens one gets the
		// same list without repeating it in its own main. Declaring is cheap — no session, no
		// metadata; a job builds those on its first run.
		//
		// But declaring is NOT read-free: Register() asks sys_job for a stored schedule so a
		// setting made in the Studio survives, and seeds a row when there is none. This call
		// used to stand ~25 lines ABOVE, before CreateTableJob — while the comment there claimed
		// the table was "created before the platform's jobs are declared below". The comment
		// described the INTENDED order and the code did the other one.
		//
		// It was not an old-database problem. A base created from scratch has no sys_job at this
		// point either, so EVERY first run of enterprise.exe raised "Table unknown SYS_JOB" out
		// of CreateAppDataEnv and never reached a window.
		ibRegisterPlatformJobs(applicationInstance);

		// ⭐ THE APPLICATION, UP BEFORE ANYBODY COMES IN (Max, 2026-10-20: *"first the metadata is loaded, then the
		// users connect — not the first user, as before"*). The base's first session used to make it and the first
		// to be let in ran it, so two first logins at once ran it twice (`!IsOpen()` in RunDatabase, under
		// the web server's load test). Now every session takes it ready, by its own reference; a studio's session
		// works in one of its own (ibSession::AcquireMetaData). An application that does not come up refuses the base.
		applicationInstance->m_loadMetadataFlags = request.m_loadMetadataFlags;
		if (!CreateActiveMetaData(applicationInstance, request.m_loadMetadataFlags))
			ibBackendException::Error(_("The application of the base %s could not be loaded."),
				applicationInstance->GetDatabaseDescription());

		// …THEN THE DOOR THE SESSIONS COME IN BY — the registry, its policies and its thread. It too used to start with
		// the base's first session, and two hundred first logins at once each started it (the web server's load test,
		// 2026-10-20: the policy vector torn under a push_back).
		applicationInstance->m_sessionRegistry->Start();

		// …and ITS JOBS RUN WITH IT, from the moment it is up, whoever comes in or not (Max, 2026-10-20: *"with no
		// users, a background job would never start"*): the tick runs the schedule and gives a finished background
		// run its session back, and neither waits for a person. It used to start with the base's first session.
		applicationInstance->m_jobManager->Start();

		return applicationInstance;
	}
	catch (...) {
		// …and thrown — held by another process, a table that would not be made: not left listed and half up.
		refuse();
		throw;
	}
}

bool ibApplicationInstance::DestroyAppDataEnv(ibApplicationInstance* applicationInstance)
{
	if (applicationInstance == nullptr || ibApplicationHost::Get() == nullptr)
		return false;
	ibApplicationHost::Close(applicationInstance);
	return true;
}

bool ibApplicationInstance::SetLocaleAppDataEnv(const ibString& strLocale)
{
	// The locale is the PROCESS's — settled by the first base, answered as settled to the rest.
	ibApplicationHost* const host = ibApplicationHost::Get();
	return host != nullptr && host->InitLocale(strLocale);
}

bool ibApplicationInstance::DestroyAppDataEnv()
{
	if (ibApplicationHost::Get() != nullptr) {

		// The active session itself is closed by its holder
		// (mainApp/webSession) via ibSession::Close(); each base's Close()
		// stops its registry, which drains the pending Removes.
		//
		// EVERY base, newest first, and the process with them. This used to
		// delete the instance only when its pool had been initialised, so a
		// base opened without a database (coderunner) was never
		// destroyed at all — the next Create simply replaced the pointer.
		// Pool shutdown is driven by ibApplicationInstance::Close — see it
		// for the ordering rationale.
		ibApplicationHost::CloseAll();

		// The ibPropertyObject live-register used to be printed here. It answered its question —
		// "none alive, clean teardown" — and the answer is now kept by something cheaper and
		// wider: the CRT exit dump is empty (docs/private/engineering-playbook/25-memory-leaks.md), so a
		// property object that outlives teardown shows up there by itself, named, with the
		// tracker able to produce its stack. A mutex and a set on every construction, in every
		// Debug run, to re-answer a settled question was the wrong trade.

		// Last: hand the pool's free list (texts' and buffers' blocks) back. It is a cache, but the CRT cannot tell a
		// cache from a leak — every cached block sits in the exit dump holding its old contents,
		// which is where the "leaked" fragments of metadata names came from. Draining here, past
		// the metadata tree and every session, leaves the dump saying only what actually leaked.
		// Per-module and per-thread (see the note on Drain), so this covers the backend's main
		// thread — the one that churns strings.
		ibMemoryPool::Drain();

		return true;
	}

	return false;
}

///////////////////////////////////////////////////////////////////////////////

// (The platform locale and backend.conf are the PROCESS's — ibApplicationHost::InitLocale /
//  ReadBackendConf, appHost.cpp.)

// ---------------------------------------------------------------------------
// Phased startup (split of legacy Connect). Apps compose the phases;
// runtime start is NOT here — it's driven from the session owned by the
// app's main frame (the window is built around the holder). Connect() stays
// as a convenience wrapper for callers without inter-phase hooks
// (coderunner, appserver, tests).
// ---------------------------------------------------------------------------


///////////////////////////////////////////////////////////////////////////////
#include "backend/debugger/debugClient.h"
#include "core/startProcess.h"   // ibStartProcess — a launch is asked for from a fiber too (app_run on the server)

#pragma region execute 
long ibApplicationInstance::RunApplication(const ibString& strAppName, bool searchDebug, bool useManifest, ibString* page) const
{
	// Hand the child process the raw password captured at login, not the stored hash.
	// Otherwise the child authenticates with the hash itself — which only worked
	// before MD5→PBKDF2 because the verifier silently treated hash==hash as a match,
	// and even then it let the stored hash act as a bearer token.
	//
	// Creds come from the calling thread's ibSession (ibSessionScope set
	// by the host app's mainApp once session->Open succeeds). If no
	// session is scoped — coderunner or pre-auth tools that have no
	// business spawning interactive children — we still call through with
	// empty strings; the child will fall back to its own login flow.
	ibString userName, rawPassword;
	if (auto* s = ibSession::Current()) {
		userName    = s->GetUserInfo().m_strUserName;
		rawPassword = s->GetSessionRawPassword();
	}
	const long started = RunApplication(strAppName, userName, rawPassword, searchDebug, useManifest, page);
	// The session keeps the password. A second launch of this same session
	// still has it; only the copy on this stack is overwritten.
	for (size_t i = 0; i < rawPassword.length(); ++i)
		rawPassword[i] = ibT('x');
	rawPassword.clear();
	return started;
}

long ibApplicationInstance::RunApplication(const ibString& strAppName, const ibString& strUserName, const ibString& strUserPassword, bool searchDebug, bool useManifest, ibString* page) const
{
	// All OES binaries spawn with unified `--flag=value` syntax: one long-name
	// set (server/dbport/db/user/file/ibuser/locale/debug). Passwords go on
	// the child's stdin. appworkspace.exe / appstudio.exe declare these as the
	// long name of their legacy short options, so one builder feeds every
	// parser - webserver aside, below.

	const auto add = [](ibString& cmd, const ibString& name, const ibString& value) {
		if (value.IsEmpty()) return;
		cmd += ibT(" --") + name + ibT("=\"") + value + ibT("\"");
	};

	// Resolve the binary next to this one (ibExecutablePath). A bare "enterprise" is looked up on PATH and in the
	// working directory, and it is in neither; on macOS it is not even a plain file, since the sibling is enterprise.app
	// and the executable sits inside it. Without this the fork succeeds, the exec fails, and wxExecute still returns a
	// pid — so the caller is told the application started while nothing runs. Quoted because a resolved path can contain
	// a space and the command is split on those.
	ibString executeCmd = ibT('"') + ibExecutablePath(strAppName) + ibT("\" ");

	// THE WEB SERVER publishes a file base: the base, its debugger, its language - a login is the browser's, and a
	// base on a DBMS server is no publication of it (webserver/webServer.h). Its page is opened once the server says
	// where it is.
	if (useManifest) {
		if (m_strFile.IsEmpty()) {
			ibJournalWarning(ibT("process"), ibT("%s publishes a file base, not one on a DBMS server"), strAppName);
			return 0;
		}
		add(executeCmd, ibT("file"), m_strFile);
		if (searchDebug)
			executeCmd += ibString::Format(ibT(" --debug --owner=%u"), ibCrashGuard::CurrentPidPortable());   // a debug run goes with whoever debugs it
		add(executeCmd, ibT("locale"), GetLocale());   // the base's, else the process's: the child comes up as this base's clients do

		// The wait is the core's (std::this_thread::sleep_for between its looks, up to five seconds). The page is the
		// caller's to open — a browser is a window's, and the engine draws none.
		ibString url;
		const long pid = ibStartWebServer(executeCmd, url);
		if (page != nullptr)
			*page = url;

		// Web debug attach: the server is up with --debug, its in-process
		// ibDebuggerServer is listening on one of ibPort::Debugger
		// in non-blocking (wait=false) mode. SearchServer scans + verifies
		// each port, but verified+Scanner stays Scanner — studio never
		// auto-promotes to Debugger on a non-waiting server. We retry
		// SearchServer in rounds because a single sweep can race with the
		// server's metadataCreate (debug server still coming up) — first sweep's
		// scan threads exit on connect-refused, leaving counter=-1, which
		// lets the next SearchServer call create fresh threads. Once verify
		// succeeds (m_connectionSuccess), AttachAllVerified pushes
		// CommandId_StartSession so the server flips to Debugger mode.
		if (searchDebug && pid != 0) {
			const int kRounds      = 20;   // 20 rounds * 250ms = ~5s
			const int kRoundSleepMs = 250;
			for (int round = 0; round < kRounds; ++round) {
				if (debugClient == nullptr) break;
				debugClient->SearchServer(true);
				std::this_thread::sleep_for(std::chrono::milliseconds(kRoundSleepMs));
				if (debugClient->GetConnectionSuccess())
					break;
			}
			if (debugClient != nullptr && debugClient->GetConnectionSuccess())
				debugClient->AttachAllVerified();
		}
		return pid;
	}

	if (m_strFile.IsEmpty()) {
		add(executeCmd, ibT("server"), m_strServer);
		add(executeCmd, ibT("dbport"), m_strPort);
		add(executeCmd, ibT("db"), m_strDatabase);
		add(executeCmd, ibT("user"), m_strUser);
	}
	else {
		// QUOTED, for the same reason the binary above is: the command is split on spaces, so
		// a base under "C:\My Bases\…" reached the child as two arguments and the second one was not a
		// flag anything declared. The path is the one thing here a person chooses, so it is the one
		// most likely to carry a space (2026-08-20).
		add(executeCmd, ibT("file"), m_strFile);
	}

	if (searchDebug)
		executeCmd += ibT(" --debug");

	add(executeCmd, ibT("ibuser"), strUserName);

	ibLaunchSecrets secrets;
	secrets.m_dbUser     = m_strUser;
	secrets.m_dbPassword = m_strPassword;
	secrets.m_ibUser     = strUserName;
	secrets.m_ibPassword = strUserPassword;

	add(executeCmd, ibT("locale"), GetLocale());   // the base's, else the process's: the child comes up as this base's clients do

	const long execute = ibStartProcess(executeCmd, secrets);

	if (searchDebug && execute != 0) {
		// Scan in rounds, the same way the web server's path above does, and for the same
		// reason: one sweep races the process that was just started. Its debug server
		// is created near the end of bootstrap, after the database is open, so the
		// first sweep finds nothing listening and its threads exit on connect-refused
		// with the counter spent - which is what lets the next SearchServer call make
		// fresh ones. A single sweep followed by a 1.5-second wait, which is what stood
		// here, could only ever succeed on a fast warm start.
		const int kRounds       = 60;   // 60 rounds * 250ms = ~15s, and it stops on success
		const int kRoundSleepMs = 250;

		for (int round = 0; round < kRounds; ++round) {

			if (debugClient == nullptr)
				break;

			debugClient->SearchServer(true);
			std::this_thread::sleep_for(std::chrono::milliseconds(kRoundSleepMs));

			if (debugClient->GetConnectionSuccess())
				break;
		}
	}

	return execute;
}

#pragma endregion

///////////////////////////////////////////////////////////////////////////////

bool ibApplicationInstance::AuthenticateUser(const ibString& strUserName,
                                          const ibString& strUserPassword,
                                          ibUserInfo& outInfo)
{
	// An empty name used to be accepted whenever HasAny() came back false,
	// and HasAny() came back false both for an empty table and for a
	// query that threw. An empty list that was actually read is open
	// access on every host, including the application server and the web
	// server. A list that could not be read is a refusal — and so is a user
	// that could not be read: it said "reason=unknown" while the base refused
	// every statement (#790).
	//
	// ⭐ FALSE IS THE NAME OR THE PASSWORD, AND NOTHING ELSE — what could not be read RAISES, its reason said. Returned
	// as false, a base this build cannot read (another format) answered every login as a wrong password, and the
	// client's login window asked for one forever (2026-12-14).
	bool noUsers = false;
	try {
		if (strUserName.IsEmpty())
			noUsers = !ibUserInfo::HasAny();
		else
			outInfo = ibUserInfo::Read(strUserName);
	}
	catch (const ibBackendInterruptException&) {
		throw;
	}
	catch (const ibCoreException& err) {
		try {
			if (ibLog) ibLog->Audit(ibT("auth"), ibT("login_failed"),
			                        ibString::Format(ibT("reason=user_list_unreadable detail=%s"), err.GetErrorDescription()));
		} catch (...) {}
		ibBackendException::Error(_("The base's users could not be read: %s"), err.GetErrorDescription());
	}

	if (strUserName.IsEmpty()) {
		if (noUsers) {
			try {
				if (ibLog) ibLog->Audit(ibT("auth"), ibT("open_access"), ibT("reason=empty_user_list"));
			} catch (...) {}
			return true;
		}

		// No name, in a base with users — refused at once. The hashing below is for a NAME, so that an unknown one
		// refuses no sooner than a wrong password; no name has nothing to hide, and hashing for it let anybody,
		// knowing nothing, cost the base a password's check per request (an HTTP service's caller without credentials).
		try {
			if (ibLog) ibLog->Audit(ibT("auth"), ibT("login_failed"), ibT("reason=no_name"));
		} catch (...) {}
		return false;
	}

	if (!outInfo.IsOk()) {
		// An unknown name refuses no sooner than a wrong password: refused before any hashing, it
		// answered hundreds of milliseconds faster and told which names exist. Hash runs the same
		// PBKDF2 that Verify runs on a stored hash; its answer is thrown away.
		(void)ibPasswordHash::Hash(strUserPassword);
		try {
			if (ibLog) ibLog->Audit(ibT("auth"), ibT("login_failed"),
			                        ibString::Format(ibT("user=%s reason=unknown"), strUserName));
		} catch (...) {}
		return false;
	}

	if (!ibPasswordHash::Verify(strUserPassword, outInfo.m_strUserPassword)) {
		try {
			if (ibLog) ibLog->Audit(ibT("auth"), ibT("login_failed"),
			                        ibString::Format(ibT("user=%s reason=bad_password"), strUserName),
			                        outInfo.m_strUserGuid, /*refMetaId=*/ibAppMetaId());
		} catch (...) {}
		return false;
	}

	// Re-hash: if we just verified a PBKDF2 hash with a below-policy
	// iteration count, re-store the password using the
	// current parameters. Silent — if the DB write fails we don't fail the
	// login, just keep the old hash.
	if (ibPasswordHash::NeedsRehash(outInfo.m_strUserPassword)) {
		try {
			outInfo.m_strUserPassword = ibPasswordHash::Hash(strUserPassword);
			(void)ibUserInfo::Save(outInfo);
			if (ibLog) ibLog->Audit(ibT("auth"), ibT("password_rehash"),
			                        ibString::Format(ibT("user=%s"), strUserName),
			                        outInfo.m_strUserGuid, /*refMetaId=*/ibAppMetaId());
		} catch (...) {
			// ignore — login already succeeded
		}
	}

	try {
		// an empty ref_meta_id marks a system-table (sys_user) ref — viewer recognises it as "not a metadata object,
		// drill via the User Admin form keyed by m_strUserGuid instead".
		if (ibLog) ibLog->Audit(ibT("auth"), ibT("login"),
		                        ibString::Format(ibT("user=%s"), strUserName),
		                        outInfo.m_strUserGuid, /*refMetaId=*/ibAppMetaId());
	} catch (...) {}
	return true;
}

///////////////////////////////////////////////////////////////////////////////

#include "core/memory/memoryStream.h"   // ibReaderMemory — a user/data member is walked before the base is touched
#include "core/zip/zip.h"               // ibZipReader / ibZipWriter — a backup is a zip of three members

namespace {

// The same walk LoadUserInfoFromBuffer uses. A member whose chunk header does
// not fit is a truncated backup: false, and the caller has not cleared anything.
// An empty member is a real backup (no users, or no rows).
bool BufferWalks(const ibMemoryBuffer& buffer)
{
	if (buffer.GetDataLen() == 0)
		return true;

	try {
		ibReaderMemory reader(buffer);
		std::uint64_t id = 0;
		ibReaderMemory* last = nullptr;
		while (!reader.eof()) {
			// The iterator closes `last` itself before reading the next header.
			ibReaderMemory* chunk = reader.open_chunk_iterator(id, last);
			last = nullptr;
			if (chunk == nullptr)
				break;
			last = chunk;
		}
		if (last != nullptr)
			last->close();
		return true;
	}
	catch (const ibCoreException&) {
		return false;
	}
}

// THE ARCHIVE'S STAMP, a member of its own (ibFormatStamp — the format of the base it was written from, and the platform
// that wrote it): the user and data members are the rows as they are laid out in that format, so the platform that wrote
// the base restores its archive. An archive written before it was said holds none: the first format.
constexpr const ibChar* kArchiveFormat = ibT("format");

} // namespace

bool ibApplicationInstance::LoadDatabase(const ibString& strFullPath)
{
	std::ifstream file(ibPathOf(strFullPath), std::ios::binary);
	if (!file.is_open()) {
		ibJournalError(ibT("appdata"),"Couldn't open the file '%s'.", strFullPath);
		return false;
	}

	return LoadDatabase(file);
}

bool ibApplicationInstance::LoadDatabase(std::istream& stream)
{
	// ⭐ THE BASE ALONE WHILE IT IS REPLACED: every table is cleared and written again under whoever works in it. Every
	// road passes here - the menu, `appstudio --load-database`.
	const ibSingleUserScope singleUser(ibSession::Current());

	// The archive is read to the end, and refused, before either clear. An empty
	// zip, a file that is not a zip, or a backup this build cannot read used to
	// drop the application tables and every user, then return success.
	ibZipReader zip(stream);

	ibMemoryBuffer format;
	ibMemoryBuffer application;
	ibMemoryBuffer user;
	ibMemoryBuffer data;
	bool sawFormat = false;
	bool sawApplication = false;
	bool sawUser = false;
	bool sawData = false;
	bool duplicate = false;
	bool dataBeforeApplication = false;

	for (ibString name; zip.GetNextEntry(name); ) {
		const bool isFormat = name == kArchiveFormat;
		const bool isApplication = name == ibT("application");
		const bool isUser = name == ibT("user");
		const bool isData = name == ibT("data");
		if (!isFormat && !isApplication && !isUser && !isData)
			continue;

		ibMemoryBuffer buffer;
		if (!zip.ReadEntry(buffer)) {
			ibJournalError(ibT("appdata"), "The archive entry '%s' could not be read. Nothing was cleared.", name);
			return false;
		}

		if (isFormat) {
			duplicate = duplicate || sawFormat;
			format = buffer;
			sawFormat = true;
		}
		else if (isApplication) {
			duplicate = duplicate || sawApplication;
			application = buffer;
			sawApplication = true;
		}
		else if (isUser) {
			duplicate = duplicate || sawUser;
			user = buffer;
			sawUser = true;
		}
		else {
			duplicate = duplicate || sawData;
			if (!sawApplication)
				dataBeforeApplication = true;
			data = buffer;
			sawData = true;
		}
	}

	if (duplicate) {
		ibJournalError(ibT("appdata"), "The archive repeats its format, application, user or data. Nothing was cleared.");
		return false;
	}

	// ⭐ THE ARCHIVE'S FORMAT FIRST: a later platform's is refused before anything is cleared — its rows are laid out as
	// this platform does not know. An older one's members are read as it wrote them: a release that changes how they are
	// written reads the formats before it here, by the stamp's version (docs/private/format-freeze.md).
	if (sawFormat) {
		try {
			ibReaderMemory reader(format);
			ibFormatStamp::Read(reader).Check(kBaseFormatVersion);
		}
		catch (const ibCoreException& err) {
			ibJournalError(ibT("appdata"), "%s Nothing was cleared.", err.GetErrorDescription());
			return false;
		}
	}

	// Rows can only be written once the structure holding them exists. Our own
	// writer emits application before data; a file that says otherwise is refused
	// rather than landing rows in whatever structure the database already has.
	if (dataBeforeApplication) {
		ibJournalError(ibT("appdata"), _("The file carries data before the application - it cannot be loaded"));
		return false;
	}

	if (!sawApplication || !sawUser || !sawData) {
		ibJournalError(ibT("appdata"), "The archive must contain application, user and data. Nothing was cleared.");
		return false;
	}

	if (!BufferWalks(user) || !BufferWalks(data)) {
		ibJournalError(ibT("appdata"), "The archive's user or data entry is truncated. Nothing was cleared.");
		return false;
	}

	if (activeMetaData == nullptr) {
		ibJournalError(ibT("appdata"), "There is no application to load the file into. Nothing was cleared.");
		return false;
	}

	// The application is read first by the very reader that applies it below, into a
	// separate application that nothing runs: a blob that reader refuses leaves the
	// base untouched.
	try {
		if (!ibMetaData::MakeShared<ibMetaDataApplicationFile>()->LoadApplicationFromBuffer(application)) {
			ibJournalError(ibT("appdata"), "The file has no application this build can read. Nothing was cleared.");
			return false;
		}
	}
	catch (const ibCoreException& err) {
		ibJournalError(ibT("appdata"), "%s Nothing was cleared.", err.GetErrorDescription());
		return false;
	}

	// Both clears. The old `&&` ran the user clear only when the schema clear
	// had already failed, so a restored base kept every user the archive did
	// not name. A schema clear that fails leaves the users where they were.
	if (!ClearDatabase())
		return false;
	if (!ClearTableUser())
		CreateTableUser();

	// LoadApplicationFromBuffer already RUNs the loaded tree (the
	// ibMetaDataApplication override). No separate RunDatabase here,
	// that would be a double-run (asserts !IsOpen()).
	if (!activeMetaData->LoadApplicationFromBuffer(application))
		return false;

	// The application is applied before the rows: it creates the tables,
	// with the column ids, that `data` is about to be written into. A failed
	// apply stops the load.
	if (!activeMetaData->SaveDatabase(saveApplicationFlag)) {
		ibJournalError(ibT("appdata"),_("The application from the file could not be applied - the data was not loaded"));
		return false;
	}

	if (!LoadUserInfoFromBuffer(user))
		return false;

	if (!activeMetaData->RestoreDataFromBuffer(data))
		return false;

	return true;
}

bool ibApplicationInstance::SaveDatabase(const ibString& strFullPath)
{
	// ⭐ THE BASE IS TAKEN ALONE BEFORE THE FILE IS MADE: refused, nothing is left where the unload was to go. The refusal
	// came after the open and left an empty file there (2026-12-17); the stream's own scope now finds the mode held.
	const ibSingleUserScope singleUser(ibSession::Current());

	std::ofstream file(ibPathOf(strFullPath), std::ios::binary | std::ios::trunc);
	if (!file.is_open())
	{
		ibJournalError(ibT("appdata"),"Cannot create output file %s", strFullPath);
		return false;
	}

	// ⚠ NO HALF OF AN ARCHIVE IS LEFT BEHIND: a save that stops - refused, thrown or short of disk - takes its file back.
	bool saved = false;
	try {
		saved = SaveDatabase(file);
	}
	catch (...) {
		file.close();
		ibRemoveFile(strFullPath);
		throw;
	}
	// ⚠ ON DISK WHEN THE FILE CLOSED: a full disk says so at the close, not at the last write.
	file.close();
	if (saved && !file.fail())
		return true;
	ibRemoveFile(strFullPath);
	return false;
}

bool ibApplicationInstance::SaveDatabase(std::ostream& out)
{
	// ⭐ THE BASE ALONE WHILE IT IS WRITTEN, as its load and its clear are: a record written by somebody halfway through the
	// dump is in one member and not in the other. Every road passes here - the menu, MCP database_unload.
	const ibSingleUserScope singleUser(ibSession::Current());

	// Three members, application first: a restore writes rows only into the structure the application made. A member that
	// cannot be made is not written, and a backup without one restores nothing - so none is written then. Before them,
	// the format they are written in (kArchiveFormat).
	ibZipWriter zip(out);

	ibWriterMemory bufferFormat;
	ibFormatStamp(GetFormatVersion()).Write(bufferFormat);
	if (!zip.PutNextEntry(kArchiveFormat) || !zip.Write(bufferFormat.pointer(), bufferFormat.size()))
		return false;

	ibMemoryBuffer bufferApplication;
	if (!activeMetaData->SaveApplicationToBuffer(bufferApplication))
		return false;
	if (!zip.PutNextEntry(ibT("application")) || !zip.Write(bufferApplication.GetData(), bufferApplication.GetDataLen()))
		return false;

	ibMemoryBuffer bufferUser;
	if (!SaveUserInfoToBuffer(bufferUser))
		return false;
	if (!zip.PutNextEntry(ibT("user")) || !zip.Write(bufferUser.GetData(), bufferUser.GetDataLen()))
		return false;

	ibMemoryBuffer bufferData;
	if (!activeMetaData->DumpDataToBuffer(bufferData))
		return false;
	if (!zip.PutNextEntry(ibT("data")) || !zip.Write(bufferData.GetData(), bufferData.GetDataLen()))
		return false;

	// The central directory: an archive without it is a file that exists and is not a zip.
	return zip.Close();
}

bool ibApplicationInstance::ClearDatabase()
{
	if (activeMetaData == nullptr)
		return false;

	// The base alone while it is emptied, as while it is unloaded and loaded.
	const ibSingleUserScope singleUser(ibSession::Current());

	if (!activeMetaData->ReCreateDatabase())
		return false;

	return true;
}

ibString ibApplicationInstance::GetDatabaseDescription() const
{
	// Where the base lives: a PostgreSQL server's database, or a Firebird folder.
	if (!m_strServer.IsEmpty())
		return m_strServer + ibT(":") + m_strPort + ibT("/") + m_strDatabase;
	return m_strFile;
}

///////////////////////////////////////////////////////////////////////////////


