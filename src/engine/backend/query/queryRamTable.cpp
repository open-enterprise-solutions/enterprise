////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : RAM table helpers — the balance roll-forward shared by registers
////////////////////////////////////////////////////////////////////////////

#include "queryRamTable.h"

#include "backend/system/value/valueTable.h"   // ibValueModelTable — ToValueTable
#include "backend/system/value/valueType.h"    // ibValueTypeDescription::AdjustValue

namespace {

// The one load behind both ToValueTable: `Rows` is const when the cells are copied and not when they are
// moved. Here and not in the header — nobody outside asks for it.
template <class Rows>
ibValue LoadValueTable(const std::vector<ibQueryRamColumn>& ramColumns, Rows& ramRows)
{
	ibValueModelTable* const table = new ibValueModelTable();
	// 🛑 Held while its rows are made: a table fresh from `new` has a count of zero, a row that takes the
	// model and lets go drives it through zero, and that deletes the table under the loop (valueQueryable.cpp,
	// M::ToValueTable, measured 2026-09-10).
	const ibValue keep(table);

	ibValueModelTable::ibValueModelColumnCollection* const columns = table->GetColumnCollection();
	std::vector<ibQueryId> ids;   // each table column's id, in step with ramColumns
	ids.reserve(ramColumns.size());
	for (const ibQueryRamColumn& column : ramColumns) {
		const auto* const added = columns->AddColumn(column.m_name, column.m_type,
			column.m_caption.IsEmpty() ? column.m_name : column.m_caption);
		ids.push_back(added != nullptr ? static_cast<ibQueryId>(added->GetColumnId()) : ibQueryId());
	}

	// 🛑 THE ROWS GO IN WITHOUT A NOTIFY. AppendRow is the door a PERSON adds a row through: it notifies the
	// model, and the notify makes the view's order stale, which is recomputed over every row there is — once
	// per row, O(n²): 50 000 rows took seventy seconds (measured on the LINQ answer). A table being built has
	// nobody watching it. A row starts as the model's own empty row (NewRow — every column its type's empty
	// value), and a cell this table holds is adjusted to its column's type on the way in.
	//
	// `std::move` of a const cell is still the const cell, so the copying load copies and the moving one moves.
	for (auto& source : ramRows) {
		ibComposerNode* const row = table->NewRow();
		for (size_t i = 0; i < ids.size(); ++i)
			if (auto* const cell = source.find_value(ramColumns[i].m_id))
				row->AppendTableValue(ids[i], ibValueTypeDescription::AdjustValue(ramColumns[i].m_type, std::move(*cell)));
		table->Append(row, /*notify*/ false);
	}

	return keep;
}

} // namespace

ibValue ibQueryRamTable::ToValueTable() const &
{
	return LoadValueTable(m_columns, m_rows);
}

ibValue ibQueryRamTable::ToValueTable() &&
{
	return LoadValueTable(m_columns, m_rows);
}

long ibQueryRamTable::AppendRow(const std::vector<ibQueryId>& ids, std::vector<ibValue>& cells)
{
	// By position and by pointer, never by iterator — a checked build registers each one under a global lock
	// (rowValues.h).
	const size_t count = ids.size() < cells.size() ? ids.size() : cells.size();
	std::vector<size_t> order;
	order.reserve(count);
	for (size_t i = 0; i < count; ++i)
		if (ids[i] != 0)
			order.push_back(i);
	// By id, and of two under one id the earlier first — the later is laid over it below.
	const ibQueryId* const id = ids.data();
	std::sort(order.data(), order.data() + order.size(),
		[id](size_t a, size_t b) { return id[a] != id[b] ? id[a] < id[b] : a < b; });

	Row::container_type laid;
	laid.reserve(order.size());
	for (size_t k = 0; k < order.size(); ++k) {
		const size_t i = order[k];
		if (!laid.empty() && laid.back().first == id[i])
			laid.back().second = std::move(cells[i]);
		else
			laid.emplace_back(id[i], std::move(cells[i]));
	}
	m_rows.emplace_back().swap_sorted(laid);
	return static_cast<long>(m_rows.size()) - 1;
}

void FoldBalancesForward(ibQueryRamTable& table,
                         const std::vector<ibQueryId>& keyColumns,
                         ibQueryId periodColumn,
                         const std::vector<ibBalanceFoldSlot>& slots,
                         const ibBalanceOpening& opening)
{
	(void)periodColumn;   // rows arrive ordered by period within a key; the fold only needs that order

	// The running balance per key, carried across the rows of that key. Seeded from what each key
	// held ENTERING the interval — without that seed every key would appear to start at zero, which
	// is the classic way a stock report shows correct turnovers and nonsense balances.
	ibBalanceOpening running = opening;

	// The key is the TUPLE of the key columns' values — identity, not presentation,
	// and no longer rendered to text to say so (see ibValueSeqHash, value.h).
	auto keyOf = [&](long row) {
		std::vector<ibValue> k;
		k.reserve(keyColumns.size());
		for (const ibQueryId id : keyColumns)
			k.push_back(table.GetCell(row, id));
		return k;
	};

	for (long r = 0; r < table.RowCount(); ++r) {
		const std::vector<ibValue> key = keyOf(r);
		std::map<ibQueryId, ibNumber>& carry = running[key];

		for (const ibBalanceFoldSlot& s : slots) {
			const ibNumber receipt = table.GetCell(r, s.m_receipt).GetNumber();
			const ibNumber expense = table.GetCell(r, s.m_expense).GetNumber();
			const ibNumber turnover = receipt - expense;

			// Opening is whatever the previous period of THIS key closed at (zero on first sight).
			const ibNumber open  = carry[s.m_turnover];
			const ibNumber close = open + turnover;

			table.SetCell(r, s.m_turnover, ibValue(turnover));
			table.SetCell(r, s.m_opening,  ibValue(open));
			table.SetCell(r, s.m_closing,  ibValue(close));

			carry[s.m_turnover] = close;   // keyed by the slot, so several resources fold independently
		}
	}
}
