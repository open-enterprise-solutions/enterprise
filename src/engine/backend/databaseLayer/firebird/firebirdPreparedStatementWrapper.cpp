#include "firebirdPreparedStatementWrapper.h"
#include "firebirdDatabaseLayer.h"
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/databaseLayer/databaseLayerException.h"
#include "firebirdResultSet.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

ibPreparedStatementFirebirdWrapper::ibPreparedStatementFirebirdWrapper(ibInterfaceFirebird* pInterface, isc_db_handle pDatabase, isc_tr_handle pTransaction, const ibString& strSQL)
	: ibDatabaseErrorReporter(), m_strSQL(strSQL)
{
	m_pInterface = pInterface;
	m_pDatabase = pDatabase;
	m_pTransaction = pTransaction;

	m_pStatement = 0;
	m_pParameters = NULL;
	m_bManageStatement = true;
	m_bManageTransaction = false;

	if (GetErrorCode() != DATABASE_LAYER_OK) ThrowDatabaseException();
}

ibPreparedStatementFirebirdWrapper::~ibPreparedStatementFirebirdWrapper()
{
	ResetErrorCodes();

	if (m_pStatement && m_bManageStatement)
	{
		int nReturn = m_pInterface->GetIscDsqlFreeStatement()(m_Status, &m_pStatement, DSQL_drop);
		if (nReturn != 0)
		{
			// ⭐ DOES NOT RAISE, and it used to — the one site in this driver where the audit ran the
			// other way. This is a DESTRUCTOR: a statement is most often destroyed while an
			// exception is already travelling (a bind refused, a query failed), and a throw during
			// unwinding is std::terminate, not an error report. The whole point of raising a failed
			// bind is lost if the statement's own cleanup then kills the process instead of letting
			// the reason reach the caller. Freeing a server-side handle is cleanup and follows the
			// project's cleanup rule: report, never throw.
			InterpretErrorCodes();
			ibJournalError(ibT("db.firebird"),ibT("Firebird: isc_dsql_free_statement failed (%s)"), GetErrorMessage());
		}
	}

	// The parameter descriptor is the collection's once Prepare has made it; a prepare refused before that leaves it here.
	if (m_pParameterCollection == nullptr)
		free(m_pParameters);
}

// The column of a statement of one line the engine points at, by the numbers its status vector says it in; 0 - it says none.
static long FindErrorColumn(const ISC_STATUS* status)
{
	for (; *status != isc_arg_end; status += *status == isc_arg_cstring ? 3 : 2)
		if (status[0] == isc_arg_gds && status[1] == isc_dsql_line_col_error
			&& status[2] == isc_arg_number && status[3] == 1 && status[4] == isc_arg_number)
			return static_cast<long>(status[5]);
	return 0;
}

bool ibPreparedStatementFirebirdWrapper::Prepare(const ibString& strSQL)
{
	m_strSQL = strSQL;
	return Prepare();
}

bool ibPreparedStatementFirebirdWrapper::Prepare()
{
	ResetErrorCodes();

	int nReturn = m_pInterface->GetIscDsqlAllocateStatement()(m_Status, &m_pDatabase, &m_pStatement);
	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return false;
	}

	m_pParameters = (XSQLDA*)malloc(XSQLDA_LENGTH(1));

	if (m_pParameters == NULL)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return false;
	}

	m_pParameters->version = SQLDA_VERSION1;
	m_pParameters->sqln = 1;

	std::string sqlBuffer = ConvertToUnicodeStream(m_strSQL);
	nReturn = m_pInterface->GetIscDsqlPrepare()(m_Status, &m_pTransaction, &m_pStatement, 0, (char*)sqlBuffer.c_str(), SQL_DIALECT_CURRENT, m_pParameters);
	if (nReturn != 0)
	{
		InterpretErrorCodes();
		// …and the words it points at: "line 1, column 2499" is no place a person can look at.
		if (const long column = FindErrorColumn(m_Status); column > 0 && m_strSQL.length() > 200)
			SetErrorMessage(GetErrorMessage() + ibT("\n…") + m_strSQL.Mid(static_cast<size_t>(std::max(0L, column - 80)), 160) + ibT("…"));
		ThrowDatabaseException();
		return false;
	}

	nReturn = m_pInterface->GetIscDsqlDescribeBind()(m_Status, &m_pStatement, SQL_DIALECT_CURRENT, m_pParameters);

	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return false;
	}

	if (m_pParameters->sqld > m_pParameters->sqln)
	{
		int nParameters = m_pParameters->sqld;
		free(m_pParameters);
		m_pParameters = (XSQLDA*)malloc(XSQLDA_LENGTH(nParameters));
		// Checked like the first allocation above: the old block is already freed, so a failure here
		// leaves the member NULL and the very next line would write through it.
		if (m_pParameters == NULL)
		{
			SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
			SetErrorMessage(ibT("Out of memory allocating the parameter descriptor"));
			ThrowDatabaseException();
			return false;
		}
		m_pParameters->version = SQLDA_VERSION1;
		m_pParameters->sqln = nParameters;
		nReturn = m_pInterface->GetIscDsqlDescribeBind()(m_Status, &m_pStatement, SQL_DIALECT_CURRENT, m_pParameters);
		if (nReturn != 0)
		{
			InterpretErrorCodes();
			ThrowDatabaseException();
			return false;
		}
	}

	m_pParameterCollection = std::make_unique<ibDatabaseParameterFirebirdCollection>(m_pInterface, m_pParameters);

	return true;
}

// set field
void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, int nValue)
{
	m_pParameterCollection->SetParam(nPosition, nValue);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, double dblValue)
{
	m_pParameterCollection->SetParam(nPosition, dblValue);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, const ibNumber& dblValue)
{
	m_pParameterCollection->SetParam(nPosition, dblValue);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, const ibString& strValue)
{
	m_pParameterCollection->SetParam(nPosition, strValue);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition)
{
	m_pParameterCollection->SetParam(nPosition);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, const void* pData, long nDataLength)
{
	m_pParameterCollection->SetParam(nPosition, pData, nDataLength);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, const ibDateTimeParts& date)
{
	m_pParameterCollection->SetParam(nPosition, date);
}

void ibPreparedStatementFirebirdWrapper::SetParam(int nPosition, bool bValue)
{
	m_pParameterCollection->SetParam(nPosition, bValue);
}

int ibPreparedStatementFirebirdWrapper::GetParameterCount()
{
	if (m_pParameters == NULL)
		return 0;
	else
		return m_pParameters->sqld;
}

