////////////////////////////////////////////////////////////////////////////
//	Description : L4-1 — the living set of temp tables and locks (queryTempStore.h)
////////////////////////////////////////////////////////////////////////////

#include "queryTempStore.h"

#include "backend/query/queryable.h"   // ibBackendQueryable + ibComputedProviderInstance
#include "backend/query/queryColumn.h" // ibBackendQueryColumn

#include <algorithm>
#include <map>
#include <unordered_map>   // per-column index — keyed by the value, see ibValueHash (value.h)

namespace {

// A column of a stored temp table — name + type + the id its cells are stored at. NO attribute
// behind it, which is exactly why a temp table can exist without a metaobject.
class ibTempStoreColumn : public ibBackendQueryColumn
{
public:
	ibTempStoreColumn(const ibString& name, const ibTypeDescription& type, ibQueryId id, bool available, const ibMetaData* metaData)
		: m_name(name), m_type(type), m_id(id), m_available(available), m_metaData(metaData) {}

	ibString           GetName()         const override { return m_name; }
	ibString           GetPhysicalName() const override { return m_name; }
	ibTypeDescription& GetTypeDesc()     const override { return m_type; }
	ibQueryId           GetColumnId()     const override { return m_id; }
	// ⭐ WHETHER WHAT IT WAS MADE FROM MAY BE SHOWN (feature options) — the select that made the table
	// answered it (ibQueryOutputColumn::m_available), and the table keeps the answer. It answered yes for
	// everything before, so a report reading a temp table showed what the base does not use.
	bool               IsAvailable()     const override { return m_available; }
	// …and its values are the application's the table was stored with.
	const ibMetaData*  GetMetaData()     const override { return m_metaData; }

private:
	ibString                  m_name;
	mutable ibTypeDescription m_type;   // mutable: GetTypeDesc() is const but the interface returns a non-const ref
	ibQueryId                  m_id;
	bool                      m_available;
	const ibMetaData*         m_metaData;
};

// A snapshot standing in the source registry as an ordinary queryable, so the statements after it
// read it by name exactly like a catalog. The RAM twin of ibTempTableQueryable (which wraps a
// RUNTIME value table): same shape, but it owns an L3 snapshot directly, because that is what a
// select produced.
class ibTempStoreQueryable : public ibBackendQueryable
{
public:
	ibTempStoreQueryable(ibQueryRamTable&& rows, const std::vector<ibString>& indexedColumns, const ibMetaData* metaData)
		: m_rows(std::move(rows)), m_metaData(metaData)
	{
		for (const ibQueryRamColumn& c : m_rows.Columns())
			m_columns.push_back(std::make_shared<ibTempStoreColumn>(c.m_name, c.m_type, c.m_id, c.m_available, metaData));

		// THE INDEX, built once when the table is stored. A map from the value in an indexed column
		// to the rows carrying it — which is the whole of what an index is, and the reason a read
		// filtering that column does not have to walk the table.
		//
		// ⚠ KEYED BY THE VALUE'S IDENTITY, NEVER BY ITS PRESENTATION. `GetString()` of a
		// REFERENCE is its description — two different references sharing one would share a
		// bucket, and, far worse, a lookup whose presentation differs by so much as a renamed
		// item would miss its bucket entirely and the matching rows would SILENTLY VANISH. The
		// filter applied downstream can drop extra rows; it cannot bring back rows the index
		// never handed over.
		//
		// ibValueHash / ibValueEqual (value.h) key by the value itself — a reference compares by
		// guid there, which is the property this needs. It used to render GetHashKey() into a
		// string per row and index THAT; same identity, one text conversion per row cheaper.
		for (const ibString& name : indexedColumns) {
			for (const ibQueryRamColumn& c : m_rows.Columns()) {
				if (!c.m_name.IsSameAs(name, false))
					continue;
				auto& byValue = m_indexes[c.m_id];
				for (long r = 0; r < m_rows.RowCount(); ++r)
					byValue[m_rows.GetCell(r, c.m_id)].push_back(r);
				break;
			}
		}
	}

	bool ContainColumn(const std::shared_ptr<const ibBackendQueryColumn>& col) const override
	{
		return std::find(m_columns.begin(), m_columns.end(), col) != m_columns.end();
	}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override { return m_columns; }

	ibBackendQueryProvider& GetProvider() const override { return ibComputedProviderInstance(); }

