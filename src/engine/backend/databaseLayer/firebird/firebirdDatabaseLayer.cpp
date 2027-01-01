#include "firebirdDatabaseLayer.h"

#include "backend/appData.h"                          // ibInstanceStorage — where a base lives
#include "backend/databaseLayer/databaseDriver.h"
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/databaseLayer/databaseLayerException.h"

#include "engine/ibase.h"

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
#include "firebirdInterface.h"
#endif

#include "firebirdPreparedStatement.h"
#include "firebirdResultSet.h"
#include "firebirdLeaderMode.h"
#include "firebirdLocalServer.h"
#include "firebirdMaintenanceScheduler.h"
#include "firebirdMaintenance.h"   // RunSweep / RunBackupRestoreCycle — the work itself
#include "firebirdCommon.h"        // ibFb::NowUnixMs
#include "core/fileSystem.h"         // ibFileExists / ibPathOf

#include <atomic>
#include <chrono>
#include <ctime>
#include <mutex>
#include <random>   // where a process's writers are numbered from
#include <set>

// ⭐⭐ THE NUMBER A WRITING TRANSACTION GOES BY — the least that no other open transaction of this process holds. The
// split totals choose a row's shard by it (MaterializationDialect, below), so transactions that write at the same time
// write different rows: as many of them as there are shards never meet.
//
// The connection's own number (CURRENT_CONNECTION) told them apart by chance only: of eight postings at once the
// connections 155 and 163, 156 and 164, 158 and 166 were pairs of one shard, and each pair went one after the other to
// the end of its transaction — a ledger written by eight callers at 1.2 times the pace of one (measured 2026-12-23). And
// a single writer kept a row for every connection it had ever come by: 2.5 rows a key where one holds the total.
//
// Numbered from a place of its own in each process: two programs of one base, a writer each, are not both the first.
class ibFirebirdWriter {
public:
	ibFirebirdWriter() {
		ibTaken& taken = Taken();
		std::lock_guard<std::mutex> lock(taken.m_mutex);
		while (!taken.m_numbers.insert(m_number).second)
			++m_number;
	}
	~ibFirebirdWriter() {
		ibTaken& taken = Taken();
		std::lock_guard<std::mutex> lock(taken.m_mutex);
		taken.m_numbers.erase(m_number);
	}
	ibFirebirdWriter(const ibFirebirdWriter&) = delete;
	ibFirebirdWriter& operator=(const ibFirebirdWriter&) = delete;

	int Number() const { return Taken().m_from + m_number; }

private:
	struct ibTaken {
		std::mutex    m_mutex;
		std::set<int> m_numbers;
		const int     m_from = static_cast<int>(std::random_device{}() % 64);
	};
	static ibTaken& Taken() {
		static ibTaken* const s_taken = new ibTaken;   // outlives the connections a static still holds at exit
		return *s_taken;
	}
	int m_number = 0;
};

// Firebird SQL dialect — owned by the driver. Static holds the definition (a
// test reads it without constructing the driver); virtual GetDialect() exposes
// it to L2. No central factory, no type-switch.
const ibDialectDictionary& ibDatabaseLayerFirebird::Dialect()
{
	static const ibDialectDictionary s_dialect = [] {
		ibDialectDictionary d;
		d.m_paramStyle  = ibParamStyle::QuestionMark;
		d.m_pagination  = ibPagination::FirstSkip;    // SELECT FIRST n SKIP m
		d.m_boolForm    = ibBoolForm::Smallint;       // no native boolean pre-FB3
		d.m_selectFromDual = ibT("RDB$DATABASE");     // FB has no bare FROM-less SELECT — the WITH-CHECK one-row source needs a dummy table
		// 🛑 THE BOUND IS ON THE PATH, NOT ON ONE ALIAS. A relation inside nested derived tables is named in the BLR by
		// the aliases of every table around it, joined — and that string has a length of one byte: past ~210 characters
		// the request is refused as "invalid request BLR … expected record selection expression clause", the offending
		// byte a letter of an alias. Measured 2026-09-17 on the vendored 5.0.5: a balance re-keyed by turnovers-only
		// account dimensions nested seven derived tables under 31-character aliases (214 characters) and failed; the same
		// statement with its outer alias 20 characters long ran, and 26 failed. (The note on the field read the
		// 2026-09-16 failure as aliases sharing their first 31 characters; the 31 fixed it by shortening the path.)
		// Twelve — three of the head and the hash — keeps ten levels near 130.
		d.m_maxAliasLength = 12;
		d.m_maxParameters = 32767;                    // measured on the vendored 5.0.5 (2026-10-05): 30 000 ran, 50 000 refused
		d.m_maxNumberPrecision = 38;                  // NUMERIC past 18 digits is a 128-bit integer (Firebird 4+)
		d.m_groupByPosition = true;                   // GROUP BY 2 — a key that binds a value is named by its position
		// A `?` in a SELECT list is untyped here (-804), and the batched INSERT is spelled as
		// SELECTs — so each one names the column it is going into and lets FB look the type up.
		d.m_batchInsertCast = ibT("CAST({value} AS TYPE OF COLUMN {table}.{column})");   // FB 2.5+
		// UPDATE OR INSERT … MATCHING (pk) — no separate update body.
		d.m_upsertTemplate   = ibT("UPDATE OR INSERT INTO {table} ({columns}) VALUES ({values}) MATCHING ({keys})");
		d.m_upsertUpdateItem = ibEmptyString;
		d.m_returningClause  = ibT("RETURNING");      // FB 2.1+
		d.m_features.m_window = true;                 // FB3+
		// 🛑 FIREBIRD HAS NO `GROUP BY ROLLUP` — not through 5.0, whatever this line used to claim.
		// MEASURED 2026-08-22 against the vendored engine (5.0.5.1821): its parser's keyword table
		// carries PARTITION / OVER / WINDOW / MERGE / RETURNING / LATERAL and carries neither ROLLUP
		// nor CUBE nor GROUPING. (LATERAL is itself a 5.0 word, so the engine measured IS the fifth.)
		//
		// The comment that said "FB5" was inferred from the shipped security5.fdb, not from the
		// engine — and it was harmless only while nothing ever asked: the totals push-down could not
		// fire at all until 2026-08-22. The moment it could, this flag would have sent every grouped
		// report into a statement Firebird rejects. PostgreSQL keeps the road.
		//
		// ⏭ IT ARRIVES IN FIREBIRD 6 (Max), and then this is a ONE-LINE change: everything above the
		// flag — the levels, the grouping sets, the GROUPING flags, the tree assembled from them — is
		// already built and does not care which engine folds. Nothing costly is lost meanwhile:
		// Firebird runs in-process, so "hand the work to the server" has no server to hand it to, and
		// the RAM fold is the same work in the same address space.
		// ⚠ MEASURED, not recalled: the vendored engine's keyword table (plugins/engine13.dll,
		// 5.0.5.1821) carries PARTITION / OVER / WINDOW / MERGE / RETURNING / LATERAL and carries
		// neither ROLLUP nor CUBE nor GROUPING. It arrives in Firebird 6, and then this is a one-line
		// change — everything above the flag is already built and does not care which engine folds.
		//
		// ⭐ AND THE FLAG IS THE WHOLE DECISION (Max): set it true and the statement goes out in that
		// form, the engine refuses it, the report dies and stays dead until the flag is corrected.
		// Never a quiet fall back to memory — that is how a wrong flag lives for years. Which also
		// makes it the probe for "did this reach the server at all": if nothing failed, nothing went.
		// 🛑 NEITHER — MEASURED LIVE against the vendored 5.0.5.1821, twice, 2026-08-22:
		//     `SELECT … GROUPING(f) … GROUP BY ROLLUP(f)`  ->  -804 Function unknown: GROUPING
		//     `SELECT …            … GROUP BY ROLLUP(f)`   ->  -804 Function unknown: ROLLUP
		// The second run is the one that settles it, and the first is the trap: -804 was briefly read
		// as "the keyword was accepted, since an unknown one would be -104 at parse time". It is NOT.
		// An unknown word followed by `(` parses as an ordinary FUNCTION CALL, so no syntax error
		// occurs and the code cannot tell a missing keyword from a missing function — name resolution
		// simply reports the FIRST unknown it meets, and GROUPING stood earlier in the statement.
		//
		// FirebirdSQL PR #9029 adds ROLLUP / CUBE / GROUPING SETS / GROUPING / GROUPING_ID together
		// and is OPEN, not merged — which is why they are absent together. When it lands, these two
		// lines are the whole change: everything above them is built and does not care which engine
		// folds. Nothing is lost meanwhile — Firebird runs in-process, so there is no server to hand
		// the work to, and the RAM fold is the same work in the same address space.
		d.m_features.m_rollup   = false;
		d.m_features.m_grouping = false;
		d.m_features.m_cte    = true;                 // WITH … AS (…) — FB 2.1+
		d.m_features.m_recursiveCte = true;           // WITH RECURSIVE — FB 2.1+, recursive part by UNION ALL only
		d.m_features.m_similarTo = true;
		// m_multiRowValues stays FALSE — Firebird has no multi-row VALUES at any version. A batched
		// INSERT is rendered as INSERT … SELECT … UNION ALL SELECT … instead (see RenderDML)…
		// …except where the rows reach L2 as one batch: there they go as ONE one-row INSERT prepared once
		// and executed per row, which the engine compiles once instead of once per arm (the measurement
		// is on the flag). The collection restores each slot's described type before a bind, which is
		// what makes executing the statement again safe (firebirdParameterCollection.cpp).
		d.m_features.m_batchByReexecution = true;
		// type map
		d.m_typeBoolean       = ibT("SMALLINT");
		d.m_typeDate          = ibT("TIMESTAMP");
		d.m_typeBlob          = ibT("BLOB");
		d.m_typeText          = ibT("BLOB SUB_TYPE TEXT");   // the base's own charset: read and written as a string, not as bytes
		d.m_typeGuid          = ibT("VARCHAR(36)");   // VARCHAR (not CHAR): carries vary_length, so a guid reads back exact — no charset-padded CHAR tail
		// UTF8's UNICODE collation — ICU's root, from the ICU the kit carries (_fb: icuuc / icuin, intl/fbintl). Its `=` is
		// ICU's too: two spellings of one letter (é as one character and as two) are one value to the base. Said where a
		// column is created, not when its type changes: Firebird refuses COLLATE in ALTER COLUMN TYPE and keeps the
		// column's collation through it (RDB$COLLATION_ID stays 2, measured 2026-12-02), so the alter template stays the
		// default, with no {collate}.
		d.m_stringCollateClause = ibT(" COLLATE UNICODE");
		// NUMERIC holds a wider range than DECIMAL (INT128-backed) — matches ibNumber.
		d.m_typeNumberPattern = ibT("NUMERIC(%d,%d)");
		d.m_rowLockSuffix     = ibT(" WITH LOCK");     // FB pessimistic row lock (not FOR UPDATE)
		d.m_rowLockNoWaitSuffix = ibEmptyString;       // FB has no FOR UPDATE NOWAIT — noWait rides the TX (isc_tpb_nowait)
		d.m_dropColumnClause  = ibT("DROP ");          // FB rejects the COLUMN keyword: ALTER TABLE t DROP c
		d.m_renameColumnTemplate = ibT("ALTER TABLE {table} ALTER COLUMN {column} TO {name}");   // FB has no RENAME COLUMN
		// A column changing its type is given the new type's default first: FB keeps the old one through TYPE and refuses
		// it as the new type when the change commits (#909).
		d.m_alterColumnTemplate = ibT("ALTER TABLE {table} {default}ALTER COLUMN {column} TYPE {type}");
		d.m_ddlCommitBeforeData = true;                // legacy isc_* API can't mix CREATE/ALTER + bound INSERT in one TX
		// FB has no CREATE INDEX IF NOT EXISTS. It does not need one: indexes diff by name between the
		// BASELINE and TARGET snapshots, so the differ emits a CREATE only where the baseline had none.
		// It does NOT ask RDB$INDICES — reading the physical schema to decide what to emit is banned
		// (docs/private/schema-authority.md § 3); the introspection this line used to describe, and the
		// `m_indexListQuery` behind it, were removed 2026-08-14. Do not revive either.
		d.m_descendingIndexWord = ibT("DESCENDING");   // FB walks an ascending index forward only — measured 2026-10-01: 1100 ms a page backwards, 235 forwards
		d.m_rowIdColumn    = ibT("RDB$DB_KEY");         // physical row id for the pre-UNIQUE dedup (keep one row per key)
		d.m_maxIndexSegments = 16;                     // "too many keys defined for index" past this — and a failed DDL rolls the apply back
		// …and the BYTE ceiling beside it: Firebird bounds an index key at roughly page_size/4, and the
		// base is created at m_pageSize = 32768, so ~8192. Kept a little under it — a hashed key costs
		// one column, an overflowed CREATE INDEX costs the whole apply. A base ATTACHED with another page
		// answers from its own (ibDatabaseLayerFirebird::GetMaxIndexKeyBytes, read at Open).
		d.m_maxIndexKeyBytes = 8096;

		// --- period truncation: no date_trunc here, so every unit is arithmetic ---
		// Truncate-to-midnight, the base every coarser unit builds on.
		const ibString day   = ibT("CAST(CAST({expr} AS DATE) AS TIMESTAMP)");
		// Back up to the 1st: today minus (day-of-month - 1) days.
		const ibString month = ibT("DATEADD(-(EXTRACT(DAY FROM {expr}) - 1) DAY TO ") + day + ibT(")");
		// Sub-day units truncate TEXTUALLY rather than through EXTRACT + DATEADD. Firebird's
		// EXTRACT(SECOND) / EXTRACT(MILLISECOND) return FRACTIONAL values (a TIMESTAMP carries
		// 100-microsecond resolution), so subtracting them back out invites rounding — and a
		// period key that rounds occasionally lands in the wrong bucket. The textual form is
		// always 'YYYY-MM-DD HH:MM:SS.ttt', so cutting at 19 / 16 / 13 characters is exactly
		// second / minute / hour: exact and total. Ugly and correct beats elegant and approximate.
		const ibString text = ibT("CAST({expr} AS VARCHAR(24))");
		d.m_periodTrunc = {
			{ ibTotalsPeriod::Second,  ibT("CAST(SUBSTRING(") + text + ibT(" FROM 1 FOR 19) AS TIMESTAMP)") },
			{ ibTotalsPeriod::Minute,  ibT("CAST(SUBSTRING(") + text + ibT(" FROM 1 FOR 16) || ':00' AS TIMESTAMP)") },
			{ ibTotalsPeriod::Hour,    ibT("CAST(SUBSTRING(") + text + ibT(" FROM 1 FOR 13) || ':00:00' AS TIMESTAMP)") },
			{ ibTotalsPeriod::Day,     day },
			// Week: EXTRACT(WEEKDAY) is 0=Sunday..6=Saturday; (wd + 6) mod 7 is the distance back
			// to Monday (Mon->0 … Sun->6), pinning FB to the same ISO week start as the others.
			{ ibTotalsPeriod::Week,    ibT("DATEADD(-MOD(EXTRACT(WEEKDAY FROM {expr}) + 6, 7) DAY TO ") + day + ibT(")") },
			// TenDays: forward from the 1st by 0/10/20 days. MINVALUE caps the offset at 2 so a
			// 31-day month cannot open a fourth, one-day bucket.
			{ ibTotalsPeriod::TenDays, ibT("DATEADD(MINVALUE((EXTRACT(DAY FROM {expr}) - 1) / 10, 2) * 10 DAY TO ") + month + ibT(")") },
			{ ibTotalsPeriod::Month,   month },
			// Quarter / HalfYear: back up from the start of the month by (month - 1) mod 3 / 6.
			{ ibTotalsPeriod::Quarter,  ibT("DATEADD(-MOD(EXTRACT(MONTH FROM {expr}) - 1, 3) MONTH TO ") + month + ibT(")") },
			{ ibTotalsPeriod::HalfYear, ibT("DATEADD(-MOD(EXTRACT(MONTH FROM {expr}) - 1, 6) MONTH TO ") + month + ibT(")") },
			// Year: EXTRACT(YEARDAY) is 0-based (1 Jan == 0), so subtracting it lands on 1 Jan.
			{ ibTotalsPeriod::Year,    ibT("DATEADD(-EXTRACT(YEARDAY FROM {expr}) DAY TO ") + day + ibT(")") },
		};

		// ⭐ THE END OF A PERIOD IS THE START OF THE NEXT ONE, LESS A SECOND — written that way rather
		// than as ten more hand-built expressions, so the boundary rule lives in ONE place and the
		// truncations above stay the single authority on where a period begins. (ibDateTime::EndOfPeriod,
		// the RAM twin, says the same sentence in C++.)
		auto endOf = [&d](ibTotalsPeriod unit, const ibString& step) {
			return ibT("DATEADD(-1 SECOND TO DATEADD(1 ") + step + ibT(" TO ") + d.m_periodTrunc[unit] + ibT("))");
		};
		d.m_periodEnd = {
			{ ibTotalsPeriod::Second,   endOf(ibTotalsPeriod::Second,  ibT("SECOND")) },
			{ ibTotalsPeriod::Minute,   endOf(ibTotalsPeriod::Minute,  ibT("MINUTE")) },
			{ ibTotalsPeriod::Hour,     endOf(ibTotalsPeriod::Hour,    ibT("HOUR"))   },
			{ ibTotalsPeriod::Day,      endOf(ibTotalsPeriod::Day,     ibT("DAY"))    },
			{ ibTotalsPeriod::Week,     endOf(ibTotalsPeriod::Week,    ibT("WEEK"))   },
			{ ibTotalsPeriod::Month,    endOf(ibTotalsPeriod::Month,   ibT("MONTH"))  },
			{ ibTotalsPeriod::Quarter,  ibT("DATEADD(-1 SECOND TO DATEADD(3 MONTH TO ") + d.m_periodTrunc[ibTotalsPeriod::Quarter]  + ibT("))") },
			{ ibTotalsPeriod::HalfYear, ibT("DATEADD(-1 SECOND TO DATEADD(6 MONTH TO ") + d.m_periodTrunc[ibTotalsPeriod::HalfYear] + ibT("))") },
			{ ibTotalsPeriod::Year,     endOf(ibTotalsPeriod::Year,    ibT("YEAR"))   },
			// TenDays is absent on purpose: its third bucket runs to the end of the month, so "one
			// ten-day later" is not a length. The lowering refuses that unit for the moving calls
			// before either road sees it — see the note there.
		};

		// DATEADD(<n> <unit> TO <date>) is Firebird's own spelling, and it is calendar-aware for the
		// month-shaped units — adding a month to the 31st lands on the last day of a shorter one.
		//
		// ⭐ …AND THE EMPTY DATE MOVED BACK IS THE EMPTY DATE: it is the first day there is, and Firebird refused the whole
		// query for one row whose date was never filled ("value exceeds the range for valid dates", 2026-12-31). The COUNT is
		// held to what there is between the first day and the date - never the date, whose own type (a day, a moment) is the
		// answer's: a day compared with a moment was refused, "Datatypes are not comparable". A NULL date answers NULL.
		auto addOf = [](const ibString& unit, const ibString& factor) {
			return ibT("DATEADD(MAXVALUE(") + factor + ibT(", -DATEDIFF(") + unit + ibT(" FROM DATE '0001-01-01' TO {expr})) ")
				+ unit + ibT(" TO {expr})");
		};
		d.m_dateAdd = {
			{ ibTotalsPeriod::Second,   addOf(ibT("SECOND"), ibT("{count}"))     },
			{ ibTotalsPeriod::Minute,   addOf(ibT("MINUTE"), ibT("{count}"))     },
			{ ibTotalsPeriod::Hour,     addOf(ibT("HOUR"),   ibT("{count}"))     },
			{ ibTotalsPeriod::Day,      addOf(ibT("DAY"),    ibT("{count}"))     },
			{ ibTotalsPeriod::Week,     addOf(ibT("WEEK"),   ibT("{count}"))     },
			{ ibTotalsPeriod::Month,    addOf(ibT("MONTH"),  ibT("{count}"))     },
			{ ibTotalsPeriod::Quarter,  addOf(ibT("MONTH"),  ibT("({count}) * 3")) },
			{ ibTotalsPeriod::HalfYear, addOf(ibT("MONTH"),  ibT("({count}) * 6")) },
			{ ibTotalsPeriod::Year,     addOf(ibT("YEAR"),   ibT("{count}"))     },
		};

		// DATEDIFF(<unit> FROM <a> TO <b>) counts BOUNDARIES crossed, which is the whole-units answer
		// this language promises: from the 31st of January to the 1st of February is one month.
		auto diffOf = [](const ibString& unit, const ibString& divisor = ibEmptyString) {
			const ibString call = ibT("DATEDIFF(") + unit + ibT(" FROM {from} TO {to})");
			return divisor.IsEmpty() ? call : ibT("(") + call + ibT(" / ") + divisor + ibT(")");
		};
		d.m_dateDiff = {
			{ ibTotalsPeriod::Second,   diffOf(ibT("SECOND")) },
			{ ibTotalsPeriod::Minute,   diffOf(ibT("MINUTE")) },
			{ ibTotalsPeriod::Hour,     diffOf(ibT("HOUR"))   },
			{ ibTotalsPeriod::Day,      diffOf(ibT("DAY"))    },
			{ ibTotalsPeriod::Week,     diffOf(ibT("WEEK"))   },
			{ ibTotalsPeriod::Month,    diffOf(ibT("MONTH"))  },
			{ ibTotalsPeriod::Quarter,  diffOf(ibT("MONTH"), ibT("3")) },
			{ ibTotalsPeriod::HalfYear, diffOf(ibT("MONTH"), ibT("6")) },
			{ ibTotalsPeriod::Year,     diffOf(ibT("YEAR"))   },
		};

		// EXTRACT answers most of these directly. The three that need arithmetic are the ones where
		// Firebird's numbering is its own: QUARTER is not an EXTRACT unit before FB4, YEARDAY counts
		// from zero, and WEEKDAY is Sunday = 0 while this language pins Monday = 1 (ISO).
		d.m_datePart = {
			{ ibDatePart::Year,      ibT("EXTRACT(YEAR FROM {expr})")   },
			{ ibDatePart::Quarter,   ibT("((EXTRACT(MONTH FROM {expr}) - 1) / 3 + 1)") },
			{ ibDatePart::Month,     ibT("EXTRACT(MONTH FROM {expr})")  },
			{ ibDatePart::DayOfYear, ibT("(EXTRACT(YEARDAY FROM {expr}) + 1)") },
			{ ibDatePart::Day,       ibT("EXTRACT(DAY FROM {expr})")    },
			{ ibDatePart::Week,      ibT("EXTRACT(WEEK FROM {expr})")   },
			{ ibDatePart::WeekDay,   ibT("(MOD(EXTRACT(WEEKDAY FROM {expr}) + 6, 7) + 1)") },
			{ ibDatePart::Hour,      ibT("EXTRACT(HOUR FROM {expr})")   },
			{ ibDatePart::Minute,    ibT("EXTRACT(MINUTE FROM {expr})") },
			// EXTRACT(SECOND) is fractional on a TIMESTAMP — the same fact the sub-day truncations
			// above work around; the whole second is what a person asked for.
			{ ibDatePart::Second,    ibT("CAST(FLOOR(EXTRACT(SECOND FROM {expr})) AS INTEGER)") },
		};

		d.m_substring = ibT("SUBSTRING({expr} FROM {from} FOR {len})");
		// No `%`, and MOD() rounds a fraction first: the dividend less the quotient cut toward zero times the divisor. The
		// quotient is a BIGINT, so the product takes the divisor's scale and not the quotient's on top of it - a scale the
		// sum of three would overflow 64 bits at a figure of ten digits.
		d.m_modulo = ibT("({lhs} - CAST(TRUNC({lhs} / {rhs}) AS BIGINT) * {rhs})");
		return d;
	}();
	return s_dialect;
}

