#include "firebirdParameter.h"
#include "firebirdDatabaseLayer.h"
#include "firebirdBlobCompression.h"
#include "backend/databaseLayer/databaseLayerException.h"

#include <bit>   // std::bit_cast — an unsigned BIGINT written with its bits as they are
#include <cstring>

void ibDatabaseParameterFirebird::RequireParameterBuffer() const
{
	if (m_pParameter != nullptr && m_pParameter->sqldata != nullptr)
		return;
	ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
		_("Firebird: parameter buffer is not allocated (the prepared statement has no such parameter) - the table structure is likely out of date")));
}

// ctor
ibDatabaseParameterFirebird::ibDatabaseParameterFirebird(ibInterfaceFirebird* pInterface, XSQLVAR* pVar) : m_nParameterType(ibDatabaseParameterFirebird::PARAM_NULL)
{
	m_pInterface = pInterface;
	m_pParameter = pVar;

	m_nNullFlag = -1;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

// ⭐ THE NULLABLE BIT IS WHAT MAKES THE INDICATOR COUNT. Firebird reads sqlind only where sqltype carries bit 1, and
// where it does not it wants data - so a NULL bound into a parameter described without the bit was refused as
// "empty pointer to data", naming an SQLVAR index and no column. A catalog FOLDER, whose item-only attributes are NULL,
// could not be written at all (2026-11-19). A NOT NULL column is still refused - by the server, in its own words.
void ibDatabaseParameterFirebird::SetNull()
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_NULL;

	m_pParameter->sqltype |= 1;
	m_nNullFlag = -1;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

void ibDatabaseParameterFirebird::Set(const ibString& strValue)
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_STRING;
	m_strValue = strValue;

	// A STRING OF NO LIMIT — the slot described as a text blob (ibCanonicalKind::Text) has no buffer to copy into
	// (AllocateParameterSpace): the string's own bytes go into a blob of their own (ResetBlob), with no envelope, and
	// are read back as they are (ibDatabaseResultSetFirebird::GetResultBlob)
	if ((m_pParameter->sqltype & ~1) == SQL_BLOB && m_pParameter->sqlsubtype == isc_blob_text) {
		m_nParameterType = ibDatabaseParameterFirebird::PARAM_BLOB;
		const std::string bytes = ConvertToUnicodeStream(m_strValue);
		const size_t size = bytes.length();
		if (size > 0) {
			void* pBuffer = m_BufferValue.GetWriteBuf(size);
			memcpy(pBuffer, bytes.data(), size);
			m_BufferValue.UngetWriteBuf(size);
		}
		m_nBufferLength = static_cast<long unsigned int>(size);

		m_nNullFlag = 0;
		m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
		return;
	}

	// Set to SQL_TEXT manually. The bytes are made once and their length read off them — asking for the
	// length separately converted the whole string a second time.
	const std::string valueBuffer = ConvertToUnicodeStream(m_strValue);
	unsigned int length = static_cast<unsigned int>(valueBuffer.length());

	m_pParameter->sqltype = SQL_TEXT | 1;

	// NO BUFFER MEANS NO SUCH PARAMETER — say so, do not write into nothing.
	//
	// sqldata is allocated by the driver when the statement is DESCRIBED, one slot per placeholder
	// the prepared SQL actually has. A null here means the bind is addressing a parameter the
	// statement does not carry — the usual cause being a schema the code believes in and the
	// database does not (a column added to the layout, the table not yet restructured).
	//
	// It used to memcpy straight into it, so that mismatch arrived as an access violation inside
	// the CRT with nothing on the stack naming a column — a crash where a message belonged.
	if (m_pParameter->sqldata == nullptr) {
		RequireParameterBuffer();
		return;
	}

	// Raw bytes — wxStrncpy treated the buffer as wide chars and on Windows
	// (wxChar = wchar_t = 2 bytes) walked twice as far as `length`. The
	// driver hands UTF-8 to FB, so a plain memcpy of `length` bytes is the
	// only correct copy.
	//
	// ⭐⭐ CLAMPED TO THE BUFFER THAT EXISTS, AND THE CAPACITY IS READ FIRST.
	//
	// sqldata was allocated when the statement was DESCRIBED, sized from the parameter's declared
	// width (AllocateParameterSpace: `new char[sqllen + 1]` for SQL_TEXT, `+ 3` for SQL_VARYING).
	// The value's encoded length is an unrelated number — a string longer than the column it is
	// compared against wrote straight past the allocation, and heap corruption surfaces wherever the
	// next allocation happens to live, never here.
	//
	// The order matters as much as the clamp: the assignment below REPLACES sqllen with the value's
	// length, so after it there is no record of how much room the buffer has. Anything that clamps
	// later would be clamping against the value it just wrote. The two sibling branches in
	// SetParamBlob already clamp this way; this setter was the one that did not.
	// ⚠ AND ZERO MEANS "I DO NOT KNOW", NOT "THERE IS NO ROOM". Written as
	// `capacity = sqllen > 0 ? sqllen : 0`, an undescribed parameter clamped every value to NOTHING —
	// so a string went in and came back EMPTY, with the write reporting success. Caught 2026-08-14 on
	// a chart of accounts: the code survived (it is written through another path) and the description
	// was blank after every save.
	//
	// Two opposite facts must not share one number. Clamp only where the room is actually known.
	if (m_pParameter->sqllen > 0 && length > (unsigned int)m_pParameter->sqllen)
		length = (unsigned int)m_pParameter->sqllen;

	memcpy(m_pParameter->sqldata, valueBuffer.c_str(), length);
	m_pParameter->sqllen = (ISC_SHORT)length;

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

void ibDatabaseParameterFirebird::Set(const ibNumber& dblValue)
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_NUMBER;
	XSQLVAR* const pVar = m_pParameter;

	int nType = (m_pParameter->sqltype & ~1);

	// ⭐⭐ A SCALED COLUMN IS AN INTEGER WITH THE POINT IMPLIED, AND EVERY INTEGER TYPE CARRIES ONE.
	//
	// Firebird stores NUMERIC(p,s) as an integer of p digits and remembers the scale beside it, so a
	// value must be multiplied by 10^-sqlscale before it is written and divided by the same power when
	// it is read. The read side does that for every integer type (firebirdResultSet.cpp); the write
	// side did it in TWO of the four — SQL_INT64 and SQL_INT128 scaled, SQL_SHORT and SQL_LONG did not.
	//
	// It is not a corner: Firebird maps NUMERIC(1..4,s) to SMALLINT and NUMERIC(5..9,s) to INTEGER, so
	// an ordinary money declaration — `Number(9,2)` — took the unscaled branch. 1234.56 was written as
	// 1234 and read back as 12.34: a hundredfold understatement, silent, on the write path of the
	// default driver. The multiplication is written ONCE now, because a rule spelled per branch is a
	// rule two branches can miss.
	const auto scaledForStorage = [&pVar](const ibNumber& value) {
		ibNumber stored = value;
		for (int i = 0; i < -pVar->sqlscale; i++)
			stored *= 10;
		return stored;
	};

	// ⚠ AND THE STORED INTEGER MUST FIT. `ToInt()` (no argument) CLAMPS at INT_MAX and the clamped
	// value then wraps modularly into a 16-bit field — 40000 stored as -25536, a sign flip on money.
	// The checked form reports instead, and a report is the only honest answer here: a number that does
	// not fit the column cannot be written, and writing a different one is worse than refusing.
	//
	// ⚠ The description is DATA, so it rides as an ARGUMENT: `Error` is a printf-style vararg, and a
	// value handed in as the format string would read any '%' inside it as a specifier.
	const auto storedInteger = [](const ibNumber& stored, int64_t low, int64_t high, const ibChar* what) {
		int64_t out = 0;
		if (stored.ToInt(out) != 0 || out < low || out > high) {
			ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Constraint, ibBackendDatabaseException::Format(
				_("Firebird: the value does not fit the %s column it is written to (scaled: %s)"),
				what, stored.ToString()));
		}
		return out;
	};

	if (nType == SQL_SHORT)
	{
		m_numValue = scaledForStorage(dblValue);
		m_sValue   = static_cast<short>(storedInteger(m_numValue, -32768, 32767, ibT("SMALLINT")));
		m_pParameter->sqldata = (char*)&m_sValue;
	}
	else if (nType == SQL_FLOAT)
	{
		// Not scaled, and not scalable: a FLOAT column carries no sqlscale — the point is in the value.
		m_numValue = dblValue;
		m_fValue = dblValue.ToFloat();
		m_pParameter->sqldata = (char*)&m_fValue;
	}
	else if (nType == SQL_DOUBLE)
	{
		m_numValue = dblValue;
		m_dblValue = dblValue.ToDouble();
		m_pParameter->sqldata = (char*)&m_dblValue;
	}
	else if (nType == SQL_LONG)
	{
		m_numValue = scaledForStorage(dblValue);
		m_nValue   = static_cast<int32_t>(storedInteger(m_numValue, -2147483648LL, 2147483647LL, ibT("INTEGER")));
		m_pParameter->sqldata = (char*)&m_nValue;
	}
	else if (nType == SQL_INT64)
	{
		// ⚠ THE RETURN CODE IS READ. On overflow ToInt leaves `out` UNTOUCHED, so ignoring it wrote a
		// ZERO — and this branch carries more than money: `_RTRef` holds an ibClassId, an UNSIGNED
		// 64-bit value whose plugin range (0x80..0xFF) and raw-FNV ids have the top bit set. A reference
		// whose type stored as 0 is a row whose identity cannot be read back.
		//
		// So a value past INT64_MAX is not an error here — it is 64 bits that do not happen to be a
		// signed number, and a BIGINT column holds 64 bits either way. It is stored as the same bit
		// pattern, which round-trips exactly; only a value that fits NEITHER reading is refused.
		//
		// 🛑 …OF A BIGINT ALONE. A NUMERIC(18, s) lies in the same sixty-four bits and is a NUMBER: read back, the pattern
		// is another one — 12345678901234 under six decimals was written with no word and came back as −6101065172475
		// (2026-12-29). The column says which it is: a BIGINT has no subtype, a NUMERIC and a DECIMAL have theirs.
		m_numValue = scaledForStorage(dblValue);
		int64_t int64val = 0;
		if (m_numValue.ToInt(int64val) != 0) {
			unsigned long long bits = 0;
			if (pVar->sqlsubtype != 0 || m_numValue.ToInt(bits) != 0) {
				ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Constraint, ibBackendDatabaseException::Format(
					_("Firebird: the value does not fit the BIGINT column it is written to (scaled: %s)"),
					m_numValue.ToString()));
			}
			int64val = std::bit_cast<int64_t>(bits);
		}
		// The same guard the string setter carries, for the same reason: these two branches are
		// the only numeric ones that write into a buffer the DESCRIBE allocated rather than pointing
		// sqldata at a member of their own. A null here is a bind addressing a parameter the
		// statement does not have, and it used to arrive as an access violation inside the CRT.
		RequireParameterBuffer();
		memcpy(m_pParameter->sqldata, &int64val, sizeof(int64val));
	}
	else if (nType == SQL_INT128)
	{
		m_numValue = scaledForStorage(dblValue);
		RequireParameterBuffer();
		m_numValue.To128Bytes(reinterpret_cast<uint8_t*>(m_pParameter->sqldata));
	}
	else
	{
		// ⭐ RAISES, and it did not used to. A refused bind is the caller putting a value of one kind
		// where the statement expects another — the parameter simply stays unbound, the statement
		// then runs, and the caller is told nothing. That turned a wrong bind into a write that
		// REPORTED SUCCESS AND STORED NOTHING (a tabular section saving cleanly and reopening empty),
		// which is the worst shape a data-layer failure can take. The neighbouring guards in this
		// same function already raise; this one only logged.
		//
		// The SQL type is in the message because it is the whole diagnosis: it says what the
		// statement wanted, and the caller knows what it sent.
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("Firebird: a number was bound to a parameter the statement declares as SQL type %d"),
			nType));
	}

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

