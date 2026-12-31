#include "databaseQueryBuilder.h"

#include "backend/query/queryException.h"
#include "backend/session/sessionException.h"   // NoConnection is the SESSION refusing, not the query tier   // ibBackendQueryException — L3-L5 varieties (not the DB tier)

#include "backend/databaseLayer/databaseLayerException.h"   // the driver's own refusal — re-raised carrying the statement
#include "backend/databaseLayer/databaseProfiler.h"         // a statement run here is told to a database measurement
#include "backend/databaseLayer/preparedStatement.h"
#include "backend/databaseLayer/databaseResultSet.h"
#include "backend/databaseLayer/resultSetMetaData.h"
#include "backend/databaseLayer/databaseMemoryBase.h"   // the base in memory, the IR's second executor and the rows it gives
#include "backend/session/session.h"   // ibQueryResult hears its reader's cancel (ibSession::RunState)
#include "core/diagnostics/debugTrace.h"  // ibDebugTraceEnabled — the parameters' values, only when asked for

#include <set>   // ibNamedColumns

// ⭐ THE BASE IN MEMORY'S EXECUTOR — where the dialect says the base computes in memory (ibSqlFeatures::m_inMemory), the
// base IS ibDatabaseLayerMemory, and its interpreter is handed the IR as it is; none for a base that speaks SQL.
static ibQueryInterpreter* ibInterpreterOf(const std::shared_ptr<ibDatabaseLayer>& conn)
{
	return conn->GetDialect().m_features.m_inMemory ? static_cast<ibDatabaseLayerMemory&>(*conn).GetQueryInterpreter() : nullptr;
}

// --------------------------------------------------------------------------
// Parameter binding: ibValue -> ibPreparedStatement::SetParam* by type.
// Values travel through bind calls, never through the SQL text — so injection
// is impossible regardless of the value's content.
// --------------------------------------------------------------------------
void ibBindParam(ibPreparedStatement* stmt, int pos, const ibValue& v)
{
	switch (v.GetType()) {
	case TYPE_BOOLEAN: stmt->SetParamBool(pos, v.GetBoolean());   break;
	case TYPE_NUMBER:  stmt->SetParamNumber(pos, v.GetNumber());  break;
	case TYPE_DATE:    stmt->SetParamDate(pos, v.GetDate());      break;
	case TYPE_STRING:  stmt->SetParamString(pos, v.GetString());  break;
	case TYPE_NULL:
	case TYPE_EMPTY:
	default:           stmt->SetParamNull(pos);                   break;
	}
}

// What a constant in the IR becomes in a bind plan — its value, or its bytes when it carries a blob. The
// renderer spells every constant this way (RenderExpr), and a batch executed per row builds its later
// rows' plans with it rather than rendering each row again (ibRunInsertPerRow): one rule, two callers.
static ibQueryParam ibParamOfConst(const ibQueryExpr& expr)
{
	ibQueryParam p;
	p.m_external = false;
	if (expr.m_blob.GetDataLen() > 0) {
		p.m_isBlob = true;
		p.m_blob   = expr.m_blob;
	} else {
		p.m_value = expr.m_const;
	}
	return p;
}

// ⭐ A STRING COMPARED IS A STRING OF ITS OWN LENGTH, not of the column's. Firebird types a bare `?` by the column it
// faces, so a text longer than the column was refused before any row was compared — "string right truncation", SQL
// -303: `%` + text + `%` in a LIKE against a code of 8 (typing a name into an account field, 2026-09-16), a name looked
// for whole against the same code (a table's search, Exact match, 2026-11-15). Clamped to the column instead, its first
// characters would be compared and a row found that is not it. Every comparison is rendered by RenderExpr — the
// provider's conditions, a keyset's, the prefix search that builds its IR by hand — so it is pinned there, once; any
// other operand is handed back as it is.
//
// ⭐ …AND A FRACTION COMPARED IS A NUMBER OF ITS OWN SCALE, for the same reason: bound by the column, 40.014 was 40
// against a line number and 40.01 against a sum of two places, and a search typed into a list found rows that are not it
// (2026-11-15). Its scale is read off its text, the zeros it ends with dropped (40.000 is 40), its precision the widest
// the engine declares (m_maxNumberPrecision): Firebird compares two exact numbers at the finer scale, and in 64 bits a sum
// of 24000.00 brought to 15 places overflowed — past 18 digits it is a 128-bit number, and so is the comparison; an
// engine that names no widest takes the number's own digits. A whole number is exact against any column of numbers and is
// handed back bare — an integer key keeps its index; so is one of more digits than the engine declares.
static ibQueryExprPtr ibPinnedConst(const ibQueryExprPtr& operand, const ibDialectDictionary& dialect)
{
	if (!operand || operand->m_kind != ibQueryExprKind::Const)
		return operand;
	if (operand->m_const.GetType() == TYPE_STRING) {
		const int length = static_cast<int>(operand->m_const.GetString().length());
		return ibCast(operand, ibTypeString(length > 0 ? length : 1));
	}
	if (operand->m_const.GetType() != TYPE_NUMBER)
		return operand;
	const ibString text = operand->m_const.GetNumber().ToString();
	const size_t point = text.find(ibT('.'));
	if (point == ibString::npos)
		return operand;
	size_t end = text.length();
	while (end > point + 1 && text[end - 1] == ibT('0'))
		--end;
	int digits = 0;
	for (size_t at = 0; at < end; ++at)
		digits += text[at] >= ibT('0') && text[at] <= ibT('9');
	const int scale = static_cast<int>(end - point - 1);
	const int widest = static_cast<int>(dialect.m_maxNumberPrecision);
	if (scale == 0 || (widest > 0 && digits > widest))
		return operand;
	return ibCast(operand, ibTypeNumber(widest > 0 ? widest : digits, scale));
}

// What the journal says about a statement's parameters: their COUNT — a bind list is data (a password, a
// person's name), and a journal a developer mails back must not carry it.
//
// ⭐ …UNLESS THE PROCESS WAS STARTED ASKING FOR THEM (OES_TRACE_SQL_PARAMS, utils/debugTrace.h). A statement
// whose answer is wrong is often wrong in a CONSTANT the engine wrote into it, not in its text: a ledger
// balance split one item into two rows because the key's normalising CASE bound an untyped empty where the
// column's typed one belonged, and the journal showed the CASE with `?` in every place that mattered
// (2026-09-26). Each value as it would bind: a blob in hex, an empty as NULL, a caller's value by index.
// (maybe_unused: a Release build compiles the journal out, and this with it.)
[[maybe_unused]] static ibString ibJournalOfParams(const std::vector<ibQueryParam>& params)
{
	static const bool s_traceValues = ibDebugTraceEnabled("OES_TRACE_SQL_PARAMS");
	ibString text = ibString::Format(ibT("[%u params"), static_cast<unsigned>(params.size()));
	if (s_traceValues) {
		for (size_t i = 0; i < params.size(); ++i) {
			const ibQueryParam& p = params[i];
			text << (i == 0 ? ibT(": ") : ibT("; ")) << (i + 1) << ibT("=");
			if (p.m_external)
				text << ibT("&") << p.m_externalIndex;
			else if (p.m_isBlob) {
				text << ibT("0x");
				const unsigned char* bytes = static_cast<const unsigned char*>(p.m_blob.GetData());
				for (size_t b = 0; b < p.m_blob.GetDataLen(); ++b)
					text << ibString::Format(ibT("%02x"), bytes[b]);
			}
			else if (p.m_value.GetType() == TYPE_EMPTY || p.m_value.GetType() == TYPE_NULL)
				text << ibT("NULL");
			else
				text << p.m_value.GetString().Left(64);
		}
	}
	return text + ibT("]");
}

// A value as SQL writes it, the way ibBindParam binds it — a date to the second, a text quoted, an empty as NULL.
static ibString ibSqlOfValue(const ibValue& v)
{
	switch (v.GetType()) {
	case TYPE_BOOLEAN: return v.GetBoolean() ? ibT("TRUE") : ibT("FALSE");
	case TYPE_NUMBER:  return v.GetNumber().ToString();
	case TYPE_DATE:    return ibT("'") + v.GetDate().Format(ibT("%Y-%m-%d %H:%M:%S")) + ibT("'");
	case TYPE_STRING: {
		ibString text = v.GetString();
		text.Replace(ibT("'"), ibT("''"));
		return ibT("'") + text + ibT("'");
	}
	default:           return ibT("NULL");
	}
}

// Bytes as hex digits, two a byte from a table, as ibValueBinaryData::HexString writes them: a format a byte was most of
// the values of a copy into a base in memory, a reference's 16 bytes a field (MEASURED 2026-11-18).
static ibString ibHexOf(const ibMemoryBuffer& blob)
{
	static const ibChar s_digits[] = ibT("0123456789ABCDEF");
	const unsigned char* bytes = static_cast<const unsigned char*>(blob.GetData());
	ibString text;
	text.reserve(blob.GetDataLen() * 2);
	for (size_t b = 0; b < blob.GetDataLen(); ++b) {
		text += s_digits[bytes[b] >> 4];
		text += s_digits[bytes[b] & 0x0F];
	}
	return text;
}

// …and a constant of the IR as the DIALECT spells it where nothing is bound — a column's DEFAULT (RenderColumn): a
// boolean in its form, bytes through its binary template, a date as the field keeps one — at the field's own precision,
// or, where the dialect keeps a date in its text type, as the text a bind writes there (SQLite's SetParamDate).
static ibString ibSqlOfValue(const ibQueryExpr& value, const ibColumnType& type, const ibDialectDictionary& dialect)
{
	if (value.m_blob.GetDataLen() > 0) {
		ibString text = dialect.m_binaryLiteralTemplate;
		text.Replace(ibT("{hex}"), ibHexOf(value.m_blob));
		return text;
	}
	const ibValue& v = value.m_const;
	switch (v.GetType()) {
	case TYPE_BOOLEAN:
		if (dialect.m_boolForm == ibBoolForm::TrueFalse)
			return v.GetBoolean() ? ibT("TRUE") : ibT("FALSE");
		return v.GetBoolean() ? ibT("1") : ibT("0");
	case TYPE_DATE: {
		ibDateTimeParts p;
		v.GetDate().ToParts(p);
		const ibString date = ibString::Format(ibT("%04d-%02u-%02u"), p.m_year, p.m_month, p.m_day);
		const ibString time = ibString::Format(ibT("%02u:%02u:%02u"), p.m_hour, p.m_minute, p.m_second);
		const bool asText = ibMapColumnType(dialect, type) == dialect.m_typeText;
		return ibT("'") + (asText || type.m_datePrec == ibDatePrec::DateTime ? date + ibT(" ") + time
			: type.m_datePrec == ibDatePrec::Date ? date : time) + ibT("'");
	}
	default:
		return ibSqlOfValue(v);
	}
}

// What a plan binds, in placeholder order, each as SQL writes it (a blob as x'…') — asked by a database measurement of
// a run slower than every one before it (ibDatabaseProfiler::ibValues), while the run is still in hand: the plan and the
// caller's values are read where they lie.
static ibDatabaseProfiler::ibValues ibValuesOfPlan(const std::vector<ibQueryParam>& plan,
                                                   const std::vector<ibValue>& external)
{
	return [&plan, &external]() {
		std::vector<ibString> values;
		values.reserve(plan.size());
		for (const ibQueryParam& p : plan) {
			if (p.m_external) {
				const bool inRange = p.m_externalIndex >= 0 && p.m_externalIndex < static_cast<int>(external.size());
				values.push_back(inRange ? ibSqlOfValue(external[p.m_externalIndex]) : ibString(ibT("NULL")));
			}
			else if (p.m_isBlob)
				values.push_back(ibT("x'") + ibHexOf(p.m_blob) + ibT("'"));
			else
				values.push_back(ibSqlOfValue(p.m_value));
		}
		return values;
	};
}

// Bind a whole render plan in placeholder order (1-based). Inline Const values
// bind directly; Param entries pull from the caller-supplied vector.
static void ibBindPlan(ibPreparedStatement* stmt,
                       const std::vector<ibQueryParam>& plan,
                       const std::vector<ibValue>& external)
{
	int pos = 1;
	for (const ibQueryParam& p : plan) {
		if (p.m_external) {
			const bool inRange = p.m_externalIndex >= 0
			                  && p.m_externalIndex < static_cast<int>(external.size());
			ibBindParam(stmt, pos, inRange ? external[p.m_externalIndex] : ibEmptyValue);
		} else if (p.m_isBlob) {
			// Opaque bytes (a reference / binary key encoded by the metadata
			// layer). L2-1 binds them without interpreting — stays metadata-blind.
			stmt->SetParamBlob(pos, p.m_blob.GetData(), static_cast<long>(p.m_blob.GetDataLen()));
		} else {
			ibBindParam(stmt, pos, p.m_value);
		}
		++pos;
	}
}

// THE RUNS OF ONE STATEMENT STILL TO COME (ExecuteIR over several) — one cursor that, at the end of a run's
// rows, binds the next run's values and runs the same statement again (ibQueryResult::Next).
struct ibQueryRuns {
	std::vector<ibRenderedQuery> m_rendered;         // every run, in order; the first is running
	size_t                       m_next = 1;
	std::vector<ibValue>         m_external;
	ibString                     m_prepared;         // the text the statement in hand was prepared from
	bool                         m_again = false;    // the driver runs a prepared statement again (m_batchByReexecution)
};

// WHOSE CANCEL A READ HEARS (ibQueryResult::m_cancel) — the session's whose holder its connection was taken
// for: the road the cancel itself takes to the database (ibSession::Cancel -> Holder()->Cancel()). A service
// thread reads on a holder of its own and falls back to somebody else's session, whose cancel is not its.
static const std::atomic<ibRunState>* ibCancelOfReader(const ibConnectionScope& scope)
{
	ibSession* const session = ibSession::Current();
	return session != nullptr && scope.Holder() != nullptr && scope.Holder() == session->Holder()
		? session->RunState() : nullptr;
}

// A STATEMENT PREPARED AND RUN HERE IS TOLD TO A DATABASE MEASUREMENT (databaseProfiler.h) while one runs, timed from its
// preparing: preparing is the database's work as much as the run.
namespace {
struct ibStatementClock {
	const bool                                    m_measured = ibDatabaseProfiler::IsRunning();
	const ibDatabaseProfiler::ibClock::time_point m_begun =
		m_measured ? ibDatabaseProfiler::ibClock::now() : ibDatabaseProfiler::ibClock::time_point();

	ibDatabaseProfiler::ibClock::duration Spent() const { return ibDatabaseProfiler::ibClock::now() - m_begun; }
};
} // namespace

// …a read: answered with the number its rows are told by — none while nothing measures, or when no rows came back.
static std::uint64_t ibMeasuredRead(const ibStatementClock& clock, const std::shared_ptr<ibDatabaseLayer>& conn,
                                    const ibString& sql, ibPreparedStatement* stmt, const ibDatabaseResultSet* rs,
                                    const ibDatabaseProfiler::ibValues& values)
{
	if (!clock.m_measured)
		return 0;
	const ibDatabaseProfiler::ibPlan plan = [stmt] { return stmt->GetPlan(); };
	if (rs == nullptr) {
		ibDatabaseProfiler::Sql(conn.get(), sql, clock.Spent(), 0, plan, values);
		return 0;
	}
	return ibDatabaseProfiler::SqlWithResults(conn.get(), sql, clock.Spent(), plan, values);
}

// …a write: the rows it changed.
static void ibMeasuredWrite(const ibStatementClock& clock, const std::shared_ptr<ibDatabaseLayer>& conn,
                            const ibString& sql, ibPreparedStatement* stmt, int changed,
                            const ibDatabaseProfiler::ibValues& values)
{
	if (clock.m_measured)
		ibDatabaseProfiler::Sql(conn.get(), sql, clock.Spent(), changed > 0 ? static_cast<std::uint64_t>(changed) : 0,
			[stmt] { return stmt->GetPlan(); }, values);
}

// …and both for a run the base in memory executes itself (ibInterpreterOf), which no statement carries: told
// by the text `render` writes for it in the driver's dialect, called only while a measurement runs. The text names the
// run as a prepared statement's names it; nothing is prepared from it, and there is no plan to ask.
template <typename Render>
static std::uint64_t ibMeasuredRead(const ibStatementClock& clock, const std::shared_ptr<ibDatabaseLayer>& conn,
                                    Render render, const std::vector<ibValue>& external)
{
	if (!clock.m_measured)
		return 0;
	const ibDatabaseProfiler::ibClock::duration spent = clock.Spent();
	const ibRenderedQuery rendered = render();
	return ibDatabaseProfiler::SqlWithResults(conn.get(), rendered.m_sql, spent, {}, ibValuesOfPlan(rendered.m_params, external));
}

template <typename Render>
static void ibMeasuredWrite(const ibStatementClock& clock, const std::shared_ptr<ibDatabaseLayer>& conn, Render render,
                            int changed, const std::vector<ibValue>& external)
{
	if (!clock.m_measured)
		return;
	const ibDatabaseProfiler::ibClock::duration spent = clock.Spent();
	const ibRenderedQuery rendered = render();
	if (rendered.m_sql.IsEmpty())
		return;   // a statement the dialect has no text for (ANALYZE) runs as nothing, as on a driver that reads text
	ibDatabaseProfiler::Sql(conn.get(), rendered.m_sql, spent, changed > 0 ? static_cast<std::uint64_t>(changed) : 0, {},
		ibValuesOfPlan(rendered.m_params, external));
}

