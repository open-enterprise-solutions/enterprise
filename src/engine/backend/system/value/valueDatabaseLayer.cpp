////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value DatabaseLayer 
////////////////////////////////////////////////////////////////////////////

#include "valueDatabase.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/session/session.h"

//////////////////////////////////////////////////////////////////////

enum
{
	ePrepareStatement,
	eRunQuery,
	eRunQueryWithResults,
};

ibValueDatabaseLayer::ibValueDatabaseLayer() :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE)
{
}

ibValueDatabaseLayer::~ibValueDatabaseLayer()
{
}

void ibValueDatabaseLayer_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendFunc(ibT("PrepareStatement"), 1, ibT("PrepareStatement(string: query, ...)"));
	helper.AppendFunc(ibT("RunQuery"), 1, ibT("RunQuery(string: query, ...)"));
	helper.AppendFunc(ibT("RunQueryWithResults"), 1, ibT("RunQueryWithResults(string: query, ...)"));
}

#include "backend/backend_exception.h"
#include "backend/metadataApplication.h"   // activeMetaData — whose rights the running session folds

bool ibValueDatabaseLayer::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) //function call
{
	// ⭐⭐ THE ONE HATCH, CLOSED BY THE RIGHT THAT NAMES IT. Every other road to the data passes the
	// engine — the access policy, the row-level restrictions, the register rules; this one hands a
	// script the session's raw connection, so what it runs is answered by nobody. That is a tool for
	// the person who administers the data, and only for them: DataAdministration, the same right the
	// studio's administration menu asks. (Nothing runs for the caret's walk anyway — it answers stubs.)
	//
	// ⭐ THE CARET'S WALK FOR COMPLETION RUNS NO SQL — in any editor, not only the studio's. It reaches
	// these methods by CALLING them (and replays earlier calls on the same value), so a literal statement
	// typed above the caret would be executed on Ctrl+Space; the stubs below are what it gets instead. Asked
	// of the evaluation, not of the process: the studio runs no other script, and the frontend's editors
	// complete with the same walk in the client too — the composer's expression editor (census, 2026-10-01).
	const bool completing = ibBackendException::IsEvalComplete();
	if (!completing && activeMetaData != nullptr && !activeMetaData->AccessRight_DataAdministration())
		ibBackendAccessException::Error(_("DatabaseLayer runs raw SQL past the access policy - it needs the Data administration right"));

	// A statement is DATA, not a format: the three doors below are printf-style, and a script's SQL
	// handed to them as the format turned any per cent sign in it (a LIKE pattern) into a conversion
	// specifier — the same fault fixed at eight engine call sites (2026-09-15), reachable here from
	// a script.
	if (lMethodNum == ePrepareStatement)
	{
		if (!completing)
		{
			ibPreparedStatement* preparedStatement = ses_query->PrepareStatement(ibT("%s"), paParams[0]->GetString());
			if (preparedStatement == nullptr) {
				ibBackendRuntimeException::Error(ibBackendRuntimeException::GetLastError());
				return false;
			}
			pvarRetValue = new ibValuePreparedStatement(preparedStatement);
			return true;
		}

		pvarRetValue = new ibValuePreparedStatement();
		return true;
	}
	else if (lMethodNum == eRunQuery)
	{
		if (!completing)
			pvarRetValue = ses_query->RunQuery(ibT("%s"), paParams[0]->GetString());
		return true;
	}
	else if (lMethodNum == eRunQueryWithResults)
	{
		if (!completing)
		{
			ibDatabaseResultSet* resultSet = ses_query->RunQueryWithResults(ibT("%s"), paParams[0]->GetString());
			if (resultSet == nullptr) {
				ibBackendRuntimeException::Error(ses_query->GetErrorMessage());
				return false;
			}
			pvarRetValue = new ibValueResultSet(resultSet);
			return true;
		}

		pvarRetValue = new ibValueResultSet();
		return true;
	}

	return false;
}

bool ibValueDatabaseLayer::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) //procudre call
{
	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueDatabaseLayer, "DatabaseLayer", value_to_clsid("VL_DBLY"));
