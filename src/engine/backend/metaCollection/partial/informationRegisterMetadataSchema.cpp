////////////////////////////////////////////////////////////////////////////
//	Description : Information register — the STRUCTURE it declares.
//
//	The register's own table comes from the register-data base, unchanged.
//	What is this kind's own is the index a reading of ONE key rides.
////////////////////////////////////////////////////////////////////////////

#include "informationRegister.h"

#include "backend/query/provider/database/structure/schemaSnapshot.h" // ibSchemaSnapshot / ibDeclareLookupIndex
#include "backend/metaCollection/dimension/metaDimensionObject.h"    // the dimensions the lookup index leads with

// ⭐ THE RECORDS OF ONE KEY — "the rate of THIS employee as of a date" (SliceLast), and "is there a record of this
// employee in this day" (every Write of a record manager: the probe, the row lock, the delete — ibRegWhereKeyValue).
// Both are equalities on the dimensions and a RANGE on the period, and the table had no index that opens with the
// dimensions: the key of an independent register opens with the period, a recorder's with the recorder. So each of them
// walked every record of the day — 8 ms a record written once a day held 3 500 of them, growing with every one
// (measured 2026-12-23, 40 000 employees' rates on one date).
//
// The period CLOSES the index whatever is cut, as the sequence's `_KIX` and the totals' `_DL`. A register with neither a
// period nor a recorder needs none: its unique key IS the dimensions.
void ibValueMetaObjectInformationRegister::ContributeTables(ibSchemaSnapshot& out) const
{
	ibValueMetaObjectRegisterData::ContributeTables(out);

	if ((!HasPeriod() && !HasRecorder()) || GetDimensionArrayObject().empty())
		return;

	const std::shared_ptr<const ibBackendQueryable> own = GetQueryable();
	ibSchemaTable& t = out.Shared(GetAppMetaId(), own->GetQueryTableName());
	const std::shared_ptr<const ibBackendQueryColumn> period = GetRegisterPeriod()->GetQueryColumn();
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> byKey;
	for (const ibValueMetaObjectDimension* dimension : GetDimensionArrayObject())
		byKey.push_back(dimension->GetQueryColumn());
	ibDeclareLookupIndex(t, t.m_name + ibT("_KIX"), byKey, /*closing*/ period);

	// ⭐ …AND EACH DIMENSION PAST THE FIRST HAS ITS OWN, as each cut of the totals has (ibRegDeclareCutIndexes): a slice is
	// joined by any of them — the staff records of a company and an employee, by the employee — and Firebird reads a
	// joined slice once per row of the other side. `_KIX` is entered by its first dimension only; past it that read would
	// be the register whole, a row at a time.
	for (size_t cut = 1; cut < byKey.size(); ++cut)
		ibDeclareLookupIndex(t, ibPhysicalName(t.m_name + ibT("_CL"), ibAppMetaId(byKey[cut]->GetColumnId())), { byKey[cut] },
		                     /*closing*/ period);
}
