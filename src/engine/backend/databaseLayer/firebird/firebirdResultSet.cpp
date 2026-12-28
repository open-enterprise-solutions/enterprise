#include "firebirdResultSet.h"
#include "firebirdResultSetMetaData.h"
#include "firebirdDatabaseLayer.h"
#include "firebirdBlobCompression.h"
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/databaseLayer/databaseLayerException.h"

#include <charconv>   // std::to_chars — a floating value's digits, with a point whatever the locale
#include <limits>     // std::numeric_limits<float>::digits10 — the decimal digits a float carries through itself
#include <cstring>
#include <string>

ibDatabaseResultSetFirebird::ibDatabaseResultSetFirebird(ibInterfaceFirebird* pInterface)
	: ibDatabaseResultSet()
{
	m_pInterface = pInterface;
	m_pDatabase = 0;
	m_pTransaction = 0;
	m_pStatement = 0;
	m_pFields = NULL;
	m_bManageStatement = false;
	m_bManageTransaction = false;
}

//ibDatabaseResultSetFirebird::ibDatabaseResultSetFirebird(const IBPP::Statement& statement)
ibDatabaseResultSetFirebird::ibDatabaseResultSetFirebird(ibInterfaceFirebird* pInterface, isc_db_handle pDatabase, isc_tr_handle pTransaction, isc_stmt_handle pStatement, XSQLDA* pFields, bool bManageStmt /*= false*/, bool bManageTrans /*= false*/)
	: ibDatabaseResultSet()
{
	m_pInterface = pInterface;
	m_pDatabase = pDatabase;
	m_pTransaction = pTransaction;
	m_pStatement = pStatement;
	m_pFields = pFields;
	m_bManageStatement = bManageStmt;
	m_bManageTransaction = bManageTrans;

	AllocateFieldSpace();
	ReadFieldNames();
	PopulateFieldLookupMap();
}

ibDatabaseResultSetFirebird::~ibDatabaseResultSetFirebird()
{
	Close();
}

bool ibDatabaseResultSetFirebird::Next()
{
	ResetErrorCodes();

	int nReturn = m_pInterface->GetIscDsqlFetch()(m_Status, &m_pStatement, SQL_DIALECT_CURRENT, m_pFields);
	if (nReturn == 0) // No errors and retrieval successful
	{
		return true;
	}
	else if (nReturn == 100L) // No errors and no more rows
	{
		return false;
	}
	else  // Errors!!!
	{
		InterpretErrorCodes();
		// ⚠ READ BEFORE IT IS REPORTED. An interrupted fetch is a cancel, not a failure (ThrowDatabaseException
		// throws it as one); written first as an error, it put an error window in front of the person who had
		// just closed the report (a debug build shows its error lines) and a crash dump beside it (2026-09-11).
		//
		// ⚠ …AND A FAILURE IS THROWN, NOT SAID. Whoever read the rows tells the person, in the base's words; an
		// error line here was a second window over that message, saying only "Error retrieving Next record"
		// (a list whose query divides by zero, 2026-10-28). The file keeps the line, with the base's words.
		if (GetErrorCode() != DATABASE_LAYER_QUERY_CANCELLED)
			ibJournalWarning(ibT("db.firebird"), ibT("Error retrieving Next record: %s"), GetErrorMessage());
		ThrowDatabaseException();
		return false;
	}
}