// Run a rendered SELECT and wrap the cursor. Shared by Execute() and ExecuteIR() — and by the runs of one
// statement, which ride along in `runs`.
static ibQueryResult ibRunRendered(const std::shared_ptr<ibDatabaseLayer>& conn,
                                   const std::atomic<ibRunState>* cancel,
                                   const ibRenderedQuery& rendered,
                                   const std::vector<ibValue>& externalParams,
                                   std::unique_ptr<ibQueryRuns> runs = nullptr)
{
	try {
		// 🛑 A RENDERED STATEMENT IS DATA, NOT A FORMAT. PrepareStatement is printf-shaped, and SQLite's period
		// truncation is `strftime('%Y-%m-%d …')`: handed over as the format, the `%` were eaten before the engine
		// saw them — dates compared as garbage on one platform, a `%s` read a pointer that was never passed on
		// another (2026-09-15, the calculation register's tests: marks on every month, a segfault in the fact).
		// Every statement this file prepares goes as the one argument of "%s".
		const ibStatementClock clock;
		ibPreparedStatement* stmt = conn->PrepareStatement(ibT("%s"), rendered.m_sql);
		if (stmt == nullptr)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
				ibString::Format(_("Query layer failed to prepare statement: %s"), rendered.m_sql));

		ibBindPlan(stmt, rendered.m_params, externalParams);

		ibDatabaseResultSet* rs = stmt->RunQueryWithResults();
		return ibQueryResult(conn, stmt, rs, std::move(runs), cancel,
			ibMeasuredRead(clock, conn, rendered.m_sql, stmt, rs, ibValuesOfPlan(rendered.m_params, externalParams)));
	}
	// ⭐⭐ THE STATEMENT RIDES WITH THE REFUSAL. A database's complaint is about a text the engine
	// wrote and the caller has never seen: "Column unknown FLD1043_D. At line 1, column 57" — a
	// position inside a statement nothing hands over, naming a column nobody typed. It IS journalled
	// (query.sql, three lines up), but the technology journal is a file beside the binary and it is
	// 87% session heartbeat: right for whoever builds the platform, useless to whoever is writing a
	// application and has just been told their query failed (measured 2026-09-02).
	//
	// So it goes where the failure goes. The KIND, the native code and the SQLSTATE travel unchanged —
	// retry semantics belong to the driver's classification and must not be lost by re-raising.
	//
	// ⚠ THE TEXT ONLY, NEVER THE BINDINGS. Parameters are `?` here and their values stay in the bind
	// plan: a statement is structure, a value may be somebody's name or password, and this message
	// ends up in logs and in bug reports.
	//
	// ⭐ WHOLE WHILE IT CAN BE READ. A report's is tens of thousands of characters, and the one line a person needs stood
	// before them all; a long one goes to the journal, and the driver quotes the place it complains of (2026-12-30).
	catch (const ibDatabaseLayerException& err) {
		constexpr size_t readable = 2000;
		if (rendered.m_sql.length() > readable)
			ibJournalError(ibT("query.sql"), ibT("%s   %s"), err.GetErrorDescription(), rendered.m_sql);
		ibDatabaseLayerException::Throw(err.GetKind(), err.GetDriverErrorCode(), err.GetSqlState(),
			rendered.m_sql.length() > readable
				? ibString::Format(_("%s\nThe statement, %u characters long, is in the journal (query.sql)."), err.GetErrorDescription(), static_cast<unsigned int>(rendered.m_sql.length()))
				: ibString::Format(_("%s\nThe statement was: %s"), err.GetErrorDescription(), rendered.m_sql));
	}
}

// ==========================================================================
// ibDatabaseQueryBuilder — construction
// ==========================================================================

ibDatabaseQueryBuilder::ibDatabaseQueryBuilder() = default;

ibDatabaseQueryBuilder::ibDatabaseQueryBuilder(ibDatabaseConnectionHolder* holder) : m_holder(holder) {}

ibConnectionScope& ibDatabaseQueryBuilder::Scope()
{
	if (!m_scope)
		m_scope.emplace(m_holder);
	return *m_scope;
}

// ==========================================================================
// Fluent DQL construction
// ==========================================================================

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::From(const ibString& table)
{
	m_table = table;
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::From(ibQueryRelPtr source)
{
	m_source = std::move(source);
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Join(const ibString& table,
	ibQueryExprPtr on, ibQueryJoinType type)
{
	return Join(ibScan(table), std::move(on), type);
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Join(ibQueryRelPtr right,
	ibQueryExprPtr on, ibQueryJoinType type)
{
	ibQueryRelPtr left = m_source ? m_source : ibScan(m_table);
	m_source = ibJoin(std::move(left), std::move(right), std::move(on), type);
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Select(std::vector<ibString> columns)
{
	m_select = std::move(columns);
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Where(ibQueryExprPtr predicate)
{
	if (predicate) m_predicates.push_back(std::move(predicate));
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::OrderBy(const ibString& column, ibQuerySortDir dir)
{
	ibQuerySortKey key;
	key.m_expr = ibCol(column);
	key.m_dir  = dir;
	m_sortKeys.push_back(std::move(key));
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::AddSortKey(ibQuerySortKey key)
{
	m_sortKeys.push_back(std::move(key));
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Limit(long count, long offset)
{
	m_hasLimit    = true;
	m_limitCount  = count;
	m_limitOffset = offset;
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Project(std::vector<ibQueryProjItem> items)
{
	m_projection = std::move(items);
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::GroupBy(ibQueryExprPtr key)
{
	if (key) m_groupKeys.push_back(std::move(key));
	return *this;
}

ibDatabaseQueryBuilder& ibDatabaseQueryBuilder::Having(ibQueryExprPtr predicate)
{
	m_having = std::move(predicate);
	return *this;
}

// ==========================================================================
// ⭐ A WINDOW INSIDE A FOLD IS RANKED A LEVEL DOWN — `MIN(CASE WHEN ROW_NUMBER() OVER (ORDER BY …) = 1 THEN r END)`,
// the least of a reference by its order (BuildAggregateQuery, #868). SQL computes a window after the groups, so no
// statement may put one inside a fold's argument: the fold level reads a derived table instead (`q_fold`) — each column
// it reads and each such window, over the rows the WHERE leaves, the window ranked within the fold's group (the group's
// keys put first in its partition). The groups, the HAVING, the sort and the names put out stay what they were.
// ==========================================================================
namespace {

const ibChar* const kFoldInput = ibT("q_fold");

// What the fold level reads of `q_fold`, gathered as its expressions are rewritten.
struct ibFoldInput {
	const std::vector<ibQueryExprPtr>& m_groupKeys;   // the partition a window ranked there is put within
	std::vector<ibString> m_outputs;                  // the fold level's own names: a HAVING or a sort may read one
	std::vector<ibQueryProjItem> m_items;             // what q_fold projects, in the order met
	std::vector<std::pair<const ibQueryExpr*, ibString>> m_windows;   // a window ranked there, and its name
};

// Does it hold a window inside a fold's argument — below SUM / MIN / … and no window between?
bool HoldsWindowInFold(const ibQueryExprPtr& e, bool inFold)
{
	if (!e)
		return false;
	if (inFold && e->m_kind == ibQueryExprKind::Func && e->m_over)
		return true;
	const bool below = inFold || ibIsAggregate(*e);
	if (HoldsWindowInFold(e->m_lhs, below) || HoldsWindowInFold(e->m_rhs, below) || HoldsWindowInFold(e->m_else, below))
		return true;
	for (const ibQueryExprPtr& arg : e->m_args)
		if (HoldsWindowInFold(arg, below))
			return true;
	for (const auto& branch : e->m_cases)
		if (HoldsWindowInFold(branch.first, below) || HoldsWindowInFold(branch.second, below))
			return true;
	return false;
}

// The expression as the fold level reads it over `q_fold`: a qualified column by the name q_fold gives it, an
// unqualified one by its own (q_fold puts it out under it), a window inside a fold by the name of its ranking there.
// `named` — a HAVING or a sort, where a bare name outside a fold may be one the fold level puts out, and is left to it.
ibQueryExprPtr FoldLevelExpr(const ibQueryExprPtr& e, ibFoldInput& in, bool inFold, bool named)
{
	if (!e)
		return e;
	// A nested query's columns are its own sources' or the outer row's, and nothing here tells which.
	if (e->m_subquery || e->m_with)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("a window inside a fold is ranked a level down, and a nested query cannot stand beside it"));
	if (e->m_kind == ibQueryExprKind::Column) {
		if (e->m_name.IsSameAs(ibT("*")))
			return e;
		if (e->m_qualifier.IsEmpty()) {
			if (named && !inFold && std::any_of(in.m_outputs.begin(), in.m_outputs.end(),
					[&](const ibString& name) { return name.IsSameAs(e->m_name, false); }))
				return e;
			if (std::none_of(in.m_items.begin(), in.m_items.end(),
					[&](const ibQueryProjItem& item) { return item.m_alias.IsSameAs(e->m_name, false); }))
				in.m_items.push_back(ibQueryProjItem{ ibCol(e->m_name), e->m_name });
			return e;
		}
		for (const ibQueryProjItem& item : in.m_items)
			if (item.m_expr->m_kind == ibQueryExprKind::Column && item.m_expr->m_qualifier.IsSameAs(e->m_qualifier, false)
			    && item.m_expr->m_name.IsSameAs(e->m_name, false))
				return ibCol(kFoldInput, item.m_alias);
		const ibString name = ibString::Format(ibT("q_c%d"), static_cast<int>(in.m_items.size()));
		in.m_items.push_back(ibQueryProjItem{ ibCol(e->m_qualifier, e->m_name), name });
		return ibCol(kFoldInput, name);
	}
	if (inFold && e->m_kind == ibQueryExprKind::Func && e->m_over) {
		for (const auto& [window, name] : in.m_windows)
			if (window == e.get())
				return ibCol(kFoldInput, name);
		const ibString name = ibString::Format(ibT("q_w%d"), static_cast<int>(in.m_windows.size()));
		auto ranked = std::make_shared<ibQueryExpr>(*e);
		ranked->m_over = std::make_shared<ibQueryWindow>(*e->m_over);
		ranked->m_over->m_partitionBy.insert(ranked->m_over->m_partitionBy.begin(), in.m_groupKeys.begin(), in.m_groupKeys.end());
		in.m_windows.push_back({ e.get(), name });
		in.m_items.push_back(ibQueryProjItem{ ranked, name });
		return ibCol(kFoldInput, name);
	}
	const bool below = inFold || ibIsAggregate(*e);
	auto read = std::make_shared<ibQueryExpr>(*e);
	read->m_lhs  = FoldLevelExpr(e->m_lhs, in, below, named);
	read->m_rhs  = FoldLevelExpr(e->m_rhs, in, below, named);
	read->m_else = FoldLevelExpr(e->m_else, in, below, named);
	for (ibQueryExprPtr& arg : read->m_args)
		arg = FoldLevelExpr(arg, in, below, named);
	for (auto& branch : read->m_cases) {
		branch.first  = FoldLevelExpr(branch.first, in, below, named);
		branch.second = FoldLevelExpr(branch.second, in, below, named);
	}
	if (e->m_over) {   // a window over the groups — `SUM(SUM(x)) OVER ()` — reads them as the fold level does
		read->m_over = std::make_shared<ibQueryWindow>(*e->m_over);
		for (ibQueryExprPtr& key : read->m_over->m_partitionBy)
			key = FoldLevelExpr(key, in, inFold, named);
		for (ibQuerySortKey& key : read->m_over->m_orderBy)
			key.m_expr = FoldLevelExpr(key.m_expr, in, inFold, named);
	}
	return read;
}

} // namespace

// The fold level over `q_fold`, when a window stands inside one of its folds (above); the input as it was otherwise.
static ibQueryRelPtr ibLiftWindowsOutOfFolds(ibQueryRelPtr input, std::vector<ibQueryProjItem>& projection,
	std::vector<ibQueryExprPtr>& groupKeys, ibQueryExprPtr& having, std::vector<ibQuerySortKey>& sortKeys)
{
	if (std::none_of(projection.begin(), projection.end(), [](const ibQueryProjItem& item) { return HoldsWindowInFold(item.m_expr, false); })
	    && !HoldsWindowInFold(having, false))
		return input;
	const std::vector<ibQueryExprPtr> keys = groupKeys;   // as the input reads them: a window's partition
	ibFoldInput in{ keys, {}, {}, {} };
	for (const ibQueryProjItem& item : projection)
		if (!item.m_alias.IsEmpty())
			in.m_outputs.push_back(item.m_alias);
	for (ibQueryExprPtr& key : groupKeys)
		key = FoldLevelExpr(key, in, false, false);
	for (ibQueryProjItem& item : projection) {
		// …and a column put out under no name keeps the one it was read by, not the one q_fold gives it.
		if (item.m_alias.IsEmpty() && item.m_expr && item.m_expr->m_kind == ibQueryExprKind::Column)
			item.m_alias = item.m_expr->m_name;
		item.m_expr = FoldLevelExpr(item.m_expr, in, false, false);
	}
	having = FoldLevelExpr(having, in, false, true);
	for (ibQuerySortKey& key : sortKeys)
		key.m_expr = FoldLevelExpr(key.m_expr, in, false, true);
	return ibSubquery(ibProject(std::move(input), std::move(in.m_items)), kFoldInput);
}

// ==========================================================================
// Build() — fluent state -> ibQueryIR. Pure; no connection, no dialect.
// Wrap order Scan -> Filter -> Project -> Sort -> Limit; the renderer flattens
// the linear chain, so the predicates fold to a single AND-chain WHERE.
// ==========================================================================

ibQueryIR ibDatabaseQueryBuilder::Build() const
{
	ibQueryRelPtr rel = m_source ? m_source : ibScan(m_table);

	if (!m_predicates.empty()) {
		ibQueryExprPtr pred = m_predicates.front();
		for (size_t i = 1; i < m_predicates.size(); ++i)
			pred = ibBinOp(ibQueryBinOp::And, pred, m_predicates[i]);
		rel = ibFilter(rel, pred);
	}

	// A window inside a fold is ranked a level down: the fold level then reads q_fold (ibLiftWindowsOutOfFolds).
	std::vector<ibQueryProjItem> projection = m_projection;
	std::vector<ibQueryExprPtr> groupKeys = m_groupKeys;
	ibQueryExprPtr having = m_having;
	std::vector<ibQuerySortKey> sortKeys = m_sortKeys;
	rel = ibLiftWindowsOutOfFolds(std::move(rel), projection, groupKeys, having, sortKeys);

	// GROUP BY -> Aggregate (explicit projection is the SELECT list); else an explicit
	// Project() projection (dot-walk: main.* + aliased leaf columns); else a plain
	// column projection from Select(columns).
	// …and a HAVING folds with no GROUP BY, the whole input one group (as the interpreter reads it, and every engine). Built
	// as a projection, the statement lost its HAVING and gave the one row whatever its condition said (#873).
	if (!groupKeys.empty() || having) {
		rel = ibAggregate(rel, projection, groupKeys, having);
	}
	else if (!projection.empty()) {
		rel = ibProject(rel, projection);
	}
	else if (!m_select.empty()) {
		std::vector<ibQueryProjItem> columns;
		columns.reserve(m_select.size());
		for (const ibString& col : m_select)
			columns.push_back(ibQueryProjItem{ ibCol(col), ibString() });
		rel = ibProject(rel, std::move(columns));
	}

	if (!sortKeys.empty())
		rel = ibSort(rel, std::move(sortKeys));

	if (m_hasLimit)
		rel = ibLimit(rel, m_limitCount, m_limitOffset);

	return ibQueryIR(rel);
}

// ==========================================================================
// Terminals + direct paths
// ==========================================================================

ibQueryResult ibDatabaseQueryBuilder::Execute(const std::vector<ibValue>& externalParams)
{
	return ExecuteIR(Build(), externalParams);
}

ibQueryResult ibDatabaseQueryBuilder::ExecuteIR(const ibQueryIR& ir, const std::vector<ibValue>& externalParams)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	// ⭐ A BASE THAT EXECUTES THE IR ITSELF IS HANDED IT — no text is written for it (databaseQueryInterpreter.h).
	if (ibQueryInterpreter* interpreter = ibInterpreterOf(conn)) {
		const ibStatementClock clock;
		ibMemoryTable rows = interpreter->Execute(ir, externalParams);
		const std::uint64_t statement = ibMeasuredRead(clock, conn,
			[&] { return ibQueryRenderer(conn->GetDialect()).Render(ir); }, externalParams);
		return ibQueryResult(conn, std::move(rows), ibCancelOfReader(Scope()), statement);
	}

	const ibDialectDictionary& dialect = conn->GetDialect();

	ibQueryRenderer renderer(dialect);
	const ibRenderedQuery rendered = renderer.Render(ir);

	// The generated SQL contains only "?"/"$n" placeholders + identifiers +
	// keywords — no user data, no '%'. Safe through the vararg PrepareStatement.
	return ibRunRendered(conn, ibCancelOfReader(Scope()), rendered, externalParams);
}

// ⭐ ONE STATEMENT, RUN ONCE PER SET OF VALUES — a set of keys longer than one statement carries, cut into
// parts that render to one text (ibDbTableProvider::ExecuteRead). Prepared ONCE and the next part's values
// bound at the end of the rows before, where the driver runs a prepared statement again — the form
// ibSqlFeatures::m_batchByReexecution promises is the fast one on its engine, as the INSERT batch below
// already uses it. The eighty parts of a payroll sheet's employees were eighty statements prepared anew.
ibQueryResult ibDatabaseQueryBuilder::ExecuteIR(const std::vector<ibQueryIR>& runs, const std::vector<ibValue>& externalParams)
{
	if (runs.size() == 1)
		return ExecuteIR(runs.front(), externalParams);

	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));
	if (runs.empty())
		return ibQueryResult(conn, nullptr, nullptr);   // nothing to run: a cursor with no rows

	// …each run executed in turn and their rows read as one — every run is the same statement, so the same fields.
	if (ibQueryInterpreter* interpreter = ibInterpreterOf(conn)) {
		const ibStatementClock clock;
		ibMemoryTable all = interpreter->Execute(runs.front(), externalParams);
		std::vector<ibMemoryRow>& rows = all.m_rows.GetWriteRows();   // a table's, perhaps: a copy then
		for (size_t i = 1; i < runs.size(); ++i) {
			ibMemoryTable run = interpreter->Execute(runs[i], externalParams);
			for (ibMemoryRow& row : run.m_rows.TakeRows())
				rows.push_back(std::move(row));
		}
		const std::uint64_t statement = ibMeasuredRead(clock, conn,
			[&] { return ibQueryRenderer(conn->GetDialect()).Render(runs.front()); }, externalParams);
		return ibQueryResult(conn, std::move(all), ibCancelOfReader(Scope()), statement);
	}

	const ibDialectDictionary& dialect = conn->GetDialect();
	ibQueryRenderer renderer(dialect);
	std::unique_ptr<ibQueryRuns> all = std::make_unique<ibQueryRuns>();
	all->m_rendered.reserve(runs.size());
	for (const ibQueryIR& ir : runs)
		all->m_rendered.push_back(renderer.Render(ir));
	all->m_external = externalParams;
	all->m_again    = dialect.m_features.m_batchByReexecution;
	all->m_prepared = all->m_rendered.front().m_sql;
	const ibRenderedQuery& first = all->m_rendered.front();   // lives on in `all`, which the cursor keeps
	return ibRunRendered(conn, ibCancelOfReader(Scope()), first, externalParams, std::move(all));
}

ibRenderedQuery ibDatabaseQueryBuilder::Render(const ibQueryIR& ir)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	ibQueryRenderer renderer(conn->GetDialect());
	return renderer.Render(ir);
}

ibQueryResult ibDatabaseQueryBuilder::ExecuteRendered(const ibRenderedQuery& rendered,
                                                      const std::vector<ibValue>& externalParams)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	return ibRunRendered(conn, ibCancelOfReader(Scope()), rendered, externalParams);
}

bool ibDatabaseQueryBuilder::TableExists(const ibString& table)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	return conn ? conn->TableExists(table) : false;
}

std::vector<ibString> ibDatabaseQueryBuilder::GetColumns(const ibString& table)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	return conn ? conn->GetColumns(table) : std::vector<ibString>();
}

bool ibDatabaseQueryBuilder::IsOpen()
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	return conn ? conn->IsOpen() : false;
}

bool ibDatabaseQueryBuilder::IsActiveTransaction()
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	return conn ? conn->IsActiveTransaction() : false;
}

