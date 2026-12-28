#include "postgresPreparedStatementWrapper.h"
#include "postgresPreparedStatement.h"
#include "postgresResultSet.h"
#include "postgresDatabaseLayer.h"

#include "backend/databaseLayer/databaseErrorCodes.h"

#include <algorithm> // std::max — the highest `$N` of a statement
#include <atomic>    // the statement-name counter
#include <cstdlib>   // std::strtol — the affected-row count off libpq's ASCII buffer
#include <memory>    // the parameters' arrays, held while they are sent

namespace {

ibString SqlStateOf(ibInterfacePostgres* iface, PGresult* result)
{
	if (iface == nullptr || result == nullptr)
		return ibString();
	const char* state = iface->GetPQresultErrorField()(result, PG_DIAG_SQLSTATE);
	return state != nullptr ? ibString::FromUTF8(state) : ibString();
}

// ⭐ BOTH SPELLINGS OF A PARAMETER — `?`, which TranslateSQL numbers, and `$N`, which this driver's own
// dialect asks the query renderer for (ibParamStyle::DollarN) and which arrives already numbered. Counting
// only `?` gave every rendered statement no parameters at all: SetParam found no statement to hand a value
// to and dropped it, and the server was asked to bind 0 of 1 (2026-10-01, the first application-server run
// on PostgreSQL — "Bind message supplies 0 parameters, but prepared statement requires 1").
//
// ⚠ ONCE A STATEMENT, not once a parameter: a batch's INSERT is tens of thousands of characters with two thousand parameters,
// and each parameter set asked for the count - the text read through two thousand times, more than a second for a hundred
// rows. An unload went into PostgreSQL in 82 s and into a file base in 12 (2026-12-27).
int CalcParameterCount(const ibString& sql)
{
	int nParameterCount = 0;
	int nHighestDollar = 0;   // `$N` may repeat a number; the statement takes as many as the highest one
	bool bInStringLiteral = false;

	unsigned int len = sql.length();

	for (unsigned int i = 0; i < len; i++)
	{
		const ibChar c = sql[i];

		if (ibT('\'') == c) {
			// Signify that we are inside a string literal inside the SQL
			bInStringLiteral = !bInStringLiteral;
		}
		else if ((ibT('?') == c) && !bInStringLiteral) {
			nParameterCount++;
		}
		else if ((ibT('$') == c) && !bInStringLiteral) {
			int nNumber = 0;
			unsigned int j = i + 1;
			for (; j < len; j++) {
				const ibChar d = sql[j];
				if (d < ibT('0') || d > ibT('9'))
					break;
				nNumber = nNumber * 10 + static_cast<int>(d - ibT('0'));
			}
			if (j > i + 1) {          // `$` followed by digits — a placeholder, not a `$` of some other use
				nHighestDollar = std::max(nHighestDollar, nNumber);
				i = j - 1;
			}
		}
	}

	return nParameterCount + nHighestDollar;
}

// ⭐ A NAME NO STATEMENT OF THIS PROCESS HAS HAD — the server keeps a prepared statement for the life of its
// connection unless it is freed, and the pool hands a connection from thread to thread, so a name must never
// come round again. It was ten digits of rand(), whose state the CRT keeps PER THREAD from the same seed: a
// registry thread drew exactly the names the main thread had already prepared on the same connection
// ("prepared statement … already exists", 2026-10-01, the first application-server run on PostgreSQL).
// A counter cannot repeat.
ibString GenerateStatementName()
{
	static std::atomic<unsigned long long> s_counter{ 0 };
	return ibString::Format(ibT("databaselayer_%llu"), ++s_counter);
}

}

ibPreparedStatementPostgresWrapper::ibPreparedStatementPostgresWrapper(ibInterfacePostgres* pInterface, PGconn* pDatabase, const ibString& strSQL)
	: ibDatabaseErrorReporter(), m_sql(ConvertToUnicodeStream(ibPreparedStatementPostgres::TranslateSQL(strSQL))), m_nParameterCount(CalcParameterCount(strSQL))
{
	m_pInterface = pInterface;
	m_pDatabase = pDatabase;
}

ibPreparedStatementPostgresWrapper::~ibPreparedStatementPostgresWrapper()
{
}

// set field
void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, int nValue)
{
	m_Parameters.SetParam(nPosition, nValue);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, double dblValue)
{
	m_Parameters.SetParam(nPosition, dblValue);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, const ibNumber& dblValue)
{
	m_Parameters.SetParam(nPosition, dblValue);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, const ibString& strValue)
{
	m_Parameters.SetParam(nPosition, strValue);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition)
{
	m_Parameters.SetParam(nPosition);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, const void* pData, long nDataLength)
{
	m_Parameters.SetParam(nPosition, pData, nDataLength);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, const ibDateTimeParts& date)
{
	m_Parameters.SetParam(nPosition, date);
}

void ibPreparedStatementPostgresWrapper::SetParam(int nPosition, bool bValue)
{
	m_Parameters.SetParam(nPosition, bValue);
}

void ibPreparedStatementPostgresWrapper::Deallocate()
{
	if (m_pDatabase == nullptr || m_strStatementName.IsEmpty())
		return;
	const std::string sql = ConvertToUnicodeStream(ibT("DEALLOCATE \"") + m_strStatementName + ibT("\""));
	PGresult* const pResult = m_pInterface->GetPQexec()(m_pDatabase, sql.c_str());
	// A refusal is not reported: the statement then lives until its connection closes, as every one did before.
	// (Inside an aborted transaction the server takes nothing but its end — a statement closed there stays.)
	if (pResult != nullptr)
		m_pInterface->GetPQclear()(pResult);
}

// ⭐ ONE TRIP TO THE SERVER FOR A STATEMENT RUN ONCE, as nearly every one is. Prepared under a name it took three - prepared,
// run, freed - and a document's posting is eighty statements: on a server across a network the trips are the time. The server
// is asked to keep it at its second run: a batch's INSERT, whose text is worth reading once.
PGresult* ibPreparedStatementPostgresWrapper::Execute()
{
	m_sqlState.clear();
	const std::unique_ptr<char*[]> paramValues(m_Parameters.GetParamValues());
	const std::unique_ptr<int[]> paramLengths(m_Parameters.GetParamLengths());
	const std::unique_ptr<int[]> paramFormats(m_Parameters.GetParamFormats());
	const int nParameters = m_Parameters.GetSize();
	const int nResultFormat = 0; // 0 = text, 1 = binary (all or none on the result set, not column based)

	PGresult* pResult = nullptr;
	bool prepared = !m_strStatementName.IsEmpty();
	if (m_hasRun && !prepared) {
		const ibString name = GenerateStatementName();
		pResult = m_pInterface->GetPQprepare()(m_pDatabase, name.ToUtf8().c_str(), m_sql.c_str(), 0, nullptr);
		prepared = m_pInterface->GetPQresultStatus()(pResult) == PGRES_COMMAND_OK;
		if (prepared) {
			m_pInterface->GetPQclear()(pResult);
			m_strStatementName = name;
		}
	}
	if (prepared)
		pResult = m_pInterface->GetPQexecPrepared()(m_pDatabase, m_strStatementName.ToUtf8().c_str(), nParameters, paramValues.get(),
			paramLengths.get(), paramFormats.get(), nResultFormat);
	else if (!m_hasRun)
		pResult = m_pInterface->GetPQexecParams()(m_pDatabase, m_sql.c_str(), nParameters, nullptr, paramValues.get(),
			paramLengths.get(), paramFormats.get(), nResultFormat);
	m_hasRun = true;

	const ExecStatusType status = m_pInterface->GetPQresultStatus()(pResult);   // of no result - a fatal error
	if (status == PGRES_COMMAND_OK || status == PGRES_TUPLES_OK)
		return pResult;

	m_sqlState = SqlStateOf(m_pInterface, pResult);
	SetErrorCode(ibDatabaseLayerPostgres::TranslateErrorCode(status, m_pInterface->GetPQresultErrorField()(pResult, PG_DIAG_SQLSTATE)),
		ibDatabaseLayerPostgres::ClassifySqlState(m_sqlState));
	SetErrorMessage(ConvertFromUnicodeStream(pResult != nullptr ? m_pInterface->GetPQresultErrorMessage()(pResult)
		: m_pInterface->GetPQerrorMessage()(m_pDatabase)));
	m_pInterface->GetPQclear()(pResult);
	ThrowDatabaseException();
	return nullptr;
}

// ⚠ IN A TRANSACTION, UNDER A SAVEPOINT OF ITS OWN: a statement PostgreSQL refuses there aborts the whole of it, and a plan
// not given is not the statement's error.
ibString ibPreparedStatementPostgresWrapper::GetPlan()
{
	const auto run = [this](const char* sql) {
		PGresult* const pResult = m_pInterface->GetPQexec()(m_pDatabase, sql);
		const bool done = m_pInterface->GetPQresultStatus()(pResult) == PGRES_COMMAND_OK;
		m_pInterface->GetPQclear()(pResult);
		return done;
	};
	const bool inTransaction = m_pInterface->GetPQtransactionStatus()(m_pDatabase) == PQTRANS_INTRANS;
	if (inTransaction && !run("SAVEPOINT oes_plan"))
		return ibString();

	const std::unique_ptr<char*[]> paramValues(m_Parameters.GetParamValues());
	const std::unique_ptr<int[]> paramLengths(m_Parameters.GetParamLengths());
	const std::unique_ptr<int[]> paramFormats(m_Parameters.GetParamFormats());
	PGresult* const pResult = m_pInterface->GetPQexecParams()(m_pDatabase, ("EXPLAIN " + m_sql).c_str(), m_Parameters.GetSize(), nullptr,
		paramValues.get(), paramLengths.get(), paramFormats.get(), 0);
	std::string plan;   // a line of it a row
	if (m_pInterface->GetPQresultStatus()(pResult) == PGRES_TUPLES_OK) {
		for (int row = 0; row < m_pInterface->GetPQntuples()(pResult); row++)
			plan.append(row > 0 ? "\n" : "").append(m_pInterface->GetPQgetvalue()(pResult, row, 0));
	}
	m_pInterface->GetPQclear()(pResult);

	if (inTransaction) {
		run("ROLLBACK TO SAVEPOINT oes_plan");
		run("RELEASE SAVEPOINT oes_plan");
	}
	return ConvertFromUnicodeStream(plan.c_str());
}

int ibPreparedStatementPostgresWrapper::DoRunQuery()
{
	PGresult* const pResult = Execute();
	// Straight off libpq's ASCII buffer — this runs on every DML statement, and the
	// count is a decimal digit string, so neither the charset conversion nor the
	// string it fed was buying anything. Matches DoRunQuery in the layer.
	long nRows = -1;
	const char* const cmdTuples = m_pInterface->GetPQcmdTuples()(pResult);
	if (cmdTuples != nullptr && *cmdTuples != '\0')
		nRows = std::strtol(cmdTuples, nullptr, 10);
	m_pInterface->GetPQclear()(pResult);
	return (int)nRows;
}

ibDatabaseResultSet* ibPreparedStatementPostgresWrapper::DoRunQueryWithResults()
{
	return new ibDatabaseResultSetPostgres(m_pInterface, Execute());
}
