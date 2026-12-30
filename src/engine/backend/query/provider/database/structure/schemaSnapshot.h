#ifndef __SCHEMA_SNAPSHOT_H__
#define __SCHEMA_SNAPSHOT_H__

// The declarative STRUCTURE snapshot — a narrow projection of an application's physical schema
// (tables + columns + indexes), and the agnostic differ over it. This is the contract that decouples
// metadata from DDL: metadata DECLARES its tables (ibValueMetaObject::DescribeTable -> ibSchemaTable),
// SnapshotOf assembles a snapshot, and DiffSnapshots turns (baseline, target) into DDL — knowing
// NOTHING about metadata. baseline == null => create-all (a fresh DB / ReCreate).
//
// Ephemeral: built at application-save, diffed, discarded. It holds LIVE pointers (queryable / columns /
// metadata of the two in-memory applications), never owned — valid only for the duration of a save.
//
// Identity, not name, is the match key: a table is its metaId, a column its model id. So a renamed /
// retyped object is an ALTER (matched by id), and a vanished id is a DROP. (docs/private/query-language-arc.md)
//
// 🛑 THE DIFFER IS NOT WHERE A METADATA CASE IS FIXED. It compares two DECLARED snapshots — the old
// application and the new one — and knows nothing about metadata. A type, a column or a table that
// leaves the declaration is cleared or dropped the same way in EVERY table that declares it, derived
// tables included. So when an apply goes wrong, suspect the DECLARATION first: something one snapshot
// declares and should not, or misses (DescribeTable). The signs of a fix in the wrong place: a rule
// here that names a kind of metadata, and a test that has to switch the engine's own maintenance off
// (drop the totals triggers, write around the door) before it can show the defect — such a test can
// only ever see the patch. Both have happened: the hierarchy attribute, and totals after a dimension
// lost a type (#252, measured 2026-10-12: with the triggers in place the totals already matched).

#include "backend/backend.h"
#include "backend/query/queryColumn.h"   // ibBackendColumnRawDB (the snapshot OWNS its scaffold raw columns)
#include "backend/compiler/value.h"      // ibValue — a seed row is a column-id -> value map
#include "backend/databaseLayer/databaseMaterializeBuilder.h"   // L2-2 — ibMaterializeSpec / ibTotalsPeriod (pulls databaseLayer.h)

#include <memory>
#include <vector>
#include <deque>
#include <map>
#include <functional>   // ibSchemaTable::m_beforeChange — the structural check a table may carry

class ibBackendQueryable;
class ibMetaData;
class ibDatabaseConnectionHolder;
class ibRestructureInfo;
struct ibSchemaTable;

// The L3 expression a delta carries for REGENERATION (query/queryable.h). Forward-declared rather
// than included: a shared_ptr member needs no complete type, and pulling the whole queryable header
// in here would tie the structure snapshot to the navigation contract for one field.
struct ibQueryColumnExpr;
using  ibQueryColumnExprPtr = std::shared_ptr<ibQueryColumnExpr>;
// Same reasoning for the guard's regeneration form — a predicate rather than a value expression.
struct ibQueryPredicate;
using  ibQueryPredicatePtr  = std::shared_ptr<ibQueryPredicate>;
class ibMetaDataApplicationBase;
class ibRestructureInfo;
class ibStructureBatch;

// A logical column in a table snapshot — its identity (for matching) + the live column (the field-level
// diff, DiffColumnInto, reads its type off this).
struct ibSchemaColumn
{
	// The match key, never resolved to an object: the column's model id (an attribute's metaId, inside its table); in a
	// SHARED table, the number it was given — sys_const's column of a constant, the constant's application's metaId.
	ibQueryId                   m_id     = 0;
	std::shared_ptr<const ibBackendQueryColumn> m_column;   // the live column (type source for the field diff)
};

// An index declared by a table. Matched by name; a changed column set / uniqueness => drop + recreate.
struct ibSchemaIndex
{
	ibString                                 m_name;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_columns;   // logical columns it covers (expand to fields at apply)
	bool                                     m_unique = false;
	bool                                     m_descending = false;   // the twin a backward read walks
};

