#include "backend/query/provider/database/structure/schemaSnapshot.h"

#include "backend/query/provider/database/structure/structureBatch.h" // ibStructureBatch + DiffColumnInto
#include "backend/query/provider/database/structure/schemaBuilder.h"  // ibSchemaBuilder — the DDL door + FB barrier
#include "backend/query/columnLayout.h"                               // ColumnFieldNames
#include "backend/query/provider/database/columnCodec.h"              // BindWriteValue (seed cell spread)
#include "backend/databaseLayer/databaseQueryBuilder.h"               // ibDropIndex / ibQueryStatement (the seed upsert + uuid delete)
#include "backend/restructureInfo.h"                                       // ibRestructureInfo — the apply-change ledger
#include "backend/databaseLayer/databaseLayerException.h"                  // ibBackendDatabaseException — a refusal stops the apply
#include "backend/query/queryColumn.h"                                // ibBackendQueryColumn::GetName (friendly column name)
#include "backend/query/queryable.h"                                       // ibBackendQueryable::GetQueryName / GetQueryTableName
#include "backend/databaseLayer/databaseMaterializeBuilder.h"     // L2-2 RenderMaterialization — derived-state triggers + view
#include "backend/query/provider/database/structure/derivedStateBuilder.h" // L3-4 — rebuild derived state after a structure change
#include "backend/query/provider/database/dbTableProvider.h"               // BuildColumnExprIR / BuildPredicateIR — ToReadSpec's IR forms
#include "appData.h"                                                       // db_query — the local channel the seed writes target
#include "backend/system/value/valueGuid.h"                                // ibValueGuid — the row key bound as the guid it is

#include <algorithm>   // std::find / std::all_of — a column among the key's, a row of the same key
#include <set>         // the declared rows an apply puts back

ibSchemaMaterialize& ibSchemaMaterialize::Guard(const ibString& expr, const ibQueryPredicatePtr& regenExpr)
{
	// BOTH forms compose, and they must compose together: the trigger reads the text, the regeneration
	// reads the predicate, and a rule kept by one and not the other is two bodies of numbers that
	// disagree with nothing to show for it.
	if (!expr.IsEmpty())
		m_guard = m_guard.IsEmpty() ? expr : (ibT("(") + m_guard + ibT(") AND (") + expr + ibT(")"));
	if (regenExpr)
		m_guardExpr = m_guardExpr
			? ibQueryPredicate::Compose(ibQueryPredicateKind::And, m_guardExpr, regenExpr)
			: regenExpr;
	return *this;
}

ibString ibSchemaMaterialize::SourceTable() const
{
	return m_source != nullptr ? m_source->GetQueryTableName() : ibString();
}

ibMaterializeSpec ibSchemaMaterialize::ToRenderSpec(const ibString& tableName) const
{
	ibMaterializeSpec out;
	out.m_table            = tableName;
	out.m_source           = SourceTable();
	out.m_views            = m_views;   // already in L2-2's vocabulary — nothing to translate
	out.m_periodColumn     = m_periodColumn;
	out.m_periodUnitColumn = m_periodUnitColumn;
	out.m_periodSourceExpr = m_periodSourceExpr;
	out.m_periodUnits      = m_periodUnits;
	out.m_guard            = m_guard;
	out.m_shards           = m_shards;

	out.m_keyHashColumn    = m_keyHashColumn;

	// A logical column expands to its PHYSICAL fields — a reference dimension is a _RTRef/_RRRef
	// pair, not one column. Reading the layout tier instead of assuming one field per column is
	// what keeps reference dimensions working in the totals key.
	for (const std::shared_ptr<const ibBackendQueryColumn>& k : m_keys)
		for (const ibString& f : ColumnFieldNames(*k))
			out.m_keyColumns.push_back(f);

	for (const ibSchemaDelta& d : m_deltas)
		out.m_deltas.push_back({ d.m_column != nullptr ? d.m_column->GetPhysicalName() : ibString(), d.m_valueExpr });

	return out;
}

ibMaterializeSpec ibSchemaMaterialize::ToReadSpec(const ibString& tableName) const
{
	ibMaterializeSpec out = ToRenderSpec(tableName);
	if (m_source == nullptr)
		return out;

	// Every column qualified by the source table's own name — what RenderMovementRows reads it as.
	const ibString source = SourceTable();

	// Index for index: ToRenderSpec lays the deltas out in declaration order.
	for (size_t i = 0; i < m_deltas.size() && i < out.m_deltas.size(); ++i)
		if (m_deltas[i].m_regenExpr)
			out.m_deltas[i].m_valueIR = ibDbTableProvider::BuildColumnExprIR(m_source, m_deltas[i].m_regenExpr, source);
	if (m_guardExpr)
		out.m_guardIR = ibDbTableProvider::BuildPredicateIR(m_source, m_guardExpr, source);

	// The movement's instant is the period's DATE field. Stored with its type tag, the period also says it
	// IS a date — the condition that lets a reading's floor ride the movements' period index, which opens
	// with that tag.
	if (m_periodSource != nullptr) {
		const std::vector<ibColumnSlot> slots = DescribeColumnLayout(*m_periodSource);
		for (const ibColumnSlot& slot : slots) {
			if (slot.m_role == ibColumnRole::Date)
				out.m_periodSourceIR = ibCol(source, slot.m_name);
			else if (slot.m_role == ibColumnRole::Discriminator)
				out.m_periodIsDateIR = ibBinOp(ibQueryBinOp::Eq, ibCol(source, slot.m_name),
					ibConst(ibValue(ibNumber(ibPersistedTypeTag(ibColumnRole::Date)))));
		}
		if (!out.m_periodSourceIR && slots.size() == 1)
			out.m_periodSourceIR = ibCol(source, slots.front().m_name);   // a period that is its own single field
	}
	return out;
}

// A physical field's DECLARED width in BYTES, for the index-key estimate. Deliberately GENEROUS —
// UTF8 worst case, slack on the numerics — because the two errors are not symmetrical:
// overestimating moves a borderline key to the hashed identity sooner, which costs one column and is
// always safe, while underestimating lets CREATE INDEX overflow and takes the whole apply down.
//
// ⚠ A STRING IS DECLARED IN CHARACTERS AND INDEXED IN BYTES, which is the whole reason this exists:
// VARCHAR(255) in a UTF8 database is 1020 bytes, so two of them pass Firebird's ceiling on a key of
// two fields — far under any segment limit, where nothing was looking.
//
// ⚠ …AND A STRING IN UNICODE'S ORDER IS INDEXED BY ITS SORT KEY, not by its bytes (m_stringCollateClause, 2026-12-02):
// Firebird reserves 6 bytes a character for it (Utf16Collation::keyLength), so VARCHAR(255) is 1530, and three of them
// pass the ceiling that three of them in the base's own order did not.
//
// ⚠ …AND A FIELD OF A KEY OF SEVERAL IS STORED IN RUNS OF FOUR BYTES, each run a fifth byte after it — Firebird's
// compound key, ⌈width/4⌉ × 5 a field — and a number is indexed as a double (an INTEGER, a SMALLINT: 8 bytes) or an
// int64 key (a BIGINT: 10). Counted as declared, three UNICODE VARCHAR(210) and their three type fields were 3798 bytes
// of a 4000-byte ceiling, and Firebird refused the index at the apply's commit — "key size exceeds implementation
// restriction", the refusal IndexKeyFitsOrSay exists to say first. Measured on 16 KB pages (2026-12-02): those six
// fields fit up to VARCHAR(180) and not at 182, a lone UNICODE VARCHAR(680) fits and 700 does not — a quarter of the
// page, the segments so counted. On 32 KB pages, the page a new base is created with since (m_pageSize): the six fields
// fit up to VARCHAR(360), a lone VARCHAR(1360), one of 1076 with a 16-byte reference after it, either direction — and
// this count lets through 357 and 1076. A key of one field is counted as one of several too: a fifth too much is the safe side.
static size_t ibIndexFieldByteWidth(const ibColumnType& t)
{
	size_t width = 8;
	switch (t.m_kind) {
	case ibCanonicalKind::Boolean: width = 8; break;    // a SMALLINT where a base has no BOOLEAN
	case ibCanonicalKind::Integer: width = 8; break;
	case ibCanonicalKind::BigInt:  width = 10; break;
	case ibCanonicalKind::Date:    width = 8; break;
	case ibCanonicalKind::Guid:    width = 16; break;
	case ibCanonicalKind::Binary:  width = t.m_length > 0 ? (size_t)t.m_length : (size_t)16; break;
	case ibCanonicalKind::Number:  width = t.m_precision <= 9 ? 8u : t.m_precision <= 18 ? 10u : 18u; break;
	case ibCanonicalKind::Blob:    return 32767u;   // never index a blob — force the hash
	case ibCanonicalKind::Text:    return 32767u;   // …nor a string of no limit: a text blob on Firebird
	case ibCanonicalKind::String:  width = (size_t)((t.m_length > 0 ? t.m_length : 255) * 6 + 2); break;
	}
	return (width + 3) / 4 * 5;
}