int ibDatabaseQueryBuilder::Execute(const ibDdlStatement& ddl)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	if (ibQueryInterpreter* interpreter = ibInterpreterOf(conn)) {
		const ibStatementClock clock;
		const int changed = interpreter->Execute(ddl);
		ibMeasuredWrite(clock, conn, [&] {
			ibRenderedQuery rendered;
			rendered.m_sql = ibQueryRenderer(conn->GetDialect()).RenderDDL(ddl);
			return rendered;
		}, changed, {});
		return changed;
	}

	const ibDialectDictionary& dialect = conn->GetDialect();

	ibQueryRenderer renderer(dialect);
	const ibString sql = renderer.RenderDDL(ddl);

	// An empty render = the dialect has no statement for this DDL (e.g. ANALYZE on a driver
	// without one) — a no-op, not an empty query to run.
	if (sql.IsEmpty())
		return 0;

	// DDL text is generated by us, but it is not free of '%': a SQLite view or trigger truncates a period with
	// strftime('%Y-…'). So it is the argument of the vararg RunQuery, never its format (ibRunRendered).
	return conn->RunQuery(ibT("%s"), sql);
}

// ⭐⭐ A BATCH OF ROWS AS ONE ONE-ROW INSERT, PREPARED ONCE — the form ibSqlFeatures::m_batchByReexecution
// promises is the fast one on its engine (the measurement is on the flag).
//
// The statement is prepared again only when a row would render to a DIFFERENT text — which the rows of one
// batch do not do (same table, same columns in the same order: that is what m_extraRows means), but a guard
// that trusted it would bind one row's values into another's placeholders the day some row did. A row whose
// every value is a constant, after a first row that was the same, renders to the first row's text by
// construction — one placeholder per constant — so its plan is built straight from its values and the
// text is not made again (and not journalled again: one statement, one line). The caller said "these
// rows"; which statement carries them stays L2's business, as it already was for the UNION ALL spelling.
static bool ibConstPlanOf(const std::vector<ibQueryExprPtr>& values, std::vector<ibQueryParam>& plan)
{
	plan.clear();
	for (const ibQueryExprPtr& value : values) {
		if (!value || value->m_kind != ibQueryExprKind::Const)
			return false;
		plan.push_back(ibParamOfConst(*value));
	}
	return true;
}

static int ibRunInsertPerRow(const std::shared_ptr<ibDatabaseLayer>& conn, const ibDialectDictionary& dialect,
                             const ibDmlStatement& dml, const std::vector<ibValue>& externalParams)
{
	ibDmlStatement one = dml;   // everything the statement says, but one row at a time
	one.m_extraRows.clear();

	std::vector<ibQueryExprPtr> firstValues;
	for (const ibDmlAssign& assign : one.m_assignments)
		firstValues.push_back(assign.m_value);
	std::vector<ibQueryParam> plan;
	const bool firstIsConst = ibConstPlanOf(firstValues, plan);

	ibStatementGuard guard(conn, nullptr);
	ibString prepared;     // the text the statement in `guard` was prepared from
	ibString constShape;   // the text every all-constant row renders to — the first row's, when it was one
	int total = 0;
	for (size_t row = 0; row <= dml.m_extraRows.size(); ++row) {
		const std::vector<ibQueryExprPtr>* values = row > 0 ? &dml.m_extraRows[row - 1] : nullptr;
		const ibStatementClock clock;
		const bool asPrepared = values != nullptr && !constShape.IsEmpty() && prepared == constShape
			&& values->size() == firstValues.size() && ibConstPlanOf(*values, plan);
		if (!asPrepared) {
			if (values != nullptr)
				for (size_t i = 0; i < one.m_assignments.size() && i < values->size(); ++i)
					one.m_assignments[i].m_value = (*values)[i];
			ibQueryRenderer renderer(dialect);
			const ibRenderedQuery rendered = renderer.RenderDML(one);
			if (!guard || rendered.m_sql != prepared) {
				guard.reset(conn->PrepareStatement(ibT("%s"), rendered.m_sql));   // data, not a format (ibRunRendered)
				if (!guard)
					ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
						ibString::Format(_("Query layer failed to prepare statement: %s"), rendered.m_sql));
				prepared = rendered.m_sql;
			}
			if (values == nullptr && firstIsConst)
				constShape = rendered.m_sql;
			plan = rendered.m_params;
		}
		ibBindPlan(guard.get(), plan, externalParams);
		const int n = guard->RunQuery();
		ibMeasuredWrite(clock, conn, prepared, guard.get(), n, ibValuesOfPlan(plan, externalParams));
		if (n < 0)
			return n;   // a refused row stops the batch — the caller's transaction decides the rest
		total += n;
	}
	return total;
}

int ibDatabaseQueryBuilder::Execute(const ibDmlStatement& dml, const std::vector<ibValue>& externalParams)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	if (ibQueryInterpreter* interpreter = ibInterpreterOf(conn)) {
		const ibStatementClock clock;
		const int changed = interpreter->Execute(dml, externalParams);
		ibMeasuredWrite(clock, conn, [&] { return ibQueryRenderer(conn->GetDialect()).RenderDML(dml); }, changed,
			externalParams);
		return changed;
	}

	const ibDialectDictionary& dialect = conn->GetDialect();

	if (dml.m_kind == ibDmlKind::Insert && !dml.m_selectSource && !dml.m_extraRows.empty()
		&& !dialect.m_features.m_multiRowValues && dialect.m_features.m_batchByReexecution)
		return ibRunInsertPerRow(conn, dialect, dml, externalParams);

	ibQueryRenderer renderer(dialect);
	const ibRenderedQuery rendered = renderer.RenderDML(dml);

	const ibStatementClock clock;
	ibPreparedStatement* stmt = conn->PrepareStatement(ibT("%s"), rendered.m_sql);   // data, not a format (ibRunRendered)
	if (stmt == nullptr)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			ibString::Format(_("Query layer failed to prepare statement: %s"), rendered.m_sql));

	ibStatementGuard guard(conn, stmt);   // RAII close — no result set to wrap
	ibBindPlan(stmt, rendered.m_params, externalParams);
	const int changed = stmt->RunQuery();
	ibMeasuredWrite(clock, conn, rendered.m_sql, stmt, changed, ibValuesOfPlan(rendered.m_params, externalParams));
	return changed;
}

ibQueryResult ibDatabaseQueryBuilder::ExecuteReturning(const ibDmlStatement& dml,
                                                       const std::vector<ibValue>& externalParams)
{
	std::shared_ptr<ibDatabaseLayer> conn = Scope().shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	if (dml.m_returning.empty())
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
			_("ExecuteReturning needs a RETURNING column list - use ibReturning(), or Execute() for a plain write."));

	if (ibQueryInterpreter* interpreter = ibInterpreterOf(conn)) {
		const ibStatementClock clock;
		ibMemoryTable rows = interpreter->ExecuteReturning(dml, externalParams);
		const std::uint64_t statement = ibMeasuredRead(clock, conn,
			[&] { return ibQueryRenderer(conn->GetDialect()).RenderDML(dml); }, externalParams);
		return ibQueryResult(conn, std::move(rows), ibCancelOfReader(Scope()), statement);
	}

	ibQueryRenderer renderer(conn->GetDialect());

	// Same door as a SELECT from here on: a RETURNING write yields a cursor, so it runs
	// through the shared rendered-statement helper and comes back as an ibQueryResult.
	return ibRunRendered(conn, ibCancelOfReader(Scope()), renderer.RenderDML(dml), externalParams);
}

// ==========================================================================
// ibQueryResult
// ==========================================================================

ibQueryResult::ibQueryResult(std::shared_ptr<ibDatabaseLayer> conn,
                             ibPreparedStatement* stmt,
                             ibDatabaseResultSet* rs,
                             const std::atomic<ibRunState>* cancel)
	: m_conn(std::move(conn)), m_stmt(stmt), m_rs(rs), m_cancel(cancel)
{
}

ibQueryResult::ibQueryResult(std::shared_ptr<ibDatabaseLayer> conn,
                             ibPreparedStatement* stmt,
                             ibDatabaseResultSet* rs,
                             std::unique_ptr<ibQueryRuns> runs,
                             const std::atomic<ibRunState>* cancel,
                             std::uint64_t statement)
	: m_conn(std::move(conn)), m_stmt(stmt), m_rs(rs), m_runs(std::move(runs)), m_cancel(cancel), m_statement(statement)
{
}

ibQueryResult::ibQueryResult(std::shared_ptr<ibDatabaseLayer> conn,
                             ibMemoryTable rows,
                             const std::atomic<ibRunState>* cancel,
                             std::uint64_t statement)
	: m_conn(std::move(conn)), m_cancel(cancel), m_statement(statement)
{
	m_rs = new ibDatabaseResultSetMemory(std::move(rows));
}

ibQueryResult::~ibQueryResult()
{
	Release();
}

ibQueryResult::ibQueryResult(ibQueryResult&& other) noexcept
	: m_conn(std::move(other.m_conn))
	, m_stmt(other.m_stmt)
	, m_rs(other.m_rs)
	, m_meta(other.m_meta)
	, m_fields(std::move(other.m_fields))
	, m_lastFields(other.m_lastFields)
	, m_columnsByName(std::move(other.m_columnsByName))
	, m_columnsByNameBuilt(other.m_columnsByNameBuilt)
	, m_runs(std::move(other.m_runs))
	, m_cancel(other.m_cancel)
	, m_statement(other.m_statement)
	, m_fetch(other.m_fetch)
	, m_rows(other.m_rows)
{
	other.m_stmt = nullptr;
	other.m_rs   = nullptr;
	other.m_meta = nullptr;
	other.m_fields.clear();
	other.m_lastFields = 0;
	other.m_columnsByName.clear();
	other.m_columnsByNameBuilt = false;
	other.m_statement = 0;
}

ibQueryResult& ibQueryResult::operator=(ibQueryResult&& other) noexcept
{
	if (this != &other) {
		Release();
		m_conn = std::move(other.m_conn);
		m_stmt = other.m_stmt;
		m_rs   = other.m_rs;
		m_meta = other.m_meta;
		m_fields             = std::move(other.m_fields);
		m_lastFields         = other.m_lastFields;
		m_columnsByName      = std::move(other.m_columnsByName);
		m_columnsByNameBuilt = other.m_columnsByNameBuilt;
		m_runs               = std::move(other.m_runs);
		m_cancel             = other.m_cancel;
		m_statement          = other.m_statement;
		m_fetch              = other.m_fetch;
		m_rows               = other.m_rows;
		other.m_stmt = nullptr;
		other.m_rs   = nullptr;
		other.m_meta = nullptr;
		other.m_fields.clear();
		other.m_lastFields = 0;
		other.m_columnsByName.clear();
		other.m_columnsByNameBuilt = false;
		other.m_statement = 0;
	}
	return *this;
}

void ibQueryResult::Release()
{
	Fetched();

	// Order: result set first (it may reference the statement), then the
	// statement. Both through the owning connection.
	if (m_rs != nullptr && m_conn) {
		m_conn->CloseResultSet(m_rs);
		m_rs = nullptr;
	}
	if (m_stmt != nullptr && m_conn) {
		m_conn->CloseStatement(m_stmt);
		m_stmt = nullptr;
	}
	m_meta = nullptr;  // owned by m_rs
	// …and what was found in it: an index means nothing without the result set it indexes.
	m_fields.clear();
	m_lastFields = 0;
	m_columnsByName.clear();
	m_columnsByNameBuilt = false;
	m_runs.reset();
}

void ibQueryResult::Fetched()
{
	if (m_statement == 0)
		return;
	ibDatabaseProfiler::Fetched(m_statement, m_fetch, m_rows);
	m_statement = 0;
	m_fetch     = {};
	m_rows      = 0;
}

ibResultSetMetaData* ibQueryResult::Meta()
{
	if (m_meta == nullptr && m_rs != nullptr)
		m_meta = m_rs->GetMetaData();
	return m_meta;
}

bool ibQueryResult::Next()
{
	// A CANCEL IS HEARD BETWEEN ROWS (m_cancel), and it leaves the way the interpreter's does — so whoever
	// started the read hears one interruption, whether it arrived through the statement or through here.
	if (ibRunCancelled(m_cancel))
		ibBackendInterruptException::Error();
	while (m_rs != nullptr) {
		// A measured statement's rows are counted, and the time the driver took handing each over.
		const ibDatabaseProfiler::ibClock::time_point begun =
			m_statement != 0 ? ibDatabaseProfiler::ibClock::now() : ibDatabaseProfiler::ibClock::time_point();
		const bool next = m_rs->Next();
		if (m_statement != 0) {
			m_fetch += ibDatabaseProfiler::ibClock::now() - begun;
			if (next)
				m_rows++;
		}
		if (next)
			return true;
		// Read to its end: told now, not when it is let go — a measurement may be taken while its holder still lives
		// (a script's cursor, at the end of a code_run).
		Fetched();
		if (m_runs == nullptr || m_runs->m_next >= m_runs->m_rendered.size())
			return false;
		// …THE NEXT RUN OF THE SAME STATEMENT, the rows before it read to their end: its cursor closed, the
		// next values bound, run again. Prepared again only where the driver cannot run it twice, or where
		// a run came out a different text than the one in hand.
		const ibRenderedQuery& run = m_runs->m_rendered[m_runs->m_next++];
		// Each handle is forgotten as it is closed: preparing, binding or running the next run can throw (a
		// cancel arrives exactly so), and Release must not close what is already closed.
		m_conn->CloseResultSet(m_rs);
		m_rs   = nullptr;
		m_meta = nullptr;   // owned by the result set just closed
		const ibStatementClock clock;
		if (!m_runs->m_again || run.m_sql != m_runs->m_prepared) {
			m_conn->CloseStatement(m_stmt);
			m_stmt = nullptr;
			m_stmt = m_conn->PrepareStatement(ibT("%s"), run.m_sql);   // data, not a format (ibRunRendered)
			if (m_stmt == nullptr)
				ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
					ibString::Format(_("Query layer failed to prepare statement: %s"), run.m_sql));
			m_runs->m_prepared = run.m_sql;
		}
		ibBindPlan(m_stmt, run.m_params, m_runs->m_external);
		m_rs = m_stmt->RunQueryWithResults();
		m_statement = ibMeasuredRead(clock, m_conn, run.m_sql, m_stmt, m_rs, ibValuesOfPlan(run.m_params, m_runs->m_external));
	}
	return false;
}

int ibQueryResult::ColumnCount()
{
	ibResultSetMetaData* md = Meta();
	return md != nullptr ? md->GetColumnCount() : 0;
}

ibString ibQueryResult::ColumnName(int column)
{
	ibResultSetMetaData* md = Meta();
	return md != nullptr ? md->GetColumnName(column) : ibString();
}

ibValue ibQueryResult::GetValue(int column)
{
	if (m_rs == nullptr)
		return ibValue();

	if (m_rs->IsFieldNull(column))
		return ibValue(TYPE_NULL);

	ibResultSetMetaData* md = Meta();
	const int type = md != nullptr ? md->GetColumnType(column)
	                               : static_cast<int>(ibResultSetMetaData::COLUMN_STRING);

	switch (type) {
	case ibResultSetMetaData::COLUMN_INTEGER:
	case ibResultSetMetaData::COLUMN_DOUBLE:
		return ibValue(m_rs->GetResultNumber(column));
	case ibResultSetMetaData::COLUMN_BOOL:
		return ibValue(m_rs->GetResultBool(column));
	case ibResultSetMetaData::COLUMN_DATE:
		return ibValue(m_rs->GetResultDate(column));
	case ibResultSetMetaData::COLUMN_NULL:
		return ibValue(TYPE_NULL);
	case ibResultSetMetaData::COLUMN_STRING:
	case ibResultSetMetaData::COLUMN_BLOB:   // BLOB not normalized in MVP — string fallback
	default:
		return ibValue(m_rs->GetResultString(column));
	}
}

ibValue ibQueryResult::GetValue(const ibString& name)
{
	const int col = ColumnIndex(name);
	if (col < 0)
		return ibValue();
	return GetValue(col);  // NB: assumes metadata column ids are 1-based (matches GetResult*)
}

int ibQueryResult::ColumnIndex(const ibString& name)
{
	// ⭐ THE COLUMNS ARE INDEXED ONCE, NOT WALKED PER CELL. This asked the metadata to find the name,
	// and the metadata walked every column converting each one's name out of the driver's buffer to
	// compare it — once per cell of every aliased output: a computed `-D.Result AS Amount` paid for a
	// walk of the whole row on each of 40 thousand rows (MEASURED 2026-09-12, Debug stack samples).
	// Same answer — the FIRST column of that name, compared as the walk compared, without case.
	if (!m_columnsByNameBuilt) {
		m_columnsByNameBuilt = true;
		if (ibResultSetMetaData* md = Meta())
			for (int i = 1; i <= md->GetColumnCount(); ++i)
				m_columnsByName.emplace(md->GetColumnName(i), i);
	}
	const auto found = m_columnsByName.find(name);
	return found != m_columnsByName.end() ? found->second : -1;
}

ibQueryResult::FieldSlots& ibQueryResult::FieldsOf(const ibString& base)
{
	// The one after the last first — the bases of a row are read in the same order every row — then the
	// rest, then a new entry. Compared as LookupField compares, without case (ibFieldNameEqual).
	const ibFieldNameEqual same;
	const size_t count = m_fields.size();
	if (count > 0) {
		const size_t next = m_lastFields + 1 < count ? m_lastFields + 1 : 0;
		if (same(m_fields[next].first, base))
			return m_fields[m_lastFields = next].second;
		for (size_t i = 0; i < count; ++i)
			if (same(m_fields[i].first, base))
				return m_fields[m_lastFields = i].second;
	}
	m_fields.emplace_back(base, FieldSlots());
	m_lastFields = m_fields.size() - 1;
	return m_fields.back().second;
}