// ⭐ A NAME THE ENGINES TAKE — 63 bytes is where Firebird refuses a name and PostgreSQL cuts one short in silence, so an
// index's name is held to it where it is declared (ibSchemaTable::Index, ListIndex), not by each declaration: one that
// fits stays as it is (every name a base has today), a longer one keeps its first characters to 54 bytes and ends with
// "_" and eight hex digits of its whole hash (ib_clsid_hash, the same in every base), so two long names alike at the
// start stay two (Max, 2026-12-11: a package's indexed tabular-section attribute reached 65).
BACKEND_API ibString ibFitPhysicalName(const ibString& name);

// A DATA row of the table — a value-table row declared as schema. The STRUCTURE says "what columns" (the
// table's m_columns); the SEED says "what rows must exist", each row a CELL MAP keyed by the SAME column
// ids (m_values: column metaId -> value). An enum row carries only its uuid (empty cell map); a predefined
// row carries its ~5 columns (name / code / description / isFolder / parent). The builder diffs two such
// tables BY CELLS: a row present only in target is inserted, a row whose cells changed is updated, a row
// gone from target is deleted — all written generically (resolve the column by id from m_columns, SetValue,
// Upsert), so the metaobject only DECLARES the data and the builder does the I/O.
struct ibSchemaSeedRow
{
	// ⭐⭐ THE IDENTITY IS A GUID, AND IT STAYS ONE ALL THE WAY DOWN. It used to be held as TEXT here,
	// so a declared row's guid was spelled out at the declaration, parsed back at the write, spelled
	// again for the delete — three conversions of a value that never needed to become words. Worse,
	// the text is what invited the write to bind it AS text into a sixteen-byte key column, where it
	// was truncated to its first sixteen characters: rows that exist under a key nothing can match,
	// and a value whose presentation is looked up BY GUID then finds nothing to show.
	ibGuid                      m_id;      // identity (the row's guid) — the match key
	ibString                    m_name;    // friendly name for the change ledger
	std::map<ibQueryId, ibValue> m_values;  // cell map: column metaId -> value (empty for an enum: uuid only)

	// Fluent cell binding: row.Set(qc, value) — the link between a column and its value in this row. The
	// cell is keyed by the column's model id (== metaId for an attribute), so baseline/target rows from
	// two different application instances still compare cell-for-cell.
	//
	// A column the application does NOT have is skipped, not written: an arrangement can retire one of
	// its own columns (a flat catalog has no Parent and no IsFolder), and a seed naming it would fill a
	// cell for a column the table does not carry. The same IsAllowed the structure walk uses, so the seed
	// and the columns it writes into cannot disagree.
	ibSchemaSeedRow& Set(const std::shared_ptr<const ibBackendQueryColumn>& qc, const ibValue& value) {
		if (qc != nullptr && qc->IsAllowed())
			m_values[qc->GetColumnId()] = value;
		return *this;
	}
};

// ==========================================================================
// DERIVED-STATE declaration — a table whose rows are a FUNCTION of another table's rows, kept
// current by a database trigger. Today: a register's totals. (docs/private/register-totals-strategy.md)
//
// The metaobject declares INTENT here — which table feeds this one, what the key is, what each
// resource accumulates, at what period grain. It never renders SQL and never names an engine:
// the materialization renderer turns this plus the driver's ibMaterializationDialect into the
// trigger / view statements. Same division as everywhere else in this file — metadata declares,
// the differ emits.
//
// Expression fields are SQL fragments over the MOVEMENT row with one placeholder, {row}, which
// the renderer replaces by the dialect's NEW / OLD alias. They are built by the metaobject from
// its own column knowledge (which field is the record type, which is the resource), so the
// renderer needs no metadata.
// ==========================================================================

