#ifndef __FIREBIRD_DATABASE_LAYER_H__
#define __FIREBIRD_DATABASE_LAYER_H__

#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/firebird/engine/ibase.h"

#include <functional>   // the maintenance pass's cancel — the calling session's run, asked
#include <memory>       // std::shared_ptr — m_pInterface is ref-counted (shared with the maintenance scheduler)

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
class ibInterfaceFirebird;
#endif

class BACKEND_API ibDatabaseLayerFirebird : public ibDatabaseLayer
{
	// FB 5 supports 4096 / 8192 / 16384 / 32768. 32768, the largest: an index key ends near a quarter of the page,
	// and a string under UNICODE's order is keyed by 6 bytes a character — on 16 KB pages an indexed string ended
	// near 680 characters, on 32 KB a string of 1024 is indexed with the row reference after it (Max, 2026-12-02:
	// "I want to put a length of 1024"; measured). The base grows by what each table and index holds in pages of
	// its own, not by its rows: the demo base restored at 32 KB is 69 MB against 59 at 16, a table of 200 000 rows
	// the same 49 MB on both. A row's own limit (64 KB) does not depend on the page. The page cache is kept in
	// BYTES (num_buffers, Open). The DPB field is a 2-byte little-endian value; 32768 fits it unsigned.
	const int32_t m_pageSize = 32768;

	// …and the page the ATTACHED base actually has, as an index-key ceiling (GetMaxIndexKeyBytes). A base
	// created before the page size was written right is 4 KB for life. 0 = not read.
	unsigned int m_maxIndexKeyBytes = 0;

	// …and the strings' order the attached base reads (GetDialect): the driver's, or, where this Firebird lacks the ICU
	// the base registered its UNICODE order under, the base's own, as before the kit carried ICU (Open).
	ibDialectDictionary m_dialect = Dialect();

public:
	// ctor()
	ibDatabaseLayerFirebird();
	ibDatabaseLayerFirebird(const ibString& strDatabase);
	ibDatabaseLayerFirebird(const ibString& strDatabase, const ibString& strUser, const ibString& strPassword);
	ibDatabaseLayerFirebird(const ibString& strServer, const ibString& strDatabase, const ibString& strUser, const ibString& strPassword);
	ibDatabaseLayerFirebird(const ibString& strServer, const ibString& strDatabase, const ibString& strUser, const ibString& strPassword, const ibString& strRole);

	ibDatabaseLayerFirebird(isc_db_handle pDatabase) { m_pDatabase = pDatabase; }

	ibDatabaseLayerFirebird(const ibDatabaseLayerFirebird& src);

	// dtor()
	virtual ~ibDatabaseLayerFirebird();

	// open database
	virtual bool Open();
	virtual bool Open(const ibString& strDatabase);
	virtual bool Open(const ibString& strDatabase, const ibString& strUser, const ibString& strPassword);
	virtual bool Open(const ibString& strServer, const ibString& strDatabase, const ibString& strUser = ibEmptyString, const ibString& strPassword = ibEmptyString);

	// close database  
	virtual bool Close();

	// Is the connection to the database open?
	virtual bool IsOpen();

	// Cancel what this attachment is running — fb_cancel_operation(raise), from any thread (see the base).
	virtual void Cancel();

	/// clone database
	virtual std::shared_ptr<ibDatabaseLayer> Clone() { return std::make_shared<ibDatabaseLayerFirebird>(*this); }

	// IsActiveTransaction inherits the base-class default (m_txDepth > 0).
	// Driver transaction primitives (DoBeginTransaction / DoCommit /
	// DoRollBack) are protected — see below.

	static int TranslateErrorCode(int nCode);
	// …OF A STATUS VECTOR — the code every error path of this driver records: the primary gds code,
	// status[1], whatever the SQLCODE says. Recording the SQLCODE instead (-803 for a duplicate key)
	// left ClassifyDatabaseError below nothing to match, so a key violation surfaced as Unknown.
	static int TranslateErrorCode(const void* status);
	// The portable Kind of a gds code — recorded with the code wherever the driver reads one
	// (SetErrorCode(code, kind)): the layer, the prepared statement, its wrapper, the result set and
	// the blob writes. FB has no SQLSTATE — the gds code is the identifier.
	static ibBackendDatabaseException::Kind ClassifyDatabaseError(int code);
	//static ibString TranslateErrorCodeToString(ibInterfaceFirebird* pInterface, int nCode, ISC_STATUS_ARRAY status);
	static ibString TranslateErrorCodeToString(ibInterfaceFirebird* pInterface, int nCode, void* status);
	static bool IsAvailable();

	// The transaction (its parameter buffer) a statement is run in when none is open: a reading's own, that only reads and
	// sees at each run what is committed by then; empty - Firebird's default, a snapshot that may write.
	static const std::string& GetReadingMode(const ibString& sql);