int ibQueryResult::FieldIndex(FieldSlots& slots, const ibString& base, unsigned slot, const ibString& suffix)
{
	if (m_rs == nullptr)
		return 0;   // no cursor — every read below answers as the named read does with none
	// A role past the slots a base keeps is asked by name every time — found as the named read finds it, only
	// not remembered. It answered "no cursor" and read empty, without a word (audit 2026-09-12).
	if (slot >= kFieldSlots)
		return m_rs->LookupField(suffix.IsEmpty() ? base : base + suffix);
	int& index = slots.m_index[slot];
	// A refusal throws out of LookupField and is not remembered — the next row asks again, and is
	// refused again, exactly as the named read was. A driver that answers "absent" with -1 instead is
	// remembered as absent, and the reads below give that driver's absent answers.
	if (index == 0)
		index = m_rs->LookupField(suffix.IsEmpty() ? base : base + suffix);
	return index;
}

// Each read answers what its NAMED twin answers — with no cursor (0) the ibQueryResult defaults, for an
// absent field (-1) the driver-base defaults (databaseResultSet.cpp) — so the two roads cannot be told
// apart by what comes back.
ibString   ibQueryResult::GetResultString(int field)                   { return m_rs == nullptr || field == 0 ? ibString()  : field < 0 ? ibString()        : m_rs->GetResultString(field); }
int        ibQueryResult::GetResultInt(int field)                      { return m_rs == nullptr || field == 0 ? 0           : field < 0 ? -1                : m_rs->GetResultInt(field); }
long long  ibQueryResult::GetResultLong(int field)                     { return m_rs == nullptr || field == 0 ? 0           : field < 0 ? -1                : m_rs->GetResultLong(field); }
bool       ibQueryResult::GetResultBool(int field)                     { return m_rs == nullptr || field == 0 ? false       : field < 0 ? false             : m_rs->GetResultBool(field); }
ibDateTime ibQueryResult::GetResultDate(int field)                     { return m_rs == nullptr || field <= 0 ? ibDateTime() : m_rs->GetResultDate(field); }
ibNumber   ibQueryResult::GetResultNumber(int field)                   { return m_rs == nullptr || field == 0 ? ibNumber()  : field < 0 ? ibNumber(-1)      : m_rs->GetResultNumber(field); }
void*      ibQueryResult::GetResultBlob(int field, ibMemoryBuffer& b)  { return m_rs == nullptr || field <= 0 ? nullptr : m_rs->GetResultBlob(field, b); }
bool       ibQueryResult::IsResultNull(int field)                      { return m_rs == nullptr || field <= 0 || m_rs->IsFieldNull(field); }

// Typed field reads by name — delegate to the borrowed driver cursor (the dialect-normalised
// physical field). The provider's value-assembly reads through these, never the raw L1 cursor.
ibString   ibQueryResult::GetResultString(const ibString& name)                  { return m_rs != nullptr ? m_rs->GetResultString(name)        : ibString(); }
int        ibQueryResult::GetResultInt(const ibString& name)                     { return m_rs != nullptr ? m_rs->GetResultInt(name)           : 0; }
long long  ibQueryResult::GetResultLong(const ibString& name)                    { return m_rs != nullptr ? m_rs->GetResultLong(name)          : 0; }
bool       ibQueryResult::GetResultBool(const ibString& name)                    { return m_rs != nullptr ? m_rs->GetResultBool(name)          : false; }
ibDateTime ibQueryResult::GetResultDate(const ibString& name)                    { return m_rs != nullptr ? m_rs->GetResultDate(name)          : ibDateTime(); }
double     ibQueryResult::GetResultDouble(const ibString& name)                  { return m_rs != nullptr ? m_rs->GetResultDouble(name)        : 0.0; }
ibNumber   ibQueryResult::GetResultNumber(const ibString& name)                  { return m_rs != nullptr ? m_rs->GetResultNumber(name)        : ibNumber(); }
void*      ibQueryResult::GetResultBlob(const ibString& name, ibMemoryBuffer& b) { return m_rs != nullptr ? m_rs->GetResultBlob(name, b)       : nullptr; }
// No cursor is not "not null" — there is nothing there at all, which is the same answer.
bool       ibQueryResult::IsResultNull(const ibString& name)                     { return m_rs == nullptr || m_rs->IsFieldNull(name); }

// ==========================================================================
// ibQueryRenderer (merged from queryRenderer.cpp)
// ==========================================================================
void ibQueryForEachExpr(const ibQueryExprPtr& expr, const std::function<void(const ibQueryExpr&)>& fn)
{
	if (!expr)
		return;
	fn(*expr);
	ibQueryForEachExpr(expr->m_lhs, fn);
	ibQueryForEachExpr(expr->m_rhs, fn);
	for (const ibQueryExprPtr& arg : expr->m_args)
		ibQueryForEachExpr(arg, fn);
	for (const auto& branch : expr->m_cases) {
		ibQueryForEachExpr(branch.first, fn);
		ibQueryForEachExpr(branch.second, fn);
	}
	ibQueryForEachExpr(expr->m_else, fn);
	if (expr->m_over) {
		for (const ibQueryExprPtr& key : expr->m_over->m_partitionBy)
			ibQueryForEachExpr(key, fn);
		for (const ibQuerySortKey& key : expr->m_over->m_orderBy)
			ibQueryForEachExpr(key.m_expr, fn);
	}
	ibQueryForEachExpr(expr->m_subquery, fn);
}

void ibQueryForEachExpr(const ibQueryRelPtr& rel, const std::function<void(const ibQueryExpr&)>& fn)
{
	if (!rel)
		return;
	ibQueryForEachExpr(rel->m_predicate, fn);
	for (const ibQueryProjItem& item : rel->m_projection)
		ibQueryForEachExpr(item.m_expr, fn);
	for (const ibQuerySortKey& key : rel->m_sortKeys)
		ibQueryForEachExpr(key.m_expr, fn);
	ibQueryForEachExpr(rel->m_joinPredicate, fn);
	for (const ibQueryExprPtr& key : rel->m_groupKeys)
		ibQueryForEachExpr(key, fn);
	ibQueryForEachExpr(rel->m_having, fn);
	ibQueryForEachExpr(rel->m_input, fn);
	ibQueryForEachExpr(rel->m_right, fn);
}

// Every named query an EXPRESSION hands along (ibQueryExpr::m_with), in the order they are met — gathered into
// the statement's WITH before the select is written (Render). A declaration left behind here would leave its name
// read and never declared. One name is declared once — two conditions that need the same walk share it.
static void CollectDeclared(const ibQueryRelPtr& rel, std::vector<ibQueryCte>& out)
{
	ibQueryForEachExpr(rel, [&out](const ibQueryExpr& expr) {
		if (!expr.m_with || !expr.m_with->m_query
		    || std::any_of(out.begin(), out.end(), [&expr](const ibQueryCte& c) { return c.m_name == expr.m_with->m_name; }))
			return;
		CollectDeclared(expr.m_with->m_query, out);   // what it reads, first
		out.push_back(*expr.m_with);
	});
}

// ⭐ A DERIVED TABLE IS WRITTEN WITH THE COLUMNS ITS READER NAMES. A register's reading publishes every figure it can work out
// and hands each of them up level by level; a query that asks one balance named two of fifteen, and the server compiled the
// other thirteen five levels deep - 63 000 characters for one number of one contract, read at every posting (2026-12-29).
// What names them is the select itself, so no source has to know what is read of it. The rows are the same with or without a
// column: where they are not - DISTINCT, UNION, ROLLUP, `SELECT *` - the table stays whole.

// The columns a select names, each with the table it says; none said - a column of any.
struct ibNamedColumns
{
	std::set<std::pair<ibString, ibString>> m_columns;

	void Append(const ibQueryExprPtr& expr)
	{
		ibQueryForEachExpr(expr, [this](const ibQueryExpr& e) {
			if (e.m_kind == ibQueryExprKind::Column)
				m_columns.emplace(e.m_qualifier.Upper(), e.m_name.Upper());
		});
	}

	bool HasColumn(const ibString& table, const ibString& column) const
	{
		const ibString of = table.Upper(), name = column.Upper();
		for (const ibString& said : { of, ibString() })
			if (m_columns.count({ said, name }) || m_columns.count({ said, ibString(ibT("*")) }))
				return true;
		return false;
	}
};

// One SELECT of a chain, the nodes RenderSelect flattens, down to what it stands over.
struct ibSelectChain
{
	std::vector<ibQueryRelPtr> m_nodes;
	ibQueryRelPtr              m_source;       // Scan / Join / Subquery; null - a select of no table
	size_t                     m_select = 0;   // …which of them holds the select list; past the last - `SELECT *`

	explicit ibSelectChain(ibQueryRelPtr rel)
	{
		for (; rel != nullptr; rel = rel->m_input) {
			if (rel->m_kind == ibQueryRelKind::Scan || rel->m_kind == ibQueryRelKind::Join || rel->m_kind == ibQueryRelKind::Subquery) {
				m_source = rel;
				break;
			}
			m_nodes.push_back(rel);
		}
		while (m_select < m_nodes.size() && m_nodes[m_select]->m_projection.empty())
			m_select++;
	}
};

// Every member of a UNION ALL, whose columns are one another's by place; false - a UNION, which compares whole rows.
static bool GetUnionMembers(const ibQueryRelPtr& select, std::vector<ibSelectChain>& members)
{
	if (select != nullptr && select->m_kind == ibQueryRelKind::Union)
		return false;
	if (select != nullptr && select->m_kind == ibQueryRelKind::UnionAll)
		return GetUnionMembers(select->m_input, members) && GetUnionMembers(select->m_right, members);
	members.emplace_back(select);
	return true;
}

// Which items of the select under `table` are read, by place; empty - all of them.
static std::vector<bool> GetReadItems(const ibQueryRelPtr& select, const ibString& table, const ibNamedColumns& columns)
{
	std::vector<ibSelectChain> members;
	if (!GetUnionMembers(select, members) || members.front().m_select == members.front().m_nodes.size())
		return {};

	const std::vector<ibQueryProjItem>& named = members.front().m_nodes[members.front().m_select]->m_projection;
	std::vector<bool> read(named.size(), false);
	for (size_t i = 0; i < named.size(); i++) {
		const bool column = named[i].m_expr != nullptr && named[i].m_expr->m_kind == ibQueryExprKind::Column;
		const ibString& name = named[i].m_alias.empty() && column ? named[i].m_expr->m_name : named[i].m_alias;
		if (name.empty() || name == ibT("*"))
			return {};
		read[i] = columns.HasColumn(table, name);
	}

	const auto folds = [](const ibQueryProjItem& item) {
		bool found = false;
		ibQueryForEachExpr(item.m_expr, [&found](const ibQueryExpr& e) { found = found || ibIsAggregate(e); });
		return found;
	};
	for (const ibSelectChain& member : members) {
		if (member.m_select == member.m_nodes.size() || member.m_nodes[member.m_select]->m_projection.size() != read.size())
			return {};
		// …and what the member names of its own list: what it sorts by and judges its groups by
		const std::vector<ibQueryProjItem>& items = member.m_nodes[member.m_select]->m_projection;
		ibNamedColumns own;
		std::vector<ibQueryExprPtr> keys;   // …a key that is an item is written by its place (RenderSelect)
		for (const ibQueryRelPtr& node : member.m_nodes) {
			if (node->m_kind == ibQueryRelKind::Distinct || node->m_rollup)
				return {};
			own.Append(node->m_having);
			for (const ibQuerySortKey& key : node->m_sortKeys) {
				own.Append(key.m_expr);
				keys.push_back(key.m_expr);
			}
		}
		for (size_t i = 0; i < items.size(); i++)
			if (own.HasColumn(ibString(), items[i].m_alias) || std::find(keys.begin(), keys.end(), items[i].m_expr) != keys.end())
				read[i] = true;
		// Folded into one row by its aggregates alone: without one it would be the rows themselves
		const auto isRead = [&](const ibQueryProjItem& item) { return bool(read[&item - items.data()]); };
		if (const auto fold = std::find_if(items.begin(), items.end(), folds); fold != items.end()
		    && std::none_of(items.begin(), items.end(), [&](const ibQueryProjItem& item) { return isRead(item) && folds(item); }))
			read[fold - items.begin()] = true;
	}
	if (std::find(read.begin(), read.end(), true) == read.end())
		read.front() = true;   // a select list is never empty
	return std::find(read.begin(), read.end(), false) == read.end() ? std::vector<bool>() : read;
}

static ibQueryRelPtr RemoveUnreadItems(const ibQueryRelPtr& select, const std::vector<bool>& read = {});

// …the same of each table a FROM stands on.
static ibQueryRelPtr RemoveUnreadItems(const ibQueryRelPtr& source, const ibNamedColumns& columns)
{
	if (source == nullptr || (source->m_kind != ibQueryRelKind::Join && source->m_kind != ibQueryRelKind::Subquery))
		return source;
	const bool join = source->m_kind == ibQueryRelKind::Join;
	const ibQueryRelPtr input = join ? RemoveUnreadItems(source->m_input, columns)
		: RemoveUnreadItems(source->m_input, GetReadItems(source->m_input, source->m_alias, columns));
	const ibQueryRelPtr right = join ? RemoveUnreadItems(source->m_right, columns) : source->m_right;
	if (input == source->m_input && right == source->m_right)
		return source;
	const auto made = std::make_shared<ibQueryRel>(*source);
	made->m_input = input;
	made->m_right = right;
	return made;
}

// The select without the items not in `read` (empty - with all of them), and its tables without what it does not name. A tree is
// shared by whoever built it, so what changes is a node of its own.
static ibQueryRelPtr RemoveUnreadItems(const ibQueryRelPtr& select, const std::vector<bool>& read)
{
	if (select == nullptr)
		return select;
	if (select->m_kind == ibQueryRelKind::Union || select->m_kind == ibQueryRelKind::UnionAll) {
		const auto made = std::make_shared<ibQueryRel>(*select);
		made->m_input = RemoveUnreadItems(select->m_input, read);
		made->m_right = RemoveUnreadItems(select->m_right, read);
		return made;
	}

	const ibSelectChain chain(select);
	std::vector<ibQueryProjItem> items;
	if (chain.m_select < chain.m_nodes.size())
		for (const ibQueryProjItem& item : chain.m_nodes[chain.m_select]->m_projection)
			if (read.empty() || read[&item - chain.m_nodes[chain.m_select]->m_projection.data()])
				items.push_back(item);

	ibNamedColumns columns;
	if (items.empty())
		columns.m_columns.emplace(ibString(), ibString(ibT("*")));
	for (const ibQueryProjItem& item : items)
		columns.Append(item.m_expr);
	for (const ibQueryRelPtr& node : chain.m_nodes) {
		columns.Append(node->m_predicate);
		columns.Append(node->m_having);
		for (const ibQueryExprPtr& key : node->m_groupKeys)
			columns.Append(key);
		for (const ibQuerySortKey& key : node->m_sortKeys)
			columns.Append(key.m_expr);
	}
	const std::function<void(const ibQueryRelPtr&)> joined = [&](const ibQueryRelPtr& source) {
		if (source == nullptr || source->m_kind != ibQueryRelKind::Join)
			return;
		columns.Append(source->m_joinPredicate);
		joined(source->m_input);
		joined(source->m_right);
	};
	joined(chain.m_source);

	ibQueryRelPtr made = RemoveUnreadItems(chain.m_source, columns);
	if (made == chain.m_source && read.empty())
		return select;
	for (size_t i = chain.m_nodes.size(); i-- > 0; ) {
		const auto node = std::make_shared<ibQueryRel>(*chain.m_nodes[i]);
		node->m_input = made;
		if (i == chain.m_select)
			node->m_projection = items;
		made = node;
	}
	return made;
}

ibRenderedQuery ibQueryRenderer::Render(const ibQueryIR& ir)
{
	m_out = ibRenderedQuery{};
	m_paramPos = 0;

	// ⭐ THE STATEMENT'S OWN NAMED QUERIES, AND THEN THOSE ITS CONDITIONS HANDED ALONG (ibQueryExpr::m_with) —
	// declared together, ahead of the select, because an engine may not nest a WITH where it is used.
	std::vector<ibQueryCte> declared(ir.m_with.begin(), ir.m_with.end());
	CollectDeclared(ir.m_root, declared);
	for (const ibQueryCte& cte : ir.m_with)
		CollectDeclared(cte.m_query, declared);
	// A QUERY HANDED ALONG IS KNOWN BY WHAT IT READS AND CALLED BY ITS PLACE. Its name says which walk it is, so that two
	// conditions share one - and it is made of the values the walk starts from. Written out, it gave the same question a text
	// of its own for every value, and the server prepared each anew: half of a month's closing (2026-12-30).
	m_handedAlong.clear();
	for (size_t i = ir.m_with.size(); i < declared.size(); ++i)
		m_handedAlong.emplace(declared[i].m_name, ibString::Format(ibT("q_t%u"), static_cast<unsigned>(m_handedAlong.size() + 1)));
	const bool recursive = std::any_of(declared.begin(), declared.end(), [](const ibQueryCte& c) { return c.m_recursive; });
	if (recursive && !m_dialect.m_features.m_recursiveCte)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
			_("This database cannot walk a hierarchy itself (WITH RECURSIVE): the subtree has to be read and passed as a list"));

	// ⭐ THE NAMED QUERIES FIRST — `WITH a AS (…), b AS (…) SELECT …`. They render BEFORE the main
	// select so their bind parameters land in placeholder order, which is the order the driver binds
	// them in: a CTE written after the select would have its values bound to the select's markers.
	ibString with;
	for (const ibQueryCte& cte : declared) {
		if (cte.m_name.IsEmpty() || !cte.m_query)
			continue;
		// REFUSED, NOT INLINED. An engine without `WITH` needs the subquery FORM, and that is a
		// different tree — rewriting it here would be L2 answering a question about the query's
		// shape, which belongs to the tier that built it (the same rule the OVER clause follows).
		if (!m_dialect.m_features.m_cte)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("This database cannot read a named query (WITH ...): write it as a nested source instead"));
		with += with.IsEmpty() ? ibT("WITH ") : ibT(", ");
		with += QuoteIdent(RelationName(cte.m_name));
		for (size_t i = 0; i < cte.m_columns.size(); ++i)
			with += (i == 0 ? ibT(" (") : ibT(", ")) + QuoteIdent(cte.m_columns[i]);
		if (!cte.m_columns.empty())
			with += ibT(")");
		with += ibT(" AS (") + RenderSelect(cte.m_query) + ibT(")");
	}
	// ONE `RECURSIVE` FOR THE WHOLE LIST — said once, before the first name, and the ordinary named queries
	// stand beside the recursive ones.
	if (recursive)
		with = ibT("WITH RECURSIVE ") + with.Mid(5);   // "WITH " -> "WITH RECURSIVE "
	if (!with.IsEmpty())
		with += ibT(" ");

	m_out.m_sql = with + RenderSelect(RemoveUnreadItems(ir.m_root));
	// Pessimistic row lock — appended to the TOP-level SELECT only (subqueries render through
	// RenderSelect above and must NOT carry it). The dialect owns the clause + its emptiness.
	if (ir.m_lockForUpdate && !m_dialect.m_rowLockSuffix.empty()) {
		m_out.m_sql += m_dialect.m_rowLockSuffix;
		if (ir.m_lockNoWait)
			m_out.m_sql += m_dialect.m_rowLockNoWaitSuffix;   // " NOWAIT" (PG); empty on FB/SQLite
	}

	// ⭐⭐ THE STATEMENT ITSELF, WHERE EVERY DRIVER PASSES. This is the one place an IR becomes SQL,
	// so one line here says what was actually sent — on Firebird, PostgreSQL, SQLite and ODBC alike.
	// The Firebird layer has always written its own; that one is about EXECUTION, this one about what
	// the engine composed, and the pair is how a wrong answer is told apart from a wrong statement.
	//
	// The parameter COUNT rather than the values, unless asked (ibJournalOfParams). The count is what a
	// reader checks against the placeholders.
	ibJournalInfo(ibT("query.sql"), ibT("%s   %s"), m_out.m_sql, ibJournalOfParams(m_out.m_params));
	return m_out;
}