// A physical name is ASCII — a class, an id's digits, a suffix, a holder the engine names (DebitTotals, Recalculation,
// Borders) — so its characters are its bytes and are counted as they are.
ibString ibFitPhysicalName(const ibString& name)
{
	constexpr size_t kLongest = 63;   // Firebird's, PostgreSQL's
	constexpr size_t kKept = 54;      // …and "_" with eight hex digits after it
	if (name.length() <= kLongest)
		return name;
	const std::uint32_t hash = static_cast<std::uint32_t>(ib_clsid_hash(name));
	ibString fitted = name.Left(kKept) + ibT("_");
	for (int shift = 28; shift >= 0; shift -= 4)
		fitted += ibT("0123456789ABCDEF")[(hash >> shift) & 0xFu];
	return fitted;
}

void ibDeclareDerivedKey(ibSchemaTable& table, const ibString& tableName,
                         const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& keyCols,
                         ibQueryId hashColumnId)
{
	if (keyCols.empty())
		return;

	const ibString indexName = tableName + ibT("_PK");

	// How wide the key really is — in PHYSICAL fields, which is what an index counts. A reference
	// column is three of them, so a key of seven columns can be an index of twenty-one segments.
	size_t fieldCount = 0;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : keyCols)
		fieldCount += ColumnFieldNames(*col).size();

	// …AND HOW WIDE IN BYTES, which the count cannot see. An index key has two ceilings and a string
	// column is declared in CHARACTERS but indexed in BYTES, so a key of two columns overflows where
	// a key of fifteen fields does not (databaseLayer.h, m_maxIndexKeyBytes).
	//
	// ⚠ DELIBERATELY GENEROUS. Overestimating moves a borderline key to the hashed identity sooner,
	// which is always safe; underestimating lets CREATE INDEX overflow and takes the apply down.
	size_t keyBytes = 0;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : keyCols)
		for (const ibColumnSlot& field : DescribeColumnLayout(*col))
			keyBytes += ibIndexFieldByteWidth(field.m_type);

	// The key must be UNIQUE: it is what the delta upserts against, and a duplicate would let two rows
	// accumulate half the movements each — totals that are individually plausible and jointly wrong.
	if (db_query == nullptr || !ibKeyNeedsHash(db_query, fieldCount, keyBytes)) {
		table.Index(indexName, keyCols, /*unique*/ true);
		return;
	}

	// PAST THE ENGINE'S CEILING. The identity moves into one hashed field; the key columns stay
	// exactly as they are, and the delta goes on matching by them (databaseMaterializeBuilder.cpp),
	// so a digest collision can only refuse an insert — never merge two keys into one row.
	// ⚠ THIRTY-TWO, AND THE NUMBER IS LOAD-BEARING. The digest is a 128-bit hash written as hex, so 32
	// characters hold it exactly — and this column is what an INDEX stands on. Left at the default 255
	// it created a VARCHAR(255), which in a UTF8 database is 1020 bytes of declared key and passes
	// Firebird's ceiling (about page_size / 4) on its own: "key size exceeds implementation
	// restriction", with the data never even reaching it.
	const std::shared_ptr<const ibBackendQueryColumn> hash = ibBackendColumnRawDB::String(KeyHashColumnName(), hashColumnId, 32);
	table.Add(hash);
	table.Index(indexName, { hash }, /*unique*/ true);
	table.m_materialize.m_keyHashColumn = KeyHashColumnName();

	// AND A WAY TO FIND THE ROW. The unique index above answers "is this key already here", not "where
	// is it": the match runs over the key COLUMNS, and an index over a digest cannot serve a comparison
	// of the fields it was made from. Without a second index every movement would scan the whole totals
	// table to find its row — correct, and slower on every posting for the life of the register.
	//
	// The leading columns that fit, greedily: the head of a totals key is the period and the account /
	// the first dimensions, which is where the selectivity is. A key column is taken whole or not at
	// all — half a reference is not a comparison anything can ride.
	//
	ibDeclareLookupIndex(table, tableName + ibT("_KL"), keyCols);
}

std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibFitLookupColumns(
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols, const std::shared_ptr<const ibBackendQueryColumn>& closingAsked,
	const std::function<bool(size_t fields, size_t bytes)>& fits)
{
	const auto measure = [](const ibBackendQueryColumn& col, size_t& fields, size_t& bytes) {
		const std::vector<ibColumnSlot> slots = DescribeColumnLayout(col);
		fields = slots.size();
		bytes = 0;
		for (const ibColumnSlot& field : slots)
			bytes += ibIndexFieldByteWidth(field.m_type);
	};

	// The closing column is paid for FIRST: what is cut to make room is a trailing column before it, never it.
	// One that does not fit even alone closes nothing, and the leading columns are taken as they always were.
	std::shared_ptr<const ibBackendQueryColumn> closing = closingAsked;
	size_t fields = 0, bytes = 0;
	if (closing != nullptr) {
		measure(*closing, fields, bytes);
		if (fits && !fits(fields, bytes)) {
			closing = nullptr;
			fields = bytes = 0;
		}
	}

	std::vector<std::shared_ptr<const ibBackendQueryColumn>> lookup;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : cols) {
		if (col == closing)
			continue;
		size_t colFields = 0, colBytes = 0;
		measure(*col, colFields, colBytes);
		if (fits && !fits(fields + colFields, bytes + colBytes))
			break;
		lookup.push_back(col);
		fields += colFields;
		bytes += colBytes;
	}
	if (closing != nullptr)
		lookup.push_back(closing);
	return lookup;
}

void ibDeclareLookupIndex(ibSchemaTable& table, const ibString& indexName,
                          const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols,
                          const std::shared_ptr<const ibBackendQueryColumn>& closing)
{
	// ⚠ ASKED THROUGH L2-2, never read off a dialect from here. A dictionary is the level below's to
	// read; this floor knows that it wants "as many leading columns as an index will hold" and nothing
	// about which engine answers. BOTH ceilings — the count alone let a key of wide strings through to a
	// CREATE INDEX the engine refused (see ibKeyNeedsHash).
	std::function<bool(size_t, size_t)> fits;
	if (db_query != nullptr)
		fits = [](size_t fields, size_t bytes) { return ibIndexKeyFits(db_query, fields, bytes); };

	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> lookup = ibFitLookupColumns(cols, closing, fits);
	if (!lookup.empty())
		table.Index(indexName, lookup, /*unique*/ false);
}

const ibSchemaTable* ibSchemaSnapshot::Find(const ibAppMetaId& id) const
{
	for (const ibSchemaTable& t : m_tables)
		if (t.m_id == id)
			return &t;
	return nullptr;
}

ibSchemaTable& ibSchemaSnapshot::CreateSchemaTable(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	ibSchemaTable t;
	t.m_id        = queryable->GetQueryTableId();   // the query layer's number, the metaobject's application metaId
	t.m_name      = queryable->GetQueryTableName();
	t.m_queryable = queryable;
	return m_tables.emplace_back(std::move(t));
}

ibSchemaTable& ibSchemaSnapshot::Shared(const ibAppMetaId& id, const ibString& name)
{
	for (ibSchemaTable& t : m_tables)
		if (t.m_id == id) {
			// Same id, different NAME means two declarations collided in the id space — the caller
			// gets somebody else's table and pours its columns into it, which surfaces much later
			// as a duplicate field or an index over columns nobody added. Ids derived from a metaId
			// must use a HIGH bit: metaIds are small sequential integers, so a low-bit tweak IS the
			// neighbouring metaobject's id.
			ibASSERT_MSG(t.m_name.IsSameAs(name, false), ibT("schema table id collision: ") + t.m_name + ibT(" vs ") + name);
			return t;
		}
	ibSchemaTable t;
	t.m_id   = id;
	t.m_name = name;
	return m_tables.emplace_back(std::move(t));
}