const ibDialectDictionary& ibDatabaseLayerFirebird::GetDialect() const
{
	return m_dialect;
}

// Firebird materialisation — the default embedded engine, and the one that pays for the
// dictionary existing at all. Two divergences are structural, not cosmetic:
//
//  1. The accumulating upsert is a MERGE. Firebird's UPDATE OR INSERT .. MATCHING (the
//     m_upsertTemplate above) can only REPLACE a column — it has no way to read the target
//     row's current value — and a totals delta must ADD to it. MERGE is the only Firebird
//     form that can see both sides, so this engine spends the {sourceRel} / {keyMatch}
//     placeholders the ON CONFLICT engines leave empty. Same concept, different statement.
//
//  2. There is no date_trunc. Period truncation is arithmetic: cast to DATE (which drops
//     the time), then subtract the offset back to the start of the unit with DATEADD. It
//     reads worse than PostgreSQL's one call and computes exactly the same key.
//
// Second is deliberately ABSENT from the truncation map: a Firebird TIMESTAMP carries
// fractional seconds at 1/10000 resolution and there is no clean, portable way to shear
// them off in an expression. Rather than emit something that silently rounds, the unit is
// unsupported and the generator refuses it. Totals at one-second granularity are not a
// real requirement — a totals row per second is a movement table with extra steps.
const ibMaterializationDialect& ibDatabaseLayerFirebird::MaterializationDialect()
{
	static const ibMaterializationDialect s_mat = [] {
		ibMaterializationDialect m;
		m.m_family = ibTriggerFamily::PerRow;
		// Firebird names the table BEFORE the timing (CREATE TRIGGER t FOR tbl ACTIVE AFTER
		// INSERT), the reverse of the ANSI-ish order — exactly the kind of reshuffle a
		// template absorbs and a token substitution could not.
		m.m_triggerShellTemplate  = ibT("CREATE TRIGGER {name} FOR {table} ACTIVE {timing} POSITION 0 AS BEGIN {body} END");
		m.m_functionShellTemplate = ibEmptyString;   // PSQL bodies inline — no separate function object
		m.m_dropTriggerTemplate   = ibT("DROP TRIGGER {name}");
		// Firebird has no IF EXISTS for either object, and a failed DDL ROLLS BACK the transaction —
		// so a drop of something never created would take the whole restructuring with it. Probe first.
		m.m_viewExistsQuery    = ibT("SELECT 1 FROM RDB$RELATIONS WHERE RDB$RELATION_NAME = UPPER('{name}')");
		m.m_triggerExistsQuery = ibT("SELECT 1 FROM RDB$TRIGGERS WHERE RDB$TRIGGER_NAME = UPPER('{name}')");

		m.m_deltaUpsertTemplate =
			ibT("MERGE INTO {table} {target} USING ({sourceRel}) {source} ON ({keyMatch}) ")
			ibT("WHEN MATCHED THEN UPDATE SET {update} ")
			ibT("WHEN NOT MATCHED THEN INSERT ({columns}) VALUES ({values})");
		m.m_deltaSourceTemplate = ibT("SELECT {selectItems}{from}{where}");
		m.m_deltaTargetAlias    = ibT("t");
		m.m_deltaSourceAlias    = ibT("s");
		// The assigned column is NOT qualified: inside MERGE … WHEN MATCHED THEN UPDATE SET,
		// Firebird takes a bare column name on the left — a `t.col = …` there is a syntax error,
		// and the parser reports it at the following token rather than at the qualifier.
		m.m_deltaUpdateItem     = ibT("{col} = COALESCE({target}.{col}, 0) + {source}.{col}");   // NULL-safe — see the default
		// NULL-safe — see the note on the default in databaseLayer.h. Firebird is the engine that
		// actually SPENDS this template (its delta is a MERGE), so it is the one where a plain `=`
		// turned an empty dimension into a duplicate-key refusal on every write.
		m.m_deltaKeyMatchItem   = ibT("{target}.{col} IS NOT DISTINCT FROM {source}.{col}");

		// THE KEY HASH — an identity for a key the sixteen-segment index cannot hold.
		//
		// CRYPT_HASH gives 128 bits per part (Firebird 4+, the driver's declared minimum), HEX_ENCODE
		// makes it ASCII so the parts can be joined at all, and COALESCE keeps a NULL part from
		// swallowing the whole expression — an all-NULL digest would be a unique index that allows
		// every duplicate, which is worse than none because it looks like one. The '~' marker cannot
		// occur in hex, so an absent value and an empty one stay different keys.
		//
		// Per PART and not over the concatenation: a key field may be a binary reference key or an
		// unbounded string, and casting either into text to join it is a character-set error or a
		// truncation. A hashed part is 32 ASCII characters whatever it holds.
		m.m_keyHashItem   = ibT("COALESCE(HEX_ENCODE(CRYPT_HASH({value} USING MD5)), '~')");
		m.m_keyHashJoin   = ibT(" || '.' || ");
		// ⭐ THE UNIT AND THE PERIOD OPEN IT, in the place of the hash's first eight characters. The index over a bare hash
		// has no order a posting could follow: every totals row it made went to a leaf page of its own, somewhere in the
		// whole history of the register, and Firebird writes a page whole — a payroll of 800 people wrote 6 870 pages of
		// 32 KB for its ledger alone (measured 2026-12-23). Opened by the period, a posting's rows stand among that
		// period's. Twenty-four characters of the hash are 96 bits, and a collision still refuses rather than merges.
		m.m_keyHashDigest = ibT("CAST({unit} AS CHAR(1)) || LPAD(CAST(COALESCE(DATEDIFF(DAY FROM DATE '0001-01-01' TO CAST({period} AS DATE)), 0) AS VARCHAR(7)), 7, '0')")
			ibT(" || SUBSTRING(HEX_ENCODE(CRYPT_HASH({expr} USING MD5)) FROM 9)");

		m.m_totalsTableSuffix  = ibEmptyString;                        // no page-fill knob in DDL
		// The number of the transaction that writes (ibFirebirdWriter), told to the attachment as it begins one; the
		// attachment's own where nobody told it — another tool's session.
		m.m_connectionIdExpr   = ibT("COALESCE(CAST(RDB$GET_CONTEXT('USER_SESSION', 'OES_WRITER') AS INTEGER), CURRENT_CONNECTION)");
		m.m_shardExprTemplate  = ibT("MOD({conn}, {n})");              // Firebird has no '%' operator
		m.m_createViewTemplate = ibT("CREATE OR ALTER VIEW {name} AS {body}");   // FB 2.5+ idempotent form
		m.m_dropViewTemplate   = ibT("DROP VIEW {name}");               // no IF EXISTS in Firebird
		return m;
	}();
	return s_mat;
}

const ibMaterializationDialect* ibDatabaseLayerFirebird::GetMaterializationDialect() const
{
	return &MaterializationDialect();
}

// ctor()
ibDatabaseLayerFirebird::ibDatabaseLayerFirebird()
	: ibDatabaseLayer()
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}

#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = ibT("");  // assume embedded database in this case
	m_strUser = ibT("sysdba");
	m_strPassword = ibT("masterkey");
	m_strDatabase = ibT("");
	m_strRole = ibEmptyString;
}

ibDatabaseLayerFirebird::ibDatabaseLayerFirebird(const ibString& strDatabase)
	: ibDatabaseLayer()
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}

#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = ibT("");  // assume embedded database in this case
	m_strUser = ibT("sysdba");
	m_strPassword = ibT("masterkey");
	m_strRole = ibEmptyString;

	Open(strDatabase);
}

ibDatabaseLayerFirebird::ibDatabaseLayerFirebird(const ibString& strDatabase, const ibString& strUser, const ibString& strPassword)
	: ibDatabaseLayer()
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}
#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = ibT("");  // assume embedded database in this case
	m_strUser = strUser;
	m_strPassword = strPassword;
	m_strRole = ibEmptyString;

	Open(strDatabase);
}

ibDatabaseLayerFirebird::ibDatabaseLayerFirebird(const ibString& strServer, const ibString& strDatabase, const ibString& strUser, const ibString& strPassword)
	: ibDatabaseLayer()
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}
#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = strServer;
	m_strUser = strUser;
	m_strPassword = strPassword;
	m_strRole = ibEmptyString;

	Open(strDatabase);
}

ibDatabaseLayerFirebird::ibDatabaseLayerFirebird(const ibString& strServer, const ibString& strDatabase, const ibString& strUser, const ibString& strPassword, const ibString& strRole)
	: ibDatabaseLayer()
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}
#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = strServer;
	m_strUser = strUser;
	m_strPassword = strPassword;
	m_strRole = strRole;

	Open(strDatabase);
}

ibDatabaseLayerFirebird::ibDatabaseLayerFirebird(const ibDatabaseLayerFirebird& src) 
{
	m_pDatabase = 0;
	m_pTransaction = 0;

#if _USE_DYNAMIC_DATABASE_LAYER_LINKING == 1
	m_pInterface = std::make_shared<ibInterfaceFirebird>();
	if (!m_pInterface->Init())
	{
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Error loading Firebird library"));
		ThrowDatabaseException();
		return;
	}
#endif
	m_pStatus = new ISC_STATUS_ARRAY();

	m_strServer = src.m_strServer;
	m_strUser = src.m_strUser;
	m_strPassword = src.m_strPassword;
	m_strRole = src.m_strRole;

	Open(src.m_strDatabase);
}

// dtor()
ibDatabaseLayerFirebird::~ibDatabaseLayerFirebird()
{
	Close();
	ISC_STATUS_ARRAY* pStatus = (ISC_STATUS_ARRAY*)m_pStatus;
	delete[] pStatus;
	m_pStatus = NULL;
	// m_pInterface is a shared_ptr: releasing our reference here frees the
	// interface ONLY if the maintenance scheduler is not still holding it.
	// Open() may have donated it to the scheduler (Standalone mode); the
	// scheduler keeps the fbclient function table alive for as long as its
	// worker may call in, so a reaped donor connection cannot dangle it.
}

// open database
bool ibDatabaseLayerFirebird::Open(const ibString& strDatabase)
{
	m_strDatabase = strDatabase;
	return Open();
}

bool ibDatabaseLayerFirebird::Open(const ibString& strDatabase, const ibString& strUser, const ibString& strPassword)
{
	m_strUser = strUser;
	m_strPassword = strPassword;

	return Open(strDatabase);
}

bool ibDatabaseLayerFirebird::Open(const ibString& strServer, const ibString& strDatabase, const ibString& strUser, const ibString& strPassword)
{
	m_strServer = strServer;
	m_strUser = strUser;
	m_strPassword = strPassword;

	return Open(strDatabase);
}

bool ibDatabaseLayerFirebird::Open()
{
	ResetErrorCodes();

	if (!m_pInterface)
		return false;

	// Leader-election orchestrator hook. UNC / SMB paths route
	// through `ibFirebirdLeaderMode::InitForDatabase` which decides
	// whether this process is leader (acquired the SMB byte-range
	// lock and hosts the database locally via a child `firebird.exe`
	// TCP listener) or follower (someone else is leader; attach to
	// them over TCP). Local paths bypass the orchestrator and
	// always go embedded — same behaviour as before leader-mode
	// landed.
	ibString strDatabaseUrl;
	if (m_strServer.IsEmpty()) {
		const auto lm = ibFirebirdLeaderMode::InitForDatabase(m_strDatabase);
		if (!lm.ok) {
			SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
			SetErrorMessage(lm.errorMessage);
			ThrowDatabaseException();
			return false;
		}
		if (lm.role == ibFirebirdLeaderMode::Role::Standalone) {
			// No lease — normal embedded attach by file path.
			strDatabaseUrl = m_strDatabase;
		} else {
			// Leader or follower — orchestrator hands back the right
			// attach URL (either `inet://localhost:<port>/<path>` for
			// the leader's own embedded-via-TCP path, or
			// `inet://leader-host:<port>/<path>` for followers).
			strDatabaseUrl = lm.connectUrl;
		}
	}
	else {
		strDatabaseUrl = m_strServer + ibT(":") + m_strDatabase;
	}

	std::string urlBuffer = ConvertToUnicodeStream(strDatabaseUrl);
	unsigned int urlLength = GetEncodedStreamLength(strDatabaseUrl);

	std::string dpbBuffer;
	{
		dpbBuffer.push_back(isc_dpb_version1);
		dpbBuffer.push_back(isc_dpb_sql_dialect);
		dpbBuffer.push_back(1); // 1 byte long
		dpbBuffer.push_back(SQL_DIALECT_CURRENT);

		// page_size DPB: only honoured by isc_create_database (ignored on
		// attach). A numeric DPB item is a LITTLE-endian integer, like
		// num_buffers below. It was written big-endian: 16384 (0x4000) reached
		// the engine as 64, was rejected without a word, and every base came
		// up at the 4096 default — where an index key ends near 1 KB, not the
		// ~4 KB the dialect's m_maxIndexKeyBytes counts on. FB 5 supports up
		// to 32768. In FOUR bytes: two hold 32768 (0x8000) as a negative
		// short, the engine takes it for "no page size" and creates the
		// base at its 8192 default - an index key then ends near 1.9 KB,
		// and a register with a long string dimension no longer applies.
		const uint32_t pageSize = (uint32_t)m_pageSize;
		dpbBuffer.push_back(isc_dpb_page_size);
		dpbBuffer.push_back(4);
		for (int shift = 0; shift < 32; shift += 8)
			dpbBuffer.push_back((char)((pageSize >> shift) & 0xFF));

		// UTF8 character set:
		//   isc_dpb_set_db_charset — only honoured on CREATE DATABASE; sets
		//     the database default charset stored in the header page.
		//   isc_dpb_lc_ctype       — sets the *connection* charset; honoured
		//     on every attach. Without it FB falls back to NONE and returns
		//     raw bytes, which corrupts non-ASCII (Cyrillic, etc.) on read.
		// Both are pushed so a freshly-created DB has UTF8 as default and
		// every attach (create or existing) talks UTF8 to the engine.
		const char sCharset[] = "UTF8";
		dpbBuffer.push_back(isc_dpb_set_db_charset);
		dpbBuffer.push_back(sizeof(sCharset) - 1);
		dpbBuffer.append(sCharset);

		dpbBuffer.push_back(isc_dpb_lc_ctype);
		dpbBuffer.push_back(sizeof(sCharset) - 1);
		dpbBuffer.append(sCharset);

		// force_write = 0 — async writes. FB defaults a freshly CREATE'd
		// embedded DB to forced/synchronous writes (FlushFileBuffers per
		// dirty page); on Windows NTFS that's ~5–10× slower than async.
		// A commit hands its pages to the system in the careful order, so a
		// crash of the PROCESS loses nothing committed; a power cut or a
		// crash of the SYSTEM loses what the system had not written yet, and
		// may cost the file. Whether Firebird flushes the file is the kit's
		// firebird.conf (MaxUnflushedWrites: it does not). An existing base is set so at
		// every attach as well: forced writes turned on by hand (gfix) do
		// not outlive our opening.
		dpbBuffer.push_back(isc_dpb_force_write);
		dpbBuffer.push_back(1);
		dpbBuffer.push_back(0);

		// Session time zone = UTC. FB 4+ supports TIMESTAMP WITH TIME ZONE;
		// pinning the session to UTC means timestamps stored/returned over
		// this connection are always normalized to UTC regardless of the
		// client OS time zone. Plain TIMESTAMP columns are unaffected.
		// Avoids "the same row reads different times on different
		// machines" surprises.
		const char sTimeZone[] = "UTC";
		dpbBuffer.push_back((char)isc_dpb_session_time_zone);
		dpbBuffer.push_back(sizeof(sTimeZone) - 1);
		dpbBuffer.append(sTimeZone);

		// ⭐⭐ SWEEP HAS ONE OWNER, AND IT IS THE JOB. sweep_interval tells Firebird to start a sweep on its
		// own once the transaction gap passes the number — in the thread of whichever connection trips
		// it, with nothing in the journal and nobody in the session list. It stood at 5000 here while
		// the `firebird.sweep` job existed to do the same work visibly: two owners, and the invisible
		// one won. A base left with thousands of rolled-back rows by a test run spun a core for minutes
		// inside enterprise.exe with no statement anywhere (Max, 2026-09-17: "do you actually own
		// this?"). So where we maintain the base ourselves (a local standalone file — the job's own
		// eligibility), the interval is 0: automatic sweep off, the job decides by the gap
		// (firebirdMaintenanceScheduler.cpp). A remote server's own setting is its owner's and is not
		// touched. Encoded as 4-byte little-endian per legacy DPB; the value is written to the header.
		if (m_strServer.IsEmpty() && ibFirebirdLeaderMode::CurrentRole() == ibFirebirdLeaderMode::Role::Standalone)
		{
			const uint32_t sweepInterval = 0;
			dpbBuffer.push_back(isc_dpb_sweep_interval);
			dpbBuffer.push_back(4);
			dpbBuffer.push_back((char)(sweepInterval       & 0xFF));
			dpbBuffer.push_back((char)((sweepInterval >> 8 ) & 0xFF));
			dpbBuffer.push_back((char)((sweepInterval >> 16) & 0xFF));
			dpbBuffer.push_back((char)((sweepInterval >> 24) & 0xFF));
		}

		// num_buffers — per-attachment page-cache size in pages, kept at 4 MB
		// whatever the page: 256 pages of 16 KB were Firebird's own default
		// where no attachment shares a cache (SuperClassic, firebird.conf);
		// at 32 KB pages the same 256 would have doubled every attachment.
		// 2048 was 32 MB per attachment, committed whole at the attach and
		// hardly touched: 1108 of the 1367 MB a server of 60 people held
		// (2026-10-31). Sixteen people posting without a pause post 3% more
		// with 32 MB, for 700 MB more: what the engine reads again it reads
		// from the system's cache (2026-12-31). Set via DPB so the
		// driver owns the policy and firebird.conf becomes a fallback for
		// engine-level settings only (ServerMode, which has no DPB
		// equivalent). Encoded as 4-byte little-endian integer per the
		// dpb_num_buffers convention.
		{
			const uint32_t numBuffers = (4u << 20) / (uint32_t)m_pageSize;
			dpbBuffer.push_back(isc_dpb_num_buffers);
			dpbBuffer.push_back(4);
			dpbBuffer.push_back((char)(numBuffers       & 0xFF));
			dpbBuffer.push_back((char)((numBuffers >> 8 ) & 0xFF));
			dpbBuffer.push_back((char)((numBuffers >> 16) & 0xFF));
			dpbBuffer.push_back((char)((numBuffers >> 24) & 0xFF));
		}

		// parallel_workers (FB 5) — per-attachment cap for the
		// operations FB 5 actually parallelises. ParallelWorkers in
		// firebird.conf is the global ceiling; this DPB value is the
		// upper bound for THIS connection (clamped to ≤
		// MaxParallelWorkers from conf). Encoded as 4-byte
		// little-endian integer.
		//
		// What FB 5 parallelises with this knob (the things OES
		// actually triggers):
		//   - Sweep — ibFirebirdMaintenance::RunSweep; faster finish
		//     ⇒ smaller window of page-cache thrash.
		//   - Backup / Restore — RunBackupRestoreCycle in the off-
		//     hours maintenance window.
		//   - CREATE INDEX / ALTER INDEX ACTIVE / index rebuild —
		//     studio deploys, data-import flows.
		//
		// What it does NOT parallelise in FB 5: regular SELECT (no
		// parallel scan yet — planned for FB 6), DML, OLTP in
		// general. OES's per-form OLTP-light query mix sees no
		// per-query latency change; the win is entirely in those
		// backend-task durations on the leader.
		//
		// Our vendored consts_pub.h is FB-4-era and stops at
		// isc_dpb_decfloat_traps (95); the parallel_workers tag was
		// added in FB 5. We're running against the FB 5.0.5 runtime,
		// so define it locally with the upstream value. The previous
		// `#ifdef isc_dpb_parallel_workers` guard silently skipped
		// the whole block because the symbol wasn't defined, leaving
		// per-attachment parallelism off. On a future header bump,
		// the duplicate `#define` will surface as a clear "macro
		// redefined" diagnostic at this site.
#ifndef isc_dpb_parallel_workers
#define isc_dpb_parallel_workers 100
#endif
		{
			const uint32_t parallelWorkers = 2;
			dpbBuffer.push_back((char)isc_dpb_parallel_workers);
			dpbBuffer.push_back(4);
			dpbBuffer.push_back((char)(parallelWorkers       & 0xFF));
			dpbBuffer.push_back((char)((parallelWorkers >> 8 ) & 0xFF));
			dpbBuffer.push_back((char)((parallelWorkers >> 16) & 0xFF));
			dpbBuffer.push_back((char)((parallelWorkers >> 24) & 0xFF));
		}

		// isc_dpb_utf8_filename is a FLAG (boolean) DPB tag — it tells
		// the engine "the database filename in the attach call is
		// encoded in UTF-8". It carries NO value (length byte = 0).
		//
		// Previously this stuffed the full URL as the tag's value,
		// which malformed the DPB. Non-UNC paths apparently survived
		// (engine ignored / skipped the bogus value), but UNC paths
		// (`\\host\share\db.fdb`) tripped a CreateFile attempt against
		// the bogus data and returned isc_io_error (335544344) before
		// the real attach completed. Server-side attach still appeared
		// to succeed (lock files were created in ProgramData), but
		// fbclient never saw a successful response.
		dpbBuffer.push_back(isc_dpb_utf8_filename);
		dpbBuffer.push_back(0);

		// The strings in UTF-8 too (isc_dpb_utf8_filename above), and each one's length is its BYTES.
		if (m_strUser.length() > 0)
		{
			const std::string user = m_strUser.ToUtf8();
			dpbBuffer.push_back(isc_dpb_user_name);
			dpbBuffer.push_back(static_cast<char>(user.length()));
			dpbBuffer.append(user);
		}

		if (m_strPassword.length() > 0)
		{
			const std::string password = m_strPassword.ToUtf8();
			dpbBuffer.push_back(isc_dpb_password);
			dpbBuffer.push_back(static_cast<char>(password.length()));
			dpbBuffer.append(password);
		}

		if (m_strRole.length() > 0)
		{
			const std::string role = m_strRole.ToUtf8();
			dpbBuffer.push_back(isc_dpb_sql_role_name);
			dpbBuffer.push_back(static_cast<char>(role.length()));
			dpbBuffer.append(role);
		}
	}

	// If the layer was previously opened, detach the old handle before
	// creating a new one — otherwise the existing isc_db_handle leaks
	// and the second isc_attach_database silently allocates a fresh
	// handle that callers won't see.
	if (m_pDatabase) {
		try { Close(); } catch (...) { /* best-effort — fall through */ }
	}
	m_pDatabase = 0;

	isc_db_handle pDatabase = m_pDatabase;

	int nReturn = 0;

	if (m_strServer.IsEmpty())
	{
		// Check existence by *file path*, not by `strDatabaseUrl`.
		// In leader-mode the URL is a TCP form like
		// `inet://localhost:<port>/\\host\share\db.fdb` — a file test
		// against that always returns false, which used to silently
		// route us into the CREATE branch even when the DB already
		// existed on the share. FB then tried to CREATE over the URL
		// and surfaced isc_io_error (335544344). The actual file path
		// (m_strDatabase) is what should drive the create-vs-attach
		// decision.
		if (!ibFileExists(m_strDatabase)){

			// Every missing level of the folder, not only the last — without it FB errors out with
			// "I/O error during open" when the containing directory does not exist yet.
			std::error_code error;
			std::filesystem::create_directories(ibPathOf(m_strDatabase).parent_path(), error);

			nReturn = m_pInterface->GetIscCreateDatabase()(*(ISC_STATUS_ARRAY*)m_pStatus,
				(unsigned short)urlLength, urlBuffer.c_str(),
				&pDatabase,
				(unsigned short)dpbBuffer.length(), dpbBuffer.c_str(),
				(unsigned short)0);
		}
		else
		{
			nReturn = m_pInterface->GetIscAttachDatabase()(*(ISC_STATUS_ARRAY*)m_pStatus,
				(unsigned short)urlLength, urlBuffer.c_str(),
				&pDatabase,
				(unsigned short)dpbBuffer.length(), dpbBuffer.c_str());
		}
	}
	else
	{
		nReturn = m_pInterface->GetIscAttachDatabase()(*(ISC_STATUS_ARRAY*)m_pStatus, urlLength, (char*)urlBuffer.c_str(),
			&pDatabase,
			dpbBuffer.length(), dpbBuffer.c_str());
	}

	m_pDatabase = pDatabase;

	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();

		return false;
	}

	// Cache the URL the new isc_db_handle was attached against so
	// ReconnectIfLeaderChanged can later detect leader handoff and
	// reattach. Empty m_strServer = local/leader-mode path; remote
	// (`server:db`) bypasses leader-mode entirely.
	m_currentConnectUrl = strDatabaseUrl;

	ibJournalInfo(ibT("db.firebird"), ibT("ibDatabaseLayerFirebird: attached to %s"),
	           strDatabaseUrl);

	// THE BASE'S OWN PAGE, not the one this driver creates bases with: a base made before the page size was
	// written right (the little-endian DPB above) is 4 KB for life, and its index keys end near 1 KB, not 4.
	// The ceiling is a quarter of the page, kept as far under it as the dialect's is (32 KB -> 8096, 16 KB -> 4000).
	// …AND THE ENGINE THAT SERVES IT, read in the same statement: a server base is served by whatever Firebird its
	// server runs, and the platform runs on 5 or later.
	m_maxIndexKeyBytes = 0;
	ibString engineVersion;
	ibPreparedStatement* pageStatement = nullptr;
	ibDatabaseResultSet* pageResult = nullptr;
	try {
		pageStatement = DoPrepareStatement(
			ibT("SELECT MON$PAGE_SIZE, RDB$GET_CONTEXT('SYSTEM', 'ENGINE_VERSION') FROM MON$DATABASE"));
		if (pageStatement != nullptr)
			pageResult = pageStatement->ExecuteQuery();
		if (pageResult != nullptr && pageResult->Next()) {
			const int pageSize = pageResult->GetResultInt(1);
			if (pageSize >= 1024)
				m_maxIndexKeyBytes = (unsigned int)(pageSize / 4 - 96);
			if (pageSize < m_pageSize)
				ibJournalInfo(ibT("db.firebird"), ibT("%s has %d-byte pages: an index key is kept under %u bytes ")
					ibT("(a backup and restore at %d bytes lifts it)"), strDatabaseUrl, pageSize, m_maxIndexKeyBytes,
					(int)m_pageSize);
			engineVersion = pageResult->GetResultString(2);
		}
	}
	catch (const ibCoreException&) {
		// Not read: the dialect's ceiling stands (GetMaxIndexKeyBytes).
	}
	if (pageResult != nullptr)
		CloseResultSet(pageResult);
	if (pageStatement != nullptr)
		CloseStatement(pageStatement);

	long engineMajor = 0;
	if (engineVersion.BeforeFirst(ibT('.')).ToLong(&engineMajor) && engineMajor < 5) {
		Close();
		SetErrorCode(DATABASE_LAYER_ERROR);
		SetErrorMessage(ibString::Format(_("Firebird %s is too old: the platform runs on Firebird 5 or later."), engineVersion));
		ThrowDatabaseException();
		return false;
	}

	// ⭐ THE STRINGS IN UNICODE'S ORDER, OR AS BEFORE THE KIT CARRIED ICU. A base keeps its UNICODE order under the ICU
	// that registered it, and Firebird refuses that order under another at the first statement that sorts or compares
	// in it, not at the attach (#790: a base made by the macOS kit, ICU 71.1, opened by Ubuntu's 74 - nobody signed in).
	// So it is asked here, by the comparison the nightly asks the example bases (.github/nightly/read-bases.sh): a
	// Firebird without the kit's ICU gets statements without COLLATE, the base's own order, and the reason is said.
	m_dialect = Dialect();
	ibPreparedStatement* orderStatement = nullptr;
	ibDatabaseResultSet* orderResult = nullptr;
	try {
		orderStatement = DoPrepareStatement(
			ibT("SELECT COUNT(*) FROM RDB$DATABASE WHERE _UTF8 'a' COLLATE UNICODE < _UTF8 'b'"));
		if (orderStatement != nullptr)
			orderResult = orderStatement->ExecuteQuery();
		if (orderResult != nullptr)
			orderResult->Next();
	}
	catch (const ibCoreException& err) {
		m_dialect.m_stringCollateClause.clear();
		ibTechJournal::Print(ibJournalMark::Warning, ibT("db.firebird"),
			ibT("%s: this Firebird does not read Unicode's string order, and strings are compared as the base's own ")
			ibT("(the kit's _fb carries the ICU it needs): %s"), strDatabaseUrl, err.GetErrorDescription());
	}
	if (orderResult != nullptr)
		CloseResultSet(orderResult);
	if (orderStatement != nullptr)
		CloseStatement(orderStatement);

	// Spin up the maintenance scheduler — ONLY for Standalone single-
	// process embedded. Leader-mode (our own spawned firebird.exe
	// holds the .fdb via TCP) cannot do gbak BR-cycle's atomic SWAP:
	// Windows rename fails with sharing violation, POSIX silently
	// re-points the inode leaving the running server on a stale
	// file. Followers must not touch the shared DB at all. Remote
	// `server:db` mode delegates maintenance to whoever owns the
	// remote server.
	// ⚠⚠ THE REGISTRATION USED TO HAPPEN HERE, AND IT COULD NOT WORK FROM HERE.
	//
	// Declaring a job WRITES to the database: the manager reads sys_job for a stored schedule and
	// seeds a row when there is none. This is `Open()` — it runs before ibApplicationInstance exists,
	// before the connection pool is initialised, and long before the startup sequence creates
	// sys_job. So the very first thing a fresh base did was fail to record `firebird.sweep`, out of
	// a call stack that has no business writing rows at all.
	//
	// Eligibility is still the DRIVER's knowledge (a local standalone file base, not leader-mode,
	// not a remote server), so the test stays; only the ACTION moved: the opening asks for the jobs
	// (RegisterJobs) after the tables, which is the only place that can honestly promise they exist.
	m_localMaintenanceEligible = m_strServer.IsEmpty()
		&& ibFirebirdLeaderMode::CurrentRole() == ibFirebirdLeaderMode::Role::Standalone;

	return true;
}

void ibDatabaseLayerFirebird::RegisterJobs(ibApplicationInstance* applicationInstance)
{
	if (m_localMaintenanceEligible)
		ibFirebirdMaintenanceJob::Register(applicationInstance);
}

// Sweep, and the periodic backup/restore cycle — whatever is due right now.
//
// A METHOD on the connection: the interface, the path and the service
// credentials are already here and stay valid for as long as this connection is
// checked out of the pool. The job borrows a connection, finds this and calls
// it — nothing is cached between calls except the two clocks below, which are
// per-process and in memory (a restart re-arms "never run", and a skipped sweep
// costs nothing but a later sweep).
// WHEN either of these is due is not decided here any more. It used to be, in two process-local
// statics — and a static is a clock that resets when the process does, so "never ran in this
// process" read as "run it now" and a sweep fired on every restart. The schedule lives on the jobs
// (firebird.sweep / firebird.backup / firebird.statistics and .uncounted, see firebirdMaintenanceScheduler.cpp), where the interval, the
// night window and the shared sys_job clock decide together, once, across every process on the base.
// What is left here is the pass itself.
bool ibDatabaseLayerFirebird::RunSweepNow(const std::function<bool()>& cancelled)
{
	if (!m_pInterface || m_strDatabase.IsEmpty())
		return false;

	ibFirebirdMaintenance::ServiceConnection conn;
	conn.username = m_strUser;
	conn.password = m_strPassword;
	// conn.server stays empty -> service_mgr on the local host.

	return ibFirebirdMaintenance::RunSweep(m_pInterface.get(), m_strDatabase, conn, cancelled)
	    == ibFirebirdMaintenance::Status::Ok;
}

bool ibDatabaseLayerFirebird::GetSweepBacklog(long long& transactions)
{
	ibDatabaseResultSet* rs = nullptr;
	try {
		rs = RunQueryWithResults(ibT("SELECT MON$OLDEST_TRANSACTION, MON$OLDEST_SNAPSHOT FROM MON$DATABASE"));
	}
	catch (const ibCoreException&) {
		ResetErrorCodes();
		return false;
	}
	const bool read = rs != nullptr && rs->Next();
	if (read)
		transactions = rs->GetResultLong(2) - rs->GetResultLong(1);
	if (rs != nullptr)
		CloseResultSet(rs);
	ResetErrorCodes();
	return read;
}

bool ibDatabaseLayerFirebird::RunBackupRestoreNow(const std::function<bool()>& cancelled)
{
	if (!m_pInterface || m_strDatabase.IsEmpty())
		return false;

	ibFirebirdMaintenance::ServiceConnection conn;
	conn.username = m_strUser;
	conn.password = m_strPassword;

	// The cycle's answer is said, not only returned: the caller keeps a yes or no, and why it was a no is
	// written nowhere else (2026-11-14 — a night's backup held the base half an hour and left no line).
	const ibFirebirdMaintenance::Status result =
		ibFirebirdMaintenance::RunBackupRestoreCycle(m_pInterface.get(), m_strDatabase, conn, cancelled);
	ibJournalInfo(ibT("firebird.backup"), ibT("backup + restore: %s"), ibFirebirdMaintenance::StatusToString(result));
	return result == ibFirebirdMaintenance::Status::Ok;
}

// ⭐ FIREBIRD COUNTS AN INDEX'S VALUES WHEN IT BUILDS IT, AND NEVER AGAIN. Ours are built with their table, which is
// empty, so every index of every base said nothing for as long as the base lived (2026-12-23: 102 of 102 at zero over
// 2.5 GB), and which index to read by, which table to begin a join with, was chosen blind. An index another
// transaction holds — an application being applied — keeps what it had till the next pass.
//
// `Uncounted` are those still at zero whose tables have a row by now: an application made in the morning and filled by noon
// waited for its first night with nothing counted, and a posting read a warehouse's every total for five of its goods
// (2026-12-29). An empty table's index stays at zero however often it is counted, so the table is asked first.
bool ibDatabaseLayerFirebird::RunStatisticsNow(const std::function<bool()>& cancelled, ibIndexes which)
{
	std::vector<ibString> indexes;
	try {
		std::vector<std::pair<ibString, ibString>> listed;   // a table and an index of it
		ibDatabaseResultSet* rs = RunQueryWithResults(ibString(ibT("SELECT TRIM(RDB$RELATION_NAME), TRIM(RDB$INDEX_NAME) FROM RDB$INDICES ")
			ibT("WHERE COALESCE(RDB$SYSTEM_FLAG, 0) = 0 AND COALESCE(RDB$INDEX_INACTIVE, 0) = 0"))
			+ (which == ibIndexes::Uncounted ? ibT(" AND RDB$STATISTICS = 0 ORDER BY 1") : ibT("")));
		while (rs != nullptr && rs->Next())
			listed.emplace_back(rs->GetResultString(1), rs->GetResultString(2));
		if (rs != nullptr)
			CloseResultSet(rs);

		ibString asked;
		bool filled = true;
		for (const auto& [table, index] : listed) {
			if (which == ibIndexes::Uncounted && table != asked) {
				rs = RunQueryWithResults(ibT("SELECT FIRST 1 1 FROM \"%s\""), table);
				filled = rs != nullptr && rs->Next();
				if (rs != nullptr)
					CloseResultSet(rs);
				asked = table;
			}
			if (filled)
				indexes.push_back(index);
		}
	}
	catch (const ibCoreException& err) {
		ResetErrorCodes();
		ibJournalWarning(ibT("firebird.statistics"), ibT("the indexes could not be listed: %s"), err.GetErrorDescription());
		return false;
	}

	if (indexes.empty())
		return true;

	const auto started = std::chrono::steady_clock::now();
	size_t counted = 0;
	for (const ibString& index : indexes) {
		if (cancelled && cancelled())
			break;
		try {
			RunQuery(ibT("SET STATISTICS INDEX \"%s\""), index);
			++counted;
		}
		catch (const ibCoreException& err) {
			ResetErrorCodes();
			ibJournalInfo(ibT("firebird.statistics"), ibT("%s keeps what it had: %s"), index, err.GetErrorDescription());
		}
	}
	ibJournalInfo(ibT("firebird.statistics"), ibT("%lld of %lld indexes counted in %lld ms"),
		static_cast<long long>(counted), static_cast<long long>(indexes.size()), static_cast<long long>(
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()));
	return counted == indexes.size();
}

// ⭐⭐ THE CANCEL — see ibDatabaseLayer::Cancel. fb_cancel_operation is the one call Firebird takes on an
// attachment another thread is using: the statement running there returns isc_cancelled to its own caller,
// which unwinds and rolls back. A status array of its own — this runs while the owning thread may be
// filling m_pStatus — and "nothing to cancel" is no failure of the caller's.
void ibDatabaseLayerFirebird::Cancel()
{
	if (!m_pInterface || m_pInterface->GetFbCancelOperation() == nullptr)
		return;
	isc_db_handle handle = m_pDatabase;   // read once: the owning thread may be reattaching
	if (handle == 0)
		return;
	ISC_STATUS_ARRAY status = {};
	const ISC_STATUS answer = m_pInterface->GetFbCancelOperation()(status, &handle, fb_cancel_raise);
	ibJournalInfo(ibT("cancel"), ibT("fb_cancel_operation(raise): %s"),
		answer == 0 ? ibString(ibT("raised")) : ibString::Format(ibT("answered %ld"), (long)status[1]));
}

// close database
bool ibDatabaseLayerFirebird::Close()
{
	// NOTE: nothing about maintenance is stopped here, and there is nothing to
	// stop. It is a registered job now: the manager owns its lifetime, and a pass
	// only ever runs on a connection borrowed for that pass. Pool slots open and
	// close constantly; none of that touches the schedule.

	CloseResultSets();
	CloseStatements();

	if (m_pDatabase)
	{
		// Roll back any TX still open on this handle so isc_detach_database
		// doesn't reject the disconnect with "active transactions". Errors
		// are intentionally ignored here — we're tearing down the
		// connection and the rollback is best-effort.
		if (m_pTransaction)
		{
			isc_tr_handle pTransaction = m_pTransaction;
			m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pTransaction);
			m_pTransaction = 0;
			// The base still counts this transaction as open — it was never told. RECORD the loss so
			// the next statement refuses instead of quietly opening (and committing) one of its own.
			m_txLost = true;
		}
		m_writer.reset();
		m_writerTold = -1;   // an attachment's knowledge goes with it

		isc_db_handle pDatabase = m_pDatabase;
		int nReturn = m_pInterface->GetIscDetachDatabase()(*(ISC_STATUS_ARRAY*)m_pStatus, &pDatabase);
		m_pDatabase = 0;
		if (nReturn != 0)
		{
			InterpretErrorCodes();
			ThrowDatabaseException();
			return false;
		}
	}

	return true;
}

bool ibDatabaseLayerFirebird::IsOpen()
{
	return (m_pDatabase != 0);
}

// Read-only mode: read + read_committed + read_consistency (FB 4+).
// read_consistency makes every statement in this TX see a stable
// snapshot of committed data without holding the snapshot for the
// entire TX (vs isc_tpb_concurrency which does). No write-intent
// locks are acquired, so SELECT-heavy paths don't conflict with
// concurrent writers. Lock timeout is irrelevant for a read-only TX
// but kept for symmetry — engine ignores it when no locks taken.
static const std::string isc_tpb_readOnlyMode = {
	isc_tpb_version3, isc_tpb_read, isc_tpb_wait, isc_tpb_read_committed, (char)isc_tpb_read_consistency,
	(char)isc_tpb_lock_timeout, 4, 30, 0, 0, 0
};

// ⭐ A READING WITH NO TRANSACTION OPEN ASKS FOR ONE THAT ONLY READS (2026-12-31). It took Firebird's default - a snapshot that
// may write - and took it twice, once to be prepared in and once more to run in. Beginning and ending such a transaction
// writes the pages the base counts its transactions on, and with a cache to each connection every other one reads them
// again: sixteen people who only looked at lists and documents made the server write 200 MB a second.
const std::string& ibDatabaseLayerFirebird::GetReadingMode(const ibString& sql)
{
	static const std::string byDefault;
	const auto beginsWith = [&sql](const ibString& word) {
		std::size_t at = 0;
		while (at < sql.size() && (sql[at] == ' ' || sql[at] == '\t' || sql[at] == '\r' || sql[at] == '\n'))
			++at;
		return sql.size() > at + word.size() && sql.Mid(at, word.size()).IsSameAs(word, false)
			&& (sql[at + word.size()] == ' ' || sql[at + word.size()] == '\t' || sql[at + word.size()] == '\r' || sql[at + word.size()] == '\n');
	};
	// …but one that locks the rows it reads writes them.
	const ibString& locks = Dialect().m_rowLockSuffix;
	const bool reads = (beginsWith(ibT("SELECT")) || beginsWith(ibT("WITH")))
		&& !(sql.size() > locks.size() && sql.Mid(sql.size() - locks.size()).IsSameAs(locks, false));
	return reads ? isc_tpb_readOnlyMode : byDefault;
}

// transaction support
void ibDatabaseLayerFirebird::DoBeginTransaction(const ibTxOptions& opts)
{
	ResetErrorCodes();

	// Single reconnect-on-leader-handoff checkpoint per TX boundary.
	// Reattach to the current leader URL if it has changed since our
	// last Open. Cheap on the hot path (URL string compare) when no
	// handoff happened. If reconnect fires, m_pDatabase is the fresh
	// handle below.
	ReconnectIfLeaderChanged();

	if (!m_pDatabase)
		return;

	// TPB layouts (read-committed / no-rec-version, the OES default).
	// Wait vs nowait drives whether SELECT ... WITH LOCK contention
	// blocks or surfaces immediately as a lock-conflict exception —
	// non-blocking acquires (ibTxOptions::noWait) use the latter.
	//
	//   ISOLATION_READ_UNCOMMITTED         = version3, write, wait,   read_committed, rec_version
	//   ISOLATION_READ_COMMITTED           = version3, write, wait,   read_committed, no_rec_version
	//   ISOLATION_REPEATABLE_READ          = version3, write, wait,   concurrency
	//   ISOLATION_SERIALIZABLE             = version3, write, wait,   consistency
	//   ISOLATION_READ_COMMITTED_READ_ONLY = version3, read,  wait,   read_committed, no_rec_version
	//
	// wait-mode TPB also pins a 30-second lock timeout: without it the
	// caller blocks indefinitely on contention (UI hangs, daemons stall).
	// 30 s is long enough that legitimate brief contention resolves and
	// short enough that a stuck peer surfaces as an exception. nowait
	// mode skips the timeout knob — the engine fails immediately anyway.
	// Encoding per FB legacy TPB: tag, length=4, little-endian int32 secs.
	static const std::string isc_tpb_waitMode = {
		isc_tpb_version3, isc_tpb_write, isc_tpb_wait, isc_tpb_read_committed, isc_tpb_no_rec_version,
		(char)isc_tpb_lock_timeout, 4, 30, 0, 0, 0
	};
	static const std::string isc_tpb_nowaitMode = {
		isc_tpb_version3, isc_tpb_write, isc_tpb_nowait, isc_tpb_read_committed, isc_tpb_no_rec_version
	};
	// WHAT IS ONLY TRIED WAITS ITS TURN, however long (ibDbTxOptions::rollbackOnly): a scenario holds what it writes until it ends, and
	// those beside it were refused after 30 seconds of their own test's neighbour (2027-01-01). Cancelled, it stops waiting; two that
	// wait for each other the server finds itself.
	static const std::string isc_tpb_triedMode = {
		isc_tpb_version3, isc_tpb_write, isc_tpb_wait, isc_tpb_read_committed, isc_tpb_no_rec_version
	};
	// (Read-only mode — isc_tpb_readOnlyMode above, a reading's of its own too.)
	// Snapshot mode: concurrency — ONE committed state for the whole transaction, not per statement.
	// This is the mode the table above calls ISOLATION_REPEATABLE_READ, and until 2026-08-22 it was
	// only ever a line in that comment; a report asking for consistent figures had nothing to ask
	// with. read_committed (the two modes above) re-reads what has committed since, which is exactly
	// what makes a report disagree with itself halfway down. See ibDbTxOptions::snapshot.
	//
	// Write-mode rather than read: a snapshot is also what a posting run wants when it reads what it
	// is about to write, and a read TPB would refuse that. The caller says readOnly when it means it.
	static const std::string isc_tpb_snapshotMode = {
		isc_tpb_version3, isc_tpb_write, isc_tpb_wait, isc_tpb_concurrency,
		(char)isc_tpb_lock_timeout, 4, 30, 0, 0, 0
	};
	// ...and the snapshot that never WAITS: a row another transaction holds is refused at once instead of
	// after the lock timeout. Housekeeping that must yield to the people working asks for it — the totals
	// fold (ibFoldShards) meets a posting's row, rolls its slice back and lets the posting through. The
	// other drivers honour noWait beside snapshot; this choice took the snapshot and dropped the noWait.
	static const std::string isc_tpb_snapshotNoWaitMode = {
		isc_tpb_version3, isc_tpb_write, isc_tpb_nowait, isc_tpb_concurrency
	};
	// ...and the same snapshot for a caller that also promises not to write. THE LIGHTEST MODE THERE
	// IS for reading: one committed state for the whole transaction, and no write-intent locks at all,
	// so it does not contend with concurrent writers. This is what an ordinary query takes; the
	// write-mode snapshot above is for the ones that materialise a temp table on the way.
	static const std::string isc_tpb_snapshotReadMode = {
		isc_tpb_version3, isc_tpb_read, isc_tpb_wait, isc_tpb_concurrency
	};
	const std::string& isc_tpb =
		opts.snapshot ? (opts.readOnly ? isc_tpb_snapshotReadMode :
		                 opts.noWait   ? isc_tpb_snapshotNoWaitMode : isc_tpb_snapshotMode) :
		opts.noWait   ? isc_tpb_nowaitMode :
		opts.readOnly ? isc_tpb_readOnlyMode :
		opts.rollbackOnly ? isc_tpb_triedMode :
		                isc_tpb_waitMode;

	isc_db_handle pDatabase = m_pDatabase;
	isc_tr_handle pTransaction = 0;

	int nReturn = m_pInterface->GetIscStartTransaction()(
		*(ISC_STATUS_ARRAY*)m_pStatus, &pTransaction, 1, &pDatabase,
		isc_tpb.size(), isc_tpb.c_str());

	m_pDatabase = pDatabase;

	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return;
	}

	m_pTransaction = pTransaction;
	m_txLost = false;   // a new transaction is a new fact — whatever was lost before is settled

	if (!opts.readOnly)
		TellWriter();
}