void ibDatabaseParameterFirebird::Set(int nValue)
{
	// ⭐ AN INTEGER GOES WHERE THE SLOT'S TYPE SAYS, as a number does (Set(ibNumber) above). This used to point
	// the slot at four bytes whatever it was declared as: right for an INTEGER, a misread for a SMALLINT, and
	// for a BIGINT eight bytes read from four, over the buffer the describe made for it. An INTEGER with no scale
	// — the codec's type tags — is written as it is; every other numeric slot takes the number's road, which
	// scales and checks the fit. Any other slot is refused, as the neighbouring setters refuse theirs: pointing
	// it at four bytes of a member left the describe's buffer behind, and — the parameter living on for the
	// statement's next rows — handed a later string bind that member to copy into.
	const int nType = (m_pParameter->sqltype & ~1);
	const bool numeric = nType == SQL_SHORT || nType == SQL_LONG || nType == SQL_INT64 || nType == SQL_INT128
		|| nType == SQL_FLOAT || nType == SQL_DOUBLE;
	if (numeric && !(nType == SQL_LONG && m_pParameter->sqlscale == 0)) {
		Set(ibNumber(nValue));
		m_nParameterType = ibDatabaseParameterFirebird::PARAM_INT;
		return;
	}
	if (nType != SQL_LONG)
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("Firebird: an integer was bound to a parameter the statement declares as SQL type %d"), nType));

	m_nParameterType = ibDatabaseParameterFirebird::PARAM_INT;
	m_nValue = nValue;

	m_pParameter->sqldata = (char*)&m_nValue;

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