void ibDatabaseResultSetFirebird::Close()
{
	CloseMetaData();

	if (m_bManageTransaction && m_pTransaction)
	{
		int nReturn = m_pInterface->GetIscCommitTransaction()(m_Status, &m_pTransaction);
		// We're done with the transaction, so set it to NULL so that we know that a new transaction must be started if we run any queries
		m_pTransaction = 0;
		if (nReturn != 0)
		{
			InterpretErrorCodes();
			ThrowDatabaseException();
		}
	}

	// Delete the statement if we have ownership of it
	if (m_bManageStatement && m_pStatement)
	{
		int nReturn = m_pInterface->GetIscDsqlFreeStatement()(m_Status, &m_pStatement, DSQL_drop);
		m_pStatement = 0;
		if (nReturn != 0)
		{
			InterpretErrorCodes();
			ThrowDatabaseException();
		}
	}
	// …and if the statement is somebody else's, CLOSE THE CURSOR on it, so it can be run again. Firebird keeps
	// a cursor open even after the last row (a fetch that answers 100 leaves it so), and running the statement
	// once more was refused while it was — the runs of one prepared statement need exactly that
	// (ibQueryResult::Next). A cursor that was never opened answers with an error here, and it means nothing:
	// its own status, and nothing is raised from a destructor's road.
	else if (m_pStatement)
	{
		ISC_STATUS_ARRAY status;
		m_pInterface->GetIscDsqlFreeStatement()(status, &m_pStatement, DSQL_close);
	}

	// Free the output fields structure
	if (m_pFields)
	{
		FreeFieldSpace();
		free(m_pFields);
		m_pFields = NULL;
	}
}


// get field
int ibDatabaseResultSetFirebird::GetResultInt(int nField)
{
	ResetErrorCodes();

	// Don't use nField-1 here since GetResultString will take care of that
	return GetResultLong(nField);
}

ibString ibDatabaseResultSetFirebird::GetResultString(int nField)
{
	ResetErrorCodes();

	// Each road returns its own string — made once, where it is known, decoded straight into the value's
	// text — rather than a string made first and copied out of (for every text field of every row).
	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
		return ibString();   // the column is NULL

	short nType = pVar->sqltype & ~1;
	if (nType == SQL_TEXT)
	{
		ibString strValue;
		ConvertFromUnicodeStream(pVar->sqldata, strValue);
		return strValue;
	}
	if (nType == SQL_VARYING)
	{
		PARAMVARY* pVary = (PARAMVARY*)pVar->sqldata;
		pVary->vary_string[pVary->vary_length] = '\0';
		ibString strValue;
		ConvertFromUnicodeStream((const char*)pVary->vary_string, strValue);
		return strValue;
	}
	// A STRING OF NO LIMIT — a text blob (ibCanonicalKind::Text), its bytes the connection's charset as a VARCHAR's
	if (nType == SQL_BLOB && pVar->sqlsubtype == isc_blob_text)
	{
		ibMemoryBuffer bytes;
		GetResultBlob(nField, bytes);
		const std::string text = bytes.GetDataLen() > 0
			? std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen()) : std::string();
		ibString strValue;
		ConvertFromUnicodeStream(text.c_str(), strValue);
		return strValue;
	}

	// Incompatible field type
	// Set error codes and throw an exception here
	SetErrorMessage(ibT("Invalid field type"));
	SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

	ThrowDatabaseException();
	return ibString();
}

long long ibDatabaseResultSetFirebird::GetResultLong(int nField)
{
	ResetErrorCodes();

	long long nReturn = 0;

	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
	{
		// The column is NULL
		nReturn = 0;
	}
	else
	{
		short nType = pVar->sqltype & ~1;
		if (nType == SQL_SHORT)
		{
			short v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			nReturn = v;
		}
		else if (nType == SQL_LONG)
		{
			// FB SQL_LONG is exactly 32 bits — read int32_t. `long` is
			// 32 bits on Windows but 64 bits on LP64 Linux, so the
			// platform-default `long*` cast would over-read on Linux.
			int32_t v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			nReturn = v;
		}
		else if (nType == SQL_INT64)
		{
			int64_t v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			nReturn = v;
		}
		else if (nType == SQL_INT128)
		{
			// Caller asked for `long long`; we expose the low 64 bits and
			// silently truncate the high half. Anything that needs the
			// full 128-bit value goes through GetResultNumber instead.
			int64_t lo = 0;
			memcpy(&lo, pVar->sqldata, sizeof(lo));
			nReturn = lo;
		}
		else
		{
			// Incompatible field type
			// We should really set error codes and throw an exception here
			nReturn = 0;

			SetErrorMessage(ibT("Invalid field type"));
			SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

			ThrowDatabaseException();
		}

		// Apply the scale to the value. sqlscale is the exponent to
		// multiply by 10^scale; the previous formula (abs(scale)*10) was
		// only right for |scale|==1 and silently corrupted everything
		// else. Negative scale means stored value = real * 10^|scale|.
		if (nReturn != 0)
		{
			short nScale = pVar->sqlscale;
			if (nScale > 0)
			{
				for (short i = 0; i < nScale; ++i) nReturn *= 10;
			}
			else if (nScale < 0)
			{
				for (short i = 0; i < -nScale; ++i) nReturn /= 10;
			}
		}
	}

	return nReturn;
}