	void SetServer(const ibString& strServer) { m_strServer = strServer; }
	void SetDatabase(const ibString& strDatabase) { m_strDatabase = strDatabase; }
	void SetUser(const ibString& strUser) { m_strUser = strUser; }
	void SetPassword(const ibString& strPassword) { m_strPassword = strPassword; }
	void SetRole(const ibString& strRole) { m_strRole = strRole; }

	// Database schema API contributed by M. Szeftel (author of wxActiveRecordGenerator)
	virtual bool TableExists(const ibString& table);
	virtual bool ViewExists(const ibString& view);
	virtual std::vector<ibString> GetTables();
	virtual std::vector<ibString> GetViews();
	virtual std::vector<ibString> GetColumns(const ibString& table);

	virtual ibString GetDatabaseLayerName() const override { return ibT("Firebird"); }

	static const ibDialectDictionary& Dialect();                       // FB dialect (no instance needed)
	virtual const ibDialectDictionary& GetDialect() const override;    // polymorphic access for L2

	// The attached base's own ceiling — read from its page at Open; the dialect's when it could not be read.
	virtual unsigned int GetMaxIndexKeyBytes() const override {
		return m_maxIndexKeyBytes != 0 ? m_maxIndexKeyBytes : ibDatabaseLayer::GetMaxIndexKeyBytes();
	}

	// Derived-state materialisation (register totals). Firebird is the DEFAULT embedded
	// database, so this is the dialect most installations will actually run, and it is also
	// the one that diverges most: an accumulating upsert must be MERGE (UPDATE OR INSERT ..
	// MATCHING can only replace), and there is no date_trunc — period truncation is built
	// from EXTRACT + DATEADD. Both differences are absorbed here, in data.
	// (docs/private/register-totals-strategy.md)
	static const ibMaterializationDialect& MaterializationDialect();
	virtual const ibMaterializationDialect* GetMaterializationDialect() const override;

	// FB-specific: route to `ReconnectIfLeaderChanged()` so callers
	// holding long-lived connections (session registry's heartbeat /
	// snapshot jobs) can recover after a leader handoff without
	// looping forever on the dead TCP socket to the old leader's
	// spawned firebird.exe.
	virtual bool ReconnectIfStale() override;


	// Row-lock dialect now lives in the dialect dictionary (m_rowLockSuffix=" WITH LOCK",
	// m_rowLockNoWaitSuffix=""); FB's NOWAIT rides the TPB (isc_tpb_nowait via ibTxOptions::noWait).

	// Housekeeping this connection can do on its own database: sweep, and the
	// periodic backup/restore cycle. Runs whatever is due and returns whether
	// anything did.
	//
	// A METHOD rather than a service with its own copy of the parameters — the
	// interface, the path and the credentials are already here, valid for as long
	// as this connection is checked out of the pool. The previous shape cached
	// them in a process-wide singleton and then had to prove the cache outlived
	// nothing it shouldn't; a connection borrowed for the call proves that by
	// construction.
	//
	// Called by the `firebird.maintenance` job on its own session's connection,
	// so the blocking Services API calls are on a worker rather than on any
	// thread someone is waiting on.
	//
	// `cancelled` — asked on every poll iteration of the Services API
	// wait, and the ONLY way out of a pass in flight: a sweep is allowed 30
	// minutes and a worker still inside one holds up the pool's shutdown for
	// exactly that long. No default argument on purpose — a caller with
	// nothing to offer here is a caller nobody can stop, and that shape is
	// what hung shutdown until 2026-08-03. What it asks must outlive the call;
	// the job asks its session's run, and the session outlives the task.
	// One maintenance pass each, run unconditionally — the caller (the platform jobs
	// firebird.sweep / firebird.backup / firebird.statistics) already decided that it is due. The cancel is the
	// running session's: a Services API pass is minutes of polling with no interpreter boundary in
	// it, so it is the only thing that can stop it — the pool's shutdown and an administrator's
	// cancel both arrive through it. Returns whether the operation reported success.
	bool RunSweepNow(const std::function<bool()>& cancelled);
	bool RunBackupRestoreNow(const std::function<bool()>& cancelled);
	// What the optimizer knows of an index — how many values it tells apart — counted anew (SET STATISTICS), a
	// transaction an index: of every one, or of those that were counted while their tables were empty and are not now.
	enum class ibIndexes { Every, Uncounted };
	bool RunStatisticsNow(const std::function<bool()>& cancelled, ibIndexes which = ibIndexes::Every);

	// How many transactions of garbage a sweep would clear — the oldest snapshot minus the oldest
	// interesting transaction, off MON$DATABASE: the number Firebird's own automatic sweep watched,
	// asked by the job that owns sweeping now. False when the monitoring table cannot be read.
	bool GetSweepBacklog(long long& transactions);

	// Sweep, backup and index statistics (ibFirebirdMaintenanceJob) — where WE maintain this base ourselves, see
	// m_localMaintenanceEligible below.
	virtual void RegisterJobs(class ibApplicationInstance* applicationInstance) override;

protected:

	// query database
	virtual int DoRunQuery(const ibString& strQuery, bool bParseQuery);
	virtual ibDatabaseResultSet* DoRunQueryWithResults(const ibString& strQuery);

	// ibPreparedStatement support
	virtual ibPreparedStatement* DoPrepareStatement(const ibString& strQuery);

	// Driver-level transaction primitives. The base-class nesting
	// counter (m_txDepth) guarantees these fire only on outermost
	// 0↔1 transitions, so we hold a single isc_tr_handle — no stack
	// of transactions is required. (FB's native API does support
	// concurrent TXs per connection, but nothing in OES needs that.)
	virtual void DoBeginTransaction(const ibTxOptions& opts) override;
	virtual void DoCommit() override;
	virtual void DoRollBack() override;

private:

	void InterpretErrorCodes();

	// Reconnect-on-leader-handoff. When `firebirdLeaderMode` reports a
	// connect URL different from `m_currentConnectUrl` (leader died /
	// handed off / we self-promoted), close the existing FB handle
	// (best-effort) and re-attach against the new URL. Returns true
	// if a reattach happened (so caller knows the previous TX / cursor
	// state is gone), false on no-op (URL still matches or remote mode).
	//
	// Called from `DoBeginTransaction` — single point where we know
	// there's no in-flight TX / prepared statement / open cursor to
	// surprise. Mid-TX connection loss continues to surface as a
	// regular exception; the *next* BeginTransaction picks up the
	// reconnect.
	bool ReconnectIfLeaderChanged();

	// Hand a server-side statement handle back on a path where nobody else will. Errors are ignored
	// BY CONTRACT: this runs while another failure is already on its way to the caller, and that one
	// is the error worth reporting. Interpret the original status BEFORE calling — this overwrites it.
	void FreeStatementQuietly(isc_stmt_handle& statement);

	// URL that the current `isc_db_handle` was attached with. Set on
	// successful `Open`; compared against `ibFirebirdLeaderMode::
	// CurrentConnectUrl()` on the reconnect path. Empty when no
	// connection / standalone mode (no leader-mode involvement).
	ibString m_currentConnectUrl;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	// Ref-counted: the maintenance scheduler (a process singleton) borrows this
	// interface and may outlive THIS pooled connection. Shared ownership keeps
	// the fbclient function table alive until BOTH the driver and the scheduler
	// release it, so a reaped donor connection cannot dangle the worker's pointer.
	std::shared_ptr<ibInterfaceFirebird> m_pInterface;
#endif

	// Is this base one WE may maintain ourselves — a local standalone file, not leader-mode, not a
	// remote server? Decided at Open, because the driver is what knows; ACTED ON in RegisterJobs,
	// which the opening calls after sys_job exists. Declaring a job writes a row, and Open runs before there is
	// anywhere to write it — see the note at the assignment.
	bool m_localMaintenanceEligible = false;

	ibString m_strServer;
	ibString m_strDatabase;
	ibString m_strUser;
	ibString m_strPassword;
	ibString m_strRole;

	// Single active transaction handle (0 when no TX is open). The
	// base class collapses nested Begin/Commit calls onto this slot,
	// so there's no need for a stack.
	isc_tr_handle m_pTransaction = 0;

	// ⭐⭐ OUR TRANSACTION DIED WITHOUT THE BASE BEING TOLD.
	//
	// The base owns m_txDepth and drivers must not touch it, so when this driver loses the native
	// handle on its own initiative — Close(), or ReconnectIfLeaderChanged() swapping the attachment
	// underneath an open TX — the two books stop agreeing: IsActiveTransaction() keeps answering YES
	// over a handle that is 0.
	//
	// That silence is what made a failed apply unrecoverable. A statement arriving with no handle
	// looks exactly like a statement arriving outside a transaction, so it opened a "quickie" TX of
	// its own AND COMMITTED IT — every ALTER after the loss went durable one by one, and the RollBack
	// the apply ended with rolled back nothing. The schema moved ahead of the application, and no
	// later apply could bring them back together.
	//
	// So the loss is RECORDED rather than inferred. While set, a statement refuses instead of
	// committing on its own, and a commit refuses instead of reporting success for work that is gone.
	// Cleared by DoBeginTransaction (a new TX is a new fact) and by DoRollBack (which is what the
	// caller wanted anyway — there is nothing left to undo).
	bool m_txLost = false;

	// The number the open transaction writes under, and the one this attachment was last told (TellWriter): what the split
	// totals choose a shard by. Held from the start of a transaction that may write to its end.
	void TellWriter();
	std::shared_ptr<class ibFirebirdWriter> m_writer;
	int m_writerTold = -1;

	isc_db_handle m_pDatabase;
	void *m_pStatus;
};

#endif // __FIREBIRD_DATABASE_LAYER_H__