// One accumulating column: a totals column plus what a single movement contributes to it.
// For a balance register the contribution carries the sign split — receipt and expense are two
// deltas whose value expressions are complementary CASEs over the record type — so the
// accumulate itself stays unconditional and only its VALUE branches.
struct ibSchemaDelta
{
	std::shared_ptr<const ibBackendQueryColumn> m_column;   // the totals column being accumulated
	ibString                    m_valueExpr;          // SQL over {row} — what this movement adds (TRIGGER)

	// The same contribution as an L3 expression, for REGENERATION. Two forms of one thing, and the
	// duplication is forced by context rather than convenience: a trigger sees ONE row through NEW /
	// OLD aliases, while a rebuild sees the whole TABLE and sums a column across it. There is no
	// single syntax that is valid in both places.
	//
	// They must agree, and what keeps them honest is not discipline but the parity test: the
	// trigger-maintained totals and a full rebuild of the same movements have to produce identical
	// rows. A divergence here fails that immediately rather than months later.
	ibQueryColumnExprPtr        m_regenExpr;
};

struct ibSchemaMaterialize
{
	// The SOURCE this table is derived from — the QUERYABLE, not a bare name. Two floors consume
	// it and they need different things from it: L3-2 wants only the physical table name (to hang
	// the triggers on), but L3-4 has to READ the source and aggregate it, and reading is what the
	// queryable exists for — it is the contract the L3 door navigates a source through. Handing
	// down a name would leave regeneration to re-resolve it, or to reach past L3 with hand-built
	// SQL; handing down the queryable means regeneration is an ordinary L3 read.
	std::shared_ptr<const ibBackendQueryable> m_source;

	// The source's physical table — resolved from the queryable, for the trigger DDL.
	BACKEND_API ibString SourceTable() const;

	// Lower this DECLARATION into the L2-2 render spec: logical columns expand into their physical
	// fields (a reference dimension is two), the source queryable resolves to a table name. That
	// expansion is a metadata question, so it happens HERE and never inside the renderer — which is
	// what keeps L2-1 metadata-blind and the dependency pointing downward.
	BACKEND_API ibMaterializeSpec ToRenderSpec(const ibString& tableName) const;

	// …AND FOR A READ OF THE ROWS AS THEY STAND (RenderStoredRows / RenderMovementRows): the same spec with
	// its IR forms filled — the guard, the movement's instant, each contribution — lowered by the source's
	// own door from the regeneration forms declared below, so a reading counts a movement by the very
	// expression a rebuild sums it by. Only a reading asks for this; the apply renders text and never pays.
	BACKEND_API ibMaterializeSpec ToReadSpec(const ibString& tableName) const;

	// The totals KEY — the columns the delta upserts against (period + dimensions, plus the shard
	// column when split). Also the PRIMARY KEY / unique index of the derived table.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_keys;

	// Set by ibDeclareDerivedKey when the key is too wide for an index on this engine: the physical
	// column that then CARRIES the key's uniqueness, filled by the delta with a digest of the key's own
	// values. Empty in the ordinary case, where the index holds the key itself.
	ibString m_keyHashColumn;

	// The period key: which key column holds the truncated period, and the movement expression it
	// is truncated FROM. Empty column name = this derived table has no period dimension at all.
	ibString       m_periodColumn;
	ibString       m_periodUnitColumn;                       // the key column holding a row's unit; empty = one unit, no such column
	ibString       m_periodSourceExpr;                       // SQL over {row} — the TRIGGER's form
	std::shared_ptr<const ibBackendQueryColumn> m_periodSource;   // the same column, for REGENERATION to group by
	// The STORED units, FINEST FIRST — each its own rows. front() is the stored grain: the floor on what can be
	// read back. More than one only with m_periodUnitColumn.
	std::vector<ibTotalsPeriod> m_periodUnits = { ibTotalsPeriod::Month };

	// Non-key columns whose values accumulate.
	std::vector<ibSchemaDelta> m_deltas;

	// Optional guard over {row}: apply this delta only when the movement populates this side.
	// Empty = unconditional. The accounting register's debit / credit split is the reason it exists.
	ibString m_guard;