// The attachment remembers what it was told, and most often is given the same number again: the statement is run when it
// changes. Not told, the shard falls to the attachment's own number — slower at worst, and no reason to refuse a write.
void ibDatabaseLayerFirebird::TellWriter()
{
	m_writer = std::make_shared<ibFirebirdWriter>();
	const int number = m_writer->Number();
	if (number == m_writerTold)
		return;
	const std::string sql = "EXECUTE BLOCK AS DECLARE R INTEGER; BEGIN R = RDB$SET_CONTEXT('USER_SESSION', 'OES_WRITER', "
		+ std::to_string(number) + "); END";
	isc_db_handle database = m_pDatabase;
	isc_tr_handle transaction = m_pTransaction;
	ISC_STATUS_ARRAY status;   // its own: not told is nobody's error
	if (m_pInterface->GetIscDsqlExecuteImmediate()(status, &database, &transaction, 0, sql.c_str(), SQL_DIALECT_CURRENT, NULL) == 0)
		m_writerTold = number;
}

void ibDatabaseLayerFirebird::FreeStatementQuietly(isc_stmt_handle& statement)
{
	if (statement == 0)
		return;
	m_pInterface->GetIscDsqlFreeStatement()(*(ISC_STATUS_ARRAY*)m_pStatus, &statement, DSQL_drop);
	statement = 0;
}

void ibDatabaseLayerFirebird::DoCommit()
{
	ResetErrorCodes();

	// A COMMIT OF WORK THAT IS GONE IS NOT A COMMIT. The handle was dropped under us (see m_txLost),
	// so everything issued since then either never ran or ran and committed on its own — either way
	// this call cannot make the caller's transaction durable, and answering "done" is what let a
	// half-applied restructuring look successful.
	if (m_txLost) {
		m_txLost = false;
		SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
		SetErrorMessage(ibT("The transaction was lost before it could be committed"));
		ThrowDatabaseException();
		return;
	}

	if (!m_pDatabase || !m_pTransaction)
		return;

	isc_tr_handle pTransaction = m_pTransaction;
	int nReturn = m_pInterface->GetIscCommitTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pTransaction);

	// ⭐⭐ FIREBIRD CLEARS THE HANDLE ON SUCCESS ONLY. This used to drop our copy unconditionally, in
	// the belief that a failed commit kills the transaction too — it does not. The transaction stays
	// ALIVE, holding every lock it took, and with the handle gone there is nothing left to roll it
	// back with: DoRollBack returns at its null check, so a rollback is issued, logged, and does
	// nothing. Everyone else then waits on locks that will never be released, and reports it as a
	// deadlock on tables that have no quarrel with each other.
	//
	// It matters here more than anywhere because Firebird compiles views and triggers AT COMMIT: a
	// bundle it cannot compile is refused exactly at the moment this handle was being discarded.
	//
	// Taking the value BACK from the API is the whole fix — FB zeroes it when it committed and leaves
	// it untouched when it did not, so the one place that knows the truth is the one we now believe.
	m_pTransaction = pTransaction;
	if (m_pTransaction == 0)
		m_writer.reset();
	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
	}
}

void ibDatabaseLayerFirebird::DoRollBack()
{
	ResetErrorCodes();

	// A rollback of a lost transaction is the one case that needs no complaint: the caller wants the
	// work gone, and it is gone. Clearing the flag here is what lets the connection be used again.
	m_txLost = false;

	if (!m_pDatabase || !m_pTransaction)
		return;

	isc_tr_handle pTransaction = m_pTransaction;
	int nReturn = m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pTransaction);
	m_pTransaction = pTransaction;   // same rule as DoCommit: FB clears it only when it succeeded
	if (m_pTransaction == 0)
		m_writer.reset();
	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
	}
}

// IsActiveTransaction inherits the base-class default (m_txDepth > 0) —
// the counter on the base is the source of truth and matches the
// drivers that don't have a native handle to probe.


// query database
int ibDatabaseLayerFirebird::DoRunQuery(const ibString& strQuery, bool bParseQuery)
{
	ResetErrorCodes();
	// Proactive leader-handoff check: any caller (TX-bound or direct
	// auto-commit) gets a self-healed connection before the query is
	// dispatched. Hot path is a single cached-string compare against
	// the leader-mode URL — no-op when nothing changed. If a handoff
	// happened mid-TX, this surfaces as an exception, which is exactly
	// what we want — caller must rollback and retry. See header.
	ReconnectIfLeaderChanged();
	if (m_pDatabase != 0)
	{
		std::string sqlDebugBuffer = ConvertToUnicodeStream(strQuery);
#ifdef DEBUG
		ibJournalInfo(ibT("db.firebird"), ibT("Running query: \"%s\"\n"), sqlDebugBuffer.c_str());
#endif // !DEBUG
		std::vector<ibString> QueryArray;
		if (bParseQuery)
			QueryArray = ParseQueries(strQuery);
		else
			QueryArray.push_back(strQuery);

		std::vector<ibString>::iterator start = QueryArray.begin();
		std::vector<ibString>::iterator stop = QueryArray.end();

		// isc_dsql_execute_immediate hands back no statement handle, so there is no
		// isc_info_sql_records round-trip to ask for a row count — this path reports 0,
		// the same as the other drivers report for a statement that touches no rows.
		// It is not a stand-in for DML: every INSERT/UPDATE/DELETE goes through the
		// prepared-statement path, whose wrapper does read the real counts.
		// Failure arrives as the exception thrown below, never as a return value.
		const long rows = 0;
		if (QueryArray.size() > 0)
		{
			// ⭐⭐ NO HANDLE IS TWO DIFFERENT FACTS, AND THEY MUST NOT BE CONFUSED.
			//
			// "Nobody opened a transaction" is an ordinary state and gets the quickie below. "The
			// transaction we were running in was lost under us" is a FAILURE, and running the
			// statement in a quickie means COMMITTING it on its own — which is precisely how a
			// restructuring left half its ALTERs durable while the apply believed it had rolled
			// back. Refuse, so the caller learns its transaction is gone instead of being told
			// every statement succeeded.
			if (m_txLost)
			{
				SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
				SetErrorMessage(ibT("The transaction was lost; the statement was not run"));
				ThrowDatabaseException();
				return DATABASE_LAYER_QUERY_RESULT_ERROR;
			}

			bool bQuickieTransaction = false;

			if (m_pTransaction == 0)
			{
				// If there's no transaction is progress, run this as a quick one-timer transaction
				bQuickieTransaction = true;
			}

			if (bQuickieTransaction)
			{
				BeginTransaction();
				if (GetErrorCode() != DATABASE_LAYER_OK)
				{
					ibJournalError(ibT("db.firebird"),ibT("Unable to start transaction"));
					ThrowDatabaseException();
					return DATABASE_LAYER_QUERY_RESULT_ERROR;
				}
			}

			while (start != stop)
			{
				std::string sqlBuffer = ConvertToUnicodeStream(*start);
				isc_db_handle pDatabase = m_pDatabase;
				isc_tr_handle pTransaction = m_pTransaction;
				// ⚠ LENGTH 0 = NULL-TERMINATED, and that is the only form that survives a long
				// statement: the API parameter is an unsigned short, so an explicit length is taken
				// MODULO 65536 — a 84-KB CREATE TRIGGER (a totals register past ~25 analytics) arrived
				// as its tail-end 18 KB and failed with "Unexpected end of command" at exactly
				// length % 65536. Both prepare paths already pass 0; this was the one caller left
				// spelling a length.
				int nReturn = m_pInterface->GetIscDsqlExecuteImmediate()(*(ISC_STATUS_ARRAY*)m_pStatus, &pDatabase, &pTransaction, 0, (char*)sqlBuffer.c_str(), SQL_DIALECT_CURRENT, NULL);
				m_pDatabase = pDatabase;
				m_pTransaction = pTransaction;
				if (nReturn != 0)
				{
					InterpretErrorCodes();
					// A FAILED STATEMENT REPORTS; IT DOES NOT DECIDE. Every other driver — Postgres,
					// ODBC — answers a failed statement with ThrowDatabaseException() and
					// leaves the transaction to whoever opened it. Firebird was the exception, and
					// the exception is what broke restructuring.
					//
					// It used to roll the CALLER's transaction back natively (isc_rollback_transaction
					// on the raw handle), on the reasoning that "the caller's own depth is theirs to
					// resolve". It is not resolvable: nothing tells the caller its transaction is
					// gone. The base's depth counter stayed up, IsActiveTransaction() kept answering
					// true over a dead handle, the rollback in OnAfterSave rolled back nothing — and
					// everything issued in between ran with no transaction at all, committing as it
					// went. That is how a failed apply left the schema ahead of the application
					// with no way back.
					//
					// Only OUR OWN transaction is ours to close, and that goes through the public
					// RollBack so the base keeps its own books (databaseLayer.h: drivers must not
					// touch m_txDepth themselves).
					//
					// THROW FIRST, ROLL BACK IN THE CATCH. DoRollBack begins with ResetErrorCodes, so a
					// rollback before the throw cleared the code and the message just read, and the
					// statement's failure went out with no description (#648). Once thrown, the
					// exception holds them — the same shape as the quickie's Commit below.
					try { ThrowDatabaseException(); }
					catch (...) {
						if (bQuickieTransaction)
							RollBack();
						throw;
					}
					return DATABASE_LAYER_QUERY_RESULT_ERROR;
				}
				start++;
			}

			if (bQuickieTransaction)
			{
				// Our own quickie, so ours to roll back: a refused Commit leaves it open.
				try { Commit(); }
				catch (...) { RollBack(); throw; }
				if (GetErrorCode() != DATABASE_LAYER_OK)
				{
					ThrowDatabaseException();
					return DATABASE_LAYER_QUERY_RESULT_ERROR;
				}
			}
		}

		return rows;
	}
	else
	{
		ibJournalError(ibT("db.firebird"),ibT("Database handle is NULL"));
		return DATABASE_LAYER_QUERY_RESULT_ERROR;
	}
}

