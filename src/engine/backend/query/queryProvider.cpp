////////////////////////////////////////////////////////////////////////////
//	Description : ibBackendQueryProvider — what the interface answers itself, for every
//	              provider alike (queryProvider.h).
////////////////////////////////////////////////////////////////////////////

#include "backend/query/queryProvider.h"

// ⭐ WHAT A SORT BY A REFERENCE COLUMN SORTS BY — the order column of what it points at (ibBackendColumnSortOrder).
// A reference to one of SEVERAL kinds — a register's recorder, an analytics slot of goods and counterparties — sorts
// by the one every kind has under ONE name: a walk through it finds it in each kind by that name, each kind's own,
// and the fields of one role meet in one COALESCE. A kind with no order of its own leaves the reference its
// identity's.
std::shared_ptr<const ibBackendQueryColumn> ibBackendQueryProvider::ResolveReferenceSortColumn(const std::shared_ptr<const ibBackendQueryable>& queryable,
                                                                               const std::shared_ptr<const ibBackendQueryColumn>& refColumn) const
{
	if (refColumn == nullptr)
		return nullptr;
	if (const std::shared_ptr<const ibBackendQueryable> target = ResolveReferenceTarget(queryable, refColumn))
		return target->GetSortColumn();
	std::shared_ptr<const ibBackendQueryColumn> shared;
	for (const std::shared_ptr<const ibBackendQueryable>& target : ResolveReferenceTargets(queryable, refColumn)) {
		std::shared_ptr<const ibBackendQueryColumn> by = target != nullptr ? target->GetSortColumn() : nullptr;
		if (by == nullptr || (shared != nullptr && !by->GetName().IsSameAs(shared->GetName(), false)))
			return nullptr;
		if (shared == nullptr)
			shared = by;
	}
	return shared;
}

// THE SOURCE'S OWN REFERENCE is ordered by its own fields, where they lie — a document by its moment, the date and
// the reference in its own row. Walked like a foreign one, it joined the table to itself.
// ⚠ BY THE SOURCE'S OWN ORDER, not its kind's: a journal's reference is of the documents it lists, and their order
// lies in their tables — `fld1202_D` asked of the journal's row (2026-11-24). Of a document the two are the same
// column's; a source with no order of its own keeps its kind's.
// ⚠ …AND ONLY WHERE THAT ORDER LIES IN THE ROW. A declaration that does not publish its inner order — a catalog read
// one level down for its totals, `q_sub0` of its reference alone — was sorted by the catalog's column it never wrote
// (`-206 Column unknown FLD2588_S`, #744): it walks to it, as a foreign reference does.
std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibBackendQueryProvider::ResolveReferenceOrderPath(
	const std::shared_ptr<const ibBackendQueryable>& queryable, const std::shared_ptr<const ibBackendQueryColumn>& refColumn) const
{
	const std::shared_ptr<const ibBackendQueryColumn> by = ResolveReferenceSortColumn(queryable, refColumn);
	if (by == nullptr || by == refColumn)
		return {};
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys = queryable->GetPrimaryKeyColumns();
	const std::shared_ptr<const ibBackendQueryColumn> own = queryable->GetSortColumn();
	if (keys.size() == 1 && keys.front() == refColumn && (own != nullptr || queryable->ContainColumn(by)))
		return { own != nullptr ? own : by };
	return { refColumn, by };
}