	// ⭐⭐ THE SAME CONDITION, IN THE FORM EACH CONSUMER SPEAKS.
	//
	// The trigger needs SQL over {row}; the REGENERATOR builds a query IR and cannot parse text. A
	// guard with only the first form is a rule the rebuild does not know: the trigger would keep
	// inactive movements out while a regeneration quietly let them in, and the two would disagree
	// about the same register with nothing to show for it but different numbers.
	//
	// Both forms are declared together, from one line at the schema, for the same reason the deltas
	// are (see ibSchemaDelta): what cannot be derived from the other must be stated beside it.
	ibQueryPredicatePtr m_guardExpr;

	// SPLIT TOTALS — how many shard rows one logical key is spread across, to relieve write
	// contention on a hot key. 1 = not split (the default today: without the fold running on a
	// schedule the read pays O(N) shards on every row forever, so splitting is for registers PROFILED
	// hot on write. Once ibDerivedState::Collapse runs regularly the tax shrinks to the OPEN period
	// alone — closed ones fold back to one row per key — and a wider default becomes defensible;
	// docs/private/register-totals-strategy.md §6a). The view absorbs the split — it sums the shards — so nothing above L3 can
	// tell a split register from a plain one. Engines without ibMaterializationDialect::
	// m_connectionIdExpr (SQLite) collapse to 1: single-writer engines have no contention to split.
	unsigned int m_shards = 1;

	// The READ views — the public surface, one per virtual table. Each is an ORDINARY relation to
	// everything above L3: it joins, filters, pages and RLS-restricts through the engine's own
	// machinery, indistinguishable from a table. What it hides is the materialisation underneath —
	// the trigger-maintained totals and, when split, the shards. Swapping what sits below changes a
	// view body and nothing else.
	//
	// Declared in L2-2's own vocabulary (a shard fold, a difference, a running sum) because that
	// vocabulary is metadata-free: the METAOBJECT decides that a running sum of the signed turnover
	// is what it calls a balance, and level 2 renders it without ever learning the word. An
	// accounting register composes the same primitives into its own tables with no change below.
	//
	// By convention the names are the owning table's physical name plus a suffix.
	std::vector<ibMaterializeView> m_views;

	// ---- fluent declaration (mirrors ibSchemaTable's own builders) ----
	ibSchemaMaterialize& Key(const std::shared_ptr<const ibBackendQueryColumn>& qc) { m_keys.push_back(qc); return *this; }
	// `source` is the movement's period COLUMN; `sourceExpr` is how the trigger names it over {row}.
	ibSchemaMaterialize& Period(const ibString& column, const std::shared_ptr<const ibBackendQueryColumn>& source,
	                            const ibString& sourceExpr, ibTotalsPeriod unit)
	{
		return Period(column, ibString(), source, sourceExpr, { unit });
	}
	// …kept at SEVERAL units, finest first: `unitColumn` is the key column that says which unit a row is of.
	ibSchemaMaterialize& Period(const ibString& column, const ibString& unitColumn, const std::shared_ptr<const ibBackendQueryColumn>& source,
	                            const ibString& sourceExpr, const std::vector<ibTotalsPeriod>& units)
	{
		m_periodColumn = column; m_periodUnitColumn = unitColumn; m_periodSource = source; m_periodSourceExpr = sourceExpr;
		m_periodUnits = units;
		return *this;
	}
	// Both forms of one contribution — see ibSchemaDelta on why the pair is unavoidable.
	ibSchemaMaterialize& Accumulate(const std::shared_ptr<const ibBackendQueryColumn>& qc, const ibString& valueExpr,
	                                const ibQueryColumnExprPtr& regenExpr = nullptr)
	{
		m_deltas.push_back({ qc, valueExpr, regenExpr }); return *this;
	}
	// Declare a read view; the returned reference takes its columns.
	ibMaterializeView& View(const ibString& name, bool withPeriod, bool dropZeroRows = false)
	{
		ibMaterializeView v;
		v.m_name = name; v.m_withPeriod = withPeriod; v.m_dropZeroRows = dropZeroRows;
		return m_views.emplace_back(std::move(v));
	}
	// ⭐⭐ A SECOND GUARD NARROWS THE FIRST — it does not REPLACE it.
	//
	// This assigned, and a correspondence accounting register declares two: "the movement is in force"
	// (Active) and "this side names an account". The second call overwrote the first, so every totals
	// table of every correspondence register accumulated INACTIVE movements — a figure that is wrong in
	// the direction nobody checks, because the rows all look like rows.
	//
	// Composing is also what the caller means each time: every guard states a reason this movement does
	// not belong in this table, and reasons accumulate. Declared in the .cpp because composing the
	// PREDICATE form needs the complete type, which this header deliberately does not pull in.
	// (Exported: the body is out of line — composing the PREDICATE form needs the complete type this
	//  header does not pull in — and a caller outside backend.dll, i.e. the test that pins the
	//  composition rule, has to reach the same one definition rather than a second inline copy.)
	BACKEND_API ibSchemaMaterialize& Guard(const ibString& expr, const ibQueryPredicatePtr& regenExpr = nullptr);
	ibSchemaMaterialize& Split(unsigned int shards)  { m_shards = shards > 0 ? shards : 1; return *this; }
};