ibDatabaseResultSet* ibDatabaseLayerFirebird::DoRunQueryWithResults(const ibString& strQuery)
{
	ResetErrorCodes();
	// Self-heal after leader handoff before the SELECT — see
	// DoRunQuery for the rationale. Cheap when no handoff happened.
	ReconnectIfLeaderChanged();
	if (m_pDatabase != 0)
	{
		std::string sqlDebugBuffer = ConvertToUnicodeStream(strQuery);
		// `#ifdef`, not `#if` — the sibling path above uses the former, and with DEBUG defined as an
		// empty macro (`/D DEBUG`) `#if DEBUG` is not "on", it is a preprocessor error or a silent
		// zero depending on the compiler. Two spellings of one switch mean one of them is off and
		// nobody notices which.
#ifdef DEBUG
		ibJournalInfo(ibT("db.firebird"), ibT("Running query: \"%s\""), sqlDebugBuffer.c_str());
#endif
		std::vector<ibString> QueryArray = ParseQueries(strQuery);

		if (QueryArray.size() > 0)
		{
			// ⭐⭐ NO HANDLE IS TWO DIFFERENT FACTS, AND THEY MUST NOT BE CONFUSED.
			//
			// "Nobody opened a transaction" is an ordinary state and gets the quickie below. "The
			// transaction we were running in was lost under us" is a FAILURE, and running the
			// statement in a quickie means COMMITTING it on its own — which is precisely how a
			// restructuring left half its ALTERs durable while the apply believed it had rolled
			// back. Refuse, so the caller learns its transaction is gone instead of being told
			// every statement succeeded.
			if (m_txLost)
			{
				SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
				SetErrorMessage(ibT("The transaction was lost; the query was not run"));
				ThrowDatabaseException();
				return nullptr;
			}

			bool bQuickieTransaction = false;

			if (m_pTransaction == 0)
			{
				// If there's no transaction is progress, run this as a quick one-timer transaction
				bQuickieTransaction = true;
			}

			if (QueryArray.size() > 1)
			{
				if (bQuickieTransaction)
				{
					BeginTransaction();
					if (GetErrorCode() != DATABASE_LAYER_OK)
					{
						ibJournalError(ibT("db.firebird"),ibT("Unable to start transaction"));
						ThrowDatabaseException();
						return NULL;
					}
				}

				// Assume that only the last statement in the array returns the result set.
				//
				// A statement that fails THROWS — DoRunQuery never answers with an error code — so the
				// failure is met in a catch: our own quickie is rolled back through the public RollBack
				// (the base keeps the depth) and the statement's exception goes on as it was. The check
				// of the error code that stood after the call never ran, and a failure before the last
				// statement left the quickie open with its depth counted (#648).
				try {
					for (unsigned int i = 0; i < QueryArray.size() - 1; i++)
						DoRunQuery(QueryArray[i], false);
				}
				catch (...) {
					if (bQuickieTransaction)
						RollBack();
					throw;
				}

				// Now commit all the previous queries before calling the query that returns a result set
				if (bQuickieTransaction)
				{
					// Our own quickie, so ours to roll back: a refused Commit leaves it open.
					try { Commit(); }
					catch (...) { RollBack(); throw; }
					if (GetErrorCode() != DATABASE_LAYER_OK)
					{
						ThrowDatabaseException();
						return NULL;
					}
				}
			} // End check if there are more than one query in the array

			isc_tr_handle pQueryTransaction = 0;
			bool bManageTransaction = false;
			if (bQuickieTransaction)
			{
				bManageTransaction = true;

				const std::string& tpbBuffer = GetReadingMode(QueryArray.back());

				isc_db_handle pDatabase = m_pDatabase;
				int nReturn = m_pInterface->GetIscStartTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction, 1, &pDatabase, tpbBuffer.size(), tpbBuffer.data());
				m_pDatabase = pDatabase;
				if (nReturn != 0)
				{
					InterpretErrorCodes();
					ThrowDatabaseException();
				}
			}
			else
			{
				pQueryTransaction = m_pTransaction;
			}

			isc_stmt_handle pStatement = 0;
			isc_db_handle pDatabase = m_pDatabase;
			int nReturn = m_pInterface->GetIscDsqlAllocateStatement()(*(ISC_STATUS_ARRAY*)m_pStatus, &pDatabase, &pStatement);
			m_pDatabase = pDatabase;
			if (nReturn != 0)
			{
				InterpretErrorCodes();

				// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
				// the transaction. A caller-owned one is left alone and the exception below reports
				// the failure — the same contract every other driver keeps (Postgres / ODBC
				// throw and never touch the transaction). Rolling back the caller's transaction from
				// here left the base class's depth counter high over a dead handle, so later work ran
				// outside any transaction and committed as it went.
				if (bManageTransaction)
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);

				ThrowDatabaseException();
				return NULL;
			}

			std::string sqlBuffer = ConvertToUnicodeStream(QueryArray[QueryArray.size() - 1]);
			nReturn = m_pInterface->GetIscDsqlPrepare()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction, &pStatement, 0, (char*)sqlBuffer.c_str(), SQL_DIALECT_CURRENT, NULL);
			if (nReturn != 0)
			{
				InterpretErrorCodes();

				// ⭐ THE STATEMENT WAS ALLOCATED ON THE SERVER, and from here nothing else will ever
				// hold it: the result set that normally takes ownership is not built on this path.
				// Read the failure first (isc_dsql_free_statement writes its own outcome into the
				// same status vector), then hand the handle back. A rejected statement is the most
				// ordinary failure there is — a typo in SQL — so leaking one per occurrence adds up
				// on a connection that lives as long as the session does.
				FreeStatementQuietly(pStatement);

				// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
				// the transaction. A caller-owned one is left alone and the exception below reports
				// the failure — the same contract every other driver keeps (Postgres / ODBC
				// throw and never touch the transaction). Rolling back the caller's transaction from
				// here left the base class's depth counter high over a dead handle, so later work ran
				// outside any transaction and committed as it went.
				if (bManageTransaction)
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);

				ThrowDatabaseException();
				return NULL;
			}

			//--------------------------------------------------------------

			XSQLDA* pOutputSqlda = (XSQLDA*)malloc(XSQLDA_LENGTH(1));
			if (pOutputSqlda == NULL)
			{
				SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
				SetErrorMessage(ibT("Out of memory allocating the result descriptor"));
				FreeStatementQuietly(pStatement);
				if (bManageTransaction)
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);
				ThrowDatabaseException();
				return NULL;
			}
			pOutputSqlda->sqln = 1;
			pOutputSqlda->version = SQLDA_VERSION1;

			// Make sure that we have enough space allocated for the result set
			nReturn = m_pInterface->GetIscDsqlDescribe()(*(ISC_STATUS_ARRAY*)m_pStatus, &pStatement, SQL_DIALECT_CURRENT, pOutputSqlda);
			if (nReturn != 0)
			{
				free(pOutputSqlda);
				InterpretErrorCodes();
				FreeStatementQuietly(pStatement);   // nobody downstream will — see the prepare branch

				// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
				// the transaction. A caller-owned one is left alone and the exception below reports
				// the failure — the same contract every other driver keeps (Postgres / ODBC
				// throw and never touch the transaction). Rolling back the caller's transaction from
				// here left the base class's depth counter high over a dead handle, so later work ran
				// outside any transaction and committed as it went.
				if (bManageTransaction)
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);

				ThrowDatabaseException();
				return NULL;
			}

			if (pOutputSqlda->sqld > pOutputSqlda->sqln)
			{
				int nColumns = pOutputSqlda->sqld;
				free(pOutputSqlda);
				pOutputSqlda = (XSQLDA*)malloc(XSQLDA_LENGTH(nColumns));
				if (pOutputSqlda == NULL)
				{
					SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
					SetErrorMessage(ibT("Out of memory allocating the result descriptor"));
					FreeStatementQuietly(pStatement);
					if (bManageTransaction)
						m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);
					ThrowDatabaseException();
					return NULL;
				}
				pOutputSqlda->sqln = nColumns;
				pOutputSqlda->version = SQLDA_VERSION1;
				nReturn = m_pInterface->GetIscDsqlDescribe()(*(ISC_STATUS_ARRAY*)m_pStatus, &pStatement, SQL_DIALECT_CURRENT, pOutputSqlda);
				if (nReturn != 0)
				{
					free(pOutputSqlda);
					InterpretErrorCodes();
					FreeStatementQuietly(pStatement);   // nobody downstream will — see the prepare branch

					// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
					// the transaction. A caller-owned one is left alone and the exception below reports
					// the failure — the same contract every other driver keeps (Postgres / ODBC
					// throw and never touch the transaction). Rolling back the caller's transaction from
					// here left the base class's depth counter high over a dead handle, so later work ran
					// outside any transaction and committed as it went.
					if (bManageTransaction)
						m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);

					ThrowDatabaseException();
					return NULL;
				}
			}

			// Create the result set object
			ibDatabaseResultSetFirebird* pResultSet = new ibDatabaseResultSetFirebird(m_pInterface.get(), m_pDatabase, pQueryTransaction, pStatement, pOutputSqlda, true, bManageTransaction);
			if (pResultSet->GetErrorCode() != DATABASE_LAYER_OK)
			{
				SetErrorCode(pResultSet->GetErrorCode(), pResultSet->GetErrorKind());
				SetErrorMessage(pResultSet->GetErrorMessage());

				// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
				// the transaction. A caller-owned one is left alone and the exception below reports
				// the failure — the same contract every other driver keeps (Postgres / ODBC
				// throw and never touch the transaction). Rolling back the caller's transaction from
				// here left the base class's depth counter high over a dead handle, so later work ran
				// outside any transaction and committed as it went.
				//
				// TAKE IT BACK BEFORE CLOSING IT. The result set holds a copy of the same handle and
				// COMMITS it when destroyed, so rolling back first and deleting after had the commit
				// land on a handle Firebird had already invalidated.
				if (bManageTransaction)
				{
					pResultSet->DetachTransaction();
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);
				}

				// Swallow any throw from the result-set dtor — we are
				// already on the error path; the original isc_dsql_*
				// failure is what we want the caller to see, not a
				// secondary cleanup exception.
				try { delete pResultSet; } catch (const ibCoreException&) {}

				ThrowDatabaseException();
				return NULL;   // unreachable today (the throw above always throws) — but the code below
				               // uses pResultSet, and that must not depend on a distant guarantee.
			}

			// Now execute the SQL
			nReturn = m_pInterface->GetIscDsqlExecute()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction, &pStatement, SQL_DIALECT_CURRENT, NULL);
			if (nReturn != 0)
			{
				InterpretErrorCodes();

				// OURS TO CLOSE, or nobody's: bManageTransaction is true only when this call started
				// the transaction. A caller-owned one is left alone and the exception below reports
				// the failure — the same contract every other driver keeps (Postgres / ODBC
				// throw and never touch the transaction). Rolling back the caller's transaction from
				// here left the base class's depth counter high over a dead handle, so later work ran
				// outside any transaction and committed as it went.
				//
				// Take the handle back from the result set first — see the branch above for why.
				if (bManageTransaction)
				{
					pResultSet->DetachTransaction();
					m_pInterface->GetIscRollbackTransaction()(*(ISC_STATUS_ARRAY*)m_pStatus, &pQueryTransaction);
				}

				// Swallow any throw from the result-set dtor — the
				// isc_dsql_execute failure above is the user-visible
				// error; a secondary cleanup exception would mask it.
				try { delete pResultSet; } catch (const ibCoreException&) {}

				ThrowDatabaseException();
				return NULL;
			}

			//--------------------------------------------------------------

			LogResultSetForCleanup(pResultSet);
			return pResultSet;
		}
		else
			return NULL;
	}
	else
	{
		ibJournalError(ibT("db.firebird"),ibT("Database handle is NULL"));
		return NULL;
	}
}

ibPreparedStatement* ibDatabaseLayerFirebird::DoPrepareStatement(const ibString& strQuery)
{
	ResetErrorCodes();
	// Self-heal after leader handoff so the statement is built against
	// the new firebird.exe handle, not the dead one — see DoRunQuery
	// for the rationale.
	ReconnectIfLeaderChanged();

	// ...and the third door onto the same fact (see m_txLost). A statement built with a null handle
	// runs in a transaction of its own and commits there, so a caller who believes it is inside a
	// transaction would have its writes go durable one by one. Refuse instead.
	if (m_txLost)
	{
		SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
		SetErrorMessage(ibT("The transaction was lost; the statement was not prepared"));
		ThrowDatabaseException();
		return NULL;
	}

	// ⚠ THE SAME LINE THE TWO DIRECT PATHS PRINT, and it was missing from the one that matters most.
	// Everything on a hot path — every list page, every keyset tick — goes through a PREPARED
	// statement, precisely so the text stays byte-identical while only the bound anchor changes. So
	// the queries one most needs to read were the only ones never shown, and a list returning the
	// wrong rows could not be diagnosed from the log at all: DDL printed, ad-hoc SELECTs printed,
	// the actual page query printed nothing.
#ifdef DEBUG
	{
		const std::string sqlDebugBuffer = ConvertToUnicodeStream(strQuery);
		ibJournalInfo(ibT("db.firebird"), ibT("Prepared query: \"%s\""), sqlDebugBuffer.c_str());
	}
#endif

	ibPreparedStatementFirebird* pStatement = ibPreparedStatementFirebird::CreateStatement(m_pInterface.get(), m_pDatabase, m_pTransaction, strQuery);
	if (pStatement && (pStatement->GetErrorCode() != DATABASE_LAYER_OK))
	{
		SetErrorCode(pStatement->GetErrorCode(), pStatement->GetErrorKind());
		SetErrorMessage(pStatement->GetErrorMessage());
		delete pStatement;

		ThrowDatabaseException();
		return NULL;
	}

	LogStatementForCleanup(pStatement);
	return pStatement;
}

bool ibDatabaseLayerFirebird::TableExists(const ibString& table)
{
	// Initialize variables
	bool bReturn = false;
	// Keep these variables outside of scope so that we can clean them up
	//  in case of an error
	ibPreparedStatement* pStatement = NULL;
	ibDatabaseResultSet* pResult = NULL;
	try {
		ibString tableUpperCase = table.Upper();
		ibString query = ibT("SELECT COUNT(*) FROM RDB$RELATIONS WHERE RDB$SYSTEM_FLAG=0 AND RDB$VIEW_BLR IS NULL AND RDB$RELATION_NAME=?;");
		pStatement = DoPrepareStatement(query);
		if (pStatement)
		{
			pStatement->SetParamString(1, tableUpperCase);
			pResult = pStatement->ExecuteQuery();
			if (pResult)
			{
				if (pResult->Next())
				{
					if (pResult->GetResultInt(1) != 0)
					{
						bReturn = true;
					}
				}
			}
		}

		if (pResult != NULL)
		{
			CloseResultSet(pResult);
			pResult = NULL;
		}

		if (pStatement != NULL)
		{
			CloseStatement(pStatement);
			pStatement = NULL;
		}
	}
	catch (const ibCoreException&) {
		// Close any still-open resources before propagating; preserves the
		// in-flight exception (sqlstate / native_code on derived types).
		if (pResult != NULL) {
			CloseResultSet(pResult);
			pResult = NULL;
		}
		if (pStatement != NULL) {
			CloseStatement(pStatement);
			pStatement = NULL;
		}
		throw;
	}

	return bReturn;
}

bool ibDatabaseLayerFirebird::ViewExists(const ibString& view)
{
	// Initialize variables
	bool bReturn = false;
	// Keep these variables outside of scope so that we can clean them up
	//  in case of an error
	ibPreparedStatement* pStatement = NULL;
	ibDatabaseResultSet* pResult = NULL;
	try {
		ibString viewUpperCase = view.Upper();
		ibString query = ibT("SELECT COUNT(*) FROM RDB$RELATIONS WHERE RDB$SYSTEM_FLAG=0 AND RDB$VIEW_BLR IS NOT NULL AND RDB$RELATION_NAME=?;");
		pStatement = DoPrepareStatement(query);
		if (pStatement)
		{
			pStatement->SetParamString(1, viewUpperCase);
			pResult = pStatement->ExecuteQuery();
			if (pResult)
			{
				if (pResult->Next())
				{
					if (pResult->GetResultInt(1) != 0)
					{
						bReturn = true;
					}
				}
			}
		}

		if (pResult != NULL)
		{
			CloseResultSet(pResult);
			pResult = NULL;
		}

		if (pStatement != NULL)
		{
			CloseStatement(pStatement);
			pStatement = NULL;
		}
	}
	catch (const ibCoreException&) {
		// Close any still-open resources before propagating; preserves the
		// in-flight exception (sqlstate / native_code on derived types).
		if (pResult != NULL) {
			CloseResultSet(pResult);
			pResult = NULL;
		}
		if (pStatement != NULL) {
			CloseStatement(pStatement);
			pStatement = NULL;
		}
		throw;
	}

	return bReturn;
}

std::vector<ibString> ibDatabaseLayerFirebird::GetTables()
{
	std::vector<ibString> returnArray;

	ibDatabaseResultSet* pResult = NULL;
	try {
		ibString query = ibT("SELECT RDB$RELATION_NAME FROM RDB$RELATIONS WHERE RDB$SYSTEM_FLAG=0 AND RDB$VIEW_BLR IS NULL");
		pResult = ExecuteQuery(query);

		while (pResult->Next())
		{
			returnArray.push_back(pResult->GetResultString(1).Trim());
		}

		if (pResult != NULL)
		{
			CloseResultSet(pResult);
			pResult = NULL;
		}
	}
	catch (const ibCoreException&) {
		// Close any still-open result set before propagating; preserves the
		// in-flight exception (sqlstate / native_code on derived types).
		if (pResult != NULL) {
			CloseResultSet(pResult);
			pResult = NULL;
		}
		throw;
	}

	return returnArray;
}