void ibDatabaseParameterFirebird::Set(double dblValue)
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_DOUBLE;

	int nType = (m_pParameter->sqltype & ~1);

	if (nType == SQL_FLOAT)
	{
		m_fValue = dblValue;
		m_pParameter->sqldata = (char*)&m_fValue;
	}
	else if (nType == SQL_DOUBLE)
	{
		m_dblValue = dblValue;
		m_pParameter->sqldata = (char*)&m_dblValue;
	}
	else
	{
		// Raises for the same reason the number branch above does — see the note there.
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("Firebird: a double was bound to a parameter the statement declares as SQL type %d"),
			nType));
	}

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

// A boolean is a SMALLINT here (the codec's type), so it goes the integer's road: into the slot's own width,
// not four bytes pointed at whatever the slot was declared as.
void ibDatabaseParameterFirebird::Set(bool bValue)
{
	Set(bValue ? 1 : 0);
	m_bValue = bValue;
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_BOOL;
}

void ibDatabaseParameterFirebird::Set(const ibDateTimeParts& date)
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_DATETIME;

	// The parts as they are - what isc_encode_timestamp takes is a calendar reading, and a calendar
	// reading is what a date value holds (fdatetime.h). Nothing here asks the machine's clock.
	struct tm dateAsTm = {};
	dateAsTm.tm_sec = static_cast<int>(date.m_second);
	dateAsTm.tm_min = static_cast<int>(date.m_minute);
	dateAsTm.tm_hour = static_cast<int>(date.m_hour);
	dateAsTm.tm_mday = static_cast<int>(date.m_day);
	dateAsTm.tm_mon = static_cast<int>(date.m_month) - 1;
	dateAsTm.tm_year = date.m_year - 1900;
	m_pInterface->GetIscEncodeTimestamp()(&dateAsTm, &m_Date);

	m_nBufferLength = sizeof(ISC_TIMESTAMP);

	// ⭐⭐ THE DECLARED TYPE DECIDES WHERE THE VALUE GOES — AND WHOSE BYTES THOSE ARE.
	//
	// AllocateParameterSpace decides about sqldata per type: a TIMESTAMP gets the deliberate nullptr a
	// setter later points at a member of its own; a DATE and a TIME get a buffer of their own size,
	// which FreeParameterSpace releases with delete[]. This setter pointed sqldata at m_Date for
	// all three. For a DATE that leaked the buffer and handed delete[] the address of a member, and
	// the debug heap stopped the process on the first write of a date-only column (a calculation
	// register's periods, 2026-09-10); a TIME did the same and sent the day number as the time.
	//
	// So a buffer the describe made is written INTO — the rule the INT64 branch keeps — and only the
	// timestamp points at the member. ISC_TIMESTAMP is {ISC_DATE, ISC_TIME}: each narrower type is one
	// half of the value already encoded.
	const int nType = (m_pParameter->sqltype & ~1);
	if (nType == SQL_TIMESTAMP)
	{
		m_pParameter->sqldata = (char*)&m_Date;
	}
	else if (nType == SQL_TYPE_DATE)
	{
		RequireParameterBuffer();
		memcpy(m_pParameter->sqldata, &m_Date.timestamp_date, sizeof(ISC_DATE));
	}
	else if (nType == SQL_TYPE_TIME)
	{
		RequireParameterBuffer();
		memcpy(m_pParameter->sqldata, &m_Date.timestamp_time, sizeof(ISC_TIME));
	}
	else
	{
		// Raises for the same reason the number branch above does — see the note there.
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("Firebird: a date was bound to a parameter the statement declares as SQL type %d"),
			nType));
	}

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