// THE CHECKS A TABLE CARRIES BEFORE IT IS TOUCHED — one per level that has a rule. A level adds its own (+=), the
// differ asks them all (each one runs, each refusal is said): false when any refused.
class ibSchemaEvent {
public:
	typedef std::function<bool(const ibSchemaTable* baseline, ibRestructureInfo*)> ibHandler;

	ibSchemaEvent& operator+=(ibHandler handler) { m_handlers.push_back(std::move(handler)); return *this; }
	bool operator()(const ibSchemaTable* baseline, ibRestructureInfo* report) const {
		bool passed = true;
		for (const ibHandler& handler : m_handlers)
			passed = handler(baseline, report) && passed;
		return passed;
	}

private:
	std::vector<ibHandler> m_handlers;
};

// One table's declared structure. Produced by a metaobject's DescribeTable(); consumed by DiffSnapshots.
struct ibSchemaTable
{
	ibAppMetaId                               m_id;          // the metaobject's application's metaId — the table match key (every package's tables in one snapshot)
	ibString                                  m_name;        // physical table name
	std::shared_ptr<const ibBackendQueryable> m_queryable;   // vends the metadata for the field diff (null for a pure drop)

	// EXTERNAL table — its CREATE / DROP is owned elsewhere (e.g. the shared sys_const, made by
	// CreateConstantSQLTable: DEFAULT / PRIMARY KEY / single-row seed the snapshot can't model). The
	// differ manages only its COLUMNS (add / drop / alter), never the table itself.
	bool                        m_external = false;

	// DERIVED table — its ROWS are a function of another table's rows, maintained by a trigger
	// (m_materialize below carries the declaration). ONE bit routes all three floors correctly:
	//   L3-2 (structure)  — builds it, its trigger and its view, like any other table
	//   L3-3 (data mover) — NEVER dumps or loads it; moving derived rows would move a stale copy
	//                       of something the destination regenerates exactly
	//   L3-4 (regenerate) — rebuilds it from the source when the trigger cannot have kept up
	//                       (restore, bulk load, a regroup that is not derivable in place)
	// "Don't move it, regenerate it, keep it consistent by trigger" — all three read off this bit.
	bool                        m_derived = false;
	ibSchemaMaterialize         m_materialize;   // meaningful only when m_derived

