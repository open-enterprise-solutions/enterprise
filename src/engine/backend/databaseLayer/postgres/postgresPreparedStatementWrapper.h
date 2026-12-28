#ifndef __POSTGRESQL_PREPARED_STATEMENT_WRAPPER_H__
#define __POSTGRESQL_PREPARED_STATEMENT_WRAPPER_H__

#include "postgresPreparedStatementParameterCollection.h"
#include "postgresInterface.h"

#include "backend/databaseLayer/databaseErrorReporter.h"
#include "backend/databaseLayer/databaseStringConverter.h"

#include "engine/libpq-fe.h"

class ibDatabaseResultSet;

class ibPreparedStatementPostgresWrapper : public ibDatabaseErrorReporter, public ibDatabaseStringConverter
{
public:
	// ctor
	ibPreparedStatementPostgresWrapper(ibInterfacePostgres* pInterface, PGconn* pDatabase, const ibString& strSQL);

	// dtor
	virtual ~ibPreparedStatementPostgresWrapper();

	// set field
	void SetParam(int nPosition, int nValue);
	void SetParam(int nPosition, double dblValue);
	void SetParam(int nPosition, const ibNumber& dblValue);
	void SetParam(int nPosition, const ibString& strValue);
	void SetParam(int nPosition);
	void SetParam(int nPosition, const void* pData, long nDataLength);
	void SetParam(int nPosition, const ibDateTimeParts& date);
	void SetParam(int nPosition, bool bValue);
	int GetParameterCount() const { return m_nParameterCount; }

	// The plan PostgreSQL chooses for it with the parameters it was last sent with (EXPLAIN — it is not run again); empty when
	// it does not say.
	ibString GetPlan();

	int DoRunQuery();
	ibDatabaseResultSet* DoRunQueryWithResults();

	// The statement throws from here, not from the layer, so the SQLSTATE
	// has to be on this reporter or the exception leaves with an empty one.
	ibString GetSqlState() const override { return m_sqlState; }

	// Frees the statement on the server, if it is kept there. Called by its owner's Close, once — not by this dtor: the owner's
	// array holds copies, and a temporary copy dying would free a statement still in use.
	void Deallocate();

private:
	// The statement run with the parameters set, and its result; a refusal throws.
	PGresult* Execute();

	ibInterfacePostgres* m_pInterface;
	PGconn* m_pDatabase;
	std::string m_sql;       // as it is sent: its parameters numbered, in UTF-8
	bool m_hasRun = false;
	int m_nParameterCount;   // counted once, as the statement is made: every parameter set asks it
	ibString m_strStatementName;   // what the server keeps it under; empty — it does not

	ibPreparedStatementPostgresParameterCollection m_Parameters;
	ibString m_sqlState;
};

#endif // __POSTGRESQL_PREPARED_STATEMENT_WRAPPER_H__