// Flatten a relation chain (Filter/Project/Sort/Limit/Aggregate over a Scan/Join/
// Subquery source) into ONE SELECT, appending its bind params to m_out in placeholder
// order. Recursive: a Subquery FROM source renders its own SELECT back through here.
ibString ibQueryRenderer::RenderSelect(const ibQueryRelPtr& root)
{
	// Set operations are a SELECT-level combinator, not a linear chain — render the
	// two members and splice (left before right keeps the bind plan in order). For an
	// ORDER BY / LIMIT over a union, wrap the union in ibSubquery (SQL needs it too).
	if (root && (root->m_kind == ibQueryRelKind::Union || root->m_kind == ibQueryRelKind::UnionAll)) {
		const ibString l = RenderSelect(root->m_input);
		const ibString r = RenderSelect(root->m_right);
		return l + (root->m_kind == ibQueryRelKind::UnionAll ? ibT(" UNION ALL ") : ibT(" UNION ")) + r;
	}

	// --- flatten the linear chain ----------------------------------------
	ibQueryRelPtr                source;             // FROM source: Scan / Join / Subquery
	std::vector<ibQueryExprPtr>  predicates;
	std::vector<ibQueryProjItem> projection;
	std::vector<ibQueryExprPtr>  groupKeys;
	ibQueryExprPtr               having;
	std::vector<ibQuerySortKey>  sortKeys;
	bool hasLimit = false, distinct = false, rollup = false;
	long limitCount = -1, limitOffset = 0;

	ibQueryRelPtr node = root;
	while (node != nullptr) {
		switch (node->m_kind) {
		case ibQueryRelKind::Scan:
		case ibQueryRelKind::Join:
		case ibQueryRelKind::Subquery:
			source = node;        // FROM source — RenderSource walks it (recursively for joins / subqueries)
			node   = nullptr;
			break;
		case ibQueryRelKind::Filter:
			if (node->m_predicate) predicates.push_back(node->m_predicate);
			node = node->m_input;
			break;
		case ibQueryRelKind::Aggregate:
			if (projection.empty()) projection = node->m_projection;
			if (groupKeys.empty())  groupKeys  = node->m_groupKeys;
			if (!having)            having     = node->m_having;
			rollup = rollup || node->m_rollup;
			node = node->m_input;
			break;
		case ibQueryRelKind::Project:
			if (projection.empty()) projection = node->m_projection;
			node = node->m_input;
			break;
		case ibQueryRelKind::Sort:
			if (sortKeys.empty()) sortKeys = node->m_sortKeys;
			node = node->m_input;
			break;
		case ibQueryRelKind::Limit:
			if (!hasLimit) { hasLimit = true; limitCount = node->m_limitCount; limitOffset = node->m_limitOffset; }
			node = node->m_input;
			break;
		case ibQueryRelKind::Distinct:
			distinct = true;
			node = node->m_input;
			break;
		default:
			node = node->m_input;
			break;
		}
	}

	// --- assemble ---------------------------------------------------------
	// FIRST/SKIP (Firebird) and TOP (MSSQL legacy) lead the SELECT; LIMIT/
	// OFFSET and OFFSET..FETCH trail the statement.
	const bool leadingPagination =
		hasLimit && (m_dialect.m_pagination == ibPagination::FirstSkip
		          || m_dialect.m_pagination == ibPagination::Top);

	ibString sql = ibT("SELECT ");

	if (leadingPagination) {
		if (m_dialect.m_pagination == ibPagination::FirstSkip) {
			if (limitCount >= 0) sql += ibString::Format(ibT("FIRST %ld "), limitCount);
			if (limitOffset > 0) sql += ibString::Format(ibT("SKIP %ld "), limitOffset);
		} else { // Top
			if (limitCount >= 0) sql += ibString::Format(ibT("TOP %ld "), limitCount);
		}
	}

	if (distinct) sql += ibT("DISTINCT ");

	if (projection.empty()) {
		sql += ibT("*");
	} else {
		for (size_t i = 0; i < projection.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += RenderExpr(projection[i].m_expr);
			if (!projection[i].m_alias.empty())
				sql += ibT(" AS ") + QuoteIdent(projection[i].m_alias);
		}
	}

	// A source-less SELECT (the WITH-CHECK derived one-row VALUES relation: a Project with no input) has
	// no Scan/Join/Subquery -> `source` stays null. Emit the dialect's dummy table (FB "RDB$DATABASE") or,
	// where a bare FROM-less SELECT is legal (PG/SQLite), no FROM at all.
	if (source)
		sql += ibT(" FROM ") + RenderSource(source);
	else if (!m_dialect.m_selectFromDual.empty())
		sql += ibT(" FROM ") + m_dialect.m_selectFromDual;

	if (!predicates.empty()) {
		sql += ibT(" WHERE ");
		for (size_t i = 0; i < predicates.size(); ++i) {
			if (i) sql += ibT(" AND ");
			sql += RenderExpr(predicates[i]);
		}
	}

	// ⭐ A KEY THAT BINDS A VALUE IS NAMED BY ITS POSITION. Written out a second time, `CASE WHEN
	// k = ? …` is not the SELECT's expression to the engine — each `?` is its own parameter — and
	// Firebird refuses the statement (-104). That is the breakdown of an account by an analytics KIND
	// (the kind is bound), which could not be read at all (2026-09-15). The key is the SAME expression
	// object as its projection item (the provider builds them as one), so the position is the item's;
	// the parameters the second rendering appended are taken back, so the bind plan binds it once.
	// ⭐ …AND THE ORDER BY OF A STATEMENT THAT GROUPS SO NAMES THEM THE SAME WAY: the engine holds a grouped sort to
	// the same test. A walk through a reference of several kinds, grouped by and sorted by, is `COALESCE(<each kind's
	// field>, ?)` in both, and the sort was written out again — -104 on `GROUP BY 1 ORDER BY COALESCE(…, ?)`
	// (2026-12-21, `Recorder.Number`). Only a grouped one: a read's select list opens with `<table>.*`, whose columns
	// a position counts, and a sort there is held to nothing.
	const bool byPosition = !groupKeys.empty() && m_dialect.m_groupByPosition && !rollup;
	const auto renderKey = [&](const ibQueryExprPtr& key) -> ibString {
		const size_t bound    = m_out.m_params.size();
		const int    boundPos = m_paramPos;   // the $N counter too — PostgreSQL numbers its placeholders
		const ibString written = RenderExpr(key);
		if (m_out.m_params.size() > bound && byPosition) {
			for (size_t p = 0; p < projection.size(); ++p)
				if (projection[p].m_expr == key) {
					m_out.m_params.erase(m_out.m_params.begin() + bound, m_out.m_params.end());
					m_paramPos = boundPos;
					return ibString::Format(ibT("%u"), static_cast<unsigned int>(p + 1));
				}
		}
		return written;
	};

	// GROUP BY + HAVING (post-aggregation) — between WHERE and ORDER BY, so the bind
	// plan stays in SQL-text order (HAVING params follow WHERE params).
	if (!groupKeys.empty()) {
		sql += ibT(" GROUP BY ");
		if (rollup) sql += m_dialect.m_rollupPrefix;   // "ROLLUP(" (standard) / "" (MSSQL WITH ROLLUP)
		for (size_t i = 0; i < groupKeys.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += renderKey(groupKeys[i]);
		}
		if (rollup) sql += m_dialect.m_rollupSuffix;   // ")" (standard) / " WITH ROLLUP" (MSSQL)
	}
	if (having)
		sql += ibT(" HAVING ") + RenderExpr(having);

	if (!sortKeys.empty()) {
		// ⭐ A PAGE WALKS AN INDEX, which is in the engine's own order: a key of the table the page reads says nothing of NULL
		// — a stored value never is one (its empty value is written). A joined table's key and a computed one do, page or not:
		// a row the join did not reach holds NULL there.
		ibQueryRelPtr paged = hasLimit ? source : nullptr;
		while (paged != nullptr && paged->m_kind == ibQueryRelKind::Join)
			paged = paged->m_input;
		const auto isOfPagedTable = [&paged](const ibQueryExprPtr& key) {
			return paged != nullptr && paged->m_kind == ibQueryRelKind::Scan && key->m_kind == ibQueryExprKind::Column
				&& (key->m_qualifier.empty() || key->m_qualifier == (paged->m_alias.empty() ? paged->m_table : paged->m_alias));
		};
		sql += ibT(" ORDER BY ");
		for (size_t i = 0; i < sortKeys.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += renderKey(sortKeys[i].m_expr);
			const bool down = sortKeys[i].m_dir == ibQuerySortDir::Desc;
			sql += down ? ibT(" DESC") : ibT(" ASC");
			if (m_dialect.m_nullsSortLast && !isOfPagedTable(sortKeys[i].m_expr))
				sql += down ? ibT(" NULLS LAST") : ibT(" NULLS FIRST");
		}
	}

	if (hasLimit && !leadingPagination) {
		if (m_dialect.m_pagination == ibPagination::LimitOffset) {
			if (limitCount >= 0) sql += ibString::Format(ibT(" LIMIT %ld"), limitCount);
			if (limitOffset > 0) sql += ibString::Format(ibT(" OFFSET %ld"), limitOffset);
		} else if (m_dialect.m_pagination == ibPagination::OffsetFetch) {
			sql += ibString::Format(ibT(" OFFSET %ld ROWS"), limitOffset);
			if (limitCount >= 0) sql += ibString::Format(ibT(" FETCH NEXT %ld ROWS ONLY"), limitCount);
		}
	}

	return sql;
}

// A LIKE's pattern as SIMILAR TO reads it, and whether it holds a class at all — without one LIKE itself asks. What means
// more there than here is escaped by '~'. (What a class is — ibString::MatchesLike.)
static bool AsSimilarTo(const ibString& like, ibString& similar)
{
	const auto itself = [&similar](ibChar c) {
		if (ibString(ibT("~[]()|^-+*%_?{}")).find(c) != ibString::npos)
			similar += ibT('~');
		similar += c;
	};
	bool classes = false;
	for (size_t i = 0; i < like.length(); ++i) {
		const size_t from = i + 1 < like.length() && like[i + 1] == ibT('^') ? i + 2 : i + 1;
		const size_t end  = like[i] == ibT('[') ? like.find(ibT(']'), from) : ibString::npos;
		if (like[i] == ibT('%') || like[i] == ibT('_'))
			similar += like[i];
		else if (end == ibString::npos || end == from)
			itself(like[i]);
		else {
			classes = true;
			similar += from == i + 1 ? ibT("[") : ibT("[^");
			for (size_t at = from; at < end; ++at)
				if (at > from && at + 1 < end && like[at] == ibT('-'))
					similar += like[at];   // a range
				else
					itself(like[at]);
			similar += ibT(']');
			i = end;
		}
	}
	return classes;
}