bool ibDatabaseResultSetFirebird::GetResultBool(int nField)
{
	ResetErrorCodes();

	// Don't use nField-1 here since GetResultString will take care of that
	int nValue = GetResultLong(nField);
	return (nValue != 0);
}

ibDateTime ibDatabaseResultSetFirebird::GetResultDate(int nField)
{
	ResetErrorCodes();

	// The parts the column holds, as the reading they are (fdatetime.h): what isc_decode_* hands back is
	// a calendar reading with no zone, and it becomes the value's date without a clock in between.
	const auto readingOf = [](const struct tm& t) {
		return ibDateTime(t.tm_year + 1900, static_cast<unsigned>(t.tm_mon + 1), static_cast<unsigned>(t.tm_mday),
			static_cast<unsigned>(t.tm_hour), static_cast<unsigned>(t.tm_min), static_cast<unsigned>(t.tm_sec));
	};

	ibDateTime dateReturn;
	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
	{
		// The column is NULL
		dateReturn = ibDateTime();
	}
	else
	{
		short nType = pVar->sqltype & ~1;
		if (nType == SQL_TIMESTAMP)
		{
			struct tm timeInTm = {};
			m_pInterface->GetIscDecodeTimestamp()((ISC_TIMESTAMP*)pVar->sqldata, &timeInTm);
			dateReturn = readingOf(timeInTm);
		}
		else if (nType == SQL_TYPE_DATE)
		{
			struct tm timeInTm = {};
			m_pInterface->GetIscDecodeSqlDate()((ISC_DATE*)pVar->sqldata, &timeInTm);
			dateReturn = readingOf(timeInTm);
		}
		else if (nType == SQL_TYPE_TIME)
		{
			// A time of day alone: that time on the empty date's day (0001-01-01), the reading the
			// reference system keeps for a time with no date - filled, and nothing but the time in it.
			// (isc_decode_sql_time leaves the day fields as it found them: a day 0, which is no day.)
			struct tm timeInTm = {};
			m_pInterface->GetIscDecodeSqlTime()((ISC_TIME*)pVar->sqldata, &timeInTm);
			dateReturn = ibDateTime(1, 1, 1, static_cast<unsigned>(timeInTm.tm_hour),
				static_cast<unsigned>(timeInTm.tm_min), static_cast<unsigned>(timeInTm.tm_sec));
		}
		else
		{
			// Incompatible field type
			// Set error codes and throw an exception here
			dateReturn = ibDateTime();

			SetErrorMessage(ibT("Invalid field type"));
			SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

			ThrowDatabaseException();
		}
	}

	return dateReturn;
}