int ibPreparedStatementFirebirdWrapper::DoRunQuery()
{
	ResetErrorCodes();

	// Blob ID values are invalidated between execute calls, so re-create any BLOB parameters now
	if(!m_pParameterCollection->ResetBlobParameters(m_pDatabase, m_pTransaction))
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return DATABASE_LAYER_QUERY_RESULT_ERROR;
	}

	int nReturn = m_pInterface->GetIscDsqlExecute()(m_Status, &m_pTransaction, &m_pStatement, SQL_DIALECT_CURRENT, m_pParameters);

	// ⭐⭐ A DUPLICATE OF A ROW THE STATEMENT COULD NOT SEE IS ASKED AGAIN. The totals' trigger adds a movement to the row of
	// its key and inserts that row where there is none; two transactions that write a key's first movement at once both see
	// none. The second waits for the first to commit and is then refused the row — which no retry inside the trigger would
	// find, since a statement and its triggers read one snapshot. Run again, the statement reads the base as it is now, and
	// adds. A posting was refused so whenever a few callers opened a period together (measured 2026-12-23: 1 of 24
	// documents by eight callers, both the accumulation and the accounting totals).
	//
	// A duplicate that IS one is refused again in the same words, the key's value among them, and goes up.
	ibString refused;
	while (nReturn != 0 && (m_Status[1] == isc_no_dup || m_Status[1] == isc_unique_key_violation)) {
		InterpretErrorCodes();
		if (GetErrorMessage() == refused)
			break;
		refused = GetErrorMessage();
		ResetErrorCodes();
		if (!m_pParameterCollection->ResetBlobParameters(m_pDatabase, m_pTransaction))
			break;
		nReturn = m_pInterface->GetIscDsqlExecute()(m_Status, &m_pTransaction, &m_pStatement, SQL_DIALECT_CURRENT, m_pParameters);
	}

	if (nReturn != 0)
	{
		InterpretErrorCodes();
		ThrowDatabaseException();
		return DATABASE_LAYER_QUERY_RESULT_ERROR;
	}

	// isc_info_sql_records is a separate round-trip after Execute; on a
	// SELECT it returns nothing useful (insert/update/delete counts are
	// all 0) — skip the call entirely. Saves a network/IPC hop on every
	// query for the most common path.
	if (IsSelectQuery())
		return 0;

	long nRows = 0;
	static char requestedInfoTypes[] = { isc_info_sql_records, isc_info_end };
	char resultBuffer[1024];
	memset(resultBuffer, 0, sizeof(resultBuffer));
	nReturn = m_pInterface->GetIscDsqlSqlInfo()(m_Status, &m_pStatement, sizeof(requestedInfoTypes), requestedInfoTypes, sizeof(resultBuffer), resultBuffer);
	if (nReturn == 0) {
		char* pBufferPosition = resultBuffer + 3;
		while (*pBufferPosition != isc_info_end) {
			char infoType = *pBufferPosition;
			pBufferPosition++;
			short nLength = m_pInterface->GetIscVaxInteger()(pBufferPosition, 2);
			pBufferPosition += 2;
			long infoData = m_pInterface->GetIscVaxInteger()(pBufferPosition, nLength);
			pBufferPosition += nLength;

			if (infoType == isc_info_req_insert_count ||
				infoType == isc_info_req_update_count ||
				infoType == isc_info_req_delete_count)
			{
				nRows += infoData;
			}
		}
	}
	return (int)nRows;
}

// Its own status array: a plan not given is not the statement's error.
ibString ibPreparedStatementFirebirdWrapper::GetPlan()
{
	static char requestedInfoTypes[] = { isc_info_sql_get_plan };
	std::vector<char> resultBuffer(32000, 0);
	ISC_STATUS_ARRAY status;
	if (m_pInterface->GetIscDsqlSqlInfo()(status, &m_pStatement, sizeof(requestedInfoTypes), requestedInfoTypes,
		static_cast<short>(resultBuffer.size()), resultBuffer.data()) != 0)
		return ibString();

	// isc_info_sql_get_plan, two bytes of length, the plan — a truncated answer starts otherwise
	if (resultBuffer[0] != isc_info_sql_get_plan)
		return ibString();
	const long length = m_pInterface->GetIscVaxInteger()(resultBuffer.data() + 1, 2);
	if (length <= 0 || length > static_cast<long>(resultBuffer.size()) - 3)
		return ibString();

	std::string plan(resultBuffer.data() + 3, static_cast<std::size_t>(length));
	plan.erase(0, plan.find_first_not_of("\r\n "));   // Firebird opens it with a line break
	return ConvertFromUnicodeStream(plan.c_str());
}