namespace {

const ibSchemaColumn* FindColumn(const std::vector<ibSchemaColumn>& cols, ibQueryId id)
{
	for (const ibSchemaColumn& c : cols)
		if (c.m_id == id)
			return &c;
	return nullptr;
}

// Columns by MODEL ID, the same key the differ matches on; a column present on one side only is an
// add or a drop, and a matched pair differs when what it may HOLD does (GetTypeValueDesc) — which
// is exactly the condition DiffColumnInto tests before it emits anything. Adding a type to a
// COMPOSITE attribute that already carries a reference lands here as "same type set is not same"
// only when the physical layout really moves; when it does not, the type descriptions compare
// equal and the table stays unchanged.
bool SameColumns(const std::vector<ibSchemaColumn>& old, const std::vector<ibSchemaColumn>& cur)
{
	if (old.size() != cur.size())
		return false;
	for (const ibSchemaColumn& c : cur) {
		const ibSchemaColumn* o = FindColumn(old, c.m_id);
		if (o == nullptr || o->m_column == nullptr || c.m_column == nullptr)
			return false;
		if (!(o->m_column->GetTypeValueDesc() == c.m_column->GetTypeValueDesc()))
			return false;
	}
	return true;
}

// (HasIndex removed with the index phases: both halves ask FindIndex now, because both need the
// index ITSELF to compare shapes, not merely to know that the name is taken.)

const ibSchemaIndex* FindIndex(const std::vector<ibSchemaIndex>& indexes, const ibString& name)
{
	for (const ibSchemaIndex& i : indexes)
		if (i.m_name == name)
			return &i;
	return nullptr;
}

// Two same-named indexes are the SAME shape iff their uniqueness, their column list (by model id,
// stable across application instances) and the PHYSICAL type of each column match. A mismatch (e.g.
// Index -> IndexWithAdditionalOrder adds the order column, a unique flip, or a dimension retyped
// from string to a reference) means the index must be dropped and rebuilt, not left as-is.
//
// The model id survives a type change. The index does not: it stands on the physical fields, and
// no engine alters a column an index references — Firebird answers "column ... is referenced in
// index" and rolls the apply back. A different layout is a different index, so the differ drops
// it before the column and puts it back after. (…and the same fields in another order: a recorder that was of one kind of
// document and is of two is sorted by the kind first — ColumnSortFields.)
bool SameIndex(const ibSchemaIndex& a, const ibSchemaIndex& b)
{
	if (a.m_unique != b.m_unique)             return false;
	if (a.m_descending != b.m_descending)     return false;
	if (a.m_columns.size() != b.m_columns.size()) return false;
	for (size_t k = 0; k < a.m_columns.size(); ++k) {
		const std::shared_ptr<const ibBackendQueryColumn>& left = a.m_columns[k];
		const std::shared_ptr<const ibBackendQueryColumn>& right = b.m_columns[k];
		if (left == nullptr || right == nullptr)
			return false;
		if (left->GetColumnId() != right->GetColumnId())
			return false;
		const std::vector<ibColumnSlot> was = DescribeColumnLayout(*left);
		const std::vector<ibColumnSlot> now = DescribeColumnLayout(*right);
		if (was.size() != now.size())
			return false;
		for (size_t f = 0; f < was.size(); ++f)
			if (was[f].m_name != now[f].m_name || !ibSameFieldType(was[f].m_type, now[f].m_type))
				return false;
		if (ColumnSortFields(*left) != ColumnSortFields(*right))
			return false;
	}
	return true;
}

// The USER-facing name of a table for the change ledger — the metaobject's name as it reads in the
// metadata tree (e.g. "Enumeration3"), not the physical "ClassNNNN". The queryable vends it directly
// (it already wraps the metaobject); the physical name is the fallback (a table with no queryable).
ibString LedgerName(const ibSchemaTable& t)
{
	return t.m_queryable != nullptr ? t.m_queryable->GetQueryName() : t.m_name;
}

// The row-key column a declared row is written and erased through — the row-identity SCAFFOLD that a
// UNIQUE index covers (the upsert's conflict target), read OFF THE SCHEMA rather than by a hardcoded
// name. A table whose key floats over other fields (a register: recorder + line / dimensions) has no
// unique scaffold key — and carries no declared rows either, so the write degrades to a plain insert.
//
// One lookup for both directions on purpose: a key found one way for the write and another for the
// delete is a row that can be created and never removed, and nothing would report it.
//
// ⭐ HELD, BECAUSE THE WRITE OUTLIVES THE SNAPSHOT. A scaffold key (a tabular section's row key) belongs
// to the snapshot — built at save, diffed, dropped — while the write it feeds runs past the DDL commit on
// Firebird. It was COPIED for that, and a declared key (a reference object's own reference, an attribute)
// must not be copied, being no raw column; the copy had to ask which kind it held. A share keeps either
// alive as it is, so the question is gone with the copy.
std::shared_ptr<const ibBackendQueryColumn> SeedKeyColumn(const ibSchemaTable& t)
{
	// ⭐ THE KEY IS WHAT A UNIQUE INDEX COVERS — scaffold or declared column, asked of the SCHEMA.
	// It used to look among the scaffolds only, which was true while every reference object carried a
	// row-key column beside its reference. An object keyed by its REFERENCE has no such scaffold, and
	// a lookup that found nothing did not fail: the upsert degraded to a plain insert, so every apply
	// added the declared rows again instead of updating them.
	const auto covered = [&t](const std::shared_ptr<const ibBackendQueryColumn>& col) {
		for (const ibSchemaIndex& idx : t.m_indexes) {
			if (!idx.m_unique || idx.m_columns.size() != 1)
				continue;   // a COMPOSITE unique key is not a single conflict target
			if (idx.m_columns.front() == col)
				return true;
		}
		return false;
	};

	for (const std::shared_ptr<const ibBackendQueryColumn>& sc : t.m_scaffold)
		if (covered(sc))
			return sc;
	for (const ibSchemaColumn& c : t.m_columns)
		if (c.m_column != nullptr && covered(c.m_column))
			return c.m_column;
	return nullptr;
}

const ibSchemaSeedRow* FindSeedRow(const std::vector<ibSchemaSeedRow>& seed, const ibGuid& id)
{
	for (const ibSchemaSeedRow& r : seed)
		if (r.m_id == id)
			return &r;
	return nullptr;
}

// The cells `row` declares otherwise than the applied application did (`old`) — every one of a row it did not declare.
// What the apply writes into a row that stands, and what its ledger calls a change. A cell no longer declared is not
// among them: there is nothing to write, it stays the data's.
//
// Compared by the values' own `==`, which for a reference is its type and guid and not its presentation (unstable, and it
// can cost a DB lookup), so the rows of two application instances compare cell for cell.
std::map<ibQueryId, ibValue> ChangedSeedCells(const ibSchemaSeedRow* old, const ibSchemaSeedRow& row)
{
	if (old == nullptr)
		return row.m_values;
	std::map<ibQueryId, ibValue> changed;
	for (const auto& cell : row.m_values) {
		const auto was = old->m_values.find(cell.first);
		if (was == old->m_values.end() || was->second != cell.second)
			changed.insert(cell);
	}
	return changed;
}

// ⭐⭐ THE IDENTITY, IN THE FORM ITS KEY COLUMN ACCEPTS — and the two forms are not interchangeable.
//
// A SCAFFOLD key is a raw guid field: handed an ibValueGuid, it writes sixteen bytes and the row is
// identified. A REFERENCE key is not a guid column at all — it spreads into _TYPE / _RTRef / _RRRef and
// is written by the metadata codec, which expects a REFERENCE value. Handed a bare guid, the codec has
// no reference to spread and writes the empty one: every declared row then lands with the same three
// fields, MATCHING folds them into each other, and a dozen declared values become ONE empty row.
//
// The split is not between KINDS of metaobject: an enumeration's reference is the same column a
// catalog's is, and since the row-key scaffold was retired every reference object is keyed this way.
// It is between a column that IS a raw field and a column that spreads — which is what IsRawColumn
// answers, and today only a tabular section still answers it yes.
//
// The declaration already carries the right value — the row sets its own reference as a cell — so that
// is what the key is written from, and the cell itself is dropped from the column list (a value named
// twice is a column repeated in the INSERT, which Firebird refuses outright).
ibValue SeedKeyValue(const ibSchemaTable& t, const std::shared_ptr<const ibBackendQueryColumn>& key, const ibSchemaSeedRow& row)
{
	if (key != nullptr && !key->IsRawColumn()) {
		for (const auto& cell : row.m_values)
			if (const ibSchemaColumn* c = FindColumn(t.m_columns, cell.first))
				if (c->m_column == key)
					return cell.second;
	}
	return ibValuePtr<ibValueGuid>(new ibValueGuid(row.m_id));
}

// Does the base hold the row of this key — spelled as the write and the erase spell it (BindWriteValue).
bool SeedRowExists(const ibSchemaTable& t, const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& key,
	const std::vector<ibValue>& keyValues, ibDatabaseConnectionHolder* holder)
{
	const ibString&   table    = t.m_name;
	const ibMetaData* metaData = t.m_queryable != nullptr ? t.m_queryable->GetMetaData() : nullptr;
	std::vector<ibString> keyFields;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : key)
		for (const ibString& f : ColumnFieldNames(*col))
			keyFields.push_back(f);

	ibQueryStatement capture(ibQueryStatement::Kind::Delete, table, keyFields, {}, holder);
	int position = 1;
	for (size_t idx = 0; idx < key.size(); idx++)
		BindWriteValue(capture, *key[idx], metaData, keyValues[idx], position);

	ibDatabaseQueryBuilder q(holder);
	q.From(table).Select(keyFields).Limit(1);
	const std::vector<ibQueryExprPtr>& values = capture.CapturedValues();
	for (size_t idx = 0; idx < keyFields.size(); idx++)
		q.Where(ibBinOp(ibQueryBinOp::Eq, ibCol(keyFields[idx]), values[idx] ? values[idx] : ibConst(ibValue())));
	ibQueryResult rs = q.Execute();
	return rs.Next();
}