double ibDatabaseResultSetFirebird::GetResultDouble(int nField)
{
	double dblReturn = 0.00;

	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
	{
		// The column is NULL
		dblReturn = 0.00;
	}
	else
	{
		short nType = pVar->sqltype & ~1;
		if (nType == SQL_FLOAT)
		{
			float v = 0.0f;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
		}
		else if (nType == SQL_DOUBLE)
		{
			double v = 0.0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
		}
		else if (nType == SQL_LONG)
		{
			int32_t v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
			for (int i = 0; i < -pVar->sqlscale; dblReturn /= 10, i++);
		}
		else if (nType == SQL_INT64)
		{
			int64_t v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = static_cast<double>(v);
			for (int i = 0; i < -pVar->sqlscale; dblReturn /= 10, i++);
		}
		else if (nType == SQL_SHORT)
		{
			short v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
			for (int i = 0; i < -pVar->sqlscale; dblReturn /= 10, i++);
		}
		else
		{
			// Incompatible field type
			// Set error codes and throw an exception here
			dblReturn = 0.00;

			SetErrorMessage(ibT("Invalid field type"));
			SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

			ThrowDatabaseException();
		}
	}

	return dblReturn;
}

// ⭐ A FLOAT READS AS THE DECIMAL IT STANDS FOR, at its own digits (digits10: six). A double is that decimal by
// ibNumber(double) itself (fifteen, fnumber.cpp); a float handed over as a double would carry its own noise into
// those fifteen - 0.1 read 0.100000001490116. The columns are NUMERIC and read exactly; a floating value comes only
// from what the server computed (2026-11-05). NaN and infinity are no decimal, and read as zero, as ibNumber(double)
// collapses them.
static ibNumber DecimalOf(float value)
{
	char digits[32];
	const std::to_chars_result written = std::to_chars(digits, digits + sizeof(digits), value,
		std::chars_format::general, std::numeric_limits<float>::digits10);
	ibNumber decimal;
	decimal.FromString(ibString::FromUTF8(digits, static_cast<size_t>(written.ptr - digits)));
	return decimal;
}

ibNumber ibDatabaseResultSetFirebird::GetResultNumber(int nField)
{
	// ⚠ ZERO IS THE DEFAULT CONSTRUCTOR, NOT `0.00`. A double literal goes through ibNumber(double),
	// which prints the double with `%.15g` and parses the text back into a big decimal to be exact about
	// it — and this line ran that for every number of every row read, before the field was even looked
	// at: it stood in the stack samples of the payroll sheet's reads (2026-09-12, Debug).
	ibNumber dblReturn;

	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
	{
		// The column is NULL
		dblReturn = ibNumber();
	}
	else
	{
		short nType = pVar->sqltype & ~1;
		if (nType == SQL_FLOAT)
		{
			float v = 0.0f;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = DecimalOf(v);
		}
		else if (nType == SQL_DOUBLE)
		{
			double v = 0.0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
		}
		// ⭐ A SCALED INTEGER IS ITS DIGITS AND ITS SCALE — the decimal point is moved (ShiftDecimal), not
		// divided for scale times over. Only a scale that lowers the value is the column's own; a
		// positive one never came from a NUMERIC and is left as it was read.
		else if (nType == SQL_LONG)
		{
			int32_t v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
			if (pVar->sqlscale < 0) dblReturn.ShiftDecimal(pVar->sqlscale);
		}
		else if (nType == SQL_INT64)
		{
			int64_t int64val = 0;
			memcpy(&int64val, pVar->sqldata, sizeof(int64val));
			dblReturn = ibNumber(int64val);
			if (pVar->sqlscale < 0) dblReturn.ShiftDecimal(pVar->sqlscale);
		}
		else if (nType == SQL_INT128)
		{
			dblReturn.From128Bytes(reinterpret_cast<const uint8_t*>(pVar->sqldata));
			if (pVar->sqlscale < 0) dblReturn.ShiftDecimal(pVar->sqlscale);
		}
		else if (nType == SQL_SHORT)
		{
			short v = 0;
			memcpy(&v, pVar->sqldata, sizeof(v));
			dblReturn = v;
			if (pVar->sqlscale < 0) dblReturn.ShiftDecimal(pVar->sqlscale);
		}
		else
		{
			// Incompatible field type
			// Set error codes and throw an exception here
			dblReturn = ibNumber();

			SetErrorMessage(ibT("Invalid field type"));
			SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

			ThrowDatabaseException();
		}
	}

	return dblReturn;
}

