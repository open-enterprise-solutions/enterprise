#include "backend/logger/loggerReader.h"

#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/preparedStatement.h"
#include "backend/databaseLayer/databaseResultSet.h"
#include "core/fileSystem.h"

#include <algorithm>
#include <ctime>   // mktime — a month's first instant on the machine's clock

namespace {

// The first instant of a month on this machine's clock, in milliseconds since 1970 UTC - what wxDateTime(1, month, year)
// held. A 13th month is January of the next year (mktime carries it).
long long MonthStartMillis(int year, int month)
{
    std::tm parts{};
    parts.tm_year = year - 1900;
    parts.tm_mon = month - 1;
    parts.tm_mday = 1;
    parts.tm_isdst = -1;   // the zone says whether summer time is on
    return static_cast<long long>(std::mktime(&parts)) * 1000;
}

bool ParseLogFileName(const ibString& name, int& year, int& month)
{
    // Expected: oes_YYYY_MM.olg
    if (!name.StartsWith(ibT("oes_"))) return false;
    long y = 0, m = 0;
    if (!name.Mid(4, 4).ToLong(&y)) return false;
    if (!name.Mid(9, 2).ToLong(&m)) return false;
    year  = static_cast<int>(y);
    month = static_cast<int>(m);
    return year >= 1970 && month >= 1 && month <= 12;
}

// Returns true when the year-month bucket intersects the filter's
// date range. Bounded by 0 → "no constraint".
bool MonthInRange(int year, int month,
                  long long from_ms, long long to_ms)
{
    if (from_ms == 0 && to_ms == 0) return true;

    // Convert (year, month) bucket to ms range [start, nextMonthStart).
    const long long bucketStart = MonthStartMillis(year, month);
    const long long bucketEnd   = MonthStartMillis(year, month + 1);

    if (from_ms != 0 && bucketEnd   <= from_ms) return false;
    if (to_ms   != 0 && bucketStart >= to_ms)   return false;
    return true;
}

// Build the WHERE clause + bind values from the filter. Returns the
// SQL fragment (without leading WHERE / AND). bindStrings receives
// string params in positional order; bindInts receives int params in
// positional order. The caller binds them after a shared statement
// prefix.
//
// We keep two parallel arrays (str / int) instead of one heterogeneous
// list to dodge wxVariant churn — bind sites are statically typed via
// SetParamString / SetParamInt at the call site below.
struct BoundFilter {
    ibString               where;       // "" or "ts_ms >= ? AND ..."
    std::vector<ibString>  strs;
    std::vector<long long> nums;     // mixed int / longlong storage
    // Order in which params are bound 1..N:
    //   p[i].first  == 'S' → strs[stringIdx++]
    //   p[i].first  == 'L' → nums[longIdx++] as double
    //   p[i].first  == 'I' → nums[longIdx++] as int
    std::vector<char> kinds;
};

BoundFilter BuildWhere(const ibLogFilter& f)
{
    BoundFilter b;
    ibString w;
    auto andAdd = [&](const ibString& clause) {
        if (!w.IsEmpty()) w += ibT(" AND ");
        w += clause;
    };

    if (f.from_ms != 0)        { andAdd(ibT("ts_ms >= ?")); b.nums.push_back(f.from_ms); b.kinds.push_back('L'); }
    if (f.to_ms   != 0)        { andAdd(ibT("ts_ms <  ?")); b.nums.push_back(f.to_ms);   b.kinds.push_back('L'); }
    // 🛑⭐⭐ AUDIT IS A KIND, NOT A SEVERITY, and it sits at 3 — above Error(2) — on a scale this
    // query reads as a THRESHOLD. So a plain `level >= ?` answered "show me the errors" with every
    // login, every document write and every assistant call in the base, and the actual failures were
    // nowhere among them. MEASURED 2026-09-06: `journal_read {level: error}` came back with fifteen
    // rows, all of them audit, not one error. The one question the journal exists to answer -
    // "what broke here while nobody was looking" - could not be asked at all.
    //
    // ⭐ SO THE LADDER STOPS AT ERROR, and audit is reachable only by asking for it BY NAME. Two
    // meanings had been folded into one number; this separates them at the only place that reads it.
    if (f.min_level >= 0) {
        if (f.min_level == static_cast<int>(ibLogLevel::Audit)) {
            andAdd(ibT("level = ?"));
            b.nums.push_back(f.min_level);
            b.kinds.push_back('I');
        }
        else {
            andAdd(ibT("level >= ? AND level <> ?"));
            b.nums.push_back(f.min_level);
            b.kinds.push_back('I');
            b.nums.push_back(static_cast<int>(ibLogLevel::Audit));
            b.kinds.push_back('I');
        }
    }
    if (!f.user_name.IsEmpty()){ andAdd(ibT("user_name = ?")); b.strs.push_back(f.user_name); b.kinds.push_back('S'); }
    if (!f.session_id.IsEmpty()){ andAdd(ibT("session_id = ?")); b.strs.push_back(f.session_id); b.kinds.push_back('S'); }
    if (!f.source.IsEmpty())   { andAdd(ibT("source = ?"));    b.strs.push_back(f.source);    b.kinds.push_back('S'); }
    if (!f.event_type.IsEmpty()){andAdd(ibT("event_type = ?"));b.strs.push_back(f.event_type);b.kinds.push_back('S'); }
    if (!f.ref_guid.IsEmpty()) { andAdd(ibT("ref_guid = ?"));  b.strs.push_back(f.ref_guid);  b.kinds.push_back('S'); }
    if (!f.search.IsEmpty())   { andAdd(ibT("message LIKE ?"));b.strs.push_back(ibT("%") + f.search + ibT("%")); b.kinds.push_back('S'); }

    b.where = w;
    return b;
}

void BindParams(ibPreparedStatement* stmt, const BoundFilter& b)
{
    std::size_t s = 0, n = 0;
    int pos = 1;
    for (char k : b.kinds) {
        switch (k) {
        case 'S': stmt->SetParamString(pos, b.strs[s++]); break;
        case 'L': stmt->SetParamDouble(pos, static_cast<double>(b.nums[n++])); break;
        case 'I': stmt->SetParamInt   (pos, static_cast<int>(b.nums[n++])); break;
        }
        ++pos;
    }
}

}   // namespace