	// A CHECK THIS TABLE CARRIES, evaluated by the differ BEFORE the table is touched. Declaring a
	// structure is not the same as being allowed to reach it: a chart of accounts that lowers its
	// analytics ceiling would strand rows on accounts that already hold more, and a change the data
	// cannot survive must be refused BEFORE any DDL, not discovered halfway through it.
	//
	// The check belongs to the declaration for the same reason the columns do — the object that knows
	// the rule attaches it while contributing, and the differ, which knows nothing about accounts,
	// simply asks. Returning false appends its own error to the ledger (which greys Apply) and leaves
	// the table alone. Empty = nothing to ask. Asked with the table as the applied application
	// declared it (`baseline`; null: a table new to it) — what a check that compares needs.
	//
	// ⭐ SEVERAL, ONE PER LEVEL THAT HAS A RULE: every level adds its own (+=) — a catalog's item its
	// presentation, a chart of accounts its analytics on top — and the differ asks every one. One function
	// that each level had to wrap around the one below was erased by the first level that assigned it.
	ibSchemaEvent m_beforeChange;

	// ⭐ MAY IT BE CHANGED INTO THIS from what the applied application declared (`baseline`; null: a table new to it) — the
	// rule every table keeps, then the levels' own (m_beforeChange). Each objection is in the ledger.
	//
	// The rule: A COLUMN HOLDS NO LESS THAN IT DID (#414) — a string part no shorter, a number part with no fewer integer and
	// no fewer fractional digits. Firebird refuses an in-place change that does not widen, whatever the rows hold ("New scale
	// specified for column ... must be at most 0"), on a statement naming a physical column; asked before the first
	// statement, it is refused naming the table and the field. Never compared with the rows.
	BACKEND_API bool BeforeChange(const ibSchemaTable* baseline, class ibRestructureInfo* report) const;

	// AND ITS PAIR, AFTER. Symmetric by construction and asymmetric in power: BEFORE may refuse, AFTER
	// may not — by then the table has been changed and there is nothing left to decline. It exists to
	// SAY things (what was migrated, what the owner did with the new shape), so it returns nothing.
	std::function<void(class ibRestructureInfo*)> m_afterChange;

	// Scaffold columns (the uuid row-key / a register's rowData) — created WITH the table, never altered.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_scaffold;
	// Logical columns (attributes / dimensions / resources) — diffed by id.
	std::vector<ibSchemaColumn>              m_columns;
	std::vector<ibSchemaIndex>               m_indexes;
	// Declared DATA rows (enum / predefined values) — diffed by uuid, applied/erased through the batch.
	std::vector<ibSchemaSeedRow>            m_seed;
	// …FOUND BY THESE where no unique index holds a row: a tabular section's line is its owner and its position, and a
	// declared line (a predefined item's) is matched and written by their cells — the line the key holds updated, or
	// one inserted where none stands; one no longer declared stays, the data's. Empty: a row is its uuid (SeedKeyColumn).
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_seedKey;

	// ---- fluent builders: a metaobject DECLARES its table by chaining these (structure first, then rows) --
	// (the queryable is bound at construction by ibSchemaSnapshot::CreateSchemaTable; External re-binds it
	//  for the shared sys_const table only.)
	ibSchemaTable& External(const std::shared_ptr<const ibBackendQueryable>& q) { if (m_queryable == nullptr) { m_queryable = q; m_external = true; } return *this; }

	// Bind a queryable for a table no metaobject vends one for — the DERIVED (totals) table. Without it
	// the table exists physically and is unreachable through the door: regeneration and the shard fold
	// both gate on a non-null queryable and quietly do nothing.
	ibSchemaTable& SelfSource(const std::shared_ptr<const ibBackendQueryable>& q)
	{
		m_queryable = q;
		return *this;
	}