void* ibDatabaseResultSetFirebird::GetResultBlob(int nField, ibMemoryBuffer& buffer)
{
	ResetErrorCodes();

	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	if (IsNull(pVar))
	{
		// The column is NULL
		ibMemoryBuffer tempBuffer(0);
		tempBuffer.SetBufSize(0);
		tempBuffer.SetDataLen(0);
		buffer = tempBuffer;
		return NULL;
	}
	else
	{
		short nType = pVar->sqltype & ~1;
		if (nType == SQL_BLOB)
		{
			ISC_QUAD blobId = *(ISC_QUAD*)pVar->sqldata;
			isc_blob_handle pBlob = 0;
			char szSegment[128];
			// Initialised, because a failed read leaves it untouched and it was being used as a
			// LENGTH regardless — the buffer below was sized from whatever happened to be on the
			// stack, and the loop appended that many bytes of it.
			unsigned short nSegmentLength = 0;

			// ⭐ ASK WHETHER IT OPENED. The status of isc_open_blob2 was dropped, and everything after
			// it read as if the blob were open: isc_get_segment on a null handle fails, but the loop's
			// second condition consults m_Status[1] — which, on that path, still holds the code from
			// whatever ran BEFORE this call. When that leftover happens to be isc_segment the loop
			// never ends, appending the same uninitialised segment forever. A blob that cannot be
			// opened has to say so, not hang.
			if (m_pInterface->GetIscOpenBlob2()(m_Status, &m_pDatabase, &m_pTransaction, &pBlob, &blobId, 0, NULL) != 0)
			{
				InterpretErrorCodes();
				ThrowDatabaseException();
				return NULL;
			}

			ibMemoryBuffer tempBuffer;
			unsigned int bufferSize = 0;
			for (;;)
			{
				const ISC_STATUS blobStatus =
					m_pInterface->GetIscGetSegment()(m_Status, &pBlob, &nSegmentLength, sizeof(szSegment), szSegment);

				// A segment arrived: either the whole one (0) or a partial one that continues
				// (isc_segment). Both carry data; anything else ends the read.
				if (blobStatus != 0 && m_Status[1] != isc_segment)
				{
					// isc_segstr_eof is the ORDINARY end of a blob, not a failure. Any other code is,
					// and it must not be returned as a short buffer that reads like a valid blob.
					const bool atEnd = (m_Status[1] == isc_segstr_eof);
					// READ THE FAILURE BEFORE CLOSING. isc_close_blob writes its own outcome into the
					// same status vector, so interpreting after it reports how the CLOSE went and
					// loses why the read stopped.
					if (!atEnd)
						InterpretErrorCodes();
					m_pInterface->GetIscCloseBlob()(m_Status, &pBlob);
					if (!atEnd)
					{
						ThrowDatabaseException();
						return NULL;
					}
					break;
				}

				tempBuffer.AppendData(szSegment, nSegmentLength);
				bufferSize += nSegmentLength;
			}

			tempBuffer.SetDataLen(bufferSize);
			tempBuffer.SetBufSize(bufferSize);

			// A TEXT BLOB (a string of no limit, ibCanonicalKind::Text) carries no envelope: it is written as the
			// string's own bytes (ibDatabaseParameterFirebird::Set), and a string that begins as the magic does
			// would have been unwrapped into something else.
			if (pVar->sqlsubtype == isc_blob_text)
				buffer = tempBuffer;
			else
			{
				// Unwrap the OESC magic-header envelope. Three cases:
				//   1. Magic present, flag = zlib → decompress.
				//   2. Magic present, flag = raw  → strip the 6-byte header.
				//   3. No magic (legacy BLOB written before this code path) →
				//      return the bytes verbatim.
				// The decision lives entirely in Unwrap; the read path never
				// branches on type-of-payload.
				buffer = ibFirebirdBlobCompression::Unwrap(tempBuffer.GetData(),
				                                           bufferSize);
			}
		}
		else if (nType == SQL_TEXT)
		{
			ibMemoryBuffer tempBuffer(pVar->sqllen);
			tempBuffer.AppendData(pVar->sqldata, pVar->sqllen);		
			buffer = tempBuffer;
		}
		else
		{
			// Incompatible field type
			// Set error codes and throw an exception here
			ibMemoryBuffer tempBuffer(0);
			tempBuffer.SetBufSize(0);
			tempBuffer.SetDataLen(0);
			buffer = tempBuffer;

			SetErrorMessage(ibT("Invalid field type"));
			SetErrorCode(DATABASE_LAYER_INCOMPATIBLE_FIELD_TYPE);

			ThrowDatabaseException();
		}
	}

	return buffer.GetData();
}