ibString ibQueryRenderer::RenderExpr(const ibQueryExprPtr& expr)
{
	if (!expr) return ibString();

	switch (expr->m_kind) {
	case ibQueryExprKind::Column: {
		// A bare "*" (the qualified all-columns form, t.*) is NOT an identifier — it
		// must not be quoted. Used by the dot-walk projection (main.* + aliased leaf
		// columns) so the joined query keeps the main row's columns by their own names.
		const ibString col = (expr->m_name == ibT("*")) ? ibString(ibT("*")) : QuoteIdent(expr->m_name);
		return expr->m_qualifier.empty()
			? col
			: AliasIdent(expr->m_qualifier) + ibT(".") + col;
	}

	case ibQueryExprKind::Const: {
		m_out.m_params.push_back(ibParamOfConst(*expr));
		return RenderPlaceholder();
	}

	case ibQueryExprKind::Param: {
		ibQueryParam p;
		p.m_external      = true;
		p.m_externalIndex = expr->m_paramIndex;
		m_out.m_params.push_back(p);
		return RenderPlaceholder();
	}

	case ibQueryExprKind::BinOp: {
		// ⭐ A REMAINDER IS THE DIALECT'S TEMPLATE, not a sign between two operands (ibDialectDictionary::m_modulo): `%` was
		// written for every engine, Firebird has none and refused the statement, and the engines that have one do not agree
		// on a fraction. A constant operand is pinned as a compared one is — a fraction bound by the column it faces lost
		// its scale. Each operand is rendered per occurrence (FillRepeated).
		if (expr->m_binOp == ibQueryBinOp::Mod)
			return FillRepeated(m_dialect.m_modulo, { { ibT("{lhs}"), ibPinnedConst(expr->m_lhs, m_dialect) },
				{ ibT("{rhs}"), ibPinnedConst(expr->m_rhs, m_dialect) } });
		// RenderExpr has a side effect (appends to the bind plan), so the lhs
		// MUST be rendered before the rhs to keep the plan in SQL-text /
		// placeholder order. operator+ does NOT sequence its operands (MSVC
		// evaluates function arguments right-to-left), so relying on
		// `"(" + RenderExpr(lhs) + ... + RenderExpr(rhs) + ")"` reversed the
		// plan per BinOp and crossed param bindings (e.g. a guid bound into a
		// DATE column → FB type-mismatch crash). Sequence explicitly.
		// A string compared is pinned to its own length, a fraction to its own scale (ibPinnedConst) — a LIKE's pattern,
		// an equality's text alike.
		const bool compares = expr->m_binOp == ibQueryBinOp::Eq || expr->m_binOp == ibQueryBinOp::Ne
			|| expr->m_binOp == ibQueryBinOp::Lt || expr->m_binOp == ibQueryBinOp::Le || expr->m_binOp == ibQueryBinOp::Gt
			|| expr->m_binOp == ibQueryBinOp::Ge || expr->m_binOp == ibQueryBinOp::Like;
		// A CLASS OF CHARACTERS ([0-9]) is no LIKE's: the server's own looked for the brackets and found nothing, and nobody
		// said so (2026-12-30). SIMILAR TO asks it.
		ibString pattern;
		const bool similar = expr->m_binOp == ibQueryBinOp::Like && expr->m_rhs && expr->m_rhs->m_kind == ibQueryExprKind::Const
			&& expr->m_rhs->m_const.GetType() == ibValueTypes::TYPE_STRING && AsSimilarTo(expr->m_rhs->m_const.GetPString(), pattern);
		if (similar && !m_dialect.m_features.m_similarTo)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("This database compares no class of characters in LIKE ([0-9], [^A-Z])"));
		const ibQueryExprPtr asked = similar ? ibConst(ibValue(pattern)) : expr->m_rhs;
		const ibString lhs = RenderExpr(compares ? ibPinnedConst(expr->m_lhs, m_dialect) : expr->m_lhs);
		const ibString rhs = RenderExpr(compares ? ibPinnedConst(asked, m_dialect) : asked);
		// ⭐ …AND A LIKE IS ASKED WITH THE CASE ASIDE — "мол" finds "Молоко", as the rows in memory are compared
		// (ibString::MatchesLike): both sides upper-cased, which every dialect spells alike. A bare LIKE answered by the
		// base's own collation, and a filter's «contains» or a search typed into a list found in a value table what it did
		// not find in a list (2026-11-15).
		if (similar)
			return ibT("(UPPER(") + lhs + ibT(") SIMILAR TO UPPER(") + rhs + ibT(") ESCAPE '~')");
		if (expr->m_binOp == ibQueryBinOp::Like)
			return ibT("(UPPER(") + lhs + ibT(") LIKE UPPER(") + rhs + ibT("))");
		return ibT("(") + lhs + ibT(" ") + BinOpText(expr->m_binOp) + ibT(" ") + rhs + ibT(")");
	}

	case ibQueryExprKind::Func: {
		// COUNT with no argument is COUNT(*). COUNT() is not SQL. (Its window is spelled after it as after any call:
		// returned early, `COUNT(*) OVER ()` lost its OVER and folded the rows into one, 2026-11-19.)
		ibString s;
		if (expr->m_args.empty() && expr->m_name.IsSameAs(ibT("COUNT"), false) && !expr->m_distinct)
			s = ibT("COUNT(*)");
		else {
			s = expr->m_name + ibT("(");
			if (expr->m_distinct)
				s += ibT("DISTINCT ");   // COUNT(DISTINCT col) — one spelling, every dialect
			for (size_t i = 0; i < expr->m_args.size(); ++i) {
				if (i) s += ibT(", ");
				s += RenderExpr(expr->m_args[i]);
			}
			s += ibT(")");
		}
		// A window is a MODIFIER of the call, so it is spelled where the call ends. The operands
		// render first (they append to the bind plan, and the plan is in SQL-text order).
		if (expr->m_over)
			s += RenderOver(*expr->m_over);
		return s;
	}

	case ibQueryExprKind::Case: {
		// CASE WHEN c THEN v ... [ELSE e] END. Render each WHEN's condition then its
		// value in order (RenderExpr appends to the bind plan; keep placeholder order).
		ibString s = ibT("(CASE");
		for (const auto& wt : expr->m_cases) {
			const ibString cond = RenderExpr(wt.first);
			const ibString val  = RenderExpr(wt.second);
			s += ibT(" WHEN ") + cond + ibT(" THEN ") + val;
		}
		if (expr->m_else) {
			const ibString els = RenderExpr(expr->m_else);
			s += ibT(" ELSE ") + els;
		}
		s += ibT(" END)");
		return s;
	}

	case ibQueryExprKind::In: {
		// A SET THAT IS A QUERY — `x IN ( SELECT … )`: its select renders here, its binds in placeholder order.
		if (expr->m_subquery) {
			const ibString lhs = RenderExpr(expr->m_lhs);
			return ibT("(") + lhs + (expr->m_negated ? ibT(" NOT IN (") : ibT(" IN ("))
				+ RenderSelect(expr->m_subquery) + ibT("))");
		}
		// Empty list = constant predicate; lhs not evaluated (so no stray bind).
		if (expr->m_args.empty())
			return expr->m_negated ? ibT("(1 = 1)") : ibT("(1 = 0)");
		const ibString lhs = RenderExpr(expr->m_lhs);
		ibString s = ibT("(") + lhs + (expr->m_negated ? ibT(" NOT IN (") : ibT(" IN ("));
		for (size_t i = 0; i < expr->m_args.size(); ++i) {
			if (i) s += ibT(", ");
			s += RenderExpr(ibPinnedConst(expr->m_args[i], m_dialect));
		}
		s += ibT("))");
		return s;
	}

	case ibQueryExprKind::IsNull: {
		const ibString lhs = RenderExpr(expr->m_lhs);
		return ibT("(") + lhs + (expr->m_negated ? ibT(" IS NOT NULL)") : ibT(" IS NULL)"));
	}

	case ibQueryExprKind::Not: {
		const ibString operand = RenderExpr(expr->m_lhs);
		return ibT("(NOT ") + operand + ibT(")");
	}

	case ibQueryExprKind::Cast: {
		// Spell the canonical target type through the dialect TYPE-MAP (SQLite date=TEXT, bool=INTEGER,
		// FB DECIMAL widened) — the same speller the DDL path uses. No dialect fork here.
		const ibString cast = ibT("CAST(") + RenderExpr(expr->m_lhs) + ibT(" AS ") + MapType(expr->m_castType) + ibT(")");
		// ⭐ …AND A STRING THE QUERY TYPES KEEPS THE ORDER ITS COLUMNS KEEP (m_stringCollateClause), said after the CAST,
		// which takes none inside: a text compared with a column (ibPinnedConst) is then the column's order on both sides,
		// and the column's index answers whatever the engine makes of two orders.
		if (expr->m_castType.m_kind != ibCanonicalKind::String || m_dialect.m_stringCollateClause.IsEmpty())
			return cast;
		return ibT("(") + cast + m_dialect.m_stringCollateClause + ibT(")");
	}

	case ibQueryExprKind::Exists:
		// A CORRELATED subquery test: the subquery renders its own SELECT (its binds land in placeholder
		// order right here) and references the outer write row's columns. `[NOT] EXISTS ( … )`.
		return (expr->m_negated ? ibT("(NOT EXISTS (") : ibT("(EXISTS ("))
		     + RenderSelect(expr->m_subquery) + ibT("))");

	// ⭐ THE CALENDAR CALLS — one shape, four dictionaries. Each looks its unit up in the map that
	// belongs to the operation and fills the template's NAMED placeholders. A unit the engine has no
	// spelling for is refused by name rather than approximated, exactly as the truncation below is:
	// "the engine cannot do THIS to a quarter" is a sentence somebody can act on, and a neighbouring
	// unit quietly substituted is a wrong number that reconciles to nothing.
	case ibQueryExprKind::PeriodEnd:
	case ibQueryExprKind::DateAdd:
	case ibQueryExprKind::DateDiff: {
		const std::map<ibTotalsPeriod, ibString>& table =
			  expr->m_kind == ibQueryExprKind::PeriodEnd ? m_dialect.m_periodEnd
			: expr->m_kind == ibQueryExprKind::DateAdd   ? m_dialect.m_dateAdd
			                                             : m_dialect.m_dateDiff;
		const auto it = table.find(expr->m_periodUnit);
		if (it == table.end())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("The database engine cannot compute this calendar operation for that unit"));
		// Each placeholder is rendered per OCCURRENCE (FillRepeated says why), and left to right, so a
		// template naming its operand twice binds twice and the plan stays in statement order.
		if (expr->m_kind == ibQueryExprKind::DateDiff)
			return FillRepeated(it->second, { { ibT("{from}"), expr->m_lhs }, { ibT("{to}"), expr->m_rhs } });
		std::vector<std::pair<ibString, ibQueryExprPtr>> operands{ { ibT("{expr}"), expr->m_lhs } };
		if (expr->m_kind == ibQueryExprKind::DateAdd && !expr->m_args.empty())
			operands.push_back({ ibT("{count}"), expr->m_args.front() });
		return FillRepeated(it->second, operands);
	}

	case ibQueryExprKind::DatePart: {
		const auto it = m_dialect.m_datePart.find(expr->m_datePart);
		if (it == m_dialect.m_datePart.end())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("The database engine cannot read this part out of a date"));
		return FillRepeated(it->second, { { ibT("{expr}"), expr->m_lhs } });
	}

	case ibQueryExprKind::Substring: {
		if (m_dialect.m_substring.IsEmpty())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("The database engine has no substring of its own"));
		// ⭐ A POSITION THE STATEMENT KNOWS IS WRITTEN AS THE INTEGER IT IS, as the 1 is when none is given. Bound, it
		// was refused twice on Firebird: a bare `?` after FROM / FOR is untyped, SQL -804 "Data type unknown" (the count
		// of what a string given a length loses), and a key grouped by and sorted by binds its positions twice, which
		// is two expressions to the engine, SQL -104 (`GROUP BY CAST(Comment AS String(3)) ORDER BY` it, 2026-11-10).
		// Every road hands a position over as the number it is - the query's provider, a statement the structure builds
		// by hand - so it is written here once. A position that is not a constant binds as it did.
		const auto fill = [this](const ibString& tpl, const ibChar* key, const ibQueryExprPtr& arg) {
			if (arg && arg->m_kind == ibQueryExprKind::Const && arg->m_const.GetType() == TYPE_NUMBER) {
				ibString out = tpl;
				out.Replace(key, ibString::Format(ibT("%d"), arg->m_const.GetNumber().ToInt()));
				return out;
			}
			return FillRepeated(tpl, { { key, arg } });
		};
		ibString out = FillRepeated(m_dialect.m_substring, { { ibT("{expr}"), expr->m_lhs } });
		out = expr->m_args.size() > 0 ? fill(out, ibT("{from}"), expr->m_args[0])
		                              : (out.Replace(ibT("{from}"), ibT("1")), out);
		out = expr->m_args.size() > 1 ? fill(out, ibT("{len}"), expr->m_args[1])
		                              : (out.Replace(ibT("{len}"), ibT("0")), out);
		return out;
	}

	case ibQueryExprKind::PeriodTrunc: {
		// Spell the unit through the dialect's truncation map — same principle as Cast above: the IR
		// carries the CONCEPT ("start of the month"), the dictionary carries the engine's spelling.
		// The engines diverge structurally here (a strftime mask, a date_trunc call, EXTRACT +
		// DATEADD arithmetic), which is exactly what a per-dialect template absorbs and a token
		// substitution could not.
		const auto it = m_dialect.m_periodTrunc.find(expr->m_periodUnit);
		if (it == m_dialect.m_periodTrunc.end())
			// Refuse loudly. Falling back to the untruncated value or a neighbouring unit would
			// produce a WRONG grouping key that still runs, still commits, and reconciles to
			// nothing — the failure would surface months later, far from here.
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("The database engine cannot truncate a period to this unit"));
		return FillRepeated(it->second, { { ibT("{expr}"), expr->m_lhs } });
	}
	}

	return ibString();
}

// ⭐⭐ A TEMPLATE THAT NAMES ITS OPERAND TWICE HAS TO RENDER IT TWICE.
//
// Several truncations spell the operand more than once — Firebird's quarter reads the month out of it,
// the day out of it, and casts it, all in one expression. Rendering ONCE and pasting the text into
// three places is correct while the operand is a COLUMN (`T.fld` repeats harmlessly) and wrong the
// moment it is anything that BINDS: `BEGINOFPERIOD(&AsOf, Quarter)` put three `?` in the statement
// and one value in the plan, and the driver walked off the end of the bind array (measured
// 2026-09-05 — the runtime died rather than refusing).
//
// So each occurrence is rendered on its own. RenderExpr appends to the bind plan as it goes, and the
// occurrences are filled LEFT TO RIGHT, so the plan comes out in statement order — the invariant
// every other multi-operand node here keeps.
//
// ⭐ …ALL THE OPERANDS IN ONE WALK OF THE TEXT. Filled one placeholder after another, two bound operands were planned in the order
// the caller named them and spelled in the dialect's: Firebird's `DATEADD(({count}) DAY TO {expr})` of a constant date bound
// the date into the count and was refused, and PostgreSQL's DATEDIFF, which writes {to} first, took one date for the other
// with nothing said (2026-12-31).
ibString ibQueryRenderer::FillRepeated(const ibString& tpl, const std::vector<std::pair<ibString, ibQueryExprPtr>>& operands)
{
	ibString out;
	for (size_t from = 0; ; ) {
		size_t at = ibString::npos;
		const std::pair<ibString, ibQueryExprPtr>* next = nullptr;
		for (const std::pair<ibString, ibQueryExprPtr>& operand : operands)
			if (const size_t found = tpl.find(operand.first, from); found < at) {
				at = found;
				next = &operand;
			}
		if (next == nullptr)
			return out + tpl.Mid(from);
		out += tpl.Mid(from, at - from);
		out += RenderExpr(next->second);
		from = at + next->first.length();
	}
}

ibString ibQueryRenderer::RenderOver(const ibQueryWindow& window)
{
	// Render the operands HERE and hand finished text to the one clause speller. PARTITION before
	// ORDER, because RenderExpr appends to the bind plan and the plan must stay in SQL-text order —
	// the same rule BinOp sequences its operands under.
	std::vector<ibString> partitionBy;
	for (const ibQueryExprPtr& e : window.m_partitionBy)
		partitionBy.push_back(RenderExpr(e));

	std::vector<ibString> orderBy;
	for (const ibQuerySortKey& key : window.m_orderBy)
		orderBy.push_back(RenderExpr(key.m_expr)
			+ ((key.m_dir == ibQuerySortDir::Desc) ? ibT(" DESC") : ibT(" ASC")));

	return ibRenderOverClause(m_dialect, partitionBy, orderBy, window.m_frame);
}

ibString ibQueryRenderer::RenderPlaceholder()
{
	++m_paramPos;
	switch (m_dialect.m_paramStyle) {
	case ibParamStyle::QuestionMark: return ibT("?");
	case ibParamStyle::DollarN:      return ibString::Format(ibT("$%d"), m_paramPos);
	case ibParamStyle::Colon:        return ibString::Format(ibT(":p%d"), m_paramPos);
	}
	return ibT("?");
}

ibString ibQueryRenderer::QuoteIdent(const ibString& name) const
{
	return m_dialect.m_identQuoteOpen + name + m_dialect.m_identQuoteClose;
}

// A relation alias the engine can tell apart from every other one. Within the dialect's limit it is itself;
// past it, its head plus a hash of the WHOLE name — deterministic, so the definition (`… AS a`) and every
// reference (`a.col`) spell it the same, and two aliases that share the head still differ. See
// ibDialectDictionary::m_maxAliasLength for the Firebird failure that asked for it.
ibString ibQueryRenderer::AliasIdent(const ibString& alias) const
{
	return QuoteIdent(ibDialectDictionary::BoundedName(alias, m_dialect.m_maxAliasLength));
}

ibString ibQueryRenderer::RelationName(const ibString& name) const
{
	const auto handed = m_handedAlong.find(name);
	return handed == m_handedAlong.end() ? name : handed->second;
}

// A table named without an alias — a FROM, the target of an UPDATE or a DELETE — as `table` (QuoteIdent) and its
// reference spelling `alias` (AliasIdent). It is referenced by its own name, and every reference is spelled through
// AliasIdent, so past the dialect's bound the table is given that spelling as its alias: otherwise `t.col` names a
// table the statement never had (a correlated EXISTS under a DELETE of the recalculation marks qualifies the marks
// by their table).
static ibString ibTableAsReferenced(const ibString& table, const ibString& alias)
{
	return alias == table ? table : table + ibT(" AS ") + alias;
}

ibString ibQueryRenderer::BinOpText(ibQueryBinOp op)
{
	switch (op) {
	case ibQueryBinOp::Add:    return ibT("+");
	case ibQueryBinOp::Concat: return ibT("||");   // string addition; see ibQueryBinOp::Concat
	case ibQueryBinOp::Sub:    return ibT("-");
	case ibQueryBinOp::Mul: return ibT("*");
	case ibQueryBinOp::Div: return ibT("/");
	case ibQueryBinOp::Mod: return ibT("%");   // the renderer spells it through the dialect (m_modulo)
	case ibQueryBinOp::Eq:  return ibT("=");
	case ibQueryBinOp::Ne:  return ibT("<>");
	case ibQueryBinOp::Lt:  return ibT("<");
	case ibQueryBinOp::Le:  return ibT("<=");
	case ibQueryBinOp::Gt:   return ibT(">");
	case ibQueryBinOp::Ge:   return ibT(">=");
	case ibQueryBinOp::Like: return ibT("LIKE");
	case ibQueryBinOp::And:  return ibT("AND");
	case ibQueryBinOp::Or:   return ibT("OR");
	}
	return ibT("=");
}

ibString ibQueryRenderer::JoinTypeText(ibQueryJoinType type)
{
	switch (type) {
	case ibQueryJoinType::Inner: return ibT("INNER JOIN");
	case ibQueryJoinType::Left:  return ibT("LEFT JOIN");
	case ibQueryJoinType::Right: return ibT("RIGHT JOIN");
	case ibQueryJoinType::Full:  return ibT("FULL OUTER JOIN");  // gated by m_features.m_fullOuterJoin; emulation later
	}
	return ibT("INNER JOIN");
}

// FROM source — a Scan (table name) or a Join-tree (rendered recursively). The
// ON predicate's bind params are pushed here, before the WHERE's, matching
// their left-to-right position in the finished SQL.
ibString ibQueryRenderer::RenderSource(const ibQueryRelPtr& rel)
{
	if (rel == nullptr) return ibString();

	switch (rel->m_kind) {
	case ibQueryRelKind::Scan: {
		const ibString name = RelationName(rel->m_table);
		return rel->m_alias.empty()
			? ibTableAsReferenced(QuoteIdent(name), AliasIdent(name))
			: QuoteIdent(name) + ibT(" AS ") + AliasIdent(rel->m_alias);
	}
	case ibQueryRelKind::Subquery:
		// ( SELECT ... ) AS alias — the inner relation renders its own SELECT, its
		// bind params landing in the plan at the FROM position (before the WHERE).
		return ibT("(") + RenderSelect(rel->m_input) + ibT(") AS ") + AliasIdent(rel->m_alias);
	case ibQueryRelKind::Join: {
		// Same operand-sequencing rule as BinOp: RenderSource / RenderExpr push
		// bind params as a side effect, so left source → right source → ON
		// predicate must be rendered in that order (operator+ does not sequence
		// its operands; MSVC evaluates right-to-left). Otherwise nested-join ON
		// params land in the plan out of placeholder order.
		const ibString left  = RenderSource(rel->m_input);
		const ibString right = RenderSource(rel->m_right);
		const ibString on    = RenderExpr(rel->m_joinPredicate);
		return left + ibT(" ") + JoinTypeText(rel->m_joinType) + ibT(" ")
		     + right + ibT(" ON ") + on;
	}
	default:
		// A wrapping rel (Filter/Project/...) is never a FROM source in
		// well-formed IR; fall through to its input defensively.
		return RenderSource(rel->m_input);
	}
}

// ==========================================================================
// DDL
// ==========================================================================