// Generic seed-row write — resolve each cell's column by id from the table's own m_columns; the uuid is the row key. A
// row that stands is UPDATED in the cells declared otherwise than the applied application did (`old`, ChangedSeedCells);
// one the base does not hold (no `old`) is written whole. Captured BY VALUE (the columns held, the cells copied) so the closure
// survives the FB barrier (a row into a just-created table runs post-commit, after the ephemeral snapshot is gone). No
// metadata-specific code — the row is pure data.
void WriteSeedRow(ibStructureBatch& batch, const ibSchemaTable& t, const ibSchemaSeedRow* old, const ibSchemaSeedRow& row, ibDatabaseConnectionHolder* holder)
{
	const ibString    table    = t.m_name;
	const ibMetaData* metaData = t.m_queryable != nullptr ? t.m_queryable->GetMetaData() : nullptr;
	ibDatabaseConnectionHolder* h = holder != nullptr ? holder : db_query->GetHolder();   // the builder's conn, or local

	// The key, held — see SeedKeyColumn.
	//
	// ⭐⭐ AND IT IS AS MANY FIELDS AS ITS COLUMN SPREADS INTO — not one name.
	//
	// A scaffold key is a single physical field, so naming the column was naming the field, and the two
	// were the same sentence while every declared row was keyed by a scaffold. A key that is a REFERENCE
	// is not: it occupies three fields (_TYPE / _RTRef / _RRRef), the unique index over it covers all
	// three (ibStructureBatch::CreateIndex expands the same way), and the bind below pushes three
	// values. Naming one produced a statement whose column list and parameter list did not describe the
	// same row - "UPDATE OR INSERT INTO … (fld1622, fld1622_TYPE, fld1622_RTRef, fld1622_RRRef, …)" -
	// and Firebird answered about the one name that is not a column at all.
	const std::shared_ptr<const ibBackendQueryColumn> key = SeedKeyColumn(t);
	const std::vector<ibString> keyFields = key != nullptr
		? ColumnFieldNames(*key)
		: std::vector<ibString>();
	const ibValue keyValue = SeedKeyValue(t, key, row);

	// Resolve each cell to the table's live column by id (a cell for a column the table lacks is dropped).
	//
	// ⭐ AND THE KEY IS NOT ALSO A CELL. When the key is a DECLARED column, the row that declares its
	// value declares it twice over: once as the identity the upsert matches on, once as an ordinary
	// cell - the row's reference IS its key, and it is written as a cell because that is how a row says
	// what it holds. Both spread to the same physical fields, so the statement listed
	// fld1622_TYPE twice and Firebird refused it ("column cannot be repeated in INSERT statement").
	// The key wins: it carries the same value, and it is the one the MATCHING clause needs.
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> cells;
	for (const auto& cell : ChangedSeedCells(old, row))
		if (const ibSchemaColumn* c = FindColumn(t.m_columns, cell.first))
			if (c->m_column != key)
				cells.push_back({ c->m_column, cell.second });

	const bool stands = old != nullptr;
	if (stands && cells.empty())
		return;   // it stands, and nothing about it is declared otherwise — the rest is the data's

	batch.Insert([table, keyValue, keyFields, key, cells, stands, metaData, h]() -> bool {
		// A seed row is a VALUE-TABLE row keyed by its scaffold key (the uuid) — UPSERT matching on THAT
		// key, NOT the queryable's data-reference (a seed never sets it, and an enum table has no such
		// column, so matching on it raised "FLDxxxx_TYPE does not belong"). Columns = the key + each
		// cell's physical field spread; cell values bind through the column codec like a real row write.
		const bool hasKey = !keyFields.empty();
		std::vector<ibString> columns = keyFields;
		for (const auto& cell : cells)
			for (const ibString& f : ColumnFieldNames(*cell.first))
				columns.push_back(f);

		ibQueryStatement stmt(stands ? ibQueryStatement::Kind::Update : ibQueryStatement::Kind::Upsert, table, columns, keyFields, h);
		int position = 1;
		// ⭐⭐ EVERY VALUE GOES THROUGH THE WRITE PATH'S OWN DOOR — key and cells alike.
		//
		// The key used to be bound here by hand, as the guid's TEXT, into a column declared BINARY(16)
		// (columnLayout.cpp § THE ROW KEY): the engine stored what fitted, so every declared row landed
		// under a key that is the FIRST SIXTEEN CHARACTERS of its own guid — rows that exist and cannot
		// be found by identity, which a list shows as "Not found <…>". The codec is not the answer to
		// that either: it serves METADATA columns and opens with a type discriminator, which a raw key
		// has no field for. BindWriteValue is the one that knows both kinds, and it is what the ordinary
		// row write has always used — so the seed now writes a row exactly the way saving one does.
		if (hasKey)
			BindWriteValue(stmt, *key, metaData, keyValue, position);
		for (const auto& cell : cells)
			BindWriteValue(stmt, *cell.first, metaData, cell.second, position);
		stmt.RunQuery();   // a real failure THROWS; the affected-row count (0 = no change) is not an error
		return true;
	});
}

// Generic seed-row DELETE by identity — the same key, in the same form, the write used. A delete
// spelled differently from the write matches no row and reports success, which is the quietest way to
// leave a retired value in the table for good.
void EraseSeedRow(ibStructureBatch& batch, const ibSchemaTable& t, const ibSchemaSeedRow& row, ibDatabaseConnectionHolder* holder)
{
	const ibString    table    = t.m_name;
	const ibMetaData* metaData = t.m_queryable != nullptr ? t.m_queryable->GetMetaData() : nullptr;
	const std::shared_ptr<const ibBackendQueryColumn> key = SeedKeyColumn(t);   // found the same way the write finds it
	const ibValue keyValue = SeedKeyValue(t, key, row);   // and SPELLED the same way — see SeedKeyValue
	ibDatabaseConnectionHolder* h = holder != nullptr ? holder : db_query->GetHolder();
	batch.Insert([table, keyValue, key, metaData, h]() -> bool {
		if (key == nullptr)
			return true;   // no key to delete by — the table carries no declared rows either
		ibQueryStatement del(ibQueryStatement::Kind::Delete, table, ColumnFieldNames(*key), {}, h);
		int position = 1;
		BindWriteValue(del, *key, metaData, keyValue, position);
		del.RunQuery();    // a real failure THROWS; deleting a row that isn't there (0 rows) is not an error
		return true;
	});
}

// ⭐ THE SECOND SEED SCHEME — a section's declared lines, found by their place (ibSchemaTable::m_seedKey: the owner and
// the position), not by a uuid. No unique index holds a line, so there is no upsert: the two applications decide, as
// they decide the structure — a line declared before is UPDATED (the cells it declares otherwise written, any other left
// the data's, as an item's is), a new one INSERTED. A place is not an identity: a line the application
// stops declaring is not erased, it stays the data's, an ordinary line (Max, 2026-11-02). Whether a place may be taken
// is not the write's question: it is the owner's check before the update (m_beforeChange).
//
// A declared line that is not there was taken out by a person, and stays out — unless its owner was gone too: an item put
// back (`putBack`) comes with the lines it declares, else an account returned without its analytics.
int DiffSeedLinesInto(ibStructureBatch& batch, const ibSchemaTable* old, const ibSchemaTable& cur, const std::set<ibGuid>& putBack,
	ibRestructureInfo* report, ibDatabaseConnectionHolder* holder)
{
	const ibString    table    = cur.m_name;
	const ibMetaData* metaData = cur.m_queryable != nullptr ? cur.m_queryable->GetMetaData() : nullptr;
	ibDatabaseConnectionHolder* h = holder != nullptr ? holder : db_query->GetHolder();

	// The key's columns, held — the write runs past the snapshot (see SeedKeyColumn).
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& key = cur.m_seedKey;
	std::vector<ibString> keyFields;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : key)
		for (const ibString& f : ColumnFieldNames(*col))
			keyFields.push_back(f);

	// The same place: the same cells under the key, each asked by the id the row binds it by.
	const auto samePlace = [&key](const ibSchemaSeedRow& a, const ibSchemaSeedRow& b) {
		return std::all_of(key.begin(), key.end(), [&a, &b](const std::shared_ptr<const ibBackendQueryColumn>& col) {
			const auto lhs = a.m_values.find(col->GetColumnId());
			const auto rhs = b.m_values.find(col->GetColumnId());
			return lhs != a.m_values.end() && rhs != b.m_values.end() && lhs->second == rhs->second;
		});
	};

	const auto ownerPutBack = [&key, &putBack](const ibSchemaSeedRow& row) {
		const auto owner = row.m_values.find(key.front()->GetColumnId());
		ibValueGuid* guid = nullptr;
		return owner != row.m_values.end() && owner->second.ConvertToValue(guid) && guid != nullptr
			&& putBack.count(static_cast<ibGuid>(*guid)) != 0;
	};

	for (const ibSchemaSeedRow& row : cur.m_seed) {
		const ibSchemaSeedRow* o = nullptr;
		if (old != nullptr)
			for (const ibSchemaSeedRow& orow : old->m_seed)
				if (samePlace(orow, row)) {
					o = &orow;
					break;
				}
		const std::map<ibQueryId, ibValue> changed = ChangedSeedCells(o, row);
		if (report != nullptr && (o == nullptr || !changed.empty()))
			report->AppendInfo((o != nullptr ? _("Change value ") : _("Add value ")) + row.m_name + _(" in ") + LedgerName(cur));

		std::vector<ibValue> keyValues;
		for (const std::shared_ptr<const ibBackendQueryColumn>& col : key) {
			const auto cell = row.m_values.find(col->GetColumnId());
			keyValues.push_back(cell != row.m_values.end() ? cell->second : ibValue());
		}
		const bool stands = o != nullptr && (!ownerPutBack(row) || SeedRowExists(cur, key, keyValues, h));
		std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>> cells;
		for (const auto& cell : stands ? changed : row.m_values)
			if (const ibSchemaColumn* c = FindColumn(cur.m_columns, cell.first))
				if (std::find(key.begin(), key.end(), c->m_column) == key.end())
					cells.push_back({ c->m_column, cell.second });

		if (stands && cells.empty())
			continue;   // …and nothing in it is declared otherwise

		batch.Insert([table, key, keyFields, keyValues, cells, stands, metaData, h]() -> bool {
			std::vector<ibString> columns = keyFields;
			for (const auto& cell : cells)
				for (const ibString& f : ColumnFieldNames(*cell.first))
					columns.push_back(f);

			// UPDATE … SET the cells WHERE the key, or INSERT the key and the cells — the key's fields are the match.
			ibQueryStatement stmt(stands ? ibQueryStatement::Kind::Update : ibQueryStatement::Kind::Insert, table, columns,
				stands ? keyFields : std::vector<ibString>(), h);
			int position = 1;
			for (size_t idx = 0; idx < key.size(); idx++)
				BindWriteValue(stmt, *key[idx], metaData, keyValues[idx], position);
			for (const auto& cell : cells)
				BindWriteValue(stmt, *cell.first, metaData, cell.second, position);
			stmt.RunQuery();   // a real failure THROWS
			return true;
		});
	}
	return 1;
}

