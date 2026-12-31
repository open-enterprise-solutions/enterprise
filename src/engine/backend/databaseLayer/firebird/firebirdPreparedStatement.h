#ifndef __FIREBIRD_PREPARED_STATEMENT_H__
#define __FIREBIRD_PREPARED_STATEMENT_H__

#include <vector>

#include "engine/ibase.h"

#include "backend/databaseLayer/preparedStatement.h"
#include "firebirdPreparedStatementWrapper.h"
#include "firebirdInterface.h"

class ibDatabaseResultSet;

typedef std::vector<ibPreparedStatementFirebirdWrapper*> FirebirdStatementVector;

class ibPreparedStatementFirebird : public ibPreparedStatement
{
public:
	// ctor
	ibPreparedStatementFirebird(ibInterfaceFirebird* pInterface, isc_db_handle pDatabase, isc_tr_handle pTransaction);

	// dtor
	virtual ~ibPreparedStatementFirebird();

	virtual void Close();

	bool AddPreparedStatement(const ibString& strSQL);

	// get field
	virtual void SetParamInt(int nPosition, int nValue);
	virtual void SetParamDouble(int nPosition, double dblValue);
	virtual void SetParamNumber(int nPosition, const ibNumber& dblValue);
	virtual void SetParamString(int nPosition, const ibString& strValue);
	virtual void SetParamNull(int nPosition);
	virtual void SetParamBlob(int nPosition, const void* pData, long nDataLength);
	virtual void SetParamDate(int nPosition, const ibDateTime& date);
	virtual void SetParamBool(int nPosition, bool bValue);
	virtual int GetParameterCount();

	// The plan of its last statement — the one that hands the rows back — as Firebird writes it.
	virtual ibString GetPlan();

	virtual int RunQuery();
	virtual ibDatabaseResultSet* RunQueryWithResults();

	static ibPreparedStatementFirebird* CreateStatement(ibInterfaceFirebird* pInterface, isc_db_handle pDatabase, isc_tr_handle pTransaction, const ibString& strSQL);

	void SetManageTransaction(bool bManageTransaction) { m_bManageTransaction = bManageTransaction; }
	void SetReadOnly(bool bReadOnly) { m_bReadOnly = bReadOnly; }

private:

	int FindStatementAndAdjustPositionIndex(int* pPosition);
	void SetInvalidParameterPositionError(int nPosition);
	void InterpretErrorCodes();


	bool m_bManageTransaction;
	bool m_bReadOnly = false;   // the transaction it manages only reads (ibDatabaseLayerFirebird::GetReadingMode)

	isc_tr_handle m_pTransaction;
	isc_db_handle m_pDatabase;

	FirebirdStatementVector m_Statements;
	ISC_STATUS_ARRAY m_Status;

	ibInterfaceFirebird* m_pInterface;
};

#endif // __FIREBIRD_PREPARED_STATEMENT_H__