	// Add a scaffold raw column (uuid / rowData) — handed back for index use.
	std::shared_ptr<const ibBackendQueryColumn> Scaffold(const std::shared_ptr<const ibBackendQueryColumn>& col) { m_scaffold.push_back(col); return col; }
	// Add a logical column — keyed by the column's own model id (== metaId for an attribute), so the diff
	// matches columns across application instances by identity.
	ibSchemaTable& Add(const std::shared_ptr<const ibBackendQueryColumn>& qc) { m_columns.push_back({ qc->GetColumnId(), qc }); return *this; }
	// …and by the id it is given — a SHARED table's column, which several packages pour into: sys_const's column of a
	// constant goes by the constant's application's metaId, as two packages' constants both number from 1000.
	ibSchemaTable& Add(const ibAppMetaId& id, const std::shared_ptr<const ibBackendQueryColumn>& qc) { m_columns.push_back({ id, qc }); return *this; }
	ibSchemaTable& Index(const ibString& name, std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols, bool unique = false) { m_indexes.push_back({ ibFitPhysicalName(name), std::move(cols), unique }); return *this; }
	// The index a list reads by, BOTH ways: `name` ascending, and `name` + "D" descending for an engine that walks
	// an index forward only (ibDialectDictionary::m_descendingIndexWord; elsewhere the twin is never made).
	ibSchemaTable& ListIndex(const ibString& name, std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols) {
		m_indexes.push_back({ ibFitPhysicalName(name), cols, false });
		m_indexes.push_back({ ibFitPhysicalName(name + ibT("D")), std::move(cols), false, true });
		return *this;
	}

	// Declare this table as DERIVED from `source`, maintained by trigger. Returns the materialize
	// spec for fluent filling: Derived(movQueryable, view).Key(dim).Period(col, expr, unit)
	// .Accumulate(res, expr).Guard(expr).Split(4). Sets m_derived, which is what L3-3 and L3-4 read
	// — declaring materialisation and being derived are the same statement, so they cannot disagree.
	ibSchemaMaterialize& Derived(const std::shared_ptr<const ibBackendQueryable>& source)
	{
		m_derived = true;
		m_materialize.m_source = source;
		return m_materialize;
	}

	// Add a DATA row (enum value / predefined value) — returns it so cells bind fluently: AddRow(uuid,name).Set(qc,val)...
	ibSchemaSeedRow& AddRow(const ibGuid& uuid, const ibString& name = ibEmptyString)
	{
		ibSchemaSeedRow r; r.m_id = uuid; r.m_name = name;
		return m_seed.emplace_back(std::move(r));
	}
};

// ⭐⭐ DECLARE A DERIVED TABLE'S IDENTITY — the ONE place that decides HOW the key is held unique.
//
// The metaobject states WHAT the key is (the columns, in order); this states what the database is
// given to enforce it with, because that answer depends on the engine and not on the register:
//
//   the index holds the key     -> one UNIQUE index over those columns, as it always was
//   the key is too wide         -> a hash column carrying the identity, UNIQUE over that one field,
//                                  plus a plain index over the leading columns that DO fit, which is
//                                  what the delta's match then rides. Without that second index every
//                                  movement would scan the totals table to find its row
//
// Both registers with totals call it, so "how is a totals row identified" is answered once rather than
// once per register — the previous shape was `t.Index(name + "_PK", keyCols, true)` copied in both,
// which is also how one of them could have been fixed and the other left behind.
//
// `hashColumnId` gives the hash column an IDENTITY, so the differ can ADD it to an existing table and
// DROP it again when a key narrows — a scaffold column is created with its table and never migrated,
// which would leave a register that gained an analytic with a table shaped for the old key.
BACKEND_API void ibDeclareDerivedKey(ibSchemaTable& table, const ibString& tableName,
                                     const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& keyCols,
                                     ibQueryId hashColumnId);

// A PLAIN (non-unique) index over the LEADING columns of `cols` that one index holds on this engine — a
// column taken whole or not at all, because half a reference is not a comparison anything can ride. The
// lookup path for reads that name those columns first: the second index of a hashed totals key above,
// and a calculation register's "records of this employee". Both ceilings are the engine's (segments,
// and bytes — a string is declared in characters and indexed in bytes); nothing fits = no index.
//
// ⭐ `closing` IS A COLUMN THE INDEX ENDS WITH WHATEVER IS CUT. "Equalities on these, a RANGE on that" - the
// dimensions of a totals table and its period - is served only while the range column stands right after the
// equalities that were kept. Cut greedily from the end it was the PERIOD that went first, and the index a
// register with many dimensions got could narrow by them and then walk the key's whole history. With a
// closing column the cut takes trailing `cols` instead and the closing one stays last.
BACKEND_API void ibDeclareLookupIndex(ibSchemaTable& table, const ibString& indexName,
                                      const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols,
                                      const std::shared_ptr<const ibBackendQueryColumn>& closing = nullptr);