// SEED application, poured into the SAME batch as the structure so a row seeded into a just-created table defers past
// the DDL commit (FB barrier). What is written is what the two applications differ by, as the structure is:
//   * not in baseline            -> new      -> written whole                + "Add value"
//   * in baseline, cells changed -> changed  -> the changed cells written    + "Change value"
//   * in baseline, cells equal   -> unchanged-> written whole only if absent, silently (no ledger line)
//   * gone from target           -> removed  -> delete                       + "Remove value"
//
// ⭐⭐ A DECLARED VALUE IS WRITTEN WHEN IT IS SAID, NOT ON EVERY APPLY (#859). Once the row stands, its code, its
// description, its deletion mark are data a person edits: written again by an apply that said nothing about them, a code
// changed to 5 came back as the declared 0. A declaration that changes still reaches the base — the law renumbers an
// account, and its code follows.
//
// ⭐ AND A ROW THAT IS NOT THERE IS PUT BACK, declared anew or not: both applications agree the value exists, so no diff
// would ever mention a row lost (deleted past the platform, or by a second phase that failed in an older build). The
// base is asked for that alone, whether the row stands (SeedRowExists); what goes into it stays the diff's. It is asked
// here, before anything is written, and the rows put back are said in `putBack`: a section's table comes after its
// owner's, and the lines of such an owner go back with it.
int DiffSeedInto(ibStructureBatch& batch, const ibSchemaTable* old, const ibSchemaTable& cur, std::set<ibGuid>& putBack,
	ibRestructureInfo* report, ibDatabaseConnectionHolder* holder)
{
	if (!cur.m_seedKey.empty())
		return DiffSeedLinesInto(batch, old, cur, putBack, report, holder);   // a section's lines — found by their place, above

	const std::shared_ptr<const ibBackendQueryColumn> key = SeedKeyColumn(cur);
	ibDatabaseConnectionHolder* h = holder != nullptr ? holder : db_query->GetHolder();
	for (const ibSchemaSeedRow& row : cur.m_seed) {
		const ibSchemaSeedRow* o = (old != nullptr) ? FindSeedRow(old->m_seed, row.m_id) : nullptr;
		const bool stands = o != nullptr && key != nullptr && SeedRowExists(cur, { key }, { SeedKeyValue(cur, key, row) }, h);
		if (o != nullptr && !stands)
			putBack.insert(row.m_id);

		WriteSeedRow(batch, cur, stands ? o : nullptr, row, holder);
		if (report != nullptr && (o == nullptr || !ChangedSeedCells(o, row).empty()))
			report->AppendInfo((o != nullptr ? _("Change value ") : _("Add value ")) + row.m_name + _(" in ") + LedgerName(cur));
	}
	if (old != nullptr) {
		for (const ibSchemaSeedRow& orow : old->m_seed) {
			if (FindSeedRow(cur.m_seed, orow.m_id) != nullptr)
				continue;
			EraseSeedRow(batch, cur, orow, holder);
			if (report != nullptr)
				report->AppendWarning(_("Remove value ") + orow.m_name + _(" from ") + LedgerName(cur));
		}
	}
	return 1;
}

// Every logical column a table stands on — the scaffold, then the declared columns. What a DROP carries
// so the compensation ledger can put the table back (ibStructureBatch::DropTable).
std::vector<std::shared_ptr<const ibBackendQueryColumn>> TableColumnsOf(const ibSchemaTable& t)
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns = t.m_scaffold;
	for (const ibSchemaColumn& c : t.m_columns)
		columns.push_back(c.m_column);
	return columns;
}

// A column's friendly name for the change ledger (falls back to the physical field if unnamed).
ibString ColName(const std::shared_ptr<const ibBackendQueryColumn>& col)
{
	if (col == nullptr) return ibEmptyString;
	const ibString name = col->GetName();
	return name.empty() ? col->GetPhysicalName() : name;
}

// CREATE: a table only in target. Scaffold creates it; logical columns are ADDed; indexes follow.
// An EXTERNAL table (sys_const) is created elsewhere — the differ only ADDs its columns, no table/index.
// Reporting: a real table create is ONE ledger line; an external table reports its added columns instead
// (no table line, since it owns no create here).
int CreateTable(ibStructureBatch& batch, const ibSchemaTable& t, ibRestructureInfo* report)
{
	// A TABLE IS BORN WITH ITS SCAFFOLD, AND A TABLE WITHOUT ONE IS BORN WITH ITS OWN COLUMNS. SQL has no
	// `CREATE TABLE x ()` — Firebird answers "Token unknown ... )" and the whole application apply aborts. That is
	// what a REGISTER became when its rowData-blob scaffold was dropped (2026-08-02): identity there floats over
	// the dimensions, it has no row-key column, so the create carried nothing and no new register could be
	// created at all (existing ones were unaffected — they diff through AlterTable). The logical columns then
	// ride the create instead of a follow-up ADD each. `CreateIndex` has guarded its empty case all along.
	bool columnsRodeTheCreate = false;
	if (!t.m_external) {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> createWith = t.m_scaffold;
		if (createWith.empty()) {
			for (const ibSchemaColumn& c : t.m_columns)
				createWith.push_back(c.m_column);
			columnsRodeTheCreate = true;
		}
		// Still nothing? Then there is no table to speak of — a register declared with no fields at all. Emitting
		// the create anyway is the very statement that fails; skip it and let the NEXT apply create the table once
		// the user gives it a dimension (the differ sees it missing from the baseline and comes back here).
		if (createWith.empty())
			return 1;
		batch.CreateTable(createWith);
		if (report != nullptr)
			report->AppendInfo(_("Create table ") + LedgerName(t));
	}
	for (const ibSchemaColumn& c : t.m_columns) {
		if (!columnsRodeTheCreate)
			DiffColumnInto(batch, c.m_column, nullptr);
		if (report != nullptr && t.m_external)
			report->AppendInfo(_("Add ") + ColName(c.m_column) + _(" to ") + LedgerName(t));
	}
	if (!t.m_external)
		for (const ibSchemaIndex& i : t.m_indexes)
			batch.CreateIndex(i.m_name, i.m_columns, i.m_unique, i.m_descending);
	return 1;
}

// ALTER: a table in both. Columns diff by id (DiffColumnInto handles add / drop / type-change); indexes
// diff by name (present-only-in-target -> create, only-in-baseline -> drop). Scaffold never changes.
// Reporting: add / drop is reported unconditionally; a MATCHED column is reported as "Change" ONLY when
// its slot diff actually emitted DDL (StepCount grew) — an unchanged column stays silent.
int AlterTable(ibStructureBatch& batch, const ibSchemaTable& old, const ibSchemaTable& cur, ibRestructureInfo* report, ibSchemaBuilder& schema)
{
	int retCode = 1;

	// ⭐⭐ INDEXES COME DOWN FIRST, COLUMNS SECOND, INDEXES BACK UP LAST — and the order is forced by
	// the engine, not chosen for tidiness. A column that an index stands on cannot be dropped:
	// Firebird answers "column SHARD_ ... is referenced in index ..._PK" and rolls the apply back.
	//
	// Turning split totals OFF is exactly that shape: the shard column leaves the key, so the index
	// changes (drop + recreate) AND the column disappears. Both steps were planned correctly and
	// merely run in the wrong order — the drop of the index sat in the index phase, after the column
	// phase had already failed.
	//
	// ⚠ WHY ONLY THE ACCUMULATION REGISTER SHOWED IT. The accounting register's totals table is
	// re-created wholesale (its key is too wide for an index, so a re-key means DROP TABLE), and a
	// dropped table takes its indexes with it. The accumulation register's key fits, so it is ALTERed
	// in place — and only an ALTER can meet this.
	for (const ibSchemaIndex& o : old.m_indexes) {
		const ibSchemaIndex* c = FindIndex(cur.m_indexes, o.m_name);
		if (c == nullptr || !SameIndex(o, *c)) {
			batch.DropIndex(o.m_name, o.m_columns, o.m_unique, o.m_descending);   // the shape rides along for the compensation
			if (report != nullptr)
				report->AppendInfo((c == nullptr ? _("Remove index ") : _("Rebuild index ")) + o.m_name);
		}
	}

	for (const ibSchemaColumn& c : cur.m_columns) {
		const ibSchemaColumn* o = FindColumn(old.m_columns, c.m_id);
		const size_t before = batch.StepCount();
		long long cut = 0;
		const long long cleared = DiffColumnInto(batch, c.m_column, o != nullptr ? o->m_column : nullptr, &cut);   // errors THROW now
		if (report != nullptr && batch.StepCount() != before) {   // a step was emitted -> a real change
			if (o == nullptr)
				report->AppendInfo(_("Add ") + ColName(c.m_column) + _(" to ") + LedgerName(cur));
			else
				report->AppendInfo(_("Change ") + ColName(c.m_column) + _(" in ") + LedgerName(cur));
		}
		// What a removed type costs, said while the person can still refuse the apply: the values
		// are counted before the batch clears them. A derived table loses nothing — its rows are a
		// reading of the movements, which say their own loss.
		// …and what a string given a length back loses: the values are kept, their tail is not.
		if (report != nullptr && (cleared > 0 || cut > 0) && !cur.m_derived) {
			ibNumber::Format grouped;
			grouped.groupSep = ibT(' ');
			grouped.groupSize = 3;
			if (cleared > 0)
				report->AppendWarning(ibString::Format(_("%s in %s: %s stored values will be cleared"),
					ColName(c.m_column), LedgerName(cur), ibNumber(cleared).ToString(grouped)));
			if (cut > 0)
				report->AppendWarning(ibString::Format(_("%s in %s: %s stored values will be cut to the new length"),
					ColName(c.m_column), LedgerName(cur), ibNumber(cut).ToString(grouped)));
		}
	}
	for (const ibSchemaColumn& o : old.m_columns) {
		if (FindColumn(cur.m_columns, o.m_id) == nullptr) {
			DiffColumnInto(batch, nullptr, o.m_column);   // gone -> drop the whole column (errors THROW)
			if (report != nullptr)
				report->AppendWarning(_("Remove ") + ColName(o.m_column) + _(" from ") + LedgerName(cur));
		}
	}

	// Back up: everything the target declares that is not already standing unchanged. The drops for
	// the changed ones happened in the first phase, so a rebuild is a create here and nothing else.
	for (const ibSchemaIndex& i : cur.m_indexes) {
		const ibSchemaIndex* o = FindIndex(old.m_indexes, i.m_name);
		if (o == nullptr || !SameIndex(*o, i)) {
			batch.CreateIndex(i.m_name, i.m_columns, i.m_unique, i.m_descending);
			if (report != nullptr && o == nullptr)
				report->AppendInfo(_("Add index ") + i.m_name);
		}
	}

	return retCode;
}

