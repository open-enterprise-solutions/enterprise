#ifndef __IB_LOGGER_H__
#define __IB_LOGGER_H__

#include "backend/backend.h"
#include "backend/logger/loggerEntry.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

class ibLoggerQueue;
class ibLoggerSink;
class ibLoggerWriter;
class ibValue;

// ibLogger — central audit + trace facade.
//
// One per process, owned by ibApplicationInstance. Callers go through the
// `ibLog` macro: `ibLog->Audit("auth", "login", _("ok"))`.
//
// Routing:
//   - All entries go to the local SQLite sink (.olg files). In file-mode
//     the directory is next to the database file; in server-mode it's
//     under %LOCALAPPDATA%\OES\<config>\logs.
//   - PG / network sinks are deferred until compute-server arrives —
//     until then admins view a client's journal locally on that client.
//
// Methods never throw. Backend-internal errors are swallowed and a
// dropped-count surfaces as a self-log row from the writer.
class BACKEND_API ibLogger {
public:
    // Owned by ibApplicationInstance (`m_logger`) — production callers reach
    // it through `ibApplicationInstance::GetLogger()` or the `ibLog` macro.
    // The ctor stays public only so unit tests (tests/test_logger.cpp)
    // can construct standalone instances against scratch directories;
    // application code MUST NOT instantiate it directly.
    explicit ibLogger(const ibString& dir,
                      std::size_t maxQueue = 100000,
                      std::size_t maxBatch = 256,
                      int         maxWaitMs = 100);
    ~ibLogger();

    // Below-threshold entries are dropped before any formatting work
    // runs in the caller — callers should branch on IsEnabled(level)
    // before building the message string at hot sites. Audit is always
    // enabled regardless of m_minLevel (business events never silenced).
    void SetMinLevel(ibLogLevel level) { m_minLevel = level; }
    bool IsEnabled(ibLogLevel level) const {
        return level == ibLogLevel::Audit
            || static_cast<int>(level) >= static_cast<int>(m_minLevel);
    }

    ibLogger(const ibLogger&)            = delete;
    ibLogger& operator=(const ibLogger&) = delete;

    // Audit — business events (login / document write / DDL apply / ...).
    // This is the activity-log surface.
    void Audit(const ibString& source,
               const ibString& event_type,
               const ibString& message);
    void Audit(const ibString& source,
               const ibString& event_type,
               const ibString& message,
               const ibValue&  details);

    // Object-bound audit: viewer uses (refMetaId, refGuid) to drill
    // from the journal row back to the live record. refGuid is the
    // object's guid in string form (ibGuid::str()); refMetaId is the
    // application's metaId of the catalog/document type. Empty refGuid degrades
    // to the non-ref overload — admins still see the row, just
    // without drill-down.
    void Audit(const ibString& source,
               const ibString& event_type,
               const ibString& message,
               const ibString& refGuid,
               const ibAppMetaId&             refMetaId);

    // Trace — technical events for the developer.
    void Info (const ibString& source, const ibString& event_type, const ibString& message);
    void Warn (const ibString& source, const ibString& event_type, const ibString& message);
    void Error(const ibString& source, const ibString& event_type, const ibString& message);

    const ibString& GetLogDir() const { return m_dir; }

    // Start a background thread that runs ibLoggerSweep::RunOnce every
    // ~24h. retentionDays = how old .olg files must be before deletion.
    // Idempotent — second call no-ops. Stopped automatically in dtor.
    void StartDailySweep(int retentionDays);

    // Block until the writer has drained the current queue. Used by tests
    // and by ~ibApplicationInstance to flush before pool shutdown.
    void FlushBlocking();

private:
    void Emit(ibLogLevel level,
              const ibString& source,
              const ibString& event_type,
              const ibString& message,
              const ibValue*  details,
              const ibString* refGuid   = nullptr,
              const ibAppMetaId& refMetaId = ibAppMetaId());

    static long long NowMillis();
    static ibString     HostName();

    void SweepLoop();

    ibString                          m_dir;
    std::shared_ptr<ibLoggerQueue>    m_queue;
    std::shared_ptr<ibLoggerSink>     m_sink;
    std::unique_ptr<ibLoggerWriter>   m_writer;
    ibLogLevel                        m_minLevel = ibLogLevel::Info;

    // Daily sweep background — owned here so the thread joins inside
    // ~ibLogger before the sink dies.
    std::thread                       m_sweepThread;
    std::mutex                        m_sweepMutex;
    std::condition_variable           m_sweepCv;
    std::atomic<bool>                 m_sweepStop{false};
    int                               m_sweepRetentionDays = 0;

    // Subscribes to the diagnostics bus for as long as the logger lives, so a
    // script that fails at execution leaves a row behind. Declared LAST so it
    // is destroyed FIRST — unsubscribing before the queue and sink it writes
    // through go away.
    std::unique_ptr<class ibLoggerDiagnosticSink> m_diagnosticSink;
};

#endif
