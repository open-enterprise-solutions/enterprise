////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : constants - db
////////////////////////////////////////////////////////////////////////////

#include "metaStoredValueObject.h"
#include "backend/databaseLayer/databaseErrorCodes.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"   // L2 door — TableExists / Execute(DDL) / IsOpen, no raw ibDatabaseLayer
#include "backend/metaData.h"

#include "backend/appData.h"
#include "backend/query/provider/database/structure/structureBatch.h" // ibStructureBatch — the per-table DDL batch the value column fills
#include "backend/query/provider/database/structure/schemaBuilder.h"  // ibSchemaBuilder — flushes the batch on the local channel
#include "backend/query/provider/database/structure/schemaSnapshot.h" // ibSchemaSnapshot — ContributeTables (declarative structure)

/////////////////////////////////////////////////////////////////////////////////////

bool ibValueMetaObjectStoredValue::CreateConstantSQLTable()
{
	RestructureWarning(_("Create constant table"));   // static facade -> the active application's ledger

	//create constats
	ibDatabaseQueryBuilder q;
	if (!q.TableExists(ibValueMetaObjectStoredValue::GetPhysicalTableName())) {

		// A real failure THROWS; the DDL affected-row count (0) is not an error.
		q.Execute(ibCreateTable(ibValueMetaObjectStoredValue::GetPhysicalTableName(), {
				{ ibT("RECORD_KEY"), ibTypeChar(1), /*notNull*/false, /*pk*/true, ibConst(ibValue(ibT("6"))) },
			}));
		// Its row comes after the commit (CreateConstantRow): Firebird takes no row into a table its own transaction made.
	}

	return q.IsOpen();
}

// Made by the first constant written, it was made twice where two people wrote two constants at once: neither saw the other's, and
// the second was refused by the key. The lock a write takes on it (SetConstValue) held nothing for the same reason (2027-01-01).
void ibValueMetaObjectStoredValue::CreateConstantRow()
{
	ibDatabaseQueryBuilder q;
	const bool there = q.ExecuteIR(ibQueryIR(ibProject(ibScan(GetPhysicalTableName()), { { ibCol(ibT("RECORD_KEY")), ibEmptyString } }))).Next();
	if (!there)
		q.Execute(ibInsert(GetPhysicalTableName(), { { ibT("RECORD_KEY"), ibConst(ibValue(ibString(ibT("6")))) } }));
}

bool ibValueMetaObjectStoredValue::DeleteConstantSQLTable()
{
	//create constats
	ibDatabaseQueryBuilder q;
	if (q.TableExists(ibValueMetaObjectStoredValue::GetPhysicalTableName())) {

		// A real failure THROWS; the DDL affected-row count (0) is not an error.
		q.Execute(ibDropTable(ibValueMetaObjectStoredValue::GetPhysicalTableName()));
	}

	return q.IsOpen();
}

//////////////////////////////////////////////////////////////////////////////////////////////////////

// (Constant dump & restore are GONE — sys_const is just another ibSchemaTable in the application snapshot;
//  the L3-3 mover's EXTERNAL single-row mode UPDATEs its constant columns in place (the '6' key row is
//  there before it, CreateConstantRow). One source of truth: ContributeTables drives DDL AND data.)

#include "backend/objCtor.h"

/////////////////////////////////////////////////////////////////////////////////////