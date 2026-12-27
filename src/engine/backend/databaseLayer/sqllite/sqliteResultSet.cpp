#include "sqliteResultSet.h"
#include "sqlitePreparedStatement.h"
#include "sqliteDatabaseLayer.h"
#include "sqliteResultSetMetaData.h"

#include "backend/databaseLayer/databaseLayerException.h"
#include "backend/databaseLayer/databaseErrorCodes.h"

#include <cstring>

// ctor
ibDatabaseResultSetSQLite::ibDatabaseResultSetSQLite()
	: ibDatabaseResultSet()
{
	m_pStatement = nullptr;
	m_pSqliteStatement = nullptr;
	m_bManageStatement = false;
}

ibDatabaseResultSetSQLite::ibDatabaseResultSetSQLite(ibPreparedStatementSQLite* pStatement, bool bManageStatement /*= false*/)
	: ibDatabaseResultSet()
{
	m_pStatement = pStatement;
	m_pSqliteStatement = m_pStatement->GetLastStatement();
	m_bManageStatement = bManageStatement;

	// Populate field lookup map
	int nFieldCount = sqlite3_column_count(m_pSqliteStatement);
	for (int i = 0; i < nFieldCount; i++)
	{
		m_FieldLookupMap[ConvertFromUnicodeStream(sqlite3_column_name(m_pSqliteStatement, i))] = i;   // as written: the map is case-blind
	}
}

// dtor
ibDatabaseResultSetSQLite::~ibDatabaseResultSetSQLite()
{
	Close();
}


void ibDatabaseResultSetSQLite::Close()
{
	CloseMetaData();

	if (m_bManageStatement)
	{
		if (m_pStatement != nullptr)
		{
			m_pStatement->Close();
			delete m_pStatement;
			m_pStatement = nullptr;
		}
	}
}


bool ibDatabaseResultSetSQLite::Next()
{
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	int nReturn = sqlite3_step(m_pSqliteStatement);

	if (nReturn != SQLITE_ROW)
		sqlite3_reset(m_pSqliteStatement);

	if ((nReturn != SQLITE_ROW) && (nReturn != SQLITE_DONE))
	{
		SetErrorCode(ibDatabaseLayerSQLite::TranslateErrorCode(nReturn), ibDatabaseLayerSQLite::ClassifyDatabaseError(nReturn));
		if (GetErrorCode() != DATABASE_LAYER_QUERY_CANCELLED)   // a cancel is no error - see firebirdResultSet.cpp
			ibJournalError(ibT("db.sqlite"),ibT("Error with RunQueryWithResults\n"));
#if SQLITE_VERSION_NUMBER>=3002002
		// sqlite3_db_handle wasn't added to the SQLite3 API until version 3.2.2
		SetErrorMessage(ConvertFromUnicodeStream(sqlite3_errmsg(sqlite3_db_handle(m_pSqliteStatement))));
#else
		SetErrorMessage(ibT("Unknown error advancing result set"));
#endif
		ThrowDatabaseException();
		return false;
	}

	return (nReturn == SQLITE_ROW);
}


// get field
int ibDatabaseResultSetSQLite::GetResultInt(int nField)
{
	int nValue = -1;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	nValue = sqlite3_column_int(m_pSqliteStatement, nField - 1);

	return nValue;
}

ibString ibDatabaseResultSetSQLite::GetResultString(int nField)
{
	ibString strValue;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	ConvertFromUnicodeStream((const char*)(sqlite3_column_text(m_pSqliteStatement, nField - 1)), strValue);

	return strValue;
}

long long ibDatabaseResultSetSQLite::GetResultLong(int nField)
{
	long long nValue = -1;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	// 🛑 THE WHOLE 64 BITS. The function answers `long long` and read through sqlite3_column_int, which is 32:
	// a reference's table id (a kind-typed clsid, sixty bits) came back as its low word - the bare metaId -
	// named no registered type, and the reference read EMPTY. With the binder's double on the way in, this is
	// why a reference never survived a round trip on this driver (2026-09-20).
	nValue = sqlite3_column_int64(m_pSqliteStatement, nField - 1);

	return nValue;
}

bool ibDatabaseResultSetSQLite::GetResultBool(int nField)
{
	int nValue = 0;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	nValue = sqlite3_column_int(m_pSqliteStatement, nField - 1);

	return (nValue != 0);
}