void ibDatabaseParameterFirebird::Set(const void* pData, long nDataLength)
{
	m_nParameterType = ibDatabaseParameterFirebird::PARAM_BLOB;

	int nType = (m_pParameter->sqltype & ~1);

	if (nType == SQL_BLOB) {
		// Wrap with our OESC-magic header. The wrap step decides
		// whether to zlib-compress the body (size threshold + worth-it
		// ratio) or store raw under the header. Either way the result
		// is what ends up on disk via ResetBlob's putSegment loop.
		// Read path (firebirdResultSet::GetResultBlob) detects the
		// magic and decompresses transparently; legacy BLOBs that
		// pre-date this code path have no magic and pass through
		// untouched.
		ibMemoryBuffer wrapped = ibFirebirdBlobCompression::Wrap(pData, nDataLength);
		const size_t wrappedSize = wrapped.GetDataLen();
		void* pBuffer = m_BufferValue.GetWriteBuf(wrappedSize);
		memcpy(pBuffer, wrapped.GetData(), wrappedSize);
		m_BufferValue.UngetWriteBuf(wrappedSize);
		m_nBufferLength = static_cast<long unsigned int>(wrappedSize);
	}
	else if (nType == SQL_TEXT) {
		// Fixed-length CHAR / BINARY column: raw bytes go straight into
		// sqldata (allocated to sqllen + 1 in AllocateParameterSpace).
		// Clamp to the column's declared length to avoid running past
		// the allocation; FB compares CHAR/BINARY by full declared
		// length so a short-bound buffer wouldn't match anyway.
		// ⚠ cap == 0 means UNDESCRIBED, not "no room" — clamping to it would bind nothing (see the string
		// setter above, where exactly that emptied every value).
		const long cap = (long)m_pParameter->sqllen;
		const long n   = (cap > 0 && nDataLength > cap) ? cap : nDataLength;
		RequireParameterBuffer();
		memcpy(m_pParameter->sqldata, pData, n);
	}
	else if (nType == SQL_VARYING) {
		// Variable-length VARCHAR / VARBINARY — FB describes unnamed
		// `?` parameters bound for CHAR(N) columns as SQL_VARYING in
		// some builds.  Layout in sqldata is [std::uint16_t length][N data bytes]
		// (length prefix is little-endian on x86/x64). Without this
		// branch SetParamBlob was a silent no-op against varying-typed
		// params, leaving sqldata zero-init and breaking equality
		// against a binary column whose stored value is non-zero.
		// ⚠ cap == 0 means UNDESCRIBED, not "no room" — clamping to it would bind nothing (see the string
		// setter above, where exactly that emptied every value).
		const long cap = (long)m_pParameter->sqllen;
		const long n   = (cap > 0 && nDataLength > cap) ? cap : nDataLength;
		// Length prefix as ISC_USHORT.
		ISC_USHORT len = (ISC_USHORT)n;
		RequireParameterBuffer();
		memcpy(m_pParameter->sqldata, &len, sizeof(ISC_USHORT));
		memcpy(m_pParameter->sqldata + sizeof(ISC_USHORT), pData, n);
	}
	else {
		// Raises for the same reason the number branch above does. Left to fall through, the slot kept no data
		// and was marked set, and the engine refused the whole statement far from here: bytes of a reference bound
		// to a TIMESTAMP read "empty pointer to data at SQLVAR index 13" (2026-11-19).
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Syntax, ibBackendDatabaseException::Format(
			_("Firebird: bytes were bound to a parameter the statement declares as SQL type %d"),
			nType));
	}

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator
}