	// Handed out BY COPY per read: ibQueryRamTable is move-only (a copy of a result is never
	// accidental), and a temp table is read more than once by design — that is the point of it.
	//
	// AND THIS IS WHERE AN INDEX PAYS. When the read carries an equality on an indexed column, the
	// rows come from the map; otherwise every row is copied, as before. The filter is still applied
	// downstream either way — the index changes how many rows are looked at, never which ones match.
	ibQueryRamTable ComputeRows(const std::vector<ibQueryCondition>& extra) const override
	{
		ibQueryRamTable t;
		for (const ibQueryRamColumn& c : m_rows.Columns())
			t.AddColumn(c.m_id, c.m_name, c.m_type);

		const std::vector<long>* rows = nullptr;
		for (const ibQueryCondition& condition : extra) {
			if (condition.m_op != ibQueryFilterOp::Equal || condition.m_col == nullptr)
				continue;
			if (!condition.m_path.empty())
				continue;   // a dot-walk leaf is not this table's own column
			const auto index = m_indexes.find(condition.m_col->GetColumnId());
			if (index == m_indexes.end())
				continue;
			// The SAME key on the way in and on the way out — see the ctor. Asking with a
			// presentation for a table keyed by identity is how an index answers "no rows" to a
			// question that has rows.
			const auto found = index->second.find(condition.m_value);
			rows = found != index->second.end() ? &found->second : &s_noRows;
			break;   // one index is enough; the rest of the conditions still filter downstream
		}

		auto copyRow = [this, &t](long source) {
			const long dst = t.AppendRow();
			for (const ibQueryRamColumn& c : m_rows.Columns())
				t.SetCell(dst, c.m_id, m_rows.GetCell(source, c.m_id));
		};

		if (rows != nullptr) {
			for (const long r : *rows)
				copyRow(r);
		}
		else {
			for (long r = 0; r < m_rows.RowCount(); ++r)
				copyRow(r);
		}
		return t;
	}

	ibString GetQueryTableName() const override { return ibEmptyString; }
	ibQueryId GetQueryTableId()   const override { return 0; }

	// ⭐ THE APPLICATION ITS REFERENCES BELONG TO — the query's, handed in when the table is stored, as the
	// named query takes it (ibCteQueryable). With none, a reference column could not say which catalog it
	// points at, and «IN HIERARCHY» over it stood for the named values alone: not one row under the group
	// was found, and nothing said so (2026-09-29).
	const ibMetaData* GetMetaData() const override { return m_metaData; }

private:
	ibQueryRamTable                                          m_rows;
	const ibMetaData*                                        m_metaData = nullptr;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_columns;
	// INDEXED BY: column id -> the value each row carries -> the rows carrying it.
	std::map<ibQueryId, std::unordered_map<ibValue, std::vector<long>, ibValueHash, ibValueEqual>> m_indexes;
	static const std::vector<long> s_noRows;   // an indexed value nothing has — no rows, not all rows
};

const std::vector<long> ibTempStoreQueryable::s_noRows;

} // namespace

ibQueryTempDataStore::~ibQueryTempDataStore()
{
	ForgetLocks();   // a manager's locks go with it, a package's own stay the transaction's; the tables go with the members
}

bool ibQueryTempDataStore::Has(const ibString& name) const
{
	if (m_sources.contains(name))
		return true;
	// A lock's name is matched as the language matches names — without regard to case (an unnamed one has none).
	return !name.IsEmpty() && std::any_of(m_locks.begin(), m_locks.end(),
		[&name](const auto& held) { return held.first.CmpNoCase(name) == 0; });
}

void ibQueryTempDataStore::Put(const ibString& name, ibQueryRamTable&& rows,
                               const std::vector<ibString>& indexedColumns, const ibMetaData* metaData)
{
	m_sources[name] = std::make_shared<ibTempStoreQueryable>(std::move(rows), indexedColumns, metaData);
}

void ibQueryTempDataStore::Put(const ibString& name, std::shared_ptr<std::vector<std::shared_ptr<void>>> lock)
{
	m_locks.emplace_back(name, std::move(lock));
}

bool ibQueryTempDataStore::Drop(const ibString& name)
{
	const auto it = m_sources.find(name);
	if (it == m_sources.end())
		return false;

	// The NAME goes, and the rows with it — unless a reader still holds them, and then with that reader.
	m_sources.erase(it);
	return true;
}

bool ibQueryTempDataStore::Unlock(const ibString& name)
{
	// The holds kept here go NOW: a manager's lock is let go; one the transaction holds (its provider gave it the
	// transaction, WithLock) lives to the transaction's end (Max, 2026-11-26).
	const auto held = std::find_if(m_locks.begin(), m_locks.end(),
		[&name](const auto& lock) { return !name.IsEmpty() && lock.first.CmpNoCase(name) == 0; });
	if (held == m_locks.end())
		return false;
	held->second->clear();
	m_locks.erase(held);
	return true;
}

void ibQueryTempDataStore::Close()
{
	m_sources.clear();
	for (const auto& held : m_locks)
		held.second->clear();
	m_locks.clear();
}

void ibQueryTempDataStore::ForgetLocks()
{
	m_locks.clear();
}