ibDateTime ibDatabaseResultSetSQLite::GetResultDate(int nField)
{
	// Don't use nField-1 here since GetResultString will take care of that
	// The text is the reading, read by the date's own door (fdatetime.h, ibDateTime::FromString); NULL is
	// an empty text, and reads as the empty date.
	ibDateTime date;
	date.FromString(GetResultString(nField));
	return date;
}

double ibDatabaseResultSetSQLite::GetResultDouble(int nField)
{
	double dblValue = -1;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	dblValue = sqlite3_column_double(m_pSqliteStatement, nField - 1);

	return dblValue;
}

// ⭐ A NUMBER IS READ AS SQLITE SPELLS IT, as the PostgreSQL driver reads its own text. SQLite keeps a NUMERIC as a
// double, or a whole one as an INTEGER, and spells a double with fifteen digits ("%!.15g": the decimal it was written
// as). Read through sqlite3_column_double it went to ibNumber(double), whose seventeen digits were the double's own:
// 0.43 came back 0.42999999999999999, every movement carried its tail into the sums made of it, and a register's
// balance added up in memory missed the server's SUM in the last places (#646, 2026-11-05). An INTEGER is spelled
// whole — all sixty-four bits, which a double does not carry. NULL is the empty text, and reads as zero.
// …and a whole double without the `.0` it is spelled with: `SUM(Number * 2)` showed 4.0, a decimal nobody computed.
ibNumber ibDatabaseResultSetSQLite::GetResultNumber(int nField)
{
	ibString text = GetResultString(nField);
	if (text.EndsWith(ibT(".0")))
		text.RemoveLast(2);
	ibNumber value;
	value.FromString(text);
	return value;
}

void* ibDatabaseResultSetSQLite::GetResultBlob(int nField, ibMemoryBuffer& buffer)
{
	int nLength = 0;
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	nLength = sqlite3_column_bytes(m_pSqliteStatement, nField - 1);
	if (nLength < 1)
	{
		ibMemoryBuffer tempBuffer(0);
		tempBuffer.SetDataLen(0);
		tempBuffer.SetBufSize(0);
		buffer = tempBuffer;

		return nullptr;
	}

	const void* pBlob = sqlite3_column_blob(m_pSqliteStatement, nField - 1);

	ibMemoryBuffer tempBuffer(nLength);
	void* pBuffer = tempBuffer.GetWriteBuf(nLength);
	memcpy(pBuffer, pBlob, nLength);
	tempBuffer.UngetWriteBuf(nLength);
	tempBuffer.SetDataLen(nLength);
	tempBuffer.SetBufSize(nLength);

	buffer = tempBuffer;
	return buffer.GetData();
}

bool ibDatabaseResultSetSQLite::IsFieldNull(int nField)
{
	if (m_pSqliteStatement == nullptr)
		m_pSqliteStatement = m_pStatement->GetLastStatement();
	return (nullptr == sqlite3_column_text(m_pSqliteStatement, nField - 1));
}

int ibDatabaseResultSetSQLite::LookupField(const ibString& strField)
{
	// Found, not walked — see firebirdResultSet.cpp.
	StringToIntMap::iterator SearchIterator = m_FieldLookupMap.find(strField);

	if (SearchIterator == m_FieldLookupMap.end())
	{
		// Throw rather than return -1: caller code paths in OES routinely
		// pass LookupField's result straight into GetResultXxx with no
		// sentinel check, so a missed field used to surface as a silent
		// wrong-column read. With ibDatabaseLayerException unified into
		// ibBackendException, the throw lands in the same handler chain
		// every other DB error uses.
		ibDatabaseLayerException::Throw(
			ibBackendDatabaseException::Kind::Unknown,
			DATABASE_LAYER_FIELD_NOT_IN_RESULTSET,
			/*sqlState*/ ibEmptyString,
			ibT("Field '") + strField + ibT("' not found in the resultset"));
	}
	else
	{
		return ((*SearchIterator).second + 1);  // Add +1 to make the result set 1-based rather than 0-based
	}
}

ibResultSetMetaData* ibDatabaseResultSetSQLite::GetMetaData()
{
	ibResultSetMetaData* pMetaData = new ibResultSetMetaDataSQLite(m_pSqliteStatement);
	LogMetaDataForCleanup(pMetaData);
	return pMetaData;
}
