#ifndef __RAM_COMPOSER_H__
#define __RAM_COMPOSER_H__

////////////////////////////////////////////////////////////////////////////
//	ibDataRamComposer — the L5-2 composer for a RAM value-storage source
////////////////////////////////////////////////////////////////////////////
//
// The RAM realisation of ibDataComposer. Where ibDataDBComposer (DB, L5-1) renders the settings into L4-1
// query TEXT and runs the parse → lower → walk pipeline over an ibBackendQueryable, ibDataRamComposer applies the
// SAME settings (filter + sort, + grouping later) IN PLACE over a RAM VALUE-STORAGE — ibRamValueStorage, the
// RAM analog of a queryable: a flat/tree table that OWNS the live nodes. The composer reads the storage's nodes
// DIRECTLY (no query text, no parser, no lowering, no ibRamTableQueryable / ComputeRows copy) and materialises
// the view. The composer NEVER references the model — only the DATA (the storage); mutations + notify are the
// model's job. See docs/private/ram-composer-decoupling.md.
// ⭐ ONE LADDER IS NOT FOLDED IN PLACE: a rung that unfolds a hierarchy needs the catalog's tree, so the rows go, as a
// table kept in memory, to the composer of a base held inside (ComputeTree) — outside RAM, inside an ordinary read.
//
// ComputeOrder is defined out-of-line in ramComposer.cpp (it reads the storage's node API).

#include "backend/composition/dataComposer.h"   // ibDataComposer

#include <vector>

class ibRamValueStorage;
class ibSelectorTree;

class BACKEND_API ibDataRamComposer : public ibDataComposer
{
public:
	// Bind the RAM value-storage this composer filters + sorts (NON-owning — the model owns the storage AND us).
	ibDataRamComposer& FromStorage(const ibRamValueStorage* storage) {
		m_storage = storage;
		DropMemos();   // a new source answers anew
		return *this;
	}

	bool HasSource() const override { return m_storage != nullptr; }

	// The storage's own answer — the first hop is its column (a tabular section's or a record set's asks its
	// attribute and its type; a value table's has no option over it), the rest the query model's walk (WalkFrom).
	ibQueryConstructorField WalkPath(const std::vector<ibString>& hops) const override;

	// The ONLY output: filter + sort (+ group later) the storage's nodes → their STORAGE indices in display
	// order (index i ↔ storage node i). The model (RunComposerPage) windows this by the browsed anchor and
	// returns the LIVE nodes — the node IS the storage row. NO SQL on this road, so L5-2 stays
	// self-contained; PRINTING the same composition goes through Run below. slice-1: filter + sort, flat.
	// The filter in force is read by the one engine (ibCompositionFilterHolds), straight off the setting — nothing
	// is built and nothing registered, so it is const again (it built a query AST once, and that registered values).
	// `headings` — the rungs the rows are shown under: they stand in their own order, each by its field, and the sort orders
	// the rows inside them, as in a list read from a base (ibDataDBComposer::AppendSettingsClauses).
	std::vector<long> ComputeOrder(const std::vector<ibString>& headings = {}) const;

	// ⭐⭐ …AND THAT ORDER FOLDED BY THE LADDER — by the composer of a base (m_composer), as a list read from a base is: OUTSIDE
	// the rows are in memory, INSIDE it is an ordinary read of an ordinary table. The rows as they stand in `order` go
	// into a table of their own — the rungs' values and each row's place — kept in memory (ibTempTableMode::Ram); that
	// composer reads it as its source, its rungs as its groupings, and where a rung unfolds a hierarchy it joins the
	// catalog's tree, the one read of the base. The tree it folds comes back with rung k's value under id k + 1 (the
	// groupings a field of the storage holds, in their order) and a record's storage row under
	// ibRamValueStorage::kRowColumn. Asked where some rung unfolds; a ladder of plain values is grouped where it is shown,
	// in memory, as before.
	ibSelectorTree ComputeTree(const std::vector<long>& order);

	// ⭐⭐ THE DRIVER WALK, FOR RAM. A driver does not care where rows come from — it is handed a schema and
	// then rows — so a table of values prints onto a sheet exactly as a query does; only the source differs,
	// and here it is a degenerate table rather than a database (Max, 2026-08-29).
	//
	// 🛑 IT USED TO INHERIT THE BASE'S NO-OP. The RAM display path is ComputeOrder + the live nodes windowed
	// on the model side, so nothing ever needed a walk — and anything that wanted the composition PRINTED
	// (output list, and search after it) got an empty answer from a table that plainly had rows.
	//
	// One output, the selected fields as Detail columns, the rows in the order in force; a grouping folds them by
	// its keys, and a grouping that unfolds a hierarchy by ComputeTree, as the screen does.
	virtual bool Run(ibCompositionDriver& driver) override;

	// ⚠ The no-argument Run comes with it — an override hides the whole name, and a caller holding
	// this concrete type would lose the outputs-and-their-drivers one. Same note as the DB composer.
	using ibDataComposer::Run;

	// …and a copy of itself — see ibDataComposer::Clone. The storage pointer rides along: a copy reads the
	// SAME rows, which is the whole point of taking one.
	virtual ibDataRamComposer* Clone() const override { return new ibDataRamComposer(*this); }

private:
	const ibRamValueStorage* m_storage = nullptr;   // the RAM value-storage (NON-owning; owned by the model)
	ibDataDBComposer         m_composer;            // what folds the rows where a rung unfolds a hierarchy (ComputeTree)
};

#endif // __RAM_COMPOSER_H__