// ⭐ AN INDEX THE BASE CANNOT HOLD IS REFUSED HERE, before a statement — not by the engine at CREATE INDEX,
// where the failure rolls the apply back and names nothing useful (a register's records key was declared
// with no width check at all, ROADMAP §1o). Measured the way a derived key is (ibDeclareDerivedKey): fields
// as the index counts them, bytes generously. Asked only of an index this apply CREATES — see the caller.
bool IndexKeyFitsOrSay(const std::shared_ptr<ibDatabaseLayer>& conn, const ibSchemaTable& t, const ibSchemaIndex& i,
                       ibRestructureInfo* report)
{
	size_t fieldCount = 0;
	size_t keyBytes = 0;
	ibString fields;
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : i.m_columns) {
		fieldCount += ColumnFieldNames(*col).size();
		for (const ibColumnSlot& field : DescribeColumnLayout(*col))
			keyBytes += ibIndexFieldByteWidth(field.m_type);
		fields += (fields.IsEmpty() ? ibString() : ibString(ibT(", "))) + ColName(col);
	}
	if (ibIndexKeyFits(conn, fieldCount, keyBytes))
		return true;
	if (report != nullptr)
		report->AppendError(ibString::Format(
			_("Index %s of %s is too wide for this base: %u fields and about %u bytes of key, where it holds %u and %u - shorten a field of it or take one out of the key (%s)"),
			i.m_name, LedgerName(t), (unsigned)fieldCount, (unsigned)keyBytes,
			ibIndexFieldCapacity(conn), conn->GetMaxIndexKeyBytes(), fields));
	return false;
}

} // namespace

bool ibSameSchemaIndex(const ibSchemaIndex& a, const ibSchemaIndex& b)
{
	return SameIndex(a, b);
}

// Apply a derived table's materialization bundle — drop the old triggers / view, create the new
// ones. Runs AFTER the table's own structure is in place (a trigger references its columns).
//
// The bundle is always replaced WHOLE, never patched: a trigger body carries the column list it
// was generated with, so any structural change to either the movements or the totals invalidates
// it silently. Dropping and recreating is cheap (no data moves — the totals rows are untouched)
// and removes an entire class of "trigger still writing the old column set" bugs.
//
// The DROPs are best-effort: on a first create there is nothing to drop, and not every engine has
// IF EXISTS for every object. A failed drop must not abort an apply, so it is swallowed; a failed
// CREATE is a real error and propagates.
// ...but only when the declaration actually CHANGED, or the installed objects went missing. An
// apply that touched one register used to announce a rebuild for every register in the
// application, which reads as "everything was recomputed" and buries the one line that matters.
static void ApplyMaterialization(ibSchemaBuilder& schema, ibDatabaseConnectionHolder* holder,
                                 const ibSchemaTable* old, const ibSchemaTable& t,
                                 ibRestructureInfo* report)
{
	if (!t.m_derived)
		return;

	// Hand the declaration and the connection to L2-2; which dictionaries exist, how the statements
	// are spelled and in what order they run is that level's business. This floor sees no SQL and
	// no dialect — the same way it sees neither for an ordinary DDL statement.
	ibMaterializeSpec was;
	const bool hasOld = (old != nullptr && old->m_derived);
	if (hasOld)
		was = old->m_materialize.ToRenderSpec(old->m_name);

	// ⭐⭐ THROUGH THE BARRIER, LIKE EVERY OTHER READER OF A SHAPE THIS APPLY JUST CHANGED.
	//
	// A trigger body names the columns of the MOVEMENTS table (NEW.fld…_RTRef), and on Firebird a
	// statement cannot see a shape its own transaction created: the table exists, the column exists,
	// and CREATE TRIGGER still answers "Column unknown NEW.FLDnnnn_RTRef". Installed inline, the
	// maintenance failed on every register created from scratch — the one case where the movements
	// table is guaranteed to be new.
	//
	// The barrier already exists for exactly this and was already worded for exactly this ("only its
	// shape was new", schemaBuilder.cpp); it simply had one reader — the seed writes. The bundle is
	// the second. Off a barrier dialect RunOrDefer runs it immediately and nothing changes.
	//
	// ⭐⭐ KEYED BY BOTH TABLES, and keying it by the source alone is what broke the totals switch.
	// The trigger READS the movements — that is why the source was named — but it WRITES the totals
	// table, and the view reads from it. Flipping split totals re-keys the TOTALS table (drop and
	// create) while leaving the movements untouched, so a barrier watching only the source saw
	// nothing new and installed the maintenance inside the very transaction that had just recreated
	// the table it addresses. Both tables are the bundle's shape; both belong in the question.
	// The two-table overload already existed — it was added for the regeneration and this second
	// walker of the same fact was left behind.
	//
	// The declaration is COPIED into the closure: the snapshot is ephemeral and a deferred install
	// runs after the caller has let go of it (same reason the L3-4 regeneration copies).
	const ibMaterializeSpec spec = t.m_materialize.ToRenderSpec(t.m_name);
	const ibString sourceTable = t.m_materialize.SourceTable();

	// The HOLDER travels, not the connection or the builder: a deferred install runs after this
	// function — and after the ibSchemaBuilder that started it — has gone, so a captured reference
	// would dangle. The holder outlives the save and vends the same pinned connection.
	if (!schema.RunOrDefer(sourceTable, t.m_name, [spec, was, hasOld, holder]() {
			ibSchemaBuilder deferred(holder);
			ibApplyMaterialization(deferred.Connection(), spec, hasOld ? &was : nullptr);
			return true;   // a refusal RAISES from L2-2 (docs/private/exceptions.md §5a)
		}))
		ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Unknown, ibBackendDatabaseException::Format(
			_("Failed to install the totals maintenance for %s - the restructuring was rolled back"),
			LedgerName(t)));

	// ⚠ REPORTED ONLY WHEN THE DECLARATION ACTUALLY CHANGED — the intent stated at the top of this
	// function, which had never been carried out. Every apply announced a rebuild for EVERY register
	// in the application, so adding an attribute (which no totals table even carries) printed a
	// wall of "Rebuild totals maintenance for ..." and buried the one line that mattered. The bundle
	// is still replaced whole underneath; what changes here is only what the user is told.
	if (report != nullptr) {
		if (!hasOld)
			report->AppendInfo(_("Install totals maintenance for ") + LedgerName(t));
		else if (!ibMaterializationEquivalent(schema.Connection(), was, spec))
			report->AppendInfo(_("Rebuild totals maintenance for ") + LedgerName(t));
	}
}

