#include "postgresParameter.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/databaseLayer/databaseLayerException.h"   // ibBackendDatabaseException — a kind it cannot render

#include <cstring>

// ctor
ibDatabaseParameterPostgres::ibDatabaseParameterPostgres() : m_nParameterType(ibDatabaseParameterPostgres::PARAM_NULL)
{
}

// A value's text goes to the wire as it came: encoded here, straight from its own characters, and the bytes
// kept — no string made to hold it until GetDataPtr.
ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(const ibString& strValue) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_STRING), m_CharBufferValue(ConvertToUnicodeStream(strValue)), m_nBufferLength(strValue.Length())
{
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(int nValue) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_INT)
{
	m_strValue = ibString::Format(ibT("%d"), nValue);
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(double dblValue) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_DOUBLE)
{
	m_strValue = ibString::Format(ibT("%f"), dblValue);
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(const ibNumber &dblValue) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_NUMBER)
{
	m_strValue = dblValue.ToString();
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(bool bValue) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_BOOL)
{
	m_strValue = ibString::Format(ibT("%d"), bValue);
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(const ibDateTimeParts& date) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_DATETIME)
{
	m_strDateValue = ibString::Format(ibT("%04d-%02u-%02u %02u:%02u:%02u"),
		date.m_year, date.m_month, date.m_day, date.m_hour, date.m_minute, date.m_second);
	m_nBufferLength = m_strDateValue.Length();
}

ibDatabaseParameterPostgres::ibDatabaseParameterPostgres(const void* pData, long nDataLength) : m_nParameterType(ibDatabaseParameterPostgres::PARAM_BLOB)
{
	void* pBuffer = m_BufferValue.GetWriteBuf(nDataLength);
	memcpy(pBuffer, pData, nDataLength);
	m_nBufferLength = nDataLength;
}

long ibDatabaseParameterPostgres::GetDataLength()
{
	return m_nBufferLength;
}

long* ibDatabaseParameterPostgres::GetDataLengthPointer()
{
	return &m_nBufferLength;
}

const void* ibDatabaseParameterPostgres::GetDataPtr()
{
	const void *pReturn = nullptr;

	switch (m_nParameterType)
	{
	case ibDatabaseParameterPostgres::PARAM_STRING:
		pReturn = m_CharBufferValue.c_str();   // encoded when the value was given (the constructor)
		break;
	case ibDatabaseParameterPostgres::PARAM_INT:
		m_CharBufferValue = ConvertToUnicodeStream(m_strValue);
		pReturn = m_CharBufferValue.c_str();
		break;
	case ibDatabaseParameterPostgres::PARAM_DOUBLE:
		m_CharBufferValue = ConvertToUnicodeStream(m_strValue);
		pReturn = m_CharBufferValue.c_str();
		break;
	case ibDatabaseParameterPostgres::PARAM_NUMBER:
		m_CharBufferValue = ConvertToUnicodeStream(m_strValue);
		pReturn = m_CharBufferValue.c_str();
		break;
	case ibDatabaseParameterPostgres::PARAM_DATETIME:
		m_CharBufferValue = ConvertToUnicodeStream(m_strDateValue);
		pReturn = m_CharBufferValue.c_str();
		break;
	case ibDatabaseParameterPostgres::PARAM_BOOL:
		m_CharBufferValue = ConvertToUnicodeStream(m_strValue);
		pReturn = m_CharBufferValue.c_str();
		break;
	case ibDatabaseParameterPostgres::PARAM_BLOB:
		pReturn = m_BufferValue.GetData();
		break;
	case ibDatabaseParameterPostgres::PARAM_NULL:
		pReturn = nullptr;
		break;
	default:
		// ⭐ RAISES rather than returning nullptr. PARAM_NULL above returns nullptr because a NULL is
		// what it MEANS; falling here means the kind is one this parameter cannot render, and
		// answering with the same nullptr makes "I do not know what this is" indistinguishable from
		// "this is deliberately empty" — a value silently becomes a NULL column, which reads back as
		// a legitimately absent one forever after.
		//
		// Unreachable today: every constructor sets a known kind. It is written anyway because the
		// Firebird driver's equivalent default was unreachable too, right up until a caller reached
		// it, and it cost a day of looking for a phantom (docs/private/query-engine-layers.md).
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Driver, ibBackendDatabaseException::Format(
			_("PostgreSQL: a parameter of kind %d cannot be rendered for binding"),
			(int)m_nParameterType));
		break;
	};

	return pReturn;
}

int ibDatabaseParameterPostgres::GetParameterType()
{
	return m_nParameterType;
}

bool ibDatabaseParameterPostgres::IsBinary()
{
	return (ibDatabaseParameterPostgres::PARAM_BLOB == m_nParameterType);
}