ibString ibQueryRenderer::RenderDDL(const ibDdlStatement& ddl)
{
	switch (ddl.m_kind) {
	case ibDdlKind::CreateTable: {
		// A TEMPORARY table substitutes the driver's temp CREATE prefix (from the L1 temp dialect,
		// supplied on the DDL) for "CREATE TABLE" and appends its suffix (ON COMMIT … / none).
		ibString sql = (ddl.m_temporary && !ddl.m_createPrefix.empty())
		             ? ddl.m_createPrefix + ibT(" ")
		             : ibString(ibT("CREATE TABLE "));
		if (ddl.m_ifNotExists) sql += ibT("IF NOT EXISTS ");
		sql += QuoteIdent(ddl.m_table) + ibT(" (");
		// Two columns both marked PRIMARY KEY are one key, not two. A column-level PRIMARY KEY
		// on each is illegal; the key is named once, after the columns.
		int primaryKeys = 0;
		for (const ibDdlColumn& col : ddl.m_columns)
			if (col.m_primaryKey) ++primaryKeys;
		const bool compositeKey = primaryKeys > 1;
		for (size_t i = 0; i < ddl.m_columns.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += RenderColumn(ddl.m_columns[i], !compositeKey);
		}
		if (compositeKey) {
			sql += ibT(", PRIMARY KEY (");
			bool firstKey = true;
			for (const ibDdlColumn& col : ddl.m_columns) {
				if (!col.m_primaryKey) continue;
				if (!firstKey) sql += ibT(", ");
				sql += QuoteIdent(col.m_name);
				firstKey = false;
			}
			sql += ibT(")");
		}
		sql += ibT(")");
		if (ddl.m_temporary && !ddl.m_createSuffix.empty())
			sql += ddl.m_createSuffix;
		return sql;
	}
	case ibDdlKind::DropTable: {
		ibString sql = ibT("DROP TABLE ");
		if (ddl.m_ifExists) sql += ibT("IF EXISTS ");
		sql += QuoteIdent(ddl.m_table);
		return sql;
	}
	case ibDdlKind::AddColumn: {
		ibString sql = ibT("ALTER TABLE ") + QuoteIdent(ddl.m_table) + ibT(" ADD ");
		if (!ddl.m_columns.empty()) sql += RenderColumn(ddl.m_columns[0]);
		return sql;
	}
	case ibDdlKind::DropColumn: {
		ibString sql = ibT("ALTER TABLE ") + QuoteIdent(ddl.m_table) + ibT(" ") + m_dialect.m_dropColumnClause;
		if (!ddl.m_columns.empty()) sql += QuoteIdent(ddl.m_columns[0].m_name);
		return sql;
	}
	case ibDdlKind::AlterTable: {
		// One ALTER folding every coalesced clause: ALTER TABLE t ADD c1, ADD c2, DROP COLUMN c3.
		ibString sql = ibT("ALTER TABLE ") + QuoteIdent(ddl.m_table) + ibT(" ");
		for (size_t i = 0; i < ddl.m_alterClauses.size(); ++i) {
			if (i) sql += ibT(", ");
			const ibAlterClause& clause = ddl.m_alterClauses[i];
			if (clause.m_op == ibAlterOp::Add)
				sql += ibT("ADD ") + RenderColumn(clause.m_column);
			else
				sql += m_dialect.m_dropColumnClause + QuoteIdent(clause.m_column.m_name);
		}
		return sql;
	}
	case ibDdlKind::AlterColumn: {
		// SQLite's (empty) template => throw: it cannot change a column type in place.
		if (m_dialect.m_alterColumnTemplate.empty())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("This database cannot change a column's type in place (a table rebuild is required)"));
		if (ddl.m_columns.empty())
			return ibString();
		ibString sql = m_dialect.m_alterColumnTemplate;
		sql.Replace(ibT("{table}"),  QuoteIdent(ddl.m_table));
		sql.Replace(ibT("{column}"), QuoteIdent(ddl.m_columns[0].m_name));
		// A string keeps its order through a change of type — said where the dialect's template has room for it,
		// {collate}: PostgreSQL gives a column the new type's default otherwise, and Firebird keeps the column's own and
		// refuses COLLATE there ("Token unknown", measured 2026-12-02: a length changed, the apply rolled back), so its
		// template has none.
		const ibColumnType& type = ddl.m_columns[0].m_type;
		const bool text = type.m_kind == ibCanonicalKind::String || type.m_kind == ibCanonicalKind::Text;
		sql.Replace(ibT("{type}"),    MapType(type));
		sql.Replace(ibT("{collate}"), text ? m_dialect.m_stringCollateClause : ibString());
		// …and the new type's default, given first where a dialect's template has room for it, {default}: Firebird keeps
		// the column's own through TYPE and reads it as the new type when the change commits — a date-and-time's
		// '0001-01-01 00:00:00' as a DATE is "conversion error from string" (#909, measured 2026-12-21 on Firebird 5:
		// with SET DEFAULT first in the same ALTER the change commits, and back to TIMESTAMP too). Given only when its text
		// as the new type is not its text as the old one (m_columns[1], where the alter carries it): a field changed in place
		// keeps its kind — another kind is another field, `_D`, `_S` — so the text moves with a date's precision alone. A
		// string made longer keeps its '' and is given none: Firebird refuses SET DEFAULT on it in that ALTER ("text
		// subtype 512 not located", CI 2026-12-21, FirebirdCodeLength).
		const ibDdlColumn& column = ddl.m_columns[0];
		const ibString given = column.m_default ? ibSqlOfValue(*column.m_default, type, m_dialect) : ibString();
		const bool moved = column.m_default
			&& (ddl.m_columns.size() < 2 || ibSqlOfValue(*column.m_default, ddl.m_columns[1].m_type, m_dialect) != given);
		sql.Replace(ibT("{default}"), moved
			? ibT("ALTER COLUMN ") + QuoteIdent(column.m_name) + ibT(" SET DEFAULT ") + given + ibT(", ")
			: ibString());
		return sql;
	}
	case ibDdlKind::RenameColumn: {
		if (ddl.m_columns.size() < 2)
			return ibString();
		ibString sql = m_dialect.m_renameColumnTemplate;
		sql.Replace(ibT("{table}"),  QuoteIdent(ddl.m_table));
		sql.Replace(ibT("{column}"), QuoteIdent(ddl.m_columns[0].m_name));
		sql.Replace(ibT("{name}"),   QuoteIdent(ddl.m_columns[1].m_name));
		return sql;
	}
	case ibDdlKind::CreateIndex: {
		// A descending twin exists only where the engine needs one (m_descendingIndexWord): elsewhere it renders
		// empty, and its DROP below does the same, so it is never made and never missed.
		if (ddl.m_descending && m_dialect.m_descendingIndexWord.empty())
			return ibString();
		ibString sql = ddl.m_unique ? ibT("CREATE UNIQUE ") : ibT("CREATE ");
		if (ddl.m_descending)
			sql += m_dialect.m_descendingIndexWord + ibT(" ");
		sql += ibT("INDEX ") + QuoteIdent(ddl.m_indexName) + ibT(" ON ") + QuoteIdent(ddl.m_table) + ibT(" (");
		for (size_t i = 0; i < ddl.m_indexColumns.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += QuoteIdent(ddl.m_indexColumns[i]);
		}
		sql += ibT(")");
		return sql;
	}
	case ibDdlKind::DropIndex: {
		if (ddl.m_descending && m_dialect.m_descendingIndexWord.empty())
			return ibString();   // the twin this engine never made
		ibString sql = ibT("DROP INDEX ") + QuoteIdent(ddl.m_indexName);
		if (m_dialect.m_dropIndexNeedsTable && !ddl.m_table.empty())
			sql += ibT(" ON ") + QuoteIdent(ddl.m_table);
		return sql;
	}
	case ibDdlKind::Analyze: {
		// Refresh optimiser stats: `<prefix> <table>`. A driver with no ANALYZE (empty prefix —
		// e.g. Firebird) renders empty and Execute no-ops.
		if (m_dialect.m_analyzePrefix.empty())
			return ibString();
		return m_dialect.m_analyzePrefix + ibT(" ") + QuoteIdent(ddl.m_table);
	}
	}
	return ibString();
}

ibString ibQueryRenderer::RenderColumn(const ibDdlColumn& col, bool inlinePrimaryKey)
{
	ibString s = QuoteIdent(col.m_name) + ibT(" ") + MapType(col.m_type);
	if (col.m_default) s += ibT(" DEFAULT ") + ibSqlOfValue(*col.m_default, col.m_type, m_dialect);   // before NOT NULL ("INTEGER DEFAULT 0 NOT NULL")
	if (inlinePrimaryKey && col.m_primaryKey) s += ibT(" PRIMARY KEY");   // implies NOT NULL
	else if (col.m_notNull || col.m_primaryKey) s += ibT(" NOT NULL");
	// …and a string's order LAST: Firebird takes COLLATE only after the constraints, PostgreSQL and SQLite anywhere among them.
	if (col.m_type.m_kind == ibCanonicalKind::String || col.m_type.m_kind == ibCanonicalKind::Text)
		s += m_dialect.m_stringCollateClause;
	return s;
}

ibString ibQueryRenderer::MapType(const ibColumnType& type) const
{
	return ibMapColumnType(m_dialect, type);
}

// THE ONE OVER (…) — see the header for why it is reachable rather than private (same reason as the
// type map below: L2-2 holds a dictionary, not a builder).
//
// Operands arrive FINISHED. This function owns the clause: the keywords, their order, the frame,
// and the refusal — and nothing about how a column or an expression is spelled, which is what lets
// the IR renderer and the view generator share it while quoting identifiers differently.
ibString ibRenderOverClause(const ibDialectDictionary& dialect,
                            const std::vector<ibString>& partitionBy,
                            const std::vector<ibString>& orderBy,
                            ibQueryFrame frame)
{
	if (!dialect.m_features.m_window)
		// Refuse loudly, the way an unsupported RETURNING does. The alternatives all LOOK like
		// success: emulate with a correlated subquery and a report silently goes quadratic; drop the
		// window and the figures are wrong while the query still runs.
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
			_("The database engine has no window functions"));

	ibString sql = ibT(" OVER (");

	if (!partitionBy.empty()) {
		sql += ibT("PARTITION BY ");
		for (size_t i = 0; i < partitionBy.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += partitionBy[i];
		}
	}

	if (!orderBy.empty()) {
		if (!partitionBy.empty()) sql += ibT(" ");
		sql += ibT("ORDER BY ");
		for (size_t i = 0; i < orderBy.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += orderBy[i];
		}
	}

	// The frame is written out in full on every engine. Firebird 4+, PostgreSQL and SQLite 3.25+ all
	// accept both spellings, so there is nothing to negotiate here — and writing it is the entire
	// point: an omitted frame means whatever each engine decides it means.
	//
	// A frame needs an ORDER BY to be about anything; asked for without one, it is dropped rather
	// than rendered into `RANGE … CURRENT ROW` over an unordered partition, which some engines
	// reject and others read as the whole partition. Not the rows BEFORE the current one, though:
	// dropped, that frame is the whole partition, the current row in it — a different figure that
	// runs as if it were right. So it is refused, the way a missing window is above.
	if (orderBy.empty() && frame == ibQueryFrame::RowsBeforeCurrent)
		ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
			_("The rows before the current one need an order to be counted in"));
	if (!orderBy.empty()) {
		switch (frame) {
		case ibQueryFrame::RangeThroughPeers:
			sql += ibT(" RANGE BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW");
			break;
		case ibQueryFrame::RowsThroughCurrent:
			sql += ibT(" ROWS BETWEEN UNBOUNDED PRECEDING AND CURRENT ROW");
			break;
		case ibQueryFrame::RowsBeforeCurrent:
			sql += ibT(" ROWS BETWEEN UNBOUNDED PRECEDING AND 1 PRECEDING");
			break;
		case ibQueryFrame::NoFrame:
			break;
		}
	}

	sql += ibT(")");
	return sql;
}

// THE SAME MAP, REACHABLE. It was a private method, and the second caller that needs it — the view
// renderer at L2-2 — cannot be a renderer: it holds a dictionary, not a builder. A copy of the
// switch there would be a second place where a canonical type turns into SQL, which is the one
// thing this table exists to prevent.
ibString ibMapColumnType(const ibDialectDictionary& dialect, const ibColumnType& type)
{
	switch (type.m_kind) {
	case ibCanonicalKind::Boolean: return dialect.m_typeBoolean;
	case ibCanonicalKind::Integer: return dialect.m_typeInteger;
	case ibCanonicalKind::BigInt:  return dialect.m_typeBigInt;
	case ibCanonicalKind::Blob:    return dialect.m_typeBlob;
	case ibCanonicalKind::Guid:    return dialect.m_typeGuid;
	case ibCanonicalKind::Binary:
		// PG's BYTEA carries no length — render the pattern verbatim when it has no %d.
		return dialect.m_typeBinaryPattern.Contains(ibT("%"))
		     ? ibString::Format(dialect.m_typeBinaryPattern, type.m_length > 0 ? type.m_length : 16)
		     : dialect.m_typeBinaryPattern;
	case ibCanonicalKind::Date:
		switch (type.m_datePrec) {
		case ibDatePrec::Date:     return dialect.m_typeDateOnly;
		case ibDatePrec::Time:     return dialect.m_typeTime;
		case ibDatePrec::DateTime: return dialect.m_typeDate;
		}
		return dialect.m_typeDate;
	case ibCanonicalKind::String:
		return ibString::Format(type.m_fixed ? dialect.m_typeCharPattern : dialect.m_typeStringPattern,
		                        type.m_length > 0 ? type.m_length : 255);
	case ibCanonicalKind::Text:    return dialect.m_typeText;
	case ibCanonicalKind::Number:
		return ibString::Format(dialect.m_typeNumberPattern,
		                        type.m_precision > 0 ? type.m_precision : 18, type.m_scale);
	}
	return dialect.m_typeInteger;
}

// ==========================================================================
// DML
// ==========================================================================

ibRenderedQuery ibQueryRenderer::RenderDML(const ibDmlStatement& dml)
{
	m_out = ibRenderedQuery{};
	m_paramPos = 0;

	ibString sql;

	switch (dml.m_kind) {
	case ibDmlKind::Insert: {
		// INSERT … SELECT — the row source is a relation tree (RenderSelect pushes any of its binds
		// in placeholder order). Standard SQL, identical on every driver.
		if (dml.m_selectSource) {
			sql = ibT("INSERT INTO ") + QuoteIdent(dml.m_table);
			if (!dml.m_insertColumns.empty()) {
				sql += ibT(" (");
				for (size_t i = 0; i < dml.m_insertColumns.size(); ++i) {
					if (i) sql += ibT(", ");
					sql += QuoteIdent(dml.m_insertColumns[i]);
				}
				sql += ibT(")");
			}
			sql += ibT(" ") + RenderSelect(dml.m_selectSource);
			break;
		}
		// SEVERAL ROWS ON AN ENGINE THAT HAS NO MULTI-ROW VALUES — the same rows, a different spelling.
		//
		// Firebird has no `VALUES (…), (…)` at ANY version, so the rows go out as a UNION ALL of
		// one-row SELECTs, which it does have. The FROM comes from the same m_selectFromDual the
		// source-less SELECT already uses (FB "RDB$DATABASE", nothing on PG / SQLite).
		//
		// The caller said m_extraRows either way. Which form carries them is L2's business — that is
		// the whole reason a caller may batch without knowing which engine it is talking to, and why
		// this is a second SPELLING rather than a second mechanism.
		if (!dml.m_extraRows.empty() && !m_dialect.m_features.m_multiRowValues) {
			const ibString fromDual = m_dialect.m_selectFromDual.empty()
				? ibString() : (ibT(" FROM ") + m_dialect.m_selectFromDual);

			// A SELECT list types itself, so a placeholder in one cannot take its type from the
			// column it is going into the way a VALUES list's does. Engines that need to be told
			// say so through m_batchInsertCast; the rest leave it empty and pay nothing. The
			// column comes from m_assignments — every row is IN THE SAME COLUMN ORDER, which is
			// what m_extraRows means.
			const auto value = [&](const ibQueryExprPtr& expr, size_t col) {
				const ibString rendered = RenderExpr(expr);   // pushes a bind param — call ONCE
				if (m_dialect.m_batchInsertCast.empty() || col >= dml.m_assignments.size())
					return rendered;
				ibString cast = m_dialect.m_batchInsertCast;
				cast.Replace(ibT("{value}"),  rendered);
				cast.Replace(ibT("{table}"),  QuoteIdent(dml.m_table));
				cast.Replace(ibT("{column}"), QuoteIdent(dml.m_assignments[col].m_column));
				return cast;
			};

			sql = ibT("INSERT INTO ") + QuoteIdent(dml.m_table) + ibT(" (");
			for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
				if (i) sql += ibT(", ");
				sql += QuoteIdent(dml.m_assignments[i].m_column);
			}
			sql += ibT(") SELECT ");
			for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
				if (i) sql += ibT(", ");
				sql += value(dml.m_assignments[i].m_value, i);
			}
			sql += fromDual;
			for (const std::vector<ibQueryExprPtr>& row : dml.m_extraRows) {
				sql += ibT(" UNION ALL SELECT ");
				for (size_t i = 0; i < row.size(); ++i) {
					if (i) sql += ibT(", ");
					sql += value(row[i], i);   // binds push after the prior rows' — placeholder order holds
				}
				sql += fromDual;
			}
			break;
		}

		sql = ibT("INSERT INTO ") + QuoteIdent(dml.m_table) + ibT(" (");
		for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += QuoteIdent(dml.m_assignments[i].m_column);
		}
		sql += ibT(") VALUES (");
		for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += RenderExpr(dml.m_assignments[i].m_value);   // pushes a bind param
		}
		sql += ibT(")");
		// Multi-row INSERT — each extra row appends ", (v0, v1, ...)" in the same column order; its
		// binds push after the prior rows', so the plan stays in placeholder order.
		for (const std::vector<ibQueryExprPtr>& row : dml.m_extraRows) {
			sql += ibT(", (");
			for (size_t i = 0; i < row.size(); ++i) {
				if (i) sql += ibT(", ");
				sql += RenderExpr(row[i]);
			}
			sql += ibT(")");
		}
		break;
	}
	case ibDmlKind::Update: {
		sql = ibT("UPDATE ") + ibTableAsReferenced(QuoteIdent(dml.m_table), AliasIdent(dml.m_table)) + ibT(" SET ");
		for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += QuoteIdent(dml.m_assignments[i].m_column)
			     + ibT(" = ") + RenderExpr(dml.m_assignments[i].m_value);
		}
		if (dml.m_where)
			sql += ibT(" WHERE ") + RenderExpr(dml.m_where);
		break;
	}
	case ibDmlKind::Delete: {
		sql = ibT("DELETE FROM ") + ibTableAsReferenced(QuoteIdent(dml.m_table), AliasIdent(dml.m_table));
		if (dml.m_where)
			sql += ibT(" WHERE ") + RenderExpr(dml.m_where);
		break;
	}
	case ibDmlKind::Upsert: {
		// Build the parts, then fill the dialect's UPSERT template. The renderer
		// holds NO per-DBMS spelling — that lives entirely in m_upsertTemplate /
		// m_upsertUpdateItem (dialectDictionary.h). Only {values} pushes bind
		// params, rendered here in column order, so the plan matches the text.
		auto isMatchKey = [&](const ibString& col) {
			for (const ibString& k : dml.m_matchKeys) if (k == col) return true;
			return false;
		};

		ibString columns, values;
		for (size_t i = 0; i < dml.m_assignments.size(); ++i) {
			const ibString sep = i ? ibT(", ") : ibT("");
			columns += sep + QuoteIdent(dml.m_assignments[i].m_column);
			values  += sep + RenderExpr(dml.m_assignments[i].m_value);   // pushes a bind param
		}

		// 🛑 AN UPSERT WITH NO KEY IS NOT AN UPSERT. Every dialect's template puts the key columns
		// in parentheses — MATCHING (…), ON CONFLICT (…) — so an empty list renders as `MATCHING ()`
		// and the database rejects it: Firebird answers "Token unknown - line 1, column 335, )",
		// a message that names a character position in generated text nobody has in front of them.
		//
		// The renderer is the one place that KNOWS the statement is meaningless before it is sent,
		// and it was sending it anyway. Refused here, in the platform's own words, naming the
		// table — which points at the CALLER that failed to say what identifies a row, instead of
		// leaving a person to count columns in a string.
		//
		// ⚠ Not defaulting to "all columns" or falling back to a plain INSERT: both would write
		// something, and an upsert whose identity was never stated has no correct behaviour to
		// guess at. Silence here would be a duplicate row nobody notices.
		if (dml.m_matchKeys.empty())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				ibString::Format(
					_("An upsert into '%s' names no key columns, so there is nothing to match a "
					  "row by. Whatever built this statement did not say what identifies a row."),
					dml.m_table));

		ibString keys;
		for (size_t i = 0; i < dml.m_matchKeys.size(); ++i)
			keys += (i ? ibT(", ") : ibT("")) + QuoteIdent(dml.m_matchKeys[i]);

		// {update}: m_upsertUpdateItem per non-key column (empty for FB MATCHING).
		ibString update;
		if (!m_dialect.m_upsertUpdateItem.empty()) {
			for (const ibDmlAssign& a : dml.m_assignments) {
				if (isMatchKey(a.m_column)) continue;   // PK is the identity, never updated
				ibString item = m_dialect.m_upsertUpdateItem;
				item.Replace(ibT("{col}"), QuoteIdent(a.m_column));
				if (!update.empty()) update += ibT(", ");
				update += item;
			}
		}

		sql = m_dialect.m_upsertTemplate;
		sql.Replace(ibT("{table}"),   QuoteIdent(dml.m_table));
		sql.Replace(ibT("{columns}"), columns);
		sql.Replace(ibT("{values}"),  values);
		sql.Replace(ibT("{keys}"),    keys);
		sql.Replace(ibT("{update}"),  update);
		break;
	}
	}

	// RETURNING — appended last, after every kind, because that is where all three dialects
	// that have it put the clause. A driver without one throws instead of emulating: the
	// stand-in (write, then SELECT) loses the atomicity that is the whole reason to ask.
	if (!dml.m_returning.empty()) {
		if (m_dialect.m_returningClause.IsEmpty())
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::UnsupportedNode,
				_("This database has no RETURNING clause, and emulating it would not be atomic."));

		sql += ibT(" ") + m_dialect.m_returningClause + ibT(" ");
		for (size_t i = 0; i < dml.m_returning.size(); ++i) {
			if (i) sql += ibT(", ");
			sql += QuoteIdent(dml.m_returning[i]);
		}
	}

	m_out.m_sql = sql;
	// The WRITE side, said the same way as the read (above): one line per statement, values left out
	// unless asked.
	ibJournalInfo(ibT("query.sql"), ibT("%s   %s"), m_out.m_sql, ibJournalOfParams(m_out.m_params));
	return m_out;
}