std::vector<ibString> ibDatabaseLayerFirebird::GetViews()
{
	std::vector<ibString> returnArray;

	ibDatabaseResultSet* pResult = NULL;
	try {
		ibString query = ibT("SELECT RDB$RELATION_NAME FROM RDB$RELATIONS WHERE RDB$SYSTEM_FLAG=0 AND RDB$VIEW_BLR IS NOT NULL");
		pResult = ExecuteQuery(query);

		while (pResult->Next())
		{
			returnArray.push_back(pResult->GetResultString(1).Trim());
		}

		if (pResult != NULL)
		{
			CloseResultSet(pResult);
			pResult = NULL;
		}
	}
	catch (const ibCoreException&) {
		// Close any still-open result set before propagating; preserves the
		// in-flight exception (sqlstate / native_code on derived types).
		if (pResult != NULL) {
			CloseResultSet(pResult);
			pResult = NULL;
		}
		throw;
	}

	return returnArray;
}

std::vector<ibString> ibDatabaseLayerFirebird::GetColumns(const ibString& table)
{
	// Initialize variables
	std::vector<ibString> returnArray;
	// Keep these variables outside of scope so that we can clean them up
	//  in case of an error
	ibPreparedStatement* pStatement = NULL;
	ibDatabaseResultSet* pResult = NULL;
	try {
		ibString tableUpperCase = table.Upper();
		ibString query = ibT("SELECT RDB$FIELD_NAME FROM RDB$RELATION_FIELDS WHERE RDB$RELATION_NAME=?;");
		pStatement = DoPrepareStatement(query);
		if (pStatement)
		{
			pStatement->SetParamString(1, tableUpperCase);
			pResult = pStatement->ExecuteQuery();
			if (pResult)
			{
				while (pResult->Next())
				{
					returnArray.push_back(pResult->GetResultString(1).Trim());
				}
			}
		}


		if (pResult != NULL)
		{
			CloseResultSet(pResult);
			pResult = NULL;
		}

		if (pStatement != NULL)
		{
			CloseStatement(pStatement);
			pStatement = NULL;
		}
	}
	catch (const ibCoreException&) {
		// Close any still-open resources before propagating; preserves the
		// in-flight exception (sqlstate / native_code on derived types).
		if (pResult != NULL) {
			CloseResultSet(pResult);
			pResult = NULL;
		}
		if (pStatement != NULL) {
			CloseStatement(pStatement);
			pStatement = NULL;
		}
		throw;
	}

	return returnArray;
}

int ibDatabaseLayerFirebird::TranslateErrorCode(int nCode)
{
	// An interrupted statement (Cancel -> fb_cancel_operation) is the cancel, recorded as the platform's.
	if (nCode == isc_cancelled)
		return DATABASE_LAYER_QUERY_CANCELLED;

	// Ultimately, this will probably be a map of Firebird database error code values to ibDatabaseLayer values
	// For now though, we'll just return the original error code
	return nCode;
}

//ibString ibDatabaseLayerFirebird::TranslateErrorCodeToString(ibInterfaceFirebird* pInterface, int nCode, ISC_STATUS_ARRAY status)
ibString ibDatabaseLayerFirebird::TranslateErrorCodeToString(ibInterfaceFirebird* pInterface, int nCode, void* status)
{
	char szError[512];
	ibString strReturn;

	if (nCode > -901) // Error codes less than -900 indicate that it wasn't a SQL error but an ibase system error
	{
		// ⚠ WALKED AS ISC_STATUS, NOT AS long — and the cast to the parameter type is gone with it,
		// which is the point rather than a tidy-up. `ISC_STATUS` is `intptr_t` (types_pub.h), so the
		// two agree on Win32 and on LP64 and DISAGREE on Win64, where `long` is 32 bits and the walk
		// would stride half an element: a wrong message where it did not read past the array. Nothing
		// we ship today is 64-bit on Windows, which is exactly why this was invisible — and why it
		// had to be written down or fixed rather than left to be found by a wrong error message.
		const ISC_STATUS* pVector = static_cast<const ISC_STATUS*>(status);
		pInterface->GetFbInterpret()(szError, 512, &pVector);

		strReturn = ibString::Format(ibT("%s\n"), szError);
		while (pInterface->GetFbInterpret()(szError, 512, &pVector))
		{
			strReturn += ibString::Format(ibT("%s\n"), szError);
		}

		pInterface->GetIscSqlInterprete()(nCode, szError, sizeof(szError));
		strReturn += ibString::Format(ibT("%s\n"), szError);
	}
	else
	{
		pInterface->GetIscSqlInterprete()(nCode, szError, sizeof(szError));
		strReturn = ibDatabaseStringConverter::ConvertFromUnicodeStream(szError);

		// ...and then the status vector, for the same reason the branch above reads
		// it. The sentence for the CODE is generic by construction -- "a system
		// error that precludes successful execution of subsequent statements" is
		// what every system-level failure says -- and WHICH system error it was is
		// only in the vector. Reading one and not the other is why a lock directory
		// the process cannot write, a security database it cannot reach and a file
		// it has no permission on all arrived as one indistinguishable line.
		// ⚠ AND THROUGH THE SAME CONVERTER AS THE LINE IT IS APPENDED TO, so on a locale that is not UTF-8
		// one half of one message cannot come out right and the other half not — a contradiction inside a
		// single branch, which is worse than either choice made consistently. (Found reviewing PR #99, which
		// added the vector walk here; the walk itself is Dmytro Sherstobitov's.) A message in the system's
		// code page is not UTF-8, and the converter hands such bytes to the locale's own conversion.
		const ISC_STATUS* pVector = static_cast<const ISC_STATUS*>(status);
		while (pInterface->GetFbInterpret()(szError, 512, &pVector))
			strReturn += ibT("\n") + ibDatabaseStringConverter::ConvertFromUnicodeStream(szError);
	}

	return strReturn;
}

void ibDatabaseLayerFirebird::InterpretErrorCodes()
{
	//ibJournalInfo(ibT("db.firebird"), ibT("ibDatabaseLayerFirebird::InterpretErrorCodes()"));

	long nSqlCode = m_pInterface->GetIscSqlcode()(*(ISC_STATUS_ARRAY*)m_pStatus);
	SetErrorMessage(ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface.get(), nSqlCode, *(ISC_STATUS_ARRAY*)m_pStatus));
	const int code = ibDatabaseLayerFirebird::TranslateErrorCode(m_pStatus);
	SetErrorCode(code, ClassifyDatabaseError(code));
}

int ibDatabaseLayerFirebird::TranslateErrorCode(const void* status)
{
	return TranslateErrorCode(static_cast<int>(static_cast<const ISC_STATUS*>(status)[1]));
}

ibBackendDatabaseException::Kind ibDatabaseLayerFirebird::ClassifyDatabaseError(int code)
{
	// Raw integers from iberror.h, so the classifier pulls no FB headers. They are FB's stable ABI.
	using Kind = ibBackendDatabaseException::Kind;
	switch (code) {
		// --- ConnectionLost ---
		case 335544721: // isc_network_error
		case 335544722: // isc_net_connect_err
		case 335544723: // isc_net_connect_listen_err
		case 335544724: // isc_net_event_connect_err
		case 335544725: // isc_net_event_listen_err
		case 335544726: // isc_net_read_err
		case 335544727: // isc_net_write_err
		case 335544741: // isc_server_misconfigured
		case 335544856: // isc_att_shutdown
			return Kind::ConnectionLost;

		// --- Deadlock / lock conflict ---
		case 335544336: // isc_deadlock
		case 335544345: // isc_lock_conflict
		case 335544451: // isc_update_conflict — a waiter on a row another transaction changed
		                // (outside read-committed read-consistency)
		case 335544510: // isc_lock_timeout — FB labels the expired wait a conflict
			return Kind::Deadlock;

		// (isc_cancelled is no failure — TranslateErrorCode records it as the cancel. The number that stood here
		// under that name, 335544855, is isc_collation_not_installed: it filed a missing collation as a timeout.)

		// --- Constraint violations ---
		case 335544349: // isc_no_dup
		case 335544466: // isc_foreign_key
		case 335544347: // isc_not_valid (CHECK violation)
		case 335544665: // isc_unique_key_violation
		case 335544558: // isc_check_constraint
			return Kind::Constraint;

		// --- Syntax / DSQL parse errors ---
		case 335544343: // isc_dsql_error
		case 336397208: // isc_dsql_command_err
		case 336397210: // isc_dsql_token_unk_err
		case 336003075: // isc_dsql_relation_err
		case 336003085: // isc_dsql_field_err
			return Kind::Syntax;

		default:
			return Kind::Unknown;
	}
}

bool ibDatabaseLayerFirebird::ReconnectIfStale()
{
	// Public hook on the base — forwards to our private leader-mode
	// reconnect logic. Callers from outside the FB driver use this
	// generic API; the FB-specific routing stays encapsulated.
	return ReconnectIfLeaderChanged();
}

bool ibDatabaseLayerFirebird::ReconnectIfLeaderChanged()
{
	// Remote `server:db` mode has no leader-mode involvement — caller
	// configured a fixed FB server, not a shared-file path through the
	// orchestrator. Skip.
	if (!m_strServer.IsEmpty())
		return false;

	const ibString currentLeaderUrl = ibFirebirdLeaderMode::CurrentConnectUrl();

	// Empty = leader-mode never initialised (no UNC path → standalone
	// path) or shut down. Nothing to reconnect against.
	if (currentLeaderUrl.IsEmpty())
		return false;

	// URL still matches cache = no handoff happened since our last
	// attach. Hot path; this is the common case on every
	// BeginTransaction call.
	if (currentLeaderUrl == m_currentConnectUrl)
		return false;

	// Hard fail if caller is mid-transaction. Reconnect tears down
	// the FB handle; any uncommitted work on the old leader is
	// lost. Surfacing this as a clean exception is much safer than
	// silently re-pointing the handle and letting the caller commit
	// a half-statement-tx onto the new leader. Caller is expected
	// to catch, rollback their logical TX, and retry from scratch.
	if (m_pTransaction != 0) {
		ibJournalError(ibT("db.firebird"),ibT("ibDatabaseLayerFirebird: leader handoff during ")
		           ibT("active transaction (was %s, now %s) - caller must ")
		           ibT("rollback and retry"),
		           m_currentConnectUrl, currentLeaderUrl);
		SetErrorCode(DATABASE_LAYER_ERROR_LOADING_LIBRARY);
		SetErrorMessage(ibT("Leader handoff during active transaction; "
		                    "transaction state lost. Retry."));
		ThrowDatabaseException();
		return false;
	}

	// Per-pool-clone log — every clone in ibConnectionPool::m_entries
	// hits this when the leader URL changes, so a 20-clone pool would
	// spam 20 identical "handoff detected" lines per cluster event.
	// Cluster-level handoff is already logged once by
	// ibFirebirdLeaderMode's heartbeat thread. Debug only.
	ibJournalInfo(ibT("db.firebird"), ibT("ibDatabaseLayerFirebird: leader handoff detected ")
	           ibT("(was %s, now %s); reconnecting"),
	           m_currentConnectUrl, currentLeaderUrl);

	// Tear down the existing handle — best-effort. If the underlying
	// TCP socket is already dead (leader process gone), Close will
	// fail; we ignore that and march on to the fresh Open. CloseResultSets
	// and CloseStatements inside Close invalidate any caller-held
	// result-set / prepared statement so subsequent use surfaces as
	// "handle invalid" rather than silently reading from the old
	// connection.
	try { Close(); } catch (...) { /* best-effort */ }
	m_pDatabase = 0;
	// A reconnect cannot carry a transaction across: whatever was open on the old attachment is gone,
	// and the base has not been told (it owns the depth counter, drivers do not touch it). Record the
	// loss — the alternative is the next statement mistaking "no handle" for "no transaction".
	if (m_pTransaction != 0)
		m_txLost = true;
	m_pTransaction = 0;
	m_currentConnectUrl.Clear();

	// Open() re-runs InitForDatabase + attach against whatever URL
	// the leader-mode singleton currently reports. m_strDatabase is
	// unchanged, so leader-mode's per-dbPath cache resolves the same
	// orchestrator state. Catch any exception from Open — caller
	// invoked us from DoBeginTransaction which doesn't expect reconnect
	// to throw; surface as logged failure instead.
	bool opened = false;
	try { opened = Open(); } catch (...) { opened = false; }
	if (!opened) {
		ibJournalError(ibT("db.firebird"),ibT("ibDatabaseLayerFirebird: reconnect against new ")
		           ibT("leader URL %s failed"), currentLeaderUrl);
		return false;
	}
	return true;
}

bool ibDatabaseLayerFirebird::IsAvailable()
{
	ibInterfaceFirebird library;
	return library.Init();
}

namespace {

// A FILE BASE — sys.fdb in the base's folder.
class ibDatabaseDriverFirebird : public ibDatabaseDriver {
public:
	virtual ibString GetName() const override { return ibT("Firebird"); }
	virtual bool IsFile() const override { return true; }

	virtual std::shared_ptr<ibDatabaseLayer> Open(const ibInstanceStorage& storage, bool create) const override
	{
		// ⭐ NO FILE, NO BASE — asked before the layer is. Given a path with nothing at it the layer CREATES the database
		// there (that is how a base is made), so an opening that makes nothing — a server, which only opens what its settings
		// name — left an empty sys.fdb behind and refused it without a word, at every start (2026-10-06).
		const ibChar* const file = ibT("sys.fdb");
		const ibString database = storage.m_directory + ibFILE_SEP_PATH + file;
		if (!create && !ibFileExists(database))
			ibBackendException::Error(_("There is no base in %s (no %s), and this opening does not create one."),
				storage.m_directory, file);
		const std::shared_ptr<ibDatabaseLayerFirebird> db = std::make_shared<ibDatabaseLayerFirebird>();
		if (!db->Open(database))
			ibBackendException::Error(_("The database %s did not open."), database);
		return db;
	}
};

} // namespace

DATABASE_DRIVER_REGISTER(ibDatabaseDriverFirebird, "firebird");