bool ibSchemaTable::BeforeChange(const ibSchemaTable* baseline, ibRestructureInfo* report) const
{
	bool passed = m_beforeChange(baseline, report);
	// A derived table is made anew over the movements, which keep the rule themselves.
	if (baseline == nullptr || m_derived)
		return passed;
	for (const ibSchemaColumn& column : m_columns) {
		const ibSchemaColumn* const applied = FindColumn(baseline->m_columns, column.m_id);
		if (applied == nullptr || applied->m_column == nullptr || column.m_column == nullptr)
			continue;
		const ibTypeDescription& was = applied->m_column->GetTypeValueDesc();
		const ibTypeDescription& now = column.m_column->GetTypeValueDesc();
		// A type turned between a string and a number is no narrowing: the values of the type removed are cleared, and the
		// ledger counts them. A length or a count of digits of 0 holds anything. A string of no limit given a length is no
		// in-place change at all: its column is made anew, the values cut to the length and the ledger counting them
		// (AlterField — Max, 2026-11-10), so it is not refused here.
		const bool shorter = was.ContainType(ibValueTypes::TYPE_STRING) && now.ContainType(ibValueTypes::TYPE_STRING)
			&& now.GetLength() != 0 && was.GetLength() != 0 && now.GetLength() < was.GetLength();
		// …and a number's digits are counted on both sides of the point: Number(10,0) to Number(10,2) keeps ten
		// digits and loses two whole ones.
		const bool fewerDigits = was.ContainType(ibValueTypes::TYPE_NUMBER) && now.ContainType(ibValueTypes::TYPE_NUMBER)
			&& now.GetPrecision() != 0 && (was.GetPrecision() == 0
				|| now.GetPrecision() - now.GetScale() < was.GetPrecision() - was.GetScale() || now.GetScale() < was.GetScale());
		if (shorter && report != nullptr)
			report->AppendError(ibString::Format(_("%s: the %s cannot be shorter than it was (%u, now %u)"), LedgerName(*this),
				column.m_column->GetSynonym(), unsigned(was.GetLength()), unsigned(now.GetLength())));
		if (fewerDigits && report != nullptr)
			report->AppendError(ibString::Format(
				_("%s: the %s cannot hold fewer digits than it did (%u integer and %u fractional, now %u and %u)"), LedgerName(*this),
				column.m_column->GetSynonym(), unsigned(was.GetPrecision() - was.GetScale()), unsigned(was.GetScale()),
				unsigned(now.GetPrecision() - now.GetScale()), unsigned(now.GetScale())));
		if (shorter || fewerDigits)
			passed = false;
	}
	return passed;
}

bool SameStructure(const ibSchemaSnapshot* baseline, const ibSchemaSnapshot& target)
{
	// No baseline = a fresh database: everything is new, so nothing is the same.
	if (baseline == nullptr)
		return target.Tables().empty();

	// A table on either side that the other does not have is a create or a drop.
	for (const ibSchemaTable& old : baseline->Tables())
		if (!old.m_external && target.Find(old.m_id) == nullptr)
			return false;

	for (const ibSchemaTable& cur : target.Tables()) {
		const ibSchemaTable* old = baseline->Find(cur.m_id);
		if (old == nullptr)
			return false;                                   // new table

		if (!SameColumns(old->m_columns, cur.m_columns))
			return false;

		// Indexes by name + shape (SameIndex is the differ's own test).
		if (old->m_indexes.size() != cur.m_indexes.size())
			return false;
		for (const ibSchemaIndex& i : cur.m_indexes) {
			const ibSchemaIndex* o = nullptr;
			for (const ibSchemaIndex& cand : old->m_indexes)
				if (cand.m_name == i.m_name) { o = &cand; break; }
			if (o == nullptr || !SameIndex(*o, i))
				return false;
		}

		// A derived table whose maintenance would be rebuilt is database work too.
		if (cur.m_derived != old->m_derived)
			return false;
		if (cur.m_derived && ibDerivedState::NeedsRegeneration(old, cur))
			return false;
	}

	return true;
}