bool ibDatabaseResultSetFirebird::IsFieldNull(int nField)
{
	XSQLVAR* pVar = &(m_pFields->sqlvar[nField - 1]);
	return IsNull(pVar);
}

bool ibDatabaseResultSetFirebird::IsNull(XSQLVAR* pVar)
{
	return ((pVar->sqltype & 1) && (*pVar->sqlind < 0));
}

void ibDatabaseResultSetFirebird::AllocateFieldSpace()
{
	if (m_pFields == NULL)
		return;

	for (int i = 0; i < m_pFields->sqld; i++)
	{
		XSQLVAR* pVar = &(m_pFields->sqlvar[i]);
		// Uniform array-of-char allocation per slot — FB only cares about
		// `sqldata` pointing to a memory region of the right size; the
		// engine writes typed bytes through it.  Storing as `new char[n]`
		// (instead of `(char*)new ISC_X` etc.) lets FreeFieldSpace use a
		// single delete[] without typed-vs-char* delete UB.
		switch (pVar->sqltype & ~1)
		{
		case SQL_ARRAY:
		case SQL_BLOB:
			pVar->sqldata = new char[sizeof(ISC_QUAD)];
			memset(pVar->sqldata, 0, sizeof(ISC_QUAD));
			break;
		case SQL_TIMESTAMP:
			pVar->sqldata = new char[sizeof(ISC_TIMESTAMP)];
			memset(pVar->sqldata, 0, sizeof(ISC_TIMESTAMP));
			break;
		case SQL_TYPE_TIME:
			pVar->sqldata = new char[sizeof(ISC_TIME)];
			memset(pVar->sqldata, 0, sizeof(ISC_TIME));
			break;
		case SQL_TYPE_DATE:
			pVar->sqldata = new char[sizeof(ISC_DATE)];
			memset(pVar->sqldata, 0, sizeof(ISC_DATE));
			break;
		case SQL_TEXT:
			pVar->sqldata = new char[pVar->sqllen + 1];
			memset(pVar->sqldata, '\0', pVar->sqllen);
			pVar->sqldata[pVar->sqllen] = '\0';
			break;
		case SQL_VARYING:
			pVar->sqldata = new char[pVar->sqllen + 3];
			memset(pVar->sqldata, 0, 2);
			memset(pVar->sqldata + 2, '\0', pVar->sqllen);
			pVar->sqldata[pVar->sqllen + 2] = '\0';
			break;
		case SQL_SHORT:
			pVar->sqldata = new char[sizeof(short)];
			memset(pVar->sqldata, 0, sizeof(short));
			break;
		case SQL_LONG:
			// FB SQL_LONG is exactly 32 bits — allocate by int32_t size.
			// `long` is 64 bits on LP64 (Linux x86_64); using sizeof(long)
			// would over-allocate on Linux and confuse the engine.
			pVar->sqldata = new char[sizeof(int32_t)];
			memset(pVar->sqldata, 0, sizeof(int32_t));
			break;
		case SQL_INT64:
			pVar->sqldata = new char[sizeof(ISC_INT64)];
			memset(pVar->sqldata, 0, sizeof(ISC_INT64));
			break;
		case SQL_INT128:
			pVar->sqldata = new char[sizeof(FB_I128)];
			memset(pVar->sqldata, 0, sizeof(FB_I128));
			break;
		case SQL_FLOAT:
			pVar->sqldata = new char[sizeof(float)];
			memset(pVar->sqldata, 0, sizeof(float));
			break;
		case SQL_DOUBLE:
			pVar->sqldata = new char[sizeof(double)];
			memset(pVar->sqldata, 0, sizeof(double));
			break;
		default:
			break;
		}
		// ⭐ EVERY FIELD IS ASKED FOR ITS NULL, whatever it is described as - the twin of a parameter's (SetNull). A CASE of a
		// NOT NULL column beside a parameter is described as never NULL, the parameter taking the column's type whole: its
		// NULL came back as 0 and as "", a CASE with no ELSE read as a value (#1007).
		pVar->sqltype |= 1;
		pVar->sqlind = new short(-1);
	}
}

void ibDatabaseResultSetFirebird::FreeFieldSpace()
{
	if (m_pFields == NULL)
		return;

	// Iterate sqld (described columns), not sqln (allocated capacity) —
	// AllocateFieldSpace only touches [0, sqld); slots in [sqld, sqln) hold
	// uninitialised bytes from malloc and `pVar->sqldata != 0` would be
	// reading garbage.  Symmetric to AllocateFieldSpace.
	for (int i = 0; i < m_pFields->sqld; i++)
	{
		XSQLVAR* pVar = &(m_pFields->sqlvar[i]);
		// All sqldata slots are now `new char[size]` array allocations —
		// uniform array delete is correct and previous typed scalar delete
		// (e.g. `delete (char*)new ISC_TIME`) was UB.
		if (pVar->sqldata != 0) {
			delete[] pVar->sqldata;
			pVar->sqldata = nullptr;
		}
		if ((pVar->sqltype & 1) && (pVar->sqlind != 0)) {
			delete pVar->sqlind;
			pVar->sqlind = nullptr;
		}
	}

	// XSQLDA itself is allocated with malloc() (see firebirdDatabaseLayer
	// DoRunQueryWithResults / firebirdPreparedStatementWrapper); the
	// matching free() lives in Close(). Don't null m_pFields here — that
	// would leave Close()'s free() looking at NULL and leak the outer
	// struct.
}

// ⭐ THE NAMES THE STATEMENT GAVE ITS COLUMNS, WHOLE. The descriptor has room for 31 characters of one, and the engine
// gives a column 63: a longer name came back cut, its field was "not found in the resultset", and a reader that swallows
// that read nothing where a figure stood (`fld1172_NOpeningExpandedBalanceDr` as zero, 2026-12-26). So where a name
// fills its room the statement itself is asked for all of them; every other statement costs no call more.
void ibDatabaseResultSetFirebird::ReadFieldNames()
{
	m_fieldNames.clear();
	bool cut = false;
	const XSQLVAR* pVar = m_pFields->sqlvar;
	for (int i = 0; i < m_pFields->sqld; i++, pVar++)
	{
		m_fieldNames.push_back(ConvertFromUnicodeStream(pVar->synonymname));
		cut = cut || pVar->synonymname_length >= static_cast<ISC_SHORT>(sizeof(pVar->synonymname) - 1);
	}

	std::vector<char> answer(cut ? 32000 : 0);
	for (int next = 1; cut && next <= m_pFields->sqld; )
	{
		// From the column `next` on: an answer that does not fit ends with isc_info_truncated, and the rest is asked again.
		const char request[] = { isc_info_sql_sqlda_start, 2, static_cast<char>(next & 0xFF), static_cast<char>((next >> 8) & 0xFF),
			isc_info_sql_select, isc_info_sql_describe_vars, isc_info_sql_sqlda_seq, isc_info_sql_synonym, isc_info_sql_describe_end };
		ISC_STATUS_ARRAY status;
		if (m_pInterface->GetIscDsqlSqlInfo()(status, &m_pStatement, sizeof(request), request,
			static_cast<short>(answer.size()), answer.data()) != 0)
		{
			ibJournalWarning(ibT("db.firebird"), ibT("A result has a column name longer than its descriptor holds, and the statement did not give it"));
			return;
		}

		const int asked = next;
		int column = 0;
		const char* at = answer.data();
		const char* const end = at + answer.size();
		while (at < end && *at != isc_info_end && *at != isc_info_truncated)
		{
			const char item = *at++;
			if (item == isc_info_sql_select || item == isc_info_sql_describe_end)
				continue;   // said alone
			const short length = static_cast<short>(m_pInterface->GetIscVaxInteger()(at, 2));
			at += 2;
			if (item == isc_info_sql_sqlda_seq)
				column = static_cast<int>(m_pInterface->GetIscVaxInteger()(at, length));
			else if (item == isc_info_sql_synonym && column >= next && column <= m_pFields->sqld)
			{
				m_fieldNames[static_cast<size_t>(column) - 1] = ConvertFromUnicodeStream(std::string(at, static_cast<size_t>(length)).c_str());
				next = column + 1;
			}
			at += length;
		}
		if (next == asked)
			return;   // nothing more was said
	}
}

