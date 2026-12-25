// The settings' table of a base put together by a test, as the base makes it (ibApplicationInstance::CreateTableSettings).

#ifndef _IB_TEST_SETTINGS_TABLE_H_
#define _IB_TEST_SETTINGS_TABLE_H_

#include "backend/appData.h"                                // settings_table
#include "backend/databaseLayer/databaseQueryBuilder.h"

inline void CreateSettingsTable()
{
	ibDatabaseQueryBuilder q;
	q.Execute(ibCreateTable(settings_table, {
		{ ibT("entryKey"),   ibTypeString(64),  false, true,  nullptr },
		{ ibT("category"),   ibTypeInteger(),   true,  false, nullptr },
		{ ibT("objectKey"),  ibTypeString(128), true,  false, nullptr },
		{ ibT("settingKey"), ibTypeString(128), true,  false, ibConst(ibValue(ibEmptyString)) },
		{ ibT("userKey"),    ibTypeString(36),  true,  false, ibConst(ibValue(ibEmptyString)) },
		{ ibT("changed"),    ibTypeDate(),      true,  false, nullptr },
		{ ibT("dataSize"),   ibTypeInteger(),   true,  false, nullptr },
		{ ibT("binaryData"), ibTypeBlob(),      true,  false, nullptr },
	}));
}

#endif