bool ibDatabaseParameterFirebird::ResetBlob(isc_db_handle database, isc_tr_handle transaction)
{
	// If the databaes and transaction handles aren't valid then don't try to do anything
	if ((database == 0) || (transaction == 0))
		return false;

	//m_BlobId = NULL;
	m_pBlob = 0;
	ISC_STATUS_ARRAY    status;              /* status vector */
	void* pData = m_BufferValue.GetData();
	int nDataLength = m_nBufferLength;//m_BufferValue.GetDataLen();

	memset(&m_BlobId, 0, sizeof(m_BlobId));
	int nReturn = m_pInterface->GetIscCreateBlob2()(status, &database, &transaction, &m_pBlob, &m_BlobId, 0, NULL);
	if (nReturn != 0)
	{
		const long nSqlCode = m_pInterface->GetIscSqlcode()(status);
		ibDatabaseLayerException::Throw(
			ibDatabaseLayerFirebird::ClassifyDatabaseError(ibDatabaseLayerFirebird::TranslateErrorCode(status)),
			ibDatabaseLayerFirebird::TranslateErrorCode(status),
			/*sqlState*/ ibEmptyString,
			ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface, nSqlCode, status));
	}

	int dataFetched = 0;
	char* dataPtr = (char*)pData;
	while (dataFetched < nDataLength)
	{
		unsigned short segLen = (nDataLength - dataFetched) < 0xFFFF ? (nDataLength - dataFetched) : 0xFFFF;
		nReturn = m_pInterface->GetIscPutSegment()(status, &m_pBlob, segLen, dataPtr);
		if (nReturn != 0)
		{
			const long nSqlCode = m_pInterface->GetIscSqlcode()(status);
			ibDatabaseLayerException::Throw(
				ibDatabaseLayerFirebird::ClassifyDatabaseError(ibDatabaseLayerFirebird::TranslateErrorCode(status)),
				ibDatabaseLayerFirebird::TranslateErrorCode(status),
				/*sqlState*/ ibEmptyString,
				ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface, nSqlCode, status));
		}

		dataFetched += segLen;
		dataPtr += segLen;
	}

	nReturn = m_pInterface->GetIscCloseBlob()(status, &m_pBlob);

	if (nReturn != 0)
	{
		const long nSqlCode = m_pInterface->GetIscSqlcode()(status);
		ibDatabaseLayerException::Throw(
			ibDatabaseLayerFirebird::ClassifyDatabaseError(ibDatabaseLayerFirebird::TranslateErrorCode(status)),
			ibDatabaseLayerFirebird::TranslateErrorCode(status),
			/*sqlState*/ ibEmptyString,
			ibDatabaseLayerFirebird::TranslateErrorCodeToString(m_pInterface, nSqlCode, status));
	}

	m_pParameter->sqldata = (char*)&m_BlobId;

	m_nNullFlag = 0;
	m_pParameter->sqlind = &m_nNullFlag; // NULL indicator

	return true;
}

ibDatabaseParameterFirebird::~ibDatabaseParameterFirebird()
{
}