ibLoggerReader::ibLoggerReader(const ibString& dir)
    : m_dir(dir) {}

std::vector<ibString> ibLoggerReader::CollectFiles(const ibLogFilter& filter) const
{
    std::vector<ibString> files;
    if (m_dir.IsEmpty() || !ibDirExists(m_dir)) return files;

    ibDir d(m_dir);
    if (!d.IsOpened()) return files;

    // Pair (year*100 + month) → fullPath for deterministic newest-first sort.
    std::vector<std::pair<int, ibString>> tagged;
    ibString name;
    bool more = d.GetFirst(&name, ibT("*.olg"), ibDIR_FILES);
    while (more) {
        int y = 0, m = 0;
        if (ParseLogFileName(name, y, m) && MonthInRange(y, m, filter.from_ms, filter.to_ms)) {
            tagged.emplace_back(y * 100 + m,
                                m_dir + ibFILE_SEP_PATH + name);
        }
        more = d.GetNext(&name);
    }
    std::sort(tagged.begin(), tagged.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });
    files.reserve(tagged.size());
    for (auto& p : tagged) files.push_back(std::move(p.second));
    return files;
}

std::vector<ibLogRow> ibLoggerReader::Query(const ibLogFilter& filter)
{
    std::vector<ibLogRow> rows;
    const auto files = CollectFiles(filter);
    if (files.empty()) return rows;

    BoundFilter bf = BuildWhere(filter);
    ibString sql = ibT("SELECT ts_ms, level, session_id, user_name, host,"
                       " source, event_type, message, ref_guid, ref_meta_id, details"
                       " FROM log_entry");
    if (!bf.where.IsEmpty()) sql += ibT(" WHERE ") + bf.where;
    sql += ibT(" ORDER BY ts_ms DESC, id DESC");
    // LIMIT bound per-file (after offset within file order). Whole-result
    // pagination needs cross-file sort then cut; for MVP we cap per-file
    // at limit + offset so we always have enough to fulfil the final cut.
    if (filter.limit != 0) {
        sql += ibString::Format(ibT(" LIMIT %zu"), filter.limit + filter.offset);
    }

    const std::size_t cap = filter.limit == 0
        ? static_cast<std::size_t>(-1)
        : filter.limit;
    std::size_t skipped = 0;

    for (const ibString& path : files) {
        ibDatabaseLayerSQLite db;
        if (!db.Open(path)) continue;
        try {
            ibPreparedStatement* raw = db.PrepareStatement(ibT("%s"), sql);   // a statement is data, not a format
            if (raw == nullptr) { db.Close(); continue; }
            ibStatementGuard stmt(&db, raw);
            BindParams(raw, bf);

            ibDatabaseResultSet* rs = raw->RunQueryWithResults();
            if (rs == nullptr) { db.Close(); continue; }

            while (rs->Next()) {
                if (filter.offset > 0 && skipped < filter.offset) {
                    ++skipped;
                    continue;
                }
                ibLogRow r;
                r.ts_ms       = static_cast<long long>(rs->GetResultDouble(1));
                r.level       = rs->GetResultInt(2);
                r.session_id  = rs->GetResultString(3);
                r.user_name   = rs->GetResultString(4);
                r.host        = rs->GetResultString(5);
                r.source      = rs->GetResultString(6);
                r.event_type  = rs->GetResultString(7);
                r.message     = rs->GetResultString(8);
                r.ref_guid    = rs->GetResultString(9);
                r.ref_meta_id = rs->GetResultLong(10);   // written as a whole number: a package's metaId passes 2^53

                // …and the payload, read back as the bytes it was stored as. Asked for LAST because a blob

                // is the one field worth not fetching until the row is otherwise wanted.

                rs->GetResultBlob(11, r.details);
                rows.push_back(std::move(r));
                if (rows.size() >= cap) break;
            }
            raw->CloseResultSet(rs);
        } catch (...) {
            // Swallow per-file errors — corrupted .olg in middle of
            // dir set should not kill the whole query.
        }
        db.Close();
        if (rows.size() >= cap) break;
    }
    return rows;
}

std::size_t ibLoggerReader::Count(const ibLogFilter& filter)
{
    const auto files = CollectFiles(filter);
    if (files.empty()) return 0;

    BoundFilter bf = BuildWhere(filter);
    ibString sql = ibT("SELECT COUNT(*) FROM log_entry");
    if (!bf.where.IsEmpty()) sql += ibT(" WHERE ") + bf.where;

    std::size_t total = 0;
    for (const ibString& path : files) {
        ibDatabaseLayerSQLite db;
        if (!db.Open(path)) continue;
        try {
            ibPreparedStatement* raw = db.PrepareStatement(ibT("%s"), sql);   // a statement is data, not a format
            if (raw == nullptr) { db.Close(); continue; }
            ibStatementGuard stmt(&db, raw);
            BindParams(raw, bf);

            ibDatabaseResultSet* rs = raw->RunQueryWithResults();
            if (rs != nullptr && rs->Next()) {
                total += static_cast<std::size_t>(rs->GetResultInt(1));
            }
            if (rs) raw->CloseResultSet(rs);
        } catch (...) {
            // ignore — see Query.
        }
        db.Close();
    }
    return total;
}