// ==========================================================================
// ibQueryStatement (merged from queryStatement.cpp)
// ==========================================================================
ibQueryStatement::ibQueryStatement(Kind kind, const ibString& table, std::vector<ibString> columns,
                                   std::vector<ibString> matchKeys, ibDatabaseConnectionHolder* holder)
	: m_kind(kind), m_table(table), m_columns(std::move(columns)),
	  m_matchKeys(std::move(matchKeys)), m_values(m_columns.size()), m_holder(holder)
{
}

void ibQueryStatement::Put(int position, ibQueryExprPtr expr)
{
	if (position >= 1 && position <= static_cast<int>(m_values.size()))
		m_values[position - 1] = std::move(expr);
}

// Every bind becomes a bound value node — never inlined, never executed here.
void ibQueryStatement::SetParamInt(int p, int v)                  { Put(p, ibConst(ibValue(ibNumber(v)))); }
void ibQueryStatement::SetParamDouble(int p, double v)            { Put(p, ibConst(ibValue(v))); }
void ibQueryStatement::SetParamNumber(int p, const ibNumber& v)   { Put(p, ibConst(ibValue(v))); }
void ibQueryStatement::SetParamString(int p, const ibString& v)   { Put(p, ibConst(ibValue(ibString(v)))); }   // one more owner of the text
void ibQueryStatement::SetParamNull(int p)                        { Put(p, ibConst(ibValue())); }
void ibQueryStatement::SetParamBlob(int p, const void* d, long n) { Put(p, ibConstBlob(d, static_cast<size_t>(n))); }
void ibQueryStatement::SetParamDate(int p, const ibDateTime& v)   { Put(p, ibConst(ibValue(v))); }
void ibQueryStatement::SetParamBool(int p, bool v)                { Put(p, ibConst(ibValue(v))); }

// The one bind that is not a constant: `col = col + <delta>`, evaluated by the DB. The column name
// comes from the bind position — m_columns is the bind order — so the caller supplies only the delta.
void ibQueryStatement::SetParamAccumulate(int p, const ibNumber& delta)
{
	if (p < 1 || p > static_cast<int>(m_columns.size()))
		return;
	// NULL-safe on the stored side: `NULL + delta` is NULL, and the addition vanished (a figure column added to
	// a table that already had rows — measured 2026-09-17 when the totals fold moved a quantity into such a row).
	Put(p, ibBinOp(ibQueryBinOp::Add,
		ibFunc(ibT("COALESCE"), { ibCol(m_columns[p - 1]), ibConst(ibValue(ibNumber())) }),
		ibConst(ibValue(delta))));
}

ibDmlStatement ibQueryStatement::BuildDml() const
{
	if (m_kind == Kind::Delete) {
		// DELETE ... WHERE col0 = v0 AND col1 = v1 ... (composite key). A column
		// with no bound value contributes nothing — never deletes by NULL.
		ibQueryExprPtr pred;
		for (size_t i = 0; i < m_columns.size(); ++i) {
			if (!m_values[i]) continue;
			ibQueryExprPtr eq = ibBinOp(ibQueryBinOp::Eq, ibCol(m_columns[i]), m_values[i]);
			pred = pred ? ibBinOp(ibQueryBinOp::And, pred, eq) : eq;
		}
		return ibDelete(m_table, pred);
	}

	if (m_kind == Kind::Update) {
		// UPDATE table SET <non-key cols> WHERE <key cols = value> [AND <extra predicate>]. A match-key
		// column identifies the row (WHERE); every other column is a SET assignment. The extra predicate
		// (RLS) is AND-folded in, so a restricted save that may not touch the row matches 0 rows.
		auto isMatchKey = [&](const ibString& col) {
			for (const ibString& k : m_matchKeys) if (k == col) return true;
			return false;
		};
		std::vector<ibDmlAssign> setAssigns;
		ibQueryExprPtr where;
		for (size_t i = 0; i < m_columns.size(); ++i) {
			const ibQueryExprPtr val = m_values[i] ? m_values[i] : ibConst(ibValue());
			if (isMatchKey(m_columns[i])) {
				ibQueryExprPtr eq = ibBinOp(ibQueryBinOp::Eq, ibCol(m_columns[i]), val);
				where = where ? ibBinOp(ibQueryBinOp::And, where, eq) : eq;
			}
			else
				setAssigns.push_back({ m_columns[i], val });
		}
		if (m_wherePredicate)
			where = where ? ibBinOp(ibQueryBinOp::And, where, m_wherePredicate) : m_wherePredicate;
		return ibUpdate(m_table, std::move(setAssigns), where);
	}

	std::vector<ibDmlAssign> assigns;
	assigns.reserve(m_columns.size());
	for (size_t i = 0; i < m_columns.size(); ++i)
		assigns.push_back({ m_columns[i], m_values[i] ? m_values[i] : ibConst(ibValue()) });

	return (m_kind == Kind::Upsert)
		? ibUpsert(m_table, std::move(assigns), m_matchKeys)
		: ibInsert(m_table, std::move(assigns));
}

int ibQueryStatement::RunQuery()
{
	// Default door (null holder) resolves to the session holder, so the write
	// joins any open document-save TX — same as the legacy ses_query path.
	if (m_holder != nullptr) {
		ibDatabaseQueryBuilder q(m_holder);
		return q.Execute(BuildDml());
	}
	ibDatabaseQueryBuilder q;
	return q.Execute(BuildDml());
}

ibDatabaseResultSet* ibQueryStatement::RunQueryWithResults()
{
	RunQuery();
	return nullptr;
}

// ==========================================================================
// ibBatchInsert
// ==========================================================================

// CHUNKED where the rows go as one statement, because one statement is not the same as one good statement. A
// thousand-row VALUES list (or its UNION ALL twin) is a very large parse tree and a very long statement text,
// and past some width the parse costs more than the round trips it saves. The temp-table manager settled on 50
// for the same reason, and a register row is wider than a temp row — several physical fields per logical
// column — so this stays in the same neighbourhood rather than inventing a second number.
static constexpr size_t kRowsPerStatement = 50;

ibBatchInsert::ibBatchInsert(const ibString& table, std::vector<ibString> columns, ibDatabaseConnectionHolder* holder)
	: ibQueryStatement(Kind::Insert, table, std::move(columns), {}, holder), m_scope(holder), m_held(ibDmlKind::Insert)
{
	const std::shared_ptr<ibDatabaseLayer>& conn = m_scope.shared();
	if (!conn)
		ibBackendSessionException::Throw(ibBackendSessionException::Kind::NoConnection,
			_("Query layer could not obtain a database connection from the holder."));

	const ibDialectDictionary& dialect = conn->GetDialect();
	const bool interprets = dialect.m_features.m_inMemory;
	if (interprets || (!dialect.m_features.m_multiRowValues && dialect.m_features.m_batchByReexecution)) {
		// The one-row INSERT, every value a placeholder — the text Execute's per-row form runs, rendered the
		// same way (a constant renders as a placeholder), and journalled once. A base in memory prepares nothing
		// from it: it is the text a measurement names the rows by.
		ibDmlStatement one(ibDmlKind::Insert);
		one.m_table = m_table;
		for (const ibString& column : m_columns)
			one.m_assignments.push_back(ibDmlAssign{ column, ibConst(ibValue()) });
		ibQueryRenderer renderer(dialect);
		const ibRenderedQuery rendered = renderer.RenderDML(one);
		m_preparedSql = rendered.m_sql;
		if (interprets) {
			m_cells = std::make_unique<ibMemoryTable>();
			m_cells->m_fields = m_columns;
			m_cells->m_rows.GetWriteRows().emplace_back(m_columns.size());
			return;
		}
		m_prepared = std::make_unique<ibStatementGuard>(conn, conn->PrepareStatement(ibT("%s"), rendered.m_sql));   // data, not a format
		if (!*m_prepared)
			ibBackendQueryException::Throw(ibBackendQueryException::Kind::TranslationFailure,
				ibString::Format(_("Query layer failed to prepare statement: %s"), rendered.m_sql));
		m_bound.assign(m_columns.size(), false);
	}
	else
		m_held.m_table = m_table;
}

ibBatchInsert::~ibBatchInsert() = default;

void ibBatchInsert::Bound(int p)
{
	if (p >= 1 && static_cast<size_t>(p) <= m_bound.size())
		m_bound[p - 1] = true;
}

// The row being bound (the last of `cells`) and the 0-based field a 1-based position names — as ibQueryStatement::Put
// puts a value's node; a position past the row is nobody's (the row's Set lets it be).
static ibMemoryRow& ibBoundRow(ibMemoryTable& cells)
{
	return cells.m_rows.GetWriteRows().back();
}
static size_t ibFieldOf(int position)
{
	return position >= 1 ? static_cast<size_t>(position) - 1 : static_cast<size_t>(-1);
}

// Into the row of a base in memory — the value's bytes written where the row is, no cell of its own made first — or into
// the prepared INSERT where there is one, else captured as any template's value is.
void ibBatchInsert::SetParamInt(int p, int v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), ibNumber(v));
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamInt(p, v); }
	else                 ibQueryStatement::SetParamInt(p, v);
}
void ibBatchInsert::SetParamDouble(int p, double v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), ibNumber(v));
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamNumber(p, ibNumber(v)); }
	else                 ibQueryStatement::SetParamDouble(p, v);
}
void ibBatchInsert::SetParamNumber(int p, const ibNumber& v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), v);
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamNumber(p, v); }
	else                 ibQueryStatement::SetParamNumber(p, v);
}
void ibBatchInsert::SetParamString(int p, const ibString& v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), v);
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamString(p, v); }
	else                 ibQueryStatement::SetParamString(p, v);
}
void ibBatchInsert::SetParamNull(int p)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), ibMemoryCell());
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamNull(p); }
	else                 ibQueryStatement::SetParamNull(p);
}
void ibBatchInsert::SetParamDate(int p, const ibDateTime& v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), v);
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamDate(p, v); }
	else                 ibQueryStatement::SetParamDate(p, v);
}
void ibBatchInsert::SetParamBool(int p, bool v)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), v);
	else if (m_prepared) { Bound(p); (*m_prepared)->SetParamBool(p, v); }
	else                 ibQueryStatement::SetParamBool(p, v);
}
void ibBatchInsert::SetParamBlob(int p, const void* d, long n)
{
	if (m_cells)         ibBoundRow(*m_cells).Set(ibFieldOf(p), d, n > 0 ? static_cast<size_t>(n) : 0);
	else if (!m_prepared) ibQueryStatement::SetParamBlob(p, d, n);
	else if (n > 0)      { Bound(p); (*m_prepared)->SetParamBlob(p, d, n); }
	else                 { Bound(p); (*m_prepared)->SetParamNull(p); }   // an empty blob is no value, as in a plan
}

int ibBatchInsert::RunQuery()
{
	if (m_cells) {
		// The row is bound — a field it left unbound is NULL, as a fresh row's cells are — and the next one begun, with
		// the room this one took: the rows of one batch are rows of one table.
		std::vector<ibMemoryRow>& rows = m_cells->m_rows.GetWriteRows();
		const size_t room = rows.back().Weight();
		rows.emplace_back(m_columns.size(), room);
		return m_cells->m_rows.size() - 1 >= kRowsPerStatement ? Flush() : 0;
	}

	if (m_prepared) {
		// A position this row left unbound writes NULL, as it does on the other road: the parameter lives on for
		// the statement's next rows, and would carry the row before's value into this one.
		for (size_t i = 0; i < m_bound.size(); ++i)
			if (!m_bound[i])
				(*m_prepared)->SetParamNull(static_cast<int>(i) + 1);
		m_bound.assign(m_bound.size(), false);
		const ibStatementClock clock;
		const int changed = (*m_prepared)->RunQuery();
		// Its values were bound one by one, past any plan: the run is told without them.
		ibMeasuredWrite(clock, m_scope.shared(), m_preparedSql, m_prepared->get(), changed, {});
		return changed;
	}

	// The row as values, in column order; a field left unbound writes NULL, as the statement template does.
	std::vector<ibQueryExprPtr> values;
	values.reserve(m_columns.size());
	for (const ibQueryExprPtr& value : CapturedValues())
		values.push_back(value ? value : ibConst(ibValue()));
	ClearCaptured();

	if (m_held.m_assignments.empty()) {
		for (size_t i = 0; i < m_columns.size(); ++i)
			m_held.m_assignments.push_back(ibDmlAssign{ m_columns[i], values[i] });
	}
	else
		m_held.m_extraRows.push_back(std::move(values));

	return m_held.m_extraRows.size() + 1 >= kRowsPerStatement ? Flush() : 0;
}

ibDatabaseResultSet* ibBatchInsert::RunQueryWithResults()
{
	RunQuery();
	return nullptr;
}

int ibBatchInsert::Flush()
{
	if (m_cells) {
		if (m_cells->m_rows.size() <= 1)
			return 0;
		// The rows bound go; the one being bound stays.
		ibMemoryTable rows;
		rows.m_fields = m_cells->m_fields;
		rows.m_rows = std::move(m_cells->m_rows);
		std::vector<ibMemoryRow>& bound = rows.m_rows.GetWriteRows();
		m_cells->m_rows.GetWriteRows().push_back(std::move(bound.back()));
		bound.pop_back();

		const std::shared_ptr<ibDatabaseLayer>& conn = m_scope.shared();
		const ibStatementClock clock;
		const int n = ibInterpreterOf(conn)->Insert(m_table, std::move(rows));
		ibMeasuredWrite(clock, conn, [this] { return ibRenderedQuery{ m_preparedSql, {} }; }, n, {});
		return n;
	}

	if (m_held.m_assignments.empty())
		return 0;
	ibDatabaseQueryBuilder q(m_scope.Holder());
	const int n = q.Execute(m_held);
	m_held.m_assignments.clear();
	m_held.m_extraRows.clear();
	return n;
}

// ==========================================================================
// Capability accessors — the dictionary is answered FOR the caller, not handed over
// ==========================================================================
//
// Every one of these was written at a callsite in query/**, as `layer->GetDialect().<field>`. That
// is a tier reading another tier's vocabulary: the field can change shape — a feature that becomes
// two, a template that grows an argument — and the compiler then finds the DEFINITION and not the
// readers. Asked as questions, there is one place to change and the callers keep their own words.

bool ibCanPushRollup(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_features.m_rollup;
}

// DOES IT HAVE `GROUPING(expr)` — asked APART from ROLLUP, because the two are separate facts about
// a dialect and nothing here may assume an engine that folds also has the function. Where the answer
// is no, the fold reads a row's level off its NULL keys instead.
//
// ⚠ It said "Firebird 5 has the one and not the other", and that was wrong in a way worth naming:
// the Firebird driver sets BOTH flags false (PR #9029 adds ROLLUP / CUBE / GROUPING SETS / GROUPING
// together and is still open), and a comment claiming a capability is exactly how a road gets
// declared working without ever executing. Ask the dialect; do not remember what an engine "has".
bool ibCanUseGrouping(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_features.m_grouping;
}

bool ibCanPushWindow(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_features.m_window;
}

bool ibCanUseCte(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_features.m_cte;
}

bool ibCanWalkTree(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_features.m_recursiveCte;
}

int ibExecuteDdl(const std::shared_ptr<ibDatabaseLayer>& layer, const ibDdlStatement& ddl)
{
	// A null connection is a CALLER error, not a road: every caller resolves a channel first. Nothing
	// ran, and 0 says so — this is a guard against a dereference, not a quiet "it worked".
	if (layer == nullptr)
		return 0;

	// ⚠ RunStatement, NOT RunQuery. `RunQuery` is the printf-formatting, ';'-splitting door — right
	// for text DESCRIBED by a format, wrong for text that is already final, which is exactly what a
	// rendered DDL statement is. RenderDDL produces ONE statement, so there is nothing to split, and a
	// '%' reaching a format door is eaten before the server ever sees it. (The same trap the trigger
	// bodies and the period-truncation expressions hit; databaseLayer.h says the rule above
	// RunStatement.) The two doors are indistinguishable on every DDL this renderer can produce today
	// — which is why this is a hazard removed rather than a behaviour changed.
	ibQueryRenderer renderer(layer->GetDialect());
	const ibString sql = renderer.RenderDDL(ddl);

	// ⚠ AN EMPTY RENDER IS A NO-OP, AND IT HAS TO BE SAID HERE. RenderDDL answers with nothing for a
	// statement this dialect has no form for — `AlterColumn` with no column, an `Analyze` on an engine
	// that has none. The old door hid that by accident: `RunQuery` PARSES the text into statements
	// first, and empty text yields none, so nothing ran. `RunStatement` runs what it is given, and an
	// empty command is not a no-op to a driver — Firebird takes it as a statement to prepare.
	if (sql.IsEmpty())
		return 0;

	// The statement as the DATABASE receives it — the last link of the chain the trace follows: which
	// id was minted, what the differ decided about the column that id names, and the exact text that
	// then either succeeded or came back as "column does not exist".

	return layer->RunStatement(sql);
}

bool ibDdlCommitsBeforeData(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_ddlCommitBeforeData;
}

bool ibAlterTableMultiClause(const std::shared_ptr<ibDatabaseLayer>& layer)
{
	return layer != nullptr && layer->GetDialect().m_alterTableMultiClause;
}