int DiffSnapshots(const ibSchemaSnapshot* baseline, const ibSchemaSnapshot& target, ibDatabaseConnectionHolder* holder, ibRestructureInfo* report)
{
	int retCode = 1;
	ibSchemaBuilder schema(holder);

	// ── PASS 1: every table's BEFORE event, ahead of the diff itself ────────────────────────────────
	// Deliberately NOT a branch inside the change loop below: a rule can be broken by a change the diff
	// finds NOTHING to do about — lowering a declared limit alters no column, so the loop would never
	// reach that table and the rule would never be asked. The question "may this be applied at all" is
	// therefore asked of every declaration first, before a single statement is emitted.
	//
	// A refusal stops the whole apply, not just its own table: half a structure is not a state anyone
	// asked for. Each refusal has already put its reason in the ledger, and they all run, so the user
	// sees every objection at once instead of one per attempt.
	bool refused = false;
	for (const ibSchemaTable& cur : target.Tables()) {
		if (!cur.BeforeChange(baseline != nullptr ? baseline->Find(cur.m_id) : nullptr, report))
			refused = true;
	}

	// …and every index this apply would CREATE — new, or changed — is asked whether the base can hold it
	// (IndexKeyFitsOrSay). Only those: an index standing unchanged is never questioned again, because the
	// estimate is deliberately generous and a rule that re-judged standing indexes on every apply would refuse
	// a base whose index the engine already accepted (the PR #220 guard did exactly that to a column).
	for (const ibSchemaTable& cur : target.Tables()) {
		if (cur.m_external)
			continue;
		const ibSchemaTable* old = baseline != nullptr ? baseline->Find(cur.m_id) : nullptr;
		for (const ibSchemaIndex& i : cur.m_indexes) {
			const ibSchemaIndex* standing = old != nullptr ? FindIndex(old->m_indexes, i.m_name) : nullptr;
			if (standing != nullptr && SameIndex(*standing, i))
				continue;
			if (!IndexKeyFitsOrSay(schema.Connection(), cur, i, report))   // the connection this save runs on
				refused = true;
		}
	}
	if (refused)
		return 0;

	// Tables present in baseline but gone from target -> DROP (a vanished id).
	if (baseline != nullptr) {
		for (const ibSchemaTable& old : baseline->Tables()) {
			if (target.Find(old.m_id) != nullptr)
				continue;
			// ⭐⭐ AN EXTERNAL TABLE IS NOT DROPPED — BUT ITS COLUMNS ARE STILL THE APPLICATION'S.
			//
			// sys_const is created by the system scaffold and outlives every application, so the differ
			// never drops the TABLE. It used to skip the whole table here, columns included — harmless on
			// an incremental apply (sys_const is always in the target, so this branch is never reached),
			// and wrong on the one path that does reach it: a full REBUILD diffs target -> empty, and
			// skipping meant its columns survived a teardown that removed everything else. The rebuild's
			// second half then declared them anew on a table that still had them, and Firebird answered
			// "violation of PRIMARY or UNIQUE KEY constraint on RDB$RELATION_FIELDS" — a constant's column
			// already exists — which is how loading a database failed after its structure was replaced.
			//
			// So the table stands and its declared columns come down, which is exactly what "the differ
			// manages only its COLUMNS" was supposed to mean.
			if (old.m_external) {
				ibStructureBatch external = (old.m_queryable != nullptr)
					? ibStructureBatch(old.m_queryable)
					: ibStructureBatch(old.m_name);
				for (const ibSchemaColumn& c : old.m_columns)
					if (c.m_column != nullptr)
						external.DropColumn(c.m_column);
				if (report != nullptr)
					report->AppendWarning(_("Clear ") + LedgerName(old));
				external.Flush(schema);
				continue;
			}

			// A DERIVED table does not own its maintenance: the triggers hang on the MOVEMENTS table
			// and only MENTION the totals by name. Dropping the table therefore leaves them behind,
			// firing on every subsequent write into a table that is gone — the movements stop being
			// writable, and the error surfaces nowhere near the change that caused it.
			//
			// This is the register KIND SWITCH in practice: balances and turnovers keep separate
			// tables under separate ids, so a switch is a drop of one and a create of the other. The
			// old bundle must come down by its OLD name, which is exactly what the old spec holds.
			if (old.m_derived)
				ibDropMaterialization(schema.Connection(), old.m_materialize.ToRenderSpec(old.m_name));

			// ⚠⚠ FIREBIRD TWO-PHASE PATCH — same guard, same hole as the derived replace below: a
			// failed apply's compensation cannot restore a pre-existing derived table its first
			// commit dropped (structureBuilder.cpp::UndoAppliedDdl). Comes out with the two-phase
			// apply if that is ever reworked. Data tables stay unguarded: their absence is a defect
			// and must refuse.
			if (old.m_derived && !schema.Connection()->TableExists(old.m_name))
				continue;

			ibStructureBatch batch(old.m_name);   // a drop needs no metadata
			// A DATA table's shape rides along, so a failed second phase can put it back (empty) and the
			// base matches the baseline again. A DERIVED one's does not: re-created empty it would be a
			// totals table with no rows under maintenance that counts from zero — numbers that silently
			// disagree with the movements. The differ rebuilds a missing derived table instead (below).
			if (old.m_derived)
				batch.DropTable();
			else
				batch.DropTable(TableColumnsOf(old));
			if (report != nullptr)
				report->AppendWarning(_("Drop table ") + LedgerName(old));
			batch.Flush(schema);   // errors THROW (caught by the storage's apply try/catch)
		}
	}

	// Tables in target -> CREATE (new id) or ALTER (matched id). One batch per table.
	std::set<ibGuid> putBack;   // the declared rows the base had lost — their lines go back with them (DiffSeedInto)
	for (const ibSchemaTable& cur : target.Tables()) {
		const ibSchemaTable* old = baseline != nullptr ? baseline->Find(cur.m_id) : nullptr;


		// ⭐⭐ AND THE MOVEMENTS TABLE HAS DEPENDENTS TOO. The triggers and the view hang on the SOURCE
		// table and name its columns, so a column leaving it cannot go while they stand: Firebird
		// answers "cannot delete COLUMN ... there are 4 dependencies" — one per trigger plus the view —
		// and rolls the whole apply back.
		//
		// The case below covers the mirror image (the TOTALS table being replaced) and was mistaken for
		// the whole story: dropping a dimension or a resource changes the MOVEMENTS, which the totals
		// table may follow without being re-keyed at all. Same rule, other end of the same edge.
		//
		// Nothing is re-installed here: the bundle is replaced whole further down (ApplyMaterialization),
		// and that install is deferred past the DDL commit, so it lands after these columns are gone.
		// ⚠ ASKED OF THE BASELINE, because what has to come down is what is STANDING, and what is
		// standing was declared by the old schema. Walking the TARGET instead misses exactly the case
		// that matters: an accumulation register that switches its kind leaves the previous totals
		// table un-maintained in the new schema, so the target no longer calls it derived — and the
		// triggers that actually hold the movements' columns were never dropped.
		//
		// ONLY WHERE A COLUMN MOVES. Taken down over a table that keeps its columns, every register's
		// triggers were dropped and put back by an update that changed a line of a module — two thirds of
		// its time in an application of thirty registers, and the rule that leaves an unchanged bundle
		// alone (ibApplyMaterialization) never found one standing (2026-12-30).
		if (!cur.m_derived && old != nullptr && baseline != nullptr
		    && !SameColumns(old->m_columns, cur.m_columns)) {
			for (const ibSchemaTable& dependent : baseline->Tables()) {
				if (!dependent.m_derived || dependent.m_materialize.SourceTable() != cur.m_name)
					continue;
				ibDropMaterialization(schema.Connection(),
				                      dependent.m_materialize.ToRenderSpec(dependent.m_name));
			}
		}

		// A DERIVED table whose shape changed is REPLACED, never altered.
		//
		// It holds no information of its own — every row is a function of the movements, and the
		// regeneration below recomputes all of them anyway. So migrating it in place buys nothing
		// and costs the whole class of migration edges: a re-keyed row, an index that references a
		// column being dropped, a field the physical table has and the baseline does not. Dropping
		// takes the columns and the indexes with it, and the CREATE that follows is unconditional.
		//
		// The maintenance goes first — the triggers live on the MOVEMENTS table and merely mention
		// this one by name, so they would survive the drop and fire into nothing.
		//
		// ⚠⚠ FIREBIRD TWO-PHASE PATCH — this guard exists ONLY because a Firebird apply is two
		// commits and its compensation cannot restore a pre-existing derived table the first commit
		// dropped (structureBuilder.cpp::UndoAppliedDdl — the canonical description of the hole).
		// On a one-transaction engine (Postgres) the state it guards against cannot exist. If the
		// two-phase apply is ever reworked, this guard comes OUT with it.
		//
		// The DROP is guarded exactly as the bundle's views and triggers are — a derived table is
		// the probe-before-drop class, a produced object whose replacement is the normal path (never
		// a data table: those drops stay unguarded, their absence is a defect that must refuse). It
		// may legitimately be absent here, and without the guard the next apply died on DROP -607 —
		// permanently, because the refusal rolled back the very CREATE that would have healed it.
		//
		// ⭐⭐ AND AN ABSENT ONE IS REBUILT EVEN WHEN ITS SHAPE DID NOT CHANGE. The replacement above heals
		// the absence only while the next apply still wants the NEW shape. Revert the change instead —
		// the ordinary reaction to a failed apply — and the declaration equals the baseline again, so
		// nothing asked for a rebuild, the table stayed missing, and the maintenance install referred to
		// it: "Table unknown …_BALANCETOTALS" on every apply, for good (measured 2026-09-15 on a copy).
		// Same probe, same class — the question the bundle's IsInstalled already asks of its views and
		// triggers, asked of the table they stand on. Rebuilt, it is regenerated from the movements, so
		// the totals come back RIGHT rather than empty.
		if (cur.m_derived && old != nullptr
		    && (ibDerivedState::NeedsRegeneration(old, cur) || !schema.Connection()->TableExists(old->m_name))) {
			ibDropMaterialization(schema.Connection(), old->m_materialize.ToRenderSpec(old->m_name));
			if (schema.Connection()->TableExists(old->m_name)) {
				ibStructureBatch drop(old->m_name);
				drop.DropTable();   // no shape: a derived table is never re-created by the compensation
				drop.Flush(schema);
			}
			if (report != nullptr)
				report->AppendInfo(_("Rebuild totals table ") + LedgerName(cur));
			old = nullptr;   // from here it is a CREATE, and everything below follows from that
		}

		// ⚠ A TABLE THAT STOPS BEING MAINTAINED WOULD KEEP ITS TRIGGERS — they hang on the SOURCE table
		// and only mention this one by name, so neither the "table vanished" nor the "shape changed"
		// path above covers it. There is deliberately no handling here, because nothing in the tree
		// produces that transition any more: a register declares its derived tables and their
		// maintenance unconditionally, and what varies is the delta's GUARD, not the declaration
		// (accountingRegisterMetadataSchema.cpp). If a future metatype ever does flip Derived() off on
		// a table it keeps, this is where dropping the old bundle belongs.

		// Keyed by the queryable when there IS one — it vends the metadata the field diff needs. A
		// DERIVED table has no metaobject behind it (it is declared BY one, but is not one), so it
		// is keyed by name instead; its columns are raw fields that need no metadata to diff.
		ibStructureBatch batch = (cur.m_queryable != nullptr)
			? ibStructureBatch(cur.m_queryable)
			: ibStructureBatch(cur.m_name);

		// The differ's VERDICT per table, beside the ids that produced it: "create" means the baseline
		// never had this id, "alter" means both sides have it and the columns are about to be compared.

		if (old == nullptr)
			CreateTable(batch, cur, report);
		else
			AlterTable(batch, *old, cur, report, schema);

		// DATA after structure, SAME batch: rows into a just-created table defer past the DDL commit on
		// Firebird; other dialects fill them inside the transaction (ibStructureBatch::Flush -> RunOrDefer).
		DiffSeedInto(batch, old, cur, putBack, report, holder);

		batch.Flush(schema);   // errors THROW; a 0-row (DDL / no-change) result is not a failure

		// DERIVED state last: the trigger and view reference the columns the batch just settled, so
		// this cannot run before the flush. Rebuilt on every apply — see ApplyMaterialization for why
		// replacing beats patching. Note it does NOT populate: the table is created empty and the
		// trigger only maintains it from here on, so a table with pre-existing movements needs the
		// L3-4 regeneration pass before its totals mean anything.
		ApplyMaterialization(schema, holder, old, cur, report);

		// L3-4: the bundle above only starts maintaining from NOW. A table created over a source
		// that already holds movements, or one whose grouping just changed, needs its content
		// rebuilt — and an empty totals table is not a neutral state, it reads as "no stock of
		// anything". NeedsRegeneration keeps the common case (a column merely added) free.
		//
		// ⭐⭐ AND IT RUNS THROUGH THE BARRIER DOOR — which is the whole of the rule, and replaces a
		// special case that used to stand here.
		//
		// A rebuild READS the source. On an engine that keeps DDL transactional the source is not
		// readable in the transaction that shaped it — whether this apply CREATED that table or merely
		// ADDED A COLUMN to it. Both refuse at prepare time, and both name the source as if it were the
		// problem: "Table unknown …" for the first, "Column unknown FLD…" for the second — about a
		// column three statements above.
		//
		// There USED to be a condition here instead ("skip when the source is being created in this
		// apply"), and it was a dodge: it silenced one of the two symptoms and left the other armed for
		// the first person to add a dimension. RunOrDefer answers the actual question — is this table
		// durable yet — so the rebuild simply waits for the data phase, the same door the SEED writes go
		// through. On engines without the barrier nothing waits, and a rebuild over a table created
		// empty a moment ago costs one scan of nothing.
		if (ibDerivedState::NeedsRegeneration(old, cur)) {
			// ⚠ A COPY, NOT A REFERENCE. The snapshot is EPHEMERAL — built at save, diffed, discarded —
			// and a deferred rebuild runs after the DDL commit, which is past the point the caller still
			// holds it. The table declaration copies cheaply and safely: its owned columns are
			// shared_ptr and everything else points at the live application, which outlives the save.
			const ibString sourceTable = cur.m_materialize.SourceTable();
			// The answer is READ. A deferred rebuild returns true here and reports for real in the
			// post-commit drain (ibSchemaBuilder::Flush), where a failure is a data problem in tables
			// that already exist. One that runs NOW is still inside the apply transaction, so its
			// refusal has somewhere to go — and dropping it left the apply believing the totals had
			// been rebuilt when they had not.
			// BOTH tables gate this: the rebuild reads the movements and writes the totals, and either
			// one being new in this transaction makes it unreadable until the DDL commit.
			if (!schema.RunOrDefer(sourceTable, cur.m_name, [table = cur, holder]() { return ibDerivedState::Regenerate(table, holder); }))
				ibBackendDatabaseException::Throw(ibBackendDatabaseException::Kind::Unknown, ibBackendDatabaseException::Format(
					_("Failed to rebuild the totals for %s - the restructuring was rolled back"),
					LedgerName(cur)));
		}
	}

	// ── PASS 3: every table's AFTER event, once the structure is settled ────────────────────────────
	// The pair of the first pass, and deliberately weaker: by now the tables are as declared, so there
	// is nothing left to refuse — this is where an owner SAYS what it did, or does the follow-up work
	// its new shape needs. Still inside the apply transaction, so a rollback takes it along.
	for (const ibSchemaTable& cur : target.Tables()) {
		if (cur.m_afterChange)
			cur.m_afterChange(report);
	}

	return retCode;   // 1 — success; a real DB error THREW (no return-code error signal in the apply path)
}