// Which columns such an index takes - apart from the declaration so that the cut can be asked with a ceiling
// of the caller's own (`fits(fields, bytes)`): a suite has no engine to ask, and with none nothing is ever cut.
BACKEND_API std::vector<std::shared_ptr<const ibBackendQueryColumn>> ibFitLookupColumns(
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& cols, const std::shared_ptr<const ibBackendQueryColumn>& closing,
	const std::function<bool(size_t fields, size_t bytes)>& fits);

class BACKEND_API ibSchemaSnapshot
{
public:
	// Create a NEW table from its queryable (which vends id + name + the handle) and return it for fluent
	// chaining — CreateSchemaTable(GetQueryable()).Add(qc).Add(qc).AddRow(uuid).Set(qc,v). Each call is a
	// DISTINCT table object (enum, register, catalog + each of its tabular sections). The deque backing
	// keeps the returned reference STABLE as more tables are added, so a metaobject can build its main
	// table and its tabular sections in one chain.
	ibSchemaTable& CreateSchemaTable(const std::shared_ptr<const ibBackendQueryable>& queryable);

	// Find-or-create — for a SHARED table several metaobjects extend (sys_const: every constant is one of
	// its columns). Returns the existing table if present, else a fresh one.
	ibSchemaTable& Shared(const ibAppMetaId& id, const ibString& name);

	const std::deque<ibSchemaTable>& Tables() const { return m_tables; }
	const ibSchemaTable*             Find(const ibAppMetaId& id) const;

private:
	std::deque<ibSchemaTable> m_tables;
};

// The agnostic differ: turn (baseline -> target) into DDL on `conn` (null = the local channel, db_query).
// baseline == null => every target table is new (create-all). Per-table batches; the seed (DATA) is NOT
// here — structure only. Returns the first error retCode or 1. (Knows nothing about metadata.)
//
// `report` (optional) receives a human-readable line for each REAL structural change — CREATE / DROP
// table, add / drop column, and a column ALTER ONLY when its slot diff actually emitted DDL (a no-op
// column is silent). This is what the apply-change dialog shows; pass null to diff without reporting.
BACKEND_API int DiffSnapshots(const ibSchemaSnapshot* baseline, const ibSchemaSnapshot& target,
                              ibDatabaseConnectionHolder* holder = nullptr, ibRestructureInfo* report = nullptr);

// The predicate the differ uses for "this index can stay". False when a covered column changed
// type: the model id is the same, the physical fields are not, and the index has to come down
// before that column is altered.
BACKEND_API bool ibSameSchemaIndex(const ibSchemaIndex& a, const ibSchemaIndex& b);

// Do these two snapshots describe the SAME physical structure? Tables by id, their columns by id + type,
// their indexes, and a derived table's materialisation spec. Answers the one question the apply flow asks
// BEFORE it starts: is there anything here that has to be written into the database, or does the change
// live entirely in modules, forms and properties?
//
// It is a comparison of the DECLARED structure, not a rehearsal of the differ — a rehearsal would mean a
// second mode inside the differ, where the same path sometimes executes and sometimes does not, and one
// missed branch there writes to a live database during what the caller believed was a question. The
// comparison cannot do that: it holds no connection and calls nothing.
//
// A wrong "same" is caught downstream — the DDL gate in ibStructureBatch::Flush still demands exclusive
// mode when a step does materialise. So this answers what the DIALOG needs, and the apply keeps its own
// truth.
BACKEND_API bool SameStructure(const ibSchemaSnapshot* baseline, const ibSchemaSnapshot& target);

#endif // !__SCHEMA_SNAPSHOT_H__