ibDatabaseResultSet* ibPreparedStatementFirebirdWrapper::DoRunQueryWithResults()
{
	ResetErrorCodes();

	XSQLDA* pOutputSqlda = (XSQLDA*)malloc(XSQLDA_LENGTH(1));
	if (pOutputSqlda == NULL)
	{
		SetErrorCode(DATABASE_LAYER_QUERY_RESULT_ERROR);
		SetErrorMessage(ibT("Out of memory allocating the result descriptor"));
		ThrowDatabaseException();
		return NULL;
	}
	pOutputSqlda->sqln = 1;
	pOutputSqlda->version = SQLDA_VERSION1;

	// Make sure that we have enough space allocated for the result set
	int nReturn = m_pInterface->GetIscDsqlDescribe()(m_Status, &m_pStatement, SQL_DIALECT_CURRENT, pOutputSqlda);
	if (nReturn != 0)
	{
		free(pOutputSqlda);
		InterpretErrorCodes();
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
			ThrowDatabaseException();
			return NULL;
		}
		pOutputSqlda->sqln = nColumns;
		pOutputSqlda->version = SQLDA_VERSION1;
		nReturn = m_pInterface->GetIscDsqlDescribe()(m_Status, &m_pStatement, SQL_DIALECT_CURRENT, pOutputSqlda);
		if (nReturn != 0)
		{
			free(pOutputSqlda);
			InterpretErrorCodes();
			ThrowDatabaseException();
			return NULL;
		}
	}

	// Create the result set object
	ibDatabaseResultSetFirebird* pResultSet = new ibDatabaseResultSetFirebird(m_pInterface, m_pDatabase, m_pTransaction, m_pStatement, pOutputSqlda);
	if (pResultSet->GetErrorCode() != DATABASE_LAYER_OK)
	{
		SetErrorCode(pResultSet->GetErrorCode(), pResultSet->GetErrorKind());
		SetErrorMessage(pResultSet->GetErrorMessage());

		// Swallow a possible throw from ~ibDatabaseResultSet — the
		// original isc_dsql_* error must reach the caller via
		// ThrowDatabaseException; secondary cleanup throw would mask it.
		try { delete pResultSet; } catch (const ibCoreException&) {}

		ThrowDatabaseException();
	}

	// Blob ID values are invalidated between execute calls, so re-create any BLOB parameters now
	if (!m_pParameterCollection->ResetBlobParameters(m_pDatabase, m_pTransaction)) {
		
		ThrowDatabaseException();
		
		return NULL;
	}

	// Now execute the SQL
	//nReturn = isc_dsql_execute2(m_Status, &m_pTransaction, &m_pStatement, 1, m_pParameters, pOutputSqlda);
	nReturn = m_pInterface->GetIscDsqlExecute()(m_Status, &m_pTransaction, &m_pStatement, SQL_DIALECT_CURRENT, m_pParameters);
	if (nReturn != 0)
	{
		InterpretErrorCodes();

		// Swallow on cleanup — isc_dsql_execute2 error above is the
		// user-visible one (ThrowDatabaseException below); a secondary
		// throw from the result-set dtor would mask it.
		try { delete pResultSet; } catch (const ibCoreException&) {}
		ThrowDatabaseException();
		return NULL;
	}

	m_bManageStatement = true;
	m_bManageTransaction = false;

	return pResultSet;
}

// Asked on every execution (DoRunQuery), of a text that never changes — so the first word is read where it
// lies: no copy of the statement, and not the whole of it upper-cased to look at seven characters. Every row a
// batched write runs through a prepared INSERT paid that (4 of 56 samples of a 40-thousand-employee posting,
// 2026-09-12, Debug). Same answer: leading white space skipped, then "SELECT " in any case.
bool ibPreparedStatementFirebirdWrapper::IsSelectQuery()
{
	static const ibChar kSelect[] = ibT("SELECT ");
	const ibString& text = m_strSQL;
	size_t at = 0;
	while (at < text.size() && ibIsSpace(text[at]))
		++at;
	for (size_t i = 0; kSelect[i] != 0; ++i, ++at)
		if (at >= text.size() || ibToUpper(text[at]) != kSelect[i])
			return false;
	return true;
}

void ibPreparedStatementFirebirdWrapper::InterpretErrorCodes()
{
	ibJournalInfo(ibT("db.firebird"),ibT("FirebirdPreparesStatementWrapper::InterpretErrorCodes()\n"));

	long nSqlCode = m_pInterface->GetIscSqlcode()(m_Status);
	// The primary gds code, as the layer records one (an interrupted statement is isc_cancelled).
	const int code = ibDatabaseLayerFirebird::TranslateErrorCode(m_Status);
	SetErrorCode(code, ibDatabaseLayerFirebird::ClassifyDatabaseError(code));
	SetErrorMessage(ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface, nSqlCode, m_Status));
}