void ibDatabaseResultSetFirebird::PopulateFieldLookupMap()
{
	m_FieldLookupMap.clear();

	// Every column's name to its position in the XSQLDA->sqlvar array
	for (size_t i = 0; i < m_fieldNames.size(); i++)
		m_FieldLookupMap[m_fieldNames[i]] = static_cast<int>(i);   // as written: the map itself is case-blind (StringToIntMap)
}

// ⭐ FOUND, NOT WALKED. A field is asked for by name once per CELL — the column codec reads every value by
// its field's name — and this was a walk over every field of the row with a case-insensitive compare per
// field: 17 % of a forty-thousand-employee payroll's posting sat here (MEASURED 2026-09-11, Release, stack
// samples). One lookup instead — and of the name AS ASKED: an upper-cased copy per lookup was the next
// cost down the same path, so the map ignores case itself (StringToIntMap, databaseResultSet.h).
int ibDatabaseResultSetFirebird::LookupField(const ibString& strField)
{
	StringToIntMap::iterator SearchIterator = m_FieldLookupMap.find(strField);

	if (SearchIterator == m_FieldLookupMap.end())
	{
		// See sqliteResultSet.cpp for the rationale — caller code rarely
		// checks the -1 sentinel, so we throw to land in the unified
		// ibBackendException handler chain instead.
		ibDatabaseLayerException::Throw(
			ibBackendDatabaseException::Kind::Unknown,
			DATABASE_LAYER_FIELD_NOT_IN_RESULTSET,
			/*sqlState*/ ibEmptyString,
			ibT("Field '") + strField + ibT("' not found in the resultset"));
	}
	else
	{
		return ((*SearchIterator).second + 1); // Add +1 to make the result set 1-based rather than 0-based
	}
}

void ibDatabaseResultSetFirebird::InterpretErrorCodes()
{
	// Diagnostic-only — the real error is decoded below and surfaced
	// via SetErrorMessage. Was wxLogError previously, but that just
	// printed "I'm in this function" on every fbclient failure
	// without adding context.
	long nSqlCode = m_pInterface->GetIscSqlcode()(m_Status);
	// The primary gds code, as the layer records one (an interrupted fetch is isc_cancelled).
	const int code = ibDatabaseLayerFirebird::TranslateErrorCode(m_Status);
	SetErrorCode(code, ibDatabaseLayerFirebird::ClassifyDatabaseError(code));
	SetErrorMessage(ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface, nSqlCode, m_Status));
}

ibResultSetMetaData* ibDatabaseResultSetFirebird::GetMetaData()
{
	ibResultSetMetaData* pMetaData = new ibDatabaseResultSetMetaDataFirebird(m_pFields, m_fieldNames);
	LogMetaDataForCleanup(pMetaData);
	return pMetaData;
}


