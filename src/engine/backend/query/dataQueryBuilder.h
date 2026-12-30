#ifndef __DATA_QUERY_BUILDER_H__
#define __DATA_QUERY_BUILDER_H__

// ibDataQueryBuilder — the universal (half-)L3 read entry. ONE door for every
// metadata read (catalog/document lists, hierarchical trees, enums today;
// registers / reports later) — NOT list-specific. Parallel to L2's
// ibDatabaseQueryBuilder: L2 is physical, L3 (this) is metadata.
//
// L3 in one line: built from a HOLDER (to execute) + METADATA (to resolve), it
// generates L2 BY SUBSTITUTING NAMES — metadata names become physical names:
//     metaobject         -> physical table          (GetPhysicalTableName)
//     attribute (metaId)  -> physical SQL field(s)    (_N / _S / _R)
//     reference / parent  -> guidName / _RRRef blob
// A metadata predicate "attribute X = value" becomes the L2 IR
// "physical_field_X = Const". That name substitution IS L3's job; the resulting
// ibQueryIR is metadata-free, so L2 stays metadata-blind. The substitution
// primitives live in ibMetaIRBuilder.
//
// Lives in backend/query/ — the dedicated L3 home (the L4 text parser + the L4-2
// LINQ fold both lower into this entry; the runtime invokes it).
//
// PERFORMANCE (docs/private/query-language-arc.md §19) — under every scroll tick:
//   * cacheable, no connection: the metadata resolution (the model/buffer holds
//     an ibDataQueryBuilder across ticks; rebuilds only on filter/sort change);
//   * per-fetch, borrow→run→release: FetchPage builds the page IR (cheap), runs
//     via L2, returns the RAII cursor whose dtor releases the holder reservation
//     (§12 leak protection). No connection pinned across ticks (keyset paging);
//   * the cursor anchor rides as a bound PARAM, so the SQL text is byte-identical
//     across ticks in one direction (driver prepared-statement cache hits).
//
// Row materialisation is fully L3: every consumer (list / tree / enum / register)
// reads through the selection's GetValue() (the row guid via the uuid identity column);
// no caller touches the L2 result set. HEADER PURITY: this header names NO L2 type. The L2 cursor
// is pimpl'd inside ibDataQueryResult, the rendered-page cache is opaque (built
// through a factory), the IR-building primitives (the former ibMetaIRBuilder)
// live entirely in the .cpp, and the two private members that traffic in L2 IR
// only forward-declare it. So L3 callers include this without dragging in L2.

#include "queryable.h"                                     // ibBackendQueryable, ibQueryCondition, ibQuerySortItem (L2-free)

// WHICH of the two access questions is being asked — see ibAccessPolicy. Table is the right to
// touch the source at all (before the statement); Value judges what the statement did.
enum class ibAccessStage { Table, Value };


#include "queryRamTable.h"                                  // ibQueryRamTable — the raw flat snapshot Execute() returns (L2-free)
#include "querySelectorTree.h"                              // ibSelectorTree — the folded node tree SelectTotals returns (L2-free)

#include "backend/lock/lockTypes.h"                         // ibLockMode — how a read or a write holds what it touches (WithLock)

#include <algorithm>   // std::any_of — HasDotWalk
#include <vector>
#include <utility>
#include <memory>
#include <optional>
#include <functional>   // the detach callback — see ibDataQueryResult::DetachColumns

class ibDatabaseConnectionHolder;
class ibQueryResult;        // L2 cursor — consumed by the DB result source
class ibDataResultSource;   // the selection's backing (DB scan OR RAM table) — pimpl, defined in the .cpp
class ibSelector;           // the traversal a result hands out: result.Select(mode) — defined in querySelector.h

struct ibRenderedPageCache; // build-once page cache — opaque; defined in the .cpp, created via NewPageCache()

// === selection KINDS (two axes) + aggregate / totals PODs ====================================
// At NAMESPACE scope (before ibDataQueryResult, which names them). ibDataQueryBuilder re-exposes the
// aggregate PODs as nested aliases for back-compat (ibDataQueryBuilder::AggregateItem / AggregateFn).
//
// AXIS 1 — TRAVERSAL kind (Select(kind)): Direct (rows as-is) / ByGroups (by levels) /
//   ByGroupsHierarchy (by levels + dimension hierarchy).
// Plain enum (implicitly numeric) with prefixed enumerators — the system-enum convention, so it can be
// reflected to the runtime like the other 30+ enums (ibValueEnumeration needs the enum→number conversion).
enum ibSelectKind { ibSelectKind_Direct, ibSelectKind_ByGroups, ibSelectKind_ByGroupsHierarchy };
// AXIS 2 — DIMENSION kind (TotalBy field): Elements / Hierarchy / HierarchyOnly — how a reference
//   field unfolds (folders).
enum class ibDimensionKind { Elements, Hierarchy, HierarchyOnly };

enum class ibAggregateFn { Sum, Count, Min, Max, Avg };

// One row's worth of write assignments — the column and the value to put in it. A write is a
// VECTOR of these; a single-row write is a vector of one, which is why nothing had to learn a
// second shape when batching landed.
using ibWriteRow = std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibValue>>;
// One output aggregate (.Sum/.Count…): rolls IN-PLACE into m_col (alias vestigial, used only by the
// flat SelectAggregate path). m_col null = COUNT(*).
// m_path (non-empty) = the aggregate input is a reference DOT-WALK leaf (SUM(Producer.Weight)) — the
// provider joins the path and qualifies m_col (== m_path.back()) by the join alias. Empty = plain column.
// m_expr (set) = the aggregate input is a COMPUTED expression (SUM(Qty * Price)) — the provider lowers
// it via BuildColumnExpr; m_col stays null, m_path empty. Single-source DB aggregates only (gated).
// m_distinct = fold over DISTINCT values of the input — `COUNT(DISTINCT Board)`: how many different
// boards, not how many rows have one. A property of THIS aggregate, not of the SELECT (the
// statement's own DISTINCT is a different question about the whole row).
struct ibAggregateItem { ibAggregateFn m_fn; std::shared_ptr<const ibBackendQueryColumn> m_col; ibString m_alias;
                         std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;
                         // ⭐ THE LEAST OR THE GREATEST OF A REFERENCE IS THE ONE ITS ORDER PUTS FIRST OR LAST — the
                         // walk to what its kind is ordered by, the one a sort by it walks (OrderBy): `{order}` lying
                         // in the source's own row (its own reference — a document by its moment), the input's walk
                         // and `order` through the reference (a catalog by its description, then its guid). Empty —
                         // its kind has no order of its own, and the reference is folded by its identity.
                         std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_orderPath;
                         ibQueryColumnExprPtr m_expr;
                         bool m_distinct = false;
                         // ⭐⭐ THE AREA THIS FIGURE IS COMPUTED OVER — `TOTALS SUM(x) OVER Item`.
                         //
                         // Zero = the ordinary aggregate, whose area is the LADDER: it means one
                         // thing on each heading and follows the reader's grouping. Set = the figure
                         // belongs to ONE level and is constant inside it, which is what a share's
                         // denominator is, and what other systems reach through an expression
                         // evaluated "in the context of a grouping".
                         //
                         // ⚠ NOT a window over rows. TOTALS folds NODES (it runs after the ladder),
                         // so `COUNT(x) OVER Item` counts an item's WAREHOUSES. A window over rows
                         // lives in the SELECT and is a different field entirely (ibQueryExpr::m_over).
                         //
                         // The branch is part of the address: the same depth in two branches is two
                         // different places. Null branch = the common ladder.
                         std::shared_ptr<struct ibTotalBranch> m_scopeBranch;
                         int m_scopeDepth = 0;
                         // …and the column the figure is read back through when the SERVER computed
                         // it (a window projected under an alias of its own) — m_col is then this one.
                         // Set, the figure needs no slot of its own (AggNeedsOwnSlot).
                         std::shared_ptr<const ibBackendQueryColumn> m_receiver;
                         // ⭐⭐ A BALANCE — `TOTALS SUM(x)` over a field that is `ROLE OPENING` / `ROLE CLOSING`.
                         //
                         // None = the ordinary figure. Set, a group does not add the rows up: for each
                         // KEY it takes the rows at the key's first (Opening) or last (Closing) MOMENT,
                         // and adds up those. The key is what tells one balance from another — the
                         // read's dimensions. The moment is the PERIOD fields in the order they are
                         // read, the senior first (a period, then a recorder, then a line number):
                         // compared one after another, as a point in time is.
                         ibBalanceRole m_balance = ibBalanceRole::None;
                         std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_balanceMoments;
                         std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_balanceKeys; };
// ⭐⭐ A FIGURE MADE OF FIGURES — `TOTALS SUM(Accrued) - SUM(Deducted) AS ToPay`. It folds nothing itself: each
// call inside it is an ordinary aggregate of the same set, declared under a name of its own, and m_expr reads
// them by those names (OutputRef). Worked out at every node once the tree is folded, on whichever road folded
// it (ApplyDerivedAggregates) — so no road's SQL learns of it, and none can disagree.
// m_col = the SELECTED field it answers to, the column it is written into on every heading, while a detail row
// keeps the field's own value — one column, as `SUM(Number)` and `Number` are one. Null = a slot of its own,
// read by alias (a figure named after nothing the selection carries), as COUNT(*) is — and empty on a detail row.
// (The synthetic columns its calls fold through are held by those calls' aggregates, as every aggregate holds its
// column.)
struct ibDerivedAggregate { std::shared_ptr<const ibBackendQueryColumn> m_col; ibString m_alias; ibQueryColumnExprPtr m_expr; };
// ONE FIELD of a TotalBy level — the column to roll up by + how it unfolds.
// ⭐ A LEVEL'S FIELD CARRIES ITS OWN PATH. A dot-walked dimension (`Producer.Region`) groups by a
// SYNTHETIC column — one this door made up so the fold has a stable id to key the tree on — while
// the SQL has to name the JOINED LEAF, which is the last segment of the path. Both are needed and
// they are different things, so the field holds both rather than sending a reader to look the path
// up by name in `m_dimWalks` (that list is keyed by the projection alias, which is a presentation).
//
// Empty path = a plain column: `m_col` is the field, and it is its own leaf.
// ⭐⭐ BY PERIODS — the field is read as a CALENDAR PERIOD, and the level is PADDED.
//
// Two statements, one word: the key is the field TRUNCATED to the unit (`PeriodTrunc`, the same
// expression a register's periodised turnovers group by — one truncation in the house, agreeing
// between SQL and RAM to the day), and every period BETWEEN THE BOUNDS gets a node whether or not
// the data has one. The padding is the point: a month with no movements is the very row a reader is
// looking at when they ask why nothing was sold.
//
// The bounds are OPTIONAL and empty means "from the data" — the first and last period actually read.
// Which is the only honest default: with no bounds and no rows there is no series to pad.
struct ibTotalPeriods {
	ibTotalsPeriod m_unit = ibTotalsPeriod::Month;
	ibValue        m_from;   // empty = the earliest period the data holds
	ibValue        m_to;     // empty = the latest
};

struct ibTotalField {
	std::shared_ptr<const ibBackendQueryColumn>              m_col;
	ibDimensionKind                                          m_dim;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;   // ref segments + leaf; empty = plain
	// Set = this field groups BY PERIODS. Held as a share rather than a flag beside a unit: the unit
	// and the bounds are ONE answer, and a field either has it or has nothing to say about periods.
	std::shared_ptr<ibTotalPeriods>                          m_periods;

	// WHAT THE SQL NAMES. The leaf for a dot-walk, the column itself otherwise.
	const std::shared_ptr<const ibBackendQueryColumn>& SqlCol() const { return m_path.empty() ? m_col : m_path.back(); }
	// …AND HOW IT IS READ. Asked, not inferred from a null test at each of the four places that care.
	bool ByPeriods() const { return m_periods != nullptr; }
};

// ⭐⭐ WHICH WAY A LEVEL READS — down the page or across it. A cross-table is ONE fold whose keys
// were written rows-first (see the composer's AppendSettingsClauses), and until now the shape was
// carried OUTSIDE the config, as a count the printer kept: "the first N levels are the rows". A
// count beside a list is a second statement about it, and the fold — which is where the shape
// actually has to be built — had no way to ask.
//
// So the LEVEL says it. Absence reads as Rows, which is what every level of every ordinary report
// is, so nothing written before this means anything different.
enum class ibTotalsAxis {
	Rows,       // a heading down the page
	Columns,    // a heading across it — a cross-table's column key
};

// ⭐⭐ HOW A CALLER IS LAYING THE LEVELS OUT — said as a WHOLE, because its parts are not independent
// and a number alone cannot say it.
//
// 🛑 IT WAS ONE `size_t rowLevels`, and zero meant two opposite things: "no column axis at all" (an
// ordinary report) and "everything reads across" (a table whose rows axis is empty — perfectly
// legitimate: the columns group and the rows are just the records). Under that reading the second
// case was folded as an ordinary report, so a table whose columns were its groupings produced no
// column keys and no records at all (Max, 2026-08-26 — his structure was Columns: Attribute2 →
// Attribute21 → Detail records, with Rows empty).
struct ibTotalsLayout {
	size_t       m_rowLevels   = 0;      // how many of the levels read DOWN the page
	bool         m_hasColumns  = false;  // …and whether anything reads ACROSS it at all
	// WHICH WAY THE DETAIL RECORDS READ. A record is a line of the table down the page, and a column
	// of its own across it (Max: "exactly as in the rows, so in the columns").
	ibTotalsAxis m_detailsAxis = ibTotalsAxis::Rows;
};

// ⭐⭐ WHERE A LADDER STOPS BEING ONE — `TOTALS … BY Item SPLIT Characteristic SPLIT Series`.
//
// Under a shared head the levels may go SEVERAL ways at once: the same rows, folded by characteristic
// on one side and by series on the other, each with its own order of groupings and its own selection
// (Max, 2026-08-27). A branch is not another query — the rows are read once and every branch is fed
// from that one walk, which is what makes this a fold and not a second read.
//
// ⚠ A BRANCH IS NOT AN AXIS. Which way a level reads (down the page or across it) is `m_axis` and
// stays the level's own business, so a branch may itself be a cross-table — the two questions are
// orthogonal and neither replaces the other.
//
// IT HAS AN IDENTITY, and the name is written ON it: branches are told apart by BEING the same
// branch (the levels of one share this object), never by comparing what they are called. A branch
// with no name is read by position, which is all an unnamed one is ever asked for.
struct ibTotalBranch
{
	ibString m_name;   // `SPLIT … ONTO ByCharacteristic` — empty = read by position
};

// One TotalBy dimension level. Levels apply IN ORDER; a level holds ONE OR MORE fields and its
// group key is the TUPLE of their values — "by partner AND contract" is one level, not two nested
// ones, and a field that repeats what the key already says simply adds no rows.
struct ibTotalLevel
{
	std::vector<ibTotalField> m_fields;
	// ⭐ …AND WHAT ITS KEY FIXES BESIDE IT — the outputs a walk from the key reaches, `Recorder.Date` beside `Recorder`,
	// the same in every record of the group. A heading holds them as it holds its key, read off the row that opens it: it
	// held NULL there, and a report that recalculates a document's amounts on the document's heading, from its date and
	// its currency, skipped every document (#903). NOT FIELDS — the level is not grouped, named or unfolded by them, and
	// HeadCol / IsSingleField do not see them; a server's fold groups by them beside the key, which fixes the same groups.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_carried;
	ibTotalsAxis              m_axis = ibTotalsAxis::Rows;
	// WHICH BRANCH THIS LEVEL BELONGS TO — null = the common ladder, which is every level of every
	// report written before there were branches.
	//
	// Held as a SHARE rather than an index beside the list, for the same reason `m_periods` is one:
	// an index is a second statement about the list and goes stale the moment a level moves, while a
	// share IS the belonging. The levels of one branch hold one object, so "same branch" is identity.
	std::shared_ptr<ibTotalBranch> m_branch;

	// THE HEAD — the first field. The gates that only make sense over ONE field (the hierarchy
	// unfold, the server-side group-level page) ask through here and check IsSingleField first.
	std::shared_ptr<const ibBackendQueryColumn> HeadCol() const { return m_fields.empty() ? nullptr : m_fields.front().m_col; }
	ibDimensionKind             HeadDim() const { return m_fields.empty() ? ibDimensionKind::Elements : m_fields.front().m_dim; }
	bool IsSingleField() const { return m_fields.size() == 1; }

	// One field, spelled the way every existing caller states a level.
	static ibTotalLevel One(const std::shared_ptr<const ibBackendQueryColumn>& col, ibDimensionKind dim) {
		ibTotalLevel level; level.m_fields.push_back(ibTotalField{ col, dim }); return level;
	}
};

// A dot-walk select column — a reference-navigation PATH of query columns + the
// output alias the leaf is projected under. The path's non-leaf segments are single-
// target reference columns (each resolved to its target queryable and joined on the
// self-reference key); the leaf is read on the final target. Trafficking in the L3
// column abstraction (ibBackendQueryColumn), not the concrete metaclass. (docs §22)
struct ibDotWalkColumn
{
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_path;    // ref segments + leaf column
	ibString                                 m_alias;   // output name (read via GetColumn)
};

// ⭐ A WALK MAY BE SHOWN WHILE EVERY HOP OF IT MAY BE (feature options, IsAvailable) — a hop the options
// take away takes what stands behind it too. Asked of a dot-walk's path and of a resolved column path alike.
inline bool ibIsWalkAvailable(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path)
{
	for (const std::shared_ptr<const ibBackendQueryColumn>& hop : path)
		if (hop != nullptr && !hop->IsAvailable())
			return false;
	return true;
}

// One page request — universal across read modes. The caller fills the fields
// its mode needs; the rest stay defaulted.
struct ibReadPageRequest
{
	ibFetchDirection     m_direction = ibFetchDirection::Forward;
	bool                 m_hasAnchor = false;       // cursor present? (first page = false)
	std::vector<ibValue> m_anchorSortValues;        // anchor value per sort column, in order (the keyset cursor —
	                                                // the row PK rides here as a reference value, its own tail)
	int                  m_count = 0;               // batch size (caller adds its own +1 probe)
	bool                 m_reverseSort = false;     // backward-walk flips ASC/DESC
	bool                 m_lockForUpdate = false;   // pessimistic read-for-update (register set lock) — adds the dialect's row-lock clause

	// --- hierarchy (tree) — optional -------------------------------------
	// Set ONLY on a hierarchy (tree) drill — a scope filter that fetches the children of
	// the browsed parent node. No non-hierarchy read touches these.
	bool      m_hierarchyFilter = false;   // filter by the parent reference (tree mode)
	std::shared_ptr<const ibBackendQueryColumn> m_hierarchyCol;   // the parent-ref attribute AS a column (provider derives the physical field)
	ibValue   m_hierarchyKey;              // browsed parent node KEY — the parent reference VALUE (empty = top level).
	                                       // A value, NOT a bare guid: the provider encodes it like any keyset key
	                                       // (a reference self-describes its metaId; a non-reference hierarchy rides inline)
	bool      m_isTopLevel  = false;       // top-level rows (empty parent)
	bool      m_flatScan    = false;       // flat-list view of a tree: skip the hierarchy filter
};

// ibDataQueryResult — the L3 selection. Wraps the L2 cursor and yields READY
// ibValue rows (reference reconstruction, composite assembly) — consumers never
// touch the raw driver result set. The L2 ibQueryResult is held through a
// unique_ptr (pimpl) so this header forward-declares it rather than including
// L2; the cursor's dtor (run when this selection dies) releases the holder
// reservation. Move-only — the special members are out-of-line (defined where
// ibQueryResult is complete).
class BACKEND_API ibDataQueryResult
{
public:
	// DB backing — wraps the L2 cursor (physical scan).
	ibDataQueryResult(ibQueryResult&& cursor, const std::shared_ptr<const ibBackendQueryable>& queryable);
	// RAM backing — every RAM source rides on ONE table type, ibQueryRamTable (L3's own;
	// names no runtime type): the multi-source JOIN / UNION / aggregate result AND a
	// computed virtual table (slice / balance / turnover / temp, via ComputeRows). The
	// selection walks it with the same Next() / GetValue() surface, so consumers never
	// learn which backing they have. (docs §22.1a, §22.4d, §22.6)
	ibDataQueryResult(ibQueryRamTable&& ramTable, const std::shared_ptr<const ibBackendQueryable>& queryable);
	~ibDataQueryResult();
	ibDataQueryResult(ibDataQueryResult&&) noexcept;             // moves the unique_ptr backing — noexcept
	ibDataQueryResult& operator=(ibDataQueryResult&&) noexcept;
	ibDataQueryResult(const ibDataQueryResult&)            = delete;
	ibDataQueryResult& operator=(const ibDataQueryResult&) = delete;

	bool Next();                                   // advance the selection
	// Whether there is no row at all — asked before the walk: the first row is read, and the walk begins on it.
	bool IsEmpty();

	// Typed value of a COLUMN in the current row, as a ready ibValue. The backing
	// (DB cursor / computed RAM table) recovers the attribute behind the column on its
	// own (no downcast) and materialises — so the reference column yields the row's
	// reference object too, and callers loop ALL columns uniformly. A RAW column (the
	// uuid; a computed balance field) is read straight off the backing by its RawType.
	// The row guid is NO special case: read the uuid identity column —
	//   GetValue(queryable->GetPrimaryKeyColumns().front())
	// (a raw column made on the spot is held like any other). No GetGuidString.
	ibValue GetValue(const std::shared_ptr<const ibBackendQueryColumn>& col) const;

	// A result column by its OUTPUT NAME — for aggregate columns (SUM/COUNT/… AS
	// alias) that have no source column. Group columns still read via GetValue(col).
	ibValue GetColumn(const ibString& alias) const;

	// …or a dot-walk leaf that is a reference / enum / composite — reassembled from its field spread projected
	// under `prefix` (vs the one above, which reads one scalar field). An empty / broken ref reads as the empty value.
	ibValue GetColumn(const ibString& prefix, const std::shared_ptr<const ibBackendQueryColumn>& col) const;

	// ⭐ THE ROWS AS THE TABLE THEY ALREADY ARE — for a caller about to copy every row cell by cell into a
	// table of its own (a leaf materialised for a stitch). ONE VERB, TWO FACES, because a caller may decide only
	// after reading the table's columns: on the result as it stands it LOOKS — null where the rows are read one
	// by one (a cursor, a walk already begun, or columns this result answers for itself); on a result let go of
	// (`std::move(result).GetTable()`) it TAKES — the rows move out and are gone from here, and the call says so.
	// (ibDataResultSource::Table)
	const ibQueryRamTable* GetTable() const &;
	ibQueryRamTable        GetTable() &&;

	// TRAVERSAL — selection = result.Select(mode). Drains the cursor ONCE into a flat snapshot
	// (the materialise-columns the door stamped) and hands it to an ibSelector, which decides HOW to
	// walk it per the mode — flat / hierarchy / hierarchy-only — polymorphically; the caller sees one
	// interface, never which. Configure the fold on the returned Selector (ByParentRef / ByGroups /
	// Aggregating). Consumes the result (the cursor is drained). Defined where ibSelector is complete.
	// (docs/private/query-language-arc.md §22.1b)
	ibSelector Select(ibSelectKind kind = ibSelectKind::ibSelectKind_Direct);
	// ⭐ …AND ONE BRANCH OF THE FOLD — where the totals forked (`SPLIT … ONTO <name>`), the walk that
	// hands out only that branch. One READ, several branches: this is how a composition gives each
	// of its outputs its own fold without reading the source again for any of them.
	ibSelector Select(ibSelectKind kind, const ibString& branch);

	// ⭐ THIS RESULT MAY BE READ AGAIN: its first Select keeps the rows, and every Select after it walks them. A cursor
	// gives its rows once, so whoever hands a result out to be read as often as it is asked (a script's) says so here;
	// a caller that reads once does not, and its rows are folded as they come. Rows the DBMS folded need no keeping.
	void KeepRows()                                            { m_keepRows = true; }

	// The door stamps the columns a later Select(mode) must materialise (its Select() output list +
	// aggregate inputs) — so the snapshot carries exactly what the fold reads. No-op for the working
	// fetch path (it consumes Next()/GetValue() directly and never calls Select(mode)).
	void SetMaterialiseColumns(std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols);

	// ⭐⭐ THE COLUMNS THIS RESULT ANSWERS FOR ITSELF — evaluated over the row that came back.
	//
	// Two questions no engine can be asked, and they turn out to be one arrangement:
	//
	//   * WHAT A VALUE SHOWS — `PRESENTATION(x)` is answered by the METATYPE off the loaded object, so
	//     it exists nowhere in SQL; the input column is projected and the question is put to the value
	//     that came back;
	//   * WHAT STANDS OVER A FOLD — `ISNULL(MIN(Period), &Till)`. The aggregate is registered exactly
	//     as it would be alone and lands under its alias; the expression around it is evaluated here,
	//     over the group row, reading that alias (ibQueryColumnExprKind::OutputRef).
	//
	// Held on the RESULT rather than on a road, because every road ends in one: a lazy DB cursor, a
	// composed RAM table, a fold — all of them answer `GetColumn(alias)`, and that is the whole of
	// what this needs. So there is one implementation instead of one per provider, and a road added
	// tomorrow gets it without knowing.
	void SetComputedOverRow(std::vector<ibQueryColumnSelect> columns);

	// ⭐⭐ …AND WHICH COMPUTED OUTPUTS CAME BACK AS A SPREAD RATHER THAN AS ONE FIELD. An expression that
	// answers with a COMPOSITE value — `CASE WHEN … THEN Account ELSE … END` — cannot ride one column:
	// a reference is a tag, a target type and a key, and reduced to its first value field it is the bytes
	// of a guid with nothing to rebuild it from. So the projection writes it once per physical field under
	// the alias as a PREFIX, exactly as every object output travels, and this says so.
	//
	// Held HERE for the same reason the computed-over-row columns are: every road ends in a result, and
	// `GetColumn(alias)` is the one door a caller knocks on. Told this, that door reassembles the value
	// through `GetColumn(prefix, col)` — the reader that already exists — so nothing above learns that an
	// output was ever spread (2026-09-24).
	struct ibComputedSpread {
		ibString                    m_alias;    // the name a caller asks for
		ibString                    m_prefix;   // …and where its fields were put
		std::shared_ptr<const ibBackendQueryColumn> m_col;   // the column whose spread they are
	};
	void SetComputedSpreads(std::vector<ibComputedSpread> spreads);

	// The door also stamps the totals config — the TotalBy dimension levels (in order) + the common
	// totals aggregate set — so result.Select(kind) folds by them automatically (no manual fold on
	// the Selector). (docs/private/query-language-arc.md §22.1b)
	void SetTotals(std::vector<ibTotalLevel> levels, std::vector<ibAggregateItem> aggregates,
		bool overall = false, std::vector<ibDerivedAggregate> derived = {});

	// ⭐ THE TOTALS TREE, ALREADY FOLDED BY THE DBMS. Stamped when the read was pushed down as
	// `GROUP BY ROLLUP`: the result then has no detail cursor to walk, and Select(kind) hands this
	// tree over instead of building one. Same levels, same aggregates, same shape — the push-down is
	// not taken where they would differ.
	void SetReadyTree(class ibSelectorTree tree);

	// A dot-walked dimension whose leaf is NOT one field: say under which alias PREFIX its spread was
	// projected and which column reassembles from it. See m_objectReads.
	void SetObjectRead(ibQueryId dimColumnId, const ibString& prefix, const std::shared_ptr<const ibBackendQueryColumn>& leaf);

	// The stamped totals config — read by result.Select(kind) to configure the Selector's fold.
	const std::vector<ibTotalLevel>&    TotalLevels()     const { return m_totalLevels; }
	const std::vector<ibAggregateItem>& TotalAggregates() const { return m_totalAggregates; }
	const std::vector<ibDerivedAggregate>& TotalDerived() const { return m_totalDerived; }
	bool                                TotalsOverall()   const { return m_totalsOverall; }

	// The door also stamps the SOURCE (holder + queryable + select list + filter) so the Selector can
	// run LAZY sub-selections (selection.Select() re-Executes a node's children) and resolve a
	// reference-dimension's catalog hierarchy. (docs/private/query-language-arc.md §22.1b)
	// ⭐⭐ THE SOURCE COMES HELD. A subquery / UNION branch is wrapped in an ibSubqueryQueryable, and the
	// recipe's lazy sub-selections run against it long after the lowering returned — so the result holds
	// the source as the builder did, and every column and condition of the recipe holds what it names
	// (2026-08-19 they were bare pointers, and Select() read GetTypeDesc() through freed memory while a
	// report was being composed). Max: "the two of them own it — the query dies, the result still holds
	// the skeleton… however many selects there are, they all own it, and it goes when the last of them goes".
	void SetSource(ibDatabaseConnectionHolder* holder, const std::shared_ptr<const ibBackendQueryable>& queryable,
		std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>> selectCols,
		std::vector<ibQueryCondition> conditions);

private:
	// The backing — a physical DB scan OR a computed RAM table, behind one
	// interface. The selection NEVER branches on which: it forwards to the source.
	// DB and RAM stay fully separate (two source classes in the .cpp), and no
	// consumer — not even this class — learns the backing. (docs §22.4d)
	//
	// ⭐ SHARED, because Select() hands the ROWS to the selection rather than a copy of them. A fold
	// that streams reads this very cursor — one physical scan, read once, by whoever asks first — and
	// the result stays usable (and safe) after handing it over instead of being left with a dangling
	// half of itself. There is still only ONE position: the rows are read once, which is what
	// "the selection consumes the result" always meant.
	std::shared_ptr<ibDataResultSource> m_source;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_matColumns;   // columns a Select(mode) drains into the snapshot
	std::vector<ibQueryColumnSelect> m_computedOverRow;      // …and the ones this result answers itself — see the setter
	std::vector<ibComputedSpread>    m_computedSpreads;      // …and the ones that came back as a field spread

	// ⭐ HOW A DOT-WALKED DIMENSION IS READ. Its value is not one projected field: a reference /
	// enum / composite leaf is projected as its whole physical SPREAD under an alias PREFIX, and it
	// reassembles from those fields (Column(prefix, col)). The pair is stamped by the builder — the door
	// knows it, the snapshot does not — keyed by the dimension column's own id.
	struct ibObjectRead { ibString m_prefix; std::shared_ptr<const ibBackendQueryColumn> m_leaf; };
	std::map<ibQueryId, ibObjectRead> m_objectReads;
	std::vector<ibTotalLevel>    m_totalLevels;              // totals dimensions (stamped by the door)
	std::vector<ibAggregateItem> m_totalAggregates;          // common totals aggregate set
	std::vector<ibDerivedAggregate> m_totalDerived;          // …and the figures made of them (ibDerivedAggregate)
	bool                         m_totalsOverall = false;    // walk the tree's ROOT as a row (BY OVERALL)
	// Set when the DBMS folded the levels itself — see SetReadyTree.
	std::shared_ptr<class ibSelectorTree> m_readyTree;
	// ⭐ …AND SET WHEN *WE* FOLDED THEM, on the first branch of a shared read. The rows arrive as a
	// CURSOR, and a cursor is spent by the first scan — so the second output of a composition asked
	// a drained read for more rows and got the driver's "Error retrieving Next record" (2026-08-27,
	// live). One read means one FOLD as well: the first branch builds the tree, every later branch
	// walks the same one. Distinct from m_readyTree, which says the DBMS folded it and no cursor
	// ever existed.
	std::shared_ptr<class ibSelectorTree> m_branchTree;
	bool                                   m_keepRows = false;   // KeepRows
	std::shared_ptr<const ibQueryRamTable> m_keptRows;           // …the rows, once the first Select has read them
	// source recipe (for lazy sub-selections + reference-dimension resolution)
	ibDatabaseConnectionHolder*                 m_srcHolder = nullptr;
	std::shared_ptr<const ibBackendQueryable>   m_srcQueryable;
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>> m_srcSelectCols;
	std::vector<ibQueryCondition> m_srcConditions;
};

// ibRenderedPageCache — build-once cache for a repeated page query (one scroll
// shape across ticks). Held by the persistent list model (via shared_ptr);
// Select() reuses the resolved identity sort + the rendered SQL / bind plan while
// only the external anchor Param vector changes per tick. Self-invalidating on a
// signature mismatch. It stores an L2 ibRenderedQuery, so its DEFINITION lives in
// the .cpp and it is OPAQUE here — the list model holds it through a shared_ptr
// and creates it via ibDataQueryBuilder::NewPageCache(), never naming its layout.

// ⭐ WHAT DECIDES A CACHED PAGE'S SQL, compared as what it is: the rendered text, the page's shape, and the
// query's parameters by name and VALUE. A value is compared as a value (ibValueSeqEqual, the relation a
// grouping key uses), never as its printed text: the key used to be one wxString the values were rendered
// into, which made a date its raw count and let a string that spelled `;name=` stand for another parameter.
struct ibPageSignature
{
	ibString              m_text;          // the rendered query text
	long                  m_count = 0;
	int                   m_direction = 0;
	bool                  m_reverseSort = false;
	std::vector<ibString> m_names;         // the parameters, in their names' order…
	std::vector<ibValue>  m_values;        // …and their values

	bool operator==(const ibPageSignature& other) const {
		return m_count == other.m_count && m_direction == other.m_direction && m_reverseSort == other.m_reverseSort
			&& m_text == other.m_text && m_names == other.m_names && ibValueSeqEqual()(m_values, other.m_values);
	}
};

// L3 join kind — the door's own (NOT L2's ibQueryJoinType; the door is L2-blind).
enum class ibQueryJoinKind { Inner, Left, Right, Full };   // each one the statement's (L2-1 ibQueryJoinType)

// Join ON comparison operator. Independent of the L4 AST's ibQueryCompareOp (L3 must not depend on the L4
// parser). Eq is an equi-join; a non-equi op is a theta join. The statement writes the node's real operator,
// over columns or computed sides alike (BuildColocatedFrom -> JoinOpToBinOp, dbTableProvider.cpp).
enum class ibJoinCompareOp { Eq, Ne, Lt, Le, Gt, Ge };

// ⭐⭐ THE SAME COMPARISON, READ FROM THE OTHER SIDE — `a > b` seen as `b < a`.
//
// A join's ON is written in the author's order and STORED in the node's order (left subtree first),
// so the pair is sometimes swapped on the way in (ibDataQueryBuilder::JoinNode, putSidesRight).
// Swapping the operands of `=` changes nothing, which is why this was not needed while every ON was
// an equality; swapping them under `>` inverts the sentence.
//
// 🛑 And it inverts it SILENTLY, with the right row count: `>` and `<` select different pairs but
// the same NUMBER of them, so "the next rate of this currency" came back as the PREVIOUS one and
// the seven rows looked exactly right (measured 2026-09-05, the hour the self-join started telling
// its two sides apart — before that both sides owned the same column, no swap was ever made, and
// this stood unexercised).
//
// It lives beside the enum because it is a fact ABOUT the enum, not about joins: whoever swaps a
// pair mirrors its operator, and there is one answer to what that mirror is.
inline ibJoinCompareOp ibMirrorJoinOp(ibJoinCompareOp op)
{
	switch (op) {
	case ibJoinCompareOp::Lt: return ibJoinCompareOp::Gt;
	case ibJoinCompareOp::Le: return ibJoinCompareOp::Ge;
	case ibJoinCompareOp::Gt: return ibJoinCompareOp::Lt;
	case ibJoinCompareOp::Ge: return ibJoinCompareOp::Le;
	case ibJoinCompareOp::Eq:
	case ibJoinCompareOp::Ne: break;   // symmetric — the mirror is the operator itself
	}
	return op;
}

// A JOIN's ON condition — grouped (was six scattered fields on ibQueryNode) so the mutually-exclusive ways to
// express it live in one cohesive place. By convention: m_cross = cartesian (ON TRUE); else m_exprL/m_exprR
// set = a COMPUTED join (a.x+1 <op> b.y), each side its expression; else m_colL/m_colR = explicit key columns.
// Either is the statement's ON, `m_op` its operator (Eq -> an equi-join, other m_op -> theta).
//
// ⚠ THERE IS NO FOURTH CASE ANY MORE. "All null and not cross" used to mean an auto-join by
// reference, worked out from the metadata — which made one query text mean different things as the
// metadata changed. Nothing produces that shape now; an ON is written or the join is a product.
struct ibJoinOn {
	std::shared_ptr<const ibBackendQueryColumn> m_colL;   // explicit key columns
	std::shared_ptr<const ibBackendQueryColumn> m_colR;
	// ⭐⭐ …AND THE REST OF A COMPOSITE KEY. A stock statement matches on WAREHOUSE **and** ITEM —
	// two balances of the same register meet on both or they do not meet at all — so `ON T.Goods =
	// B.Goods AND T.Warehouse = B.Warehouse` is the ordinary sentence, not an exotic one.
	//
	// Held as EXTRA PAIRS beside the first rather than replacing it with a list: every reader of a
	// single-key join goes on reading `m_colL` / `m_colR` unchanged, and only the places that
	// can honour more (the statement's ON, the composer's twins of it) look here.
	//
	// 🛑 Before this an outer join REFUSED the second comparison outright ("write the other
	// conditions in WHERE") — and for an OUTER join that advice is wrong, not merely inconvenient:
	// a condition on the null-producing side moved to WHERE turns the outer join into an inner one
	// and silently drops the rows the author asked to keep.
	// ⭐⭐ …AND EACH PART CARRIES ITS OWN COMPARISON. A composite key is NOT equality by construction:
	// "the next record of the same currency" is `B.Currency = A.Currency AND B.Period > A.Period` —
	// one equality that says WHICH series, one inequality that says WHERE IN IT. Written with a single
	// `m_op` for the whole key, that sentence could not be carried at all, and an outer join refused
	// it outright — which is how "how long did this rate hold" became inexpressible: no windows, no
	// scalar subquery, and now no join either (measured 2026-09-05).
	//
	// In a base in memory the EQUALITIES of field to field are the key the other side is filed by
	// (queryInterpreter, Statement::Join); the rest are checked per pair the key meets. So the common
	// case pays no product, and the mixed case is a scan of one key's rows rather than of all of them.
	// ⭐⭐ …AND A PART MAY BE COMPUTED, as the first pair may. "This month against the month before" is
	// `B.Item = A.Item AND B.Period = DATEADD(A.Period, MONTH, -1)`: the second part compares the two
	// sides as surely as the first, and an equality of computed sides is as good a key as one of
	// columns. Held as the first pair holds it — `m_exprL` / `m_exprR` in place of the columns.
	struct ibJoinKeyPart {
		std::shared_ptr<const ibBackendQueryColumn> m_colL;
		std::shared_ptr<const ibBackendQueryColumn> m_colR;
		ibJoinCompareOp             m_op   = ibJoinCompareOp::Eq;
		ibQueryColumnExprPtr        m_exprL;                       // computed LEFT side (instead of m_colL)
		ibQueryColumnExprPtr        m_exprR;                       // computed RIGHT side (instead of m_colR)
	};
	std::vector<ibJoinKeyPart> m_alsoOn;
	ibJoinCompareOp              m_op    = ibJoinCompareOp::Eq;   // the FIRST pair's comparison: Eq -> equi; non-Eq -> theta
	ibQueryColumnExprPtr         m_exprL;                         // computed ON: LEFT-side expr
	ibQueryColumnExprPtr         m_exprR;                         // computed ON: RIGHT-side expr
	bool                         m_cross = false;                 // CROSS / ON TRUE — keyless cartesian
};

// (ibSelectKind / ibDimensionKind — defined at namespace scope above, before ibDataQueryResult.)

// ==========================================================================
// ibQueryNode — the L3 relational TREE the door builds and the composer executes.
// A query is NOT a single source: it is a tree of heterogeneous sources combined
// horizontally (Join) and vertically (Union), nestably. Each LEAF is a queryable
// (catalog / temp table / register slice / external) that vends its own provider;
// the composer reads the tree as ONE statement — of the base, when every leaf's
// provider joins on it, else of a base in memory the leaves are copied into
// (query-one-road.md §7). Union-ready by shape — that is the whole point (FROM
// catalog, FROM temp table, then UNION).
// (docs/private/query-language-arc.md §22.1)
// ==========================================================================
struct ibQueryNode
{
	enum class Kind { Source, Join, Union };
	Kind m_kind = Kind::Source;

	// --- Source (leaf) ---------------------------------------------------
	std::shared_ptr<const ibBackendQueryable> m_queryable;   // the source this leaf reads
	ibString                                  m_alias;       // disambiguator (the column prefix)
	// What the source is read under BEFORE any join — its reader's rights, where an outer join may fill it with NULLs
	// (ibDataQueryBuilder::Restrict). Null: nothing here; what restricts the others is the WHERE's.
	ibQueryPredicatePtr                       m_restriction;

	// --- Join (horizontal): m_left ⋈ m_right ----------------------------
	std::shared_ptr<ibQueryNode> m_left;
	std::shared_ptr<ibQueryNode> m_right;
	ibQueryJoinKind              m_joinKind = ibQueryJoinKind::Inner;
	ibJoinOn                     m_on;       // the ON condition: keys / op / computed exprs / cross — see ibJoinOn

	// --- Union (vertical): N branches of one shape ----------------------
	std::vector<std::shared_ptr<ibQueryNode>> m_parts;
	// Parallel to m_parts: true = this branch was attached with UNION ALL (keep duplicates).
	// A plain-UNION branch (false) DEDUPES the accumulated rows at its operator — SQL semantics
	// (left-assoc: A UNION B UNION ALL C dedupes after B, keeps C's duplicates). parts[0] = true.
	//
	// ⭐ ONE FLAG PER PART, BY CONSTRUCTION — not by convention. Both places that ever grow a Union
	// push the part and the flag in the same breath (ibDataQueryBuilder::Union), and the places
	// that rebuild a Union copy the flags whole and emit exactly one part per input part. Nothing
	// erases, resizes or clears either vector.
	// So readers index this directly: the "flag might be missing" guard three of them carried was
	// guarding against a shape no producer can make.
	std::vector<bool> m_partAll;

	static std::shared_ptr<ibQueryNode> Source(const std::shared_ptr<const ibBackendQueryable>& q, const ibString& alias = ibEmptyString) {
		auto n = std::make_shared<ibQueryNode>();
		n->m_kind = Kind::Source; n->m_queryable = q; n->m_alias = alias;
		return n;
	}
};

// --- Access policy (RLS) — the L3-side INTERFACE only ----------------------
// The door is metadata- AND runtime-blind: access enforcement is injected as an
// OPAQUE policy. The runtime builds the concrete implementation on the SESSION
// side; the default ctor pulls it via session->GetAccessPolicy() (same place it
// pulls the holder — no new runtime include leaks into L3). The door only CALLS
// it — it never resolves roles / modules / metadata itself. Null = no
// enforcement (migration-safe; trusted / internal read paths pass none).
class BACKEND_API ibAccessPolicy
{
public:
	virtual ~ibAccessPolicy() = default;

	// ONE METHOD PER STAGE. The door calls the one matching what it is about to do and runs the
	// query — it keeps nothing of its own about access: no right, no table/row distinction, no
	// second-guessing of a statement afterwards. How each stage is checked is entirely the
	// policy's business: which right answers for it, whether that right guards the table or the
	// rows, and what restriction gets folded into `query` through the builder's own verbs (a
	// semi-join to the user's allowed set, a Where). A hard deny throws ibBackendAccessException —
	// the extreme of the same mechanism, a restriction that admits nothing.
	// ONE METHOD PER OPERATION, each asked twice — the stage says which of the two questions:
	//
	//   Table — BEFORE the statement: may this role touch these sources at all? Answered from the
	//           rights, plus whatever restriction the policy folds into `query`. This is the
	//           default question, and on a table-controlled source (a register) the whole of it.
	//   Value — AFTER it ran, with what it actually did (`affected` rows): did the write happen?
	//           Only the policy knows whether that number carries meaning — on a row-controlled
	//           source nothing written says the filter kept the statement off a row that is there;
	//           on a table-controlled one an empty result is simply an empty result.
	//
	// FALSE MEANS REFUSED, and a refusal is never silent: the policy either throws it itself, with
	// everything it knows ("not enough access rights: writing to register 'Stock'"), or answers
	// false and the door raises the same exception naming what it was doing. Two stages, two
	// possible refusals: first the right on the source, then — for a write — the right to the row
	// the statement was aimed at. TRUE = carry on.
	//
	// Selecting asks the Table question only: a read has no rows-affected to judge, and rows this
	// role may not see never reach it — the restriction filtered them, nothing to count afterwards.
	virtual bool CheckSelect(class ibDataQueryBuilder& query, const ibAccessStage& stage, long affected = 0) const = 0;
	virtual bool CheckCreate(class ibDataQueryBuilder& query, const ibAccessStage& stage, long affected = 0) const = 0;
	virtual bool CheckUpdate(class ibDataQueryBuilder& query, const ibAccessStage& stage, long affected = 0) const = 0;
	virtual bool CheckDelete(class ibDataQueryBuilder& query, const ibAccessStage& stage, long affected = 0) const = 0;
};

class ibDataQueryBuilder;

// One declared query (`.With(name, inner)`): the name it is read by and the door that produces it.
// PUBLIC because the SPEC carries the list to the provider, which lowers each into the same IR — a
// private shape there would be a fact the reader cannot name.
//
// The inner door is held by shared_ptr so a door stays COPYABLE (a subquery wrapper copies it) and so
// a copy SHARES the inner query rather than duplicating a whole query per copy.
struct ibNamedQuery { ibString m_name; std::shared_ptr<ibDataQueryBuilder> m_inner; };

// ==========================================================================
// ibDataQuerySpec — the door's accumulated query as a VALUE the provider reads.
// NO "meta" in the name: this is L3 (the door), which is metadata-BLIND — it speaks
// columns / queryable, accumulates this, and hands it to the provider it pulls from the
// queryable (ibBackendQueryable::GetProvider()). The provider owns ALL the L2 and the
// metadata->physical lowering. The door HOLDS one — its verbs write into it — and every
// terminal hands it over by reference; a provider that narrows it (a part of the keys,
// the resolved subtrees) narrows a copy. (docs/private/query-language-arc.md §22.2)
// ==========================================================================
struct ibDataQuerySpec
{
	ibDatabaseConnectionHolder*                     m_holder      = nullptr;   // threaded down — L2 borrows it per fetch
	std::shared_ptr<const ibBackendQueryable>       m_queryable;               // .From() — the source a leaf provider reads (single-source = the one source)
	std::shared_ptr<ibQueryNode>                    m_root;                    // the relational TREE (.From / .Join / .Union) — the composer walks it
	std::vector<ibQueryCondition>                   m_conditions;              // .Where() (+ .WhereKey: null-attr = row-key) (+ RLS semi-join payload conditions)
	ibQueryPredicatePtr                             m_predicate;               // .Where(tree) — full boolean WHERE (OR/NOT/IS NULL); AND-folded with m_conditions (null = none)
	std::vector<ibValue>                            m_keyIn;                   // .WhereKeyIn() — row-key IN list
	std::vector<ibQuerySortItem>                    m_sorts;                   // .OrderBy() — USER sort; identity tail appended in Select
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_groupBy;        // .GroupBy()
	// ⭐ THE TOTALS LEVELS — `TOTALS … BY a, (b, c)` — and they are NOT `m_groupBy`.
	//
	// A door that folds hierarchical totals fills `m_totals` (TotalByLevel) and never touches
	// `m_groupBy`, which only `GroupBy*` writes. The server-side fold used to read `m_groupBy` and so
	// refused every totals query the composer produced: `CanRollupTotalsShape` returns false on an
	// empty list, and for `SELECT … TOTALS SUM(x) BY Warehouse` that list IS empty.
	//
	// They cannot be mirrored into `m_groupBy` either: a LEVEL may hold several fields grouped as
	// one key (`BY (Partner, Contract)` is one heading, not two), and a flat column list cannot say
	// that — the mirror would split a tuple into two ROLLUP levels and quietly change the report.
	std::vector<ibTotalLevel>                       m_totals;                  // .TotalBy(field, dim) — in order
	std::vector<std::vector<std::shared_ptr<const ibBackendQueryColumn>>> m_groupPaths;   // parallel to m_groupBy: dot-walk path per key (empty = plain)
	// Parallel to m_groupBy as well: a COMPUTED key (null = the plain / dot-walk column). When set,
	// m_groupBy's slot holds nullptr and the alias names the output — the three vectors stay
	// index-aligned so a provider walks one loop, exactly as it already does for the dot-walk paths.
	std::vector<ibQueryColumnExprPtr>               m_groupExprs;
	std::vector<ibString>                           m_groupAliases;
	std::vector<ibAggregateItem>                    m_aggregates;              // .Group().Sum()… — GroupBy common aggregate set
	// ⭐ …AND THE TOTALS' OWN AGGREGATES, for the same reason the levels are separate: a door that
	// folds totals puts them in `m_totalAggregates` (the `Totals()` switch), so `m_aggregates` is
	// EMPTY for exactly the queries the server-side fold exists to serve. Reading the wrong one
	// projected no figures at all — the second half of the same disconnect as `m_totals`.
	std::vector<ibAggregateItem>                    m_totalAggregates;         // .Totals().Sum()…
	// .Having(tree) — the GROUPS' condition, WHERE's tree over what the fold publishes: a fold in it is the
	// OutputRef of an aggregate declared beside the others (`SUM(A) + SUM(B) <> 0`, `SUM(A) > SUM(B)`, an OR).
	ibQueryPredicatePtr                             m_having;                  // null = none
	// A WRITE IS A SET OF ROWS, AND ONE ROW IS THE DEGENERATE CASE.
	//
	// It used to be a single assignment list, so writing N lines meant N doors, N statements and N
	// round trips — a record set of a thousand lines cost a thousand of each. The vectors below are
	// the same list with one dimension added: SetValue / AddValue fill the LAST row, NextRow() opens
	// another. A caller that never calls NextRow() behaves exactly as before and pays nothing for the
	// dimension.
	//
	// The rows to write, in order. NEVER empty: a door with no SetValue still carries one empty
	// row, so a reader that wants "the row" says front() and never tests for emptiness first.
	std::vector<ibWriteRow>                         m_writeRows{ 1 };          // .SetValue() — one assignment list per row
	// Parallel to m_writeRows AND to each row's assignments (both SetValue and AddValue push here):
	// true = this assignment ACCUMULATES (col = col + value) instead of replacing. Same
	// index-aligned-vectors shape the group-by keys already use, so the provider walks one loop.
	// A BYTE a flag, not std::vector<bool>: its push_back is an insert of one bit through checked bit
	// iterators, and pushed once a cell it was nearly all of staging a register set's lines (stack samples
	// 2026-09-14, Debug).
	std::vector<std::vector<unsigned char>>         m_writeAdditive{ 1 };
	std::vector<ibDotWalkColumn>                    m_dotWalks;                // .SelectPath()
	std::vector<ibDotWalkColumn>                    m_dimWalks;                // .TotalByDotWalk() — a dot-walk TOTALS dimension: the provider
	                                                                           //   joins the path and projects the leaf's SCALAR value under
	                                                                           //   m_alias (distinct), read by a synthetic dimension column.
	std::vector<ibQueryColumnSelect>                m_selectExprs;             // .SelectExpr() — computed output columns (arithmetic / CASE)
	// The NAMED QUERIES this statement declares (`WITH …`), in declaration order — the provider
	// renders each into the statement's own IR. Empty for every query that names none, which is
	// every query that existed before this.
	std::vector<ibNamedQuery>                       m_with;
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_rowKey;         // .RowKey() — what tells its rows, as its reader says
	std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>> m_selectCols;   // .Select(col, alias) — multi-source output list
	bool                                            m_distinct    = false;     // .Distinct() — SELECT DISTINCT
	// …by THESE output columns (empty = the whole row). See ibDataQueryBuilder::Distinct.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> m_distinctBy;
	long                                            m_topCount    = 0;         // .Top() — aggregate-terminal row limit (0 = all groups)
	std::optional<ibLockMode>                       m_lock;                    // .WithLock() — what it touches held, how (none = nothing)
};

class BACKEND_API ibDataQueryBuilder
{
public:
	// Default — pulls the holder from the CURRENT SESSION. The query shape is
	// set fluently after construction (mirroring L2's ibDatabaseQueryBuilder);
	// nothing is crammed into the constructor.
	ibDataQueryBuilder();
	// Explicit holder — overrides the session default (sessionless subsystems).
	explicit ibDataQueryBuilder(ibDatabaseConnectionHolder* holder);

	// --- fluent shape (chainable) — mirrors L2's verbs, at the metadata level.
	// Fields are identified BY ATTRIBUTE (already resolved; the L4 text parser is
	// what turns a name string into the attribute). NO ibFilterRow/ibSortOrder —
	// those are the dynamic-list (table) layer's types; that layer translates its
	// filter/sort into Where/OrderBy here. (SetParameter / &Param is an L4 thing:
	// at L3 the value goes straight into Where.)
	// ⭐ EVERY SOURCE IS HELD — the tree's leaves keep the share they are handed, a metaobject's table and
	// a subquery built for this query alike, and the result keeps the primary one. A source built FOR the
	// query (a subquery, a UNION branch) dies with the last holder, with nothing to track beside it.
	ibDataQueryBuilder& From(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& alias = ibEmptyString); // primary source -> the relational tree root

	// ⭐⭐ A NAMED QUERY THIS STATEMENT DECLARES — `WITH <name> AS (<inner>)`, and then read by NAME.
	//
	// It exists for what a package already says: a statement names its result (`ONTO`) and later
	// statements read it. Until now such a read wrapped the named select in a subquery source, which
	// is a RAM source by construction (ibSubqueryQueryable vends the computed provider) — the rows came back to
	// us and the join happened here. Declared instead, the named query stays INSIDE the SQL and the
	// DBMS does the join with nothing in our memory.
	//
	// The inner door is copied whole: it is the same door any query is built with, so nothing about
	// building one changes — only where its text ends up. Declaration ORDER is kept, since an engine
	// reads them top to bottom and one may mention another.
	//
	// ⚠ ONLY WHERE THE ENGINE HAS `WITH` (ibSqlFeatures::m_cte) and only for a DB-backed inner query.
	// The caller decides that — the renderer refuses rather than rewriting, and a RAM source has no
	// SQL to declare in the first place.
	ibDataQueryBuilder& With(const ibString& name, const ibDataQueryBuilder& inner);

	// --- multi-source composition (the crown) ----------------------------
	// Add another source. Join(b) auto-joins by reference (dot-walk style); Join(b,
	// left, right) joins on explicit columns (temp / RAM / arbitrary). Union(b) stacks
	// b vertically (same projection). The door builds an ibQueryNode TREE; the composer
	// reads it as one statement — of the base, or of a base in memory the leaves are
	// copied into. (docs/private/query-one-road.md §7)
	// ⛔ NO KEYLESS OVERLOAD. `Join(b)` used to mean "work the link out from a reference" — removed
	// with the derivation behind it. A join carries its ON; a product is CrossJoin, and in the
	// language it is written with a comma.
	ibDataQueryBuilder& Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                         const std::shared_ptr<const ibBackendQueryColumn>& onLeft, const std::shared_ptr<const ibBackendQueryColumn>& onRight,
	                         ibQueryJoinKind kind = ibQueryJoinKind::Inner,
	                         const ibString& alias = ibEmptyString);                            // explicit on-columns (equality)
	ibDataQueryBuilder& Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                         const std::shared_ptr<const ibBackendQueryColumn>& onLeft, const std::shared_ptr<const ibBackendQueryColumn>& onRight,
	                         ibJoinCompareOp onOp,
	                         ibQueryJoinKind kind = ibQueryJoinKind::Inner,
	                         const ibString& alias = ibEmptyString,
	                         // …and the rest of a COMPOSITE key (`AND a.z = b.w`), written into the
	                         // statement's ON. See ibJoinOn::m_alsoOn.
	                         const std::vector<ibJoinOn::ibJoinKeyPart>& alsoOn = {});   // explicit on-cols + comparison (theta when != Eq)
	ibDataQueryBuilder& Join(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                         const ibQueryColumnExprPtr& onExprL, const ibQueryColumnExprPtr& onExprR,
	                         ibJoinCompareOp onOp,
	                         ibQueryJoinKind kind = ibQueryJoinKind::Inner,
	                         const ibString& alias = ibEmptyString,
	                         const std::vector<ibJoinOn::ibJoinKeyPart>& alsoOn = {});   // computed ON (a.x+1 <op> b.y)
	ibDataQueryBuilder& CrossJoin(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                              ibQueryJoinKind kind = ibQueryJoinKind::Inner,
	                              const ibString& alias = ibEmptyString);                        // CROSS / ON TRUE — cartesian
	// Union(b) stacks vertically. keepDuplicates = UNION ALL (default — the historic stack
	// behaviour); false = plain UNION, deduplicating the accumulated rows at this operator.
	ibDataQueryBuilder& Union(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& alias = ibEmptyString,
	                          bool keepDuplicates = true);
	ibDataQueryBuilder& Where(const std::shared_ptr<const ibBackendQueryColumn>& col,
	                          ibQueryFilterOp comparison, const ibValue& value);             // condition -> predicate (Equal/NotEqual)
	ibDataQueryBuilder& Where(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibValue& value);   // 2-arg = equality (a raw field too)
	ibDataQueryBuilder& WhereLike(const std::shared_ptr<const ibBackendQueryColumn>& col,
	                              const ibValue& pattern);                                    // col LIKE pattern (a lookup that is not exact; the language's LIKE)
	ibDataQueryBuilder& WhereCompare(const std::shared_ptr<const ibBackendQueryColumn>& col,
	                                 ibQueryFilterOp op, const ibValue& value);               // col <op> value (ordered: <=, <, >, >=, LIKE)
	// A ready-made condition, pushed VERBATIM. The composer re-reads leaves through this door, and a
	// condition is no longer three fields — it carries m_values (In), m_path, m_expr, m_asExists, m_semiJoin.
	// Rebuilding one from (col, op, value) silently drops the rest, which for an `In` means an EMPTY set,
	// i.e. "matches nothing". Forward the whole struct; every future field rides for free.
	ibDataQueryBuilder& Where(const ibQueryCondition& condition);
	// Set membership — col IN (values). THE semi-join key filter: a read in a base in memory copies one side
	// of a join first and hands that side's key values to the next (ibQueryComposer::OverMemorySpace), so the
	// other leaf reads only rows that can possibly join instead of the whole table. NULLs are dropped on the
	// way in (a NULL key matches nothing in an equi-join, and `IN (…, NULL)` is the classic SQL trap), so an
	// all-NULL or empty set renders as "matches nothing" on every base. Pass DISTINCT values — duplicates are
	// harmless but only lengthen the rendered list.
	ibDataQueryBuilder& WhereIn(const std::shared_ptr<const ibBackendQueryColumn>& col, const std::vector<ibValue>& values);
	// Full boolean WHERE — a predicate TREE (OR / NOT / IS NULL beyond the flat AND-fold of the
	// verbs above). L4 builds it from its parsed WHERE; the provider lowers it to the L2 IR. AND-folded
	// with any verb conditions / row-key filters. (docs/private/query-language-arc.md §23 — door Where via L2.)
	ibDataQueryBuilder& Where(const ibQueryPredicatePtr& predicate);
	// COMPUTED-expression WHERE — `expr <op> value` (WHERE Qty * Price > 100, a CASE …). The statement
	// lowers it via BuildColumnExpr — the base's, or that of a base in memory a COMPUTED source's rows are
	// copied into. Over a JOIN, L4 computes it one level down (GateComputedExpr, queryRewrite.cpp rule 3).
	ibDataQueryBuilder& WhereExpr(const ibQueryColumnExprPtr& expr,
	                              ibQueryFilterOp comparison, const ibValue& value);   // = / <> (Equal/NotEqual)
	ibDataQueryBuilder& WhereExprCompare(const ibQueryColumnExprPtr& expr,
	                                     ibQueryFilterOp op, const ibValue& value);     // ordered / LIKE
	// Reference DOT-WALK filter / compare — filter the LEAF attribute of a reference path
	// (Producer.Region = value). The provider auto-joins the path (the same join SelectPath builds) and
	// compares on the joined leaf. Single-source read path only. (docs §23 — dot-walk in WHERE.)
	ibDataQueryBuilder& Where(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	                          ibQueryFilterOp comparison, const ibValue& value);
	ibDataQueryBuilder& WhereCompare(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	                                 ibQueryFilterOp op, const ibValue& value);
	ibDataQueryBuilder& OrderBy(const std::shared_ptr<const ibBackendQueryColumn>& col, bool ascending);   // col (null = row-key) -> sort
	ibDataQueryBuilder& OrderBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, bool ascending); // dot-walk leaf sort
	ibDataQueryBuilder& OrderByExpr(const ibQueryColumnExprPtr& expr, bool ascending);       // ORDER BY <expression> (CASE / arithmetic / value)
	// ORDER BY an OUTPUT NAME — the only way to sort by an aggregate, which exists after the fold and
	// under the name the projection gave it (`SUM(Qty) AS Total … ORDER BY Total`). See
	// ibQuerySortItem::m_outputAlias for why it is neither a column sort nor an expression one.
	ibDataQueryBuilder& OrderByOutput(const ibString& alias, bool ascending);
	// ⭐⭐ AN ID FOR A COLUMN NOTHING DECLARED — minted HERE, and always NEGATIVE.
	//
	// A metaId is an application number: positive, small, handed out by the metadata tree. A query
	// also needs ids for columns nobody declared — an aggregate's figure, a computed projection, a
	// second reading of one table — and the SIGN is what tells the two apart, so a check is
	// `id < 0` (ibBackendQueryColumn::IsSyntheticId) and never a range against a table of bands.
	//
	// 🛑 Bands are what this replaces, and they had already failed twice by 2026-09-06: five of them
	// carved out of the positive space, one holding TWO tenants, `ibQueryId` a signed int so the last
	// band was the last there is — and me walking into an occupied one adding a sixth.
	//


	ibDataQueryBuilder& GroupBy(const std::shared_ptr<const ibBackendQueryColumn>& col);            // grouping key (reports / totals)
	ibDataQueryBuilder& GroupBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path);       // dot-walk grouping key (Producer.Region)
	// …the same key under an OUTPUT NAME of its own, which a provider projects it under and a reader reads it
	// back by. Two walks ending in ONE field (`AccountDr.Code`, `AccountCr.Code`) are one column to anybody
	// who asks by the column — the name is what keeps them two.
	ibDataQueryBuilder& GroupBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibString& alias);
	// GROUP BY <expression> — the same expression vocabulary Where/OrderBy/Select/Aggregate already
	// take (arithmetic / CASE / PeriodTrunc). Needs an explicit alias because, unlike a column key,
	// there is no physical name to read the value back by: GetColumn(alias).
	//
	// The case that pulled it in is rolling movements up to a period grain — GROUP BY the period
	// TRUNCATED to month. Grouping by the raw column instead would produce one group per distinct
	// instant, i.e. no rollup at all, so this is not sugar over GroupBy(col).
	ibDataQueryBuilder& GroupByExpr(const ibQueryColumnExprPtr& expr, const ibString& alias);

	// --- dot-walk select columns (reference navigation) ------------------
	// Add an output column that walks a reference PATH and reads a leaf attribute on
	// the related object: SelectPath({Producer, Name}, "prod_name") auto-
	// joins the producer catalog and projects its Name AS prod_name. The path
	// is resolved attributes — every NON-leaf segment is a single-target reference
	// attribute (the door resolves its target queryable and joins on the self-reference
	// column); the leaf is read on the final target. Read it back with GetColumn(alias).
	// Paths sharing a prefix reuse one join. Any target carrying a self-reference join
	// key qualifies (SelfReferenceField — catalogs, documents, charts of characteristic
	// types / accounts); a target without one is rejected, not silently dropped.
	// (docs/private/query-language-arc.md §22 dot-walk)
	ibDataQueryBuilder& SelectPath(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
	                               const ibString& alias);

	// --- computed output column (arithmetic / CASE) ----------------------
	// Project a COMPUTED expression (a * b, CASE …) under `alias`; read it back with GetColumn(alias).
	// The provider lowers the L3 expression tree to the L2 IR. Single-source read. (docs §23 computed.)
	ibDataQueryBuilder& SelectExpr(const ibQueryColumnExprPtr& expr, const ibString& alias);

	// --- aggregation (totals / totals) ------------------------------------
	// AggregateFn / AggregateItem / ibTotalLevel are defined at namespace scope (above —
	// the result and the spec hold them). Re-exposed here as nested aliases for back-compat: callers
	// keep naming ibDataQueryBuilder::AggregateItem / ::AggregateFn. (attr = null for Count -> COUNT(*).)
	using AggregateFn   = ibAggregateFn;
	using AggregateItem = ibAggregateItem;
	using ibTotalLevel  = ::ibTotalLevel;
	using ibTotalField  = ::ibTotalField;

	ibDataQueryBuilder& Aggregate(AggregateFn fn, const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias,
		bool distinct = false);
	// Aggregate over a reference DOT-WALK leaf — SUM(Producer.Weight). The provider joins the path and
	// qualifies the leaf by the join alias; read back by alias like any aggregate.
	ibDataQueryBuilder& Aggregate(AggregateFn fn, const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, const ibString& alias,
		bool distinct = false);
	// Aggregate over a COMPUTED expression — SUM(Qty * Price). The provider lowers the input via
	// BuildColumnExpr; over a JOIN its columns are the composite's (ibQueryComposer::OverComposite).
	ibDataQueryBuilder& Aggregate(AggregateFn fn, const ibQueryColumnExprPtr& expr, const ibString& alias,
		bool distinct = false);
	// ⭐⭐ …AND WHICH LEVEL AN ALREADY-DECLARED AGGREGATE IS COMPUTED OVER — `TOTALS SUM(x) OVER Item`.
	//
	// Stated separately rather than as a fourth parameter on each of the three Aggregate overloads:
	// an area is a property of the figure, not of how its input was spelled, and threading it through
	// all three would have said the same thing in three places. Addressed BY ALIAS, which is the name
	// the figure is read back under and therefore the one thing every overload agrees on.
	//
	// depth = the level's rung (1 = the first level of the ladder), branch = which ladder — null is
	// the common one. Together they are an ADDRESS, and the fields it stands for are derivable from
	// it, which is what leaves the push-down road open (the same address is `PARTITION BY <prefix>`).
	ibDataQueryBuilder& AggregateOver(const ibString& alias, std::shared_ptr<ibTotalBranch> branch, int depth);
	// …AND THAT AN ALREADY-DECLARED AGGREGATE IS A BALANCE (its field's role — OPENING / CLOSING), stated the same
	// way and for the same reason: the edge, the moment and the keys are properties of the figure, not of
	// how its input was spelled. Addressed by alias.
	ibDataQueryBuilder& AggregateAsBalance(const ibString& alias, ibBalanceRole edge,
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> moments, std::vector<std::shared_ptr<const ibBackendQueryColumn>> keys);

	// …AND THE COLUMN THE FIGURE IS READ BACK THROUGH, when the SERVER computed it. The window is
	// projected under an alias of its own, so the value must not land on the column it was computed
	// FROM — this hands the aggregate a receiver, and the fold then reads it there.
	ibDataQueryBuilder& AggregateReceiver(const ibString& alias, const std::shared_ptr<const ibBackendQueryColumn>& receiver);

	// …AND A FIGURE MADE OF THE OTHERS — `SUM(Accrued) - SUM(Deducted) AS ToPay` (ibDerivedAggregate). Its calls
	// are declared first, by Aggregate, under names of their own; `expr` reads them through OutputRef. Totals only:
	// a derived figure is worked out on the nodes of a folded tree, and only a TOTALS read has one. `col` = the
	// selected field it answers to, null = a slot of its own.
	ibDataQueryBuilder& AggregateDerived(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias, ibQueryColumnExprPtr expr);

	// ⭐ CAN THIS READ'S ENGINE COMPUTE A WINDOW? Asked of the connection THIS door was built on —
	// never of the active database. Several are open at once (the base, a comparison, one from a
	// file), and "the active one" is not necessarily mine: reaching for it is how a query comes to
	// be judged by the capabilities of somebody else's engine.
	bool CanPushWindow() const;

	ibDataQueryBuilder& Sum  (const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias) { return Aggregate(AggregateFn::Sum, col, alias); }
	ibDataQueryBuilder& Min  (const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias) { return Aggregate(AggregateFn::Min, col, alias); }
	ibDataQueryBuilder& Max  (const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias) { return Aggregate(AggregateFn::Max, col, alias); }
	ibDataQueryBuilder& Avg  (const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias) { return Aggregate(AggregateFn::Avg, col, alias); }
	ibDataQueryBuilder& Count(const ibString& alias) { return Aggregate(AggregateFn::Count, std::shared_ptr<const ibBackendQueryColumn>(), alias); }   // COUNT(*)

	// In-place overloads — the aggregate rolls INTO its own column (no alias). Routed to the CURRENT
	// aggregate context (Group() = the GroupBy set / Totals() = the TotalBy set).
	ibDataQueryBuilder& Sum  (const std::shared_ptr<const ibBackendQueryColumn>& col) { return Aggregate(AggregateFn::Sum,   col, ibEmptyString); }
	ibDataQueryBuilder& Min  (const std::shared_ptr<const ibBackendQueryColumn>& col) { return Aggregate(AggregateFn::Min,   col, ibEmptyString); }
	ibDataQueryBuilder& Max  (const std::shared_ptr<const ibBackendQueryColumn>& col) { return Aggregate(AggregateFn::Max,   col, ibEmptyString); }
	ibDataQueryBuilder& Avg  (const std::shared_ptr<const ibBackendQueryColumn>& col) { return Aggregate(AggregateFn::Avg,   col, ibEmptyString); }
	ibDataQueryBuilder& Count(const std::shared_ptr<const ibBackendQueryColumn>& col) { return Aggregate(AggregateFn::Count, col, ibEmptyString); }

	// --- totals structure: two aggregate CONTEXTS + dimension levels ----------
	// Group()  switches subsequent .Sum/.Count… into the GROUPBY common aggregate set;
	// Totals() switches them into the TOTALBY common aggregate set. Each set is COMMON across its
	// levels — a level has no own aggregates. (docs/private/query-language-arc.md §22.1b)
	ibDataQueryBuilder& Group()  { m_aggInTotals = false; return *this; }
	ibDataQueryBuilder& Totals() { m_aggInTotals = true;  return *this; }

	// SELECT DISTINCT — collapse duplicate output rows. Applies to the read.
	//
	// ⭐⭐ AND IT TAKES THE COLUMNS IT DISTINGUISHES BY, because "duplicate" is a question about the
	// OUTPUT and the read does not project one. A plain single-source read renders `SELECT *` (the
	// result picks the columns apart afterwards) — so DISTINCT over it compares whole rows, INCLUDING
	// the row key, which is unique by definition and makes the word a no-op.
	//
	// 🛑 That is exactly what it was: `SELECT DISTINCT Warehouse` produced `SELECT DISTINCT * FROM
	// AccumulationRegister1056 …` and came back with all 20 rows where 3 warehouses exist (journal,
	// 2026-09-04) — silently, as data. Passing the columns lets the provider project THEM and ask the
	// server the question the author asked.
	//
	// Empty list = the read really is over the whole row, and DISTINCT there means what it says.
	ibDataQueryBuilder& Distinct(std::vector<std::shared_ptr<const ibBackendQueryColumn>> by = {})
	{
		m_spec.m_distinct = true;
		m_spec.m_distinctBy = std::move(by);
		return *this;
	}

	// SELECT ALLOWED — "give me what I may see, do not refuse me". A refusal from the access
	// policy stops being an exception and becomes an EMPTY read (ibMakeEmptyQueryResult).
	//
	// ⚠ NEVER a default, and the asymmetry is the point: a report that quietly shows fewer rows
	// because of rights is a report that lies quietly, so the platform's normal answer to "you may
	// not read this" is to SAY so. This flag turns that sentence into "there is nothing here",
	// which is only honest when the author asked for it — a list, a choice form, a report over a
	// composite type where one closed branch must not stop the rest.
	ibDataQueryBuilder& Allowed(bool allowed = true) { m_allowed = allowed; return *this; }
	// Row limit for the AGGREGATE terminal (SELECT TOP n + GROUP BY): the DB path renders the
	// dialect LIMIT, the RAM fold truncates after grouping. Plain reads ride the page request
	// instead (ibReadPageRequest::m_count) — this is only for the unpaged SelectAggregate.
	ibDataQueryBuilder& Top(long count) { m_spec.m_topCount = count; return *this; }
	// ONE LEVEL, DECLARED WHOLE — its fields and how each unfolds. Levels apply IN ORDER, and a
	// level of several fields groups by the TUPLE of them. This is the door the multi-field level
	// comes through; the two calls below are the one-field spelling of it.
	ibDataQueryBuilder& TotalByLevel(ibTotalLevel level);
	// THE DETAIL RECORDS — the source rows, hung under the deepest heading. Its own verb rather than
	// an empty level handed to the call above, which drops one on purpose (see the .cpp).
	//
	// ⭐⭐ AND THEY BELONG TO A LADDER, not to the query. Where the totals fork, each branch has
	// records of its own (Max, 2026-08-27: each branch has detail records of its OWN) — the same source row
	// printed under this branch's headings and under that one's, which is what two cuts of one read
	// means. So the branch is named here, and the level lands in ITS ladder.
	//
	// ⚠ ORDER MATTERS, and it is the caller's to keep: the records must be declared while their own
	// branch is the last one declared, because the fold cuts the level list into ladders BY
	// NEIGHBOURHOOD. Declared after every branch instead, they would each start a ladder of their own.
	ibDataQueryBuilder& TotalsDetails(ibTotalsAxis axis = ibTotalsAxis::Rows,
		std::shared_ptr<ibTotalBranch> branch = nullptr);
	// One totals dimension level of a single field — the field to roll up by + how it unfolds.
	ibDataQueryBuilder& TotalBy(const std::shared_ptr<const ibBackendQueryColumn>& col, ibDimensionKind dim);
	ibDataQueryBuilder& TotalBy(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path, ibDimensionKind dim);   // dot-walk dimension
	// Dot-walk dimension with a caller-owned SYNTHETIC dimension column: the provider joins the path and
	// projects the leaf's scalar value under `alias` (collision-free vs the main table), and the fold groups
	// by `dimCol` (which reads that alias) under its OWN unique model id — so a self-referential dimension
	// (Parent.Code) does not clash by metaId with the row's own attribute.
	ibDataQueryBuilder& TotalByDotWalk(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
		const std::shared_ptr<const ibBackendQueryColumn>& dimCol, const ibString& alias, ibDimensionKind dim);
	// The same declaration WITHOUT a level of its own — the projection and the spread are registered
	// and the FIELD is handed back, so a caller assembling a level of several fields can put a
	// dot-walk beside a plain column in one key. TotalByDotWalk is this plus TotalByLevel.
	ibTotalField DeclareDimDotWalk(const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& path,
		const std::shared_ptr<const ibBackendQueryColumn>& dimCol, const ibString& alias, ibDimensionKind dim);
	// THE OVERALL LEVEL — one row above every dimension, folding the whole result.
	//
	// It adds no level and asks for no extra pass: the fold already rolls the whole snapshot into the
	// tree's ROOT. This says the root is WALKED as a row rather than only reachable by GetTotal().
	ibDataQueryBuilder& TotalsOverall(bool on = true) { m_totalsOverall = on; return *this; }

	// HAVING — the groups' condition, a predicate TREE as Where(tree) takes: a fold is read in it by the name it
	// is published under (ibQueryColumnExpr::OutputRef), so it says what a WHERE says, over figures. The provider
	// writes each named fold itself into the statement's HAVING (an engine reads no output name there). Several
	// Having() are AND-folded, as Where(tree) is.
	ibDataQueryBuilder& Having(const ibQueryPredicatePtr& predicate);

	// --- explicit output list (multi-source) -----------------------------
	// Select(col, alias) names ONE output column of the (joined / unioned) result, read
	// back by GetColumn(alias). Single-source reads need no select-list (consumers loop
	// attributes via GetValue); a JOIN/UNION composes columns from several leaves, so the
	// output is the select-list — each value pulled from the leaf that owns the column,
	// projected under `alias` (caller-unique). (docs/private/query-language-arc.md §22.1b)
	ibDataQueryBuilder& Select(const std::shared_ptr<const ibBackendQueryColumn>& col, const ibString& alias);

	// Row-identity (guidName) lookups — by the row's OWN key, not an attribute.
	// WhereKey: one row; WhereKeyIn: a set (rendered as an IN list behind the index prefix).
	ibDataQueryBuilder& WhereKey(const ibGuid& rowGuid);
	ibDataQueryBuilder& WhereKeyIn(const std::vector<ibGuid>& rowGuids);
	// …or by the keys as VALUES — the references themselves, which spell their key in the column's form
	// straight from their bytes (ColumnConst). A guid handed over as a guid travels as TEXT to be parsed
	// back, which forty thousand keys of a report's batch did (MEASURED 2026-09-12, stack samples).
	ibDataQueryBuilder& WhereKeyIn(const std::vector<ibValue>& rowKeys);

	// --- write surface (by COLUMN — no statement, no positions) --------
	// SetValue accumulates one COLUMN assignment for INSERT / UPSERT (the values to write,
	// including the key columns: uuid via a raw column, the data-reference / a register's
	// recorder/period/dimensions via their attributes). The same door you read through writes
	// through: From(queryable) + SetValue(col, value)* + Insert()/Upsert(); DELETE keys off
	// Where() only. The UPSERT match is the QUERYABLE's uniqueness key (GetPrimaryKeyColumns — a
	// record's data-reference, a register's composite), NOT a per-column flag. The uuid is the read
	// keyset (the primary key). The provider does the per-column physical decomposition + positional bind
	// DEEP in L2 (ExecuteWrite builds an ibQueryStatement and calls SetValueAttribute); no field
	// / position is ever visible here. The column is the ibBackendQueryColumn abstraction (an
	// attribute's query face is one; a raw db field — ibBackendColumnRawDB — is one too). (docs §22.1)
	ibDataQueryBuilder& SetValue(const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& value);

	// ACCUMULATE instead of assign — `column = column + delta`, evaluated by the DB. UPDATE only
	// (an INSERT has no current value to add to), and numeric single-field columns only: the point
	// is arithmetic, and a spread column (a reference is two fields) has none.
	//
	// Why it exists rather than read-modify-write on the client: between the read and the write
	// another writer's delta lands, and assignment SILENTLY discards it. The addition happens inside
	// the statement, so concurrent deltas compose instead of overwriting each other — the same
	// property that lets a totals trigger accumulate without coordinating with anyone. Pass a
	// negative delta to subtract.
	//
	// Mechanically it is not a new capability, only a newly reachable one: an ibQueryStatement's
	// values ARE IR expressions (a plain SetValue just happens to put a Const there), so this puts
	// `Add(Col, Const)` in the same slot. No L2 change, no raw SQL.
	ibDataQueryBuilder& AddValue(const std::shared_ptr<const ibBackendQueryColumn>& column, const ibValue& delta);

	// CLOSE THE ROW BEING ASSEMBLED AND OPEN THE NEXT — the whole batch surface, one verb.
	//
	// `SetValue(a).SetValue(b).NextRow().SetValue(a).SetValue(b).Insert()` writes TWO rows in ONE
	// statement. Every row must name the same columns in the same order: the columns are the
	// statement's, not the row's, so a row that named different ones would silently write its values
	// into somebody else's fields. The provider REFUSES a ragged set rather than guessing.
	//
	// Insert() is the terminal that batches. Upsert / Update / Delete stay one-row (an UPSERT needs
	// the dialect's own match form, and Firebird's UPDATE OR INSERT takes no SELECT source), so
	// calling this before them raises rather than quietly writing the first row only.
	//
	// Calling it on an EMPTY current row is a no-op, so a caller may end its loop with NextRow()
	// without producing a phantom row of nulls.
	ibDataQueryBuilder& NextRow();

	// How many rows are staged (1 before any NextRow — the degenerate case is still a set).
	std::size_t RowsStaged() const { return m_spec.m_writeRows.size(); }

	// Effective sort order = user sort ++ the queryable's identity tail (deduped
	// by metaId; the row-key sentinel kept once). This is the cursor's TOTAL
	// order — Select() uses it internally, and a caller that builds a keyset
	// anchor iterates it to produce the per-column anchor values in EXACTLY the
	// order BuildAnchorPredicate binds them.
	static std::vector<ibQuerySortItem> EffectiveSort(const std::shared_ptr<const ibBackendQueryable>& queryable,
	                                                  const std::vector<ibQuerySortItem>& userSorts);

	// --- terminal --------------------------------------------------------
	// Run the SELECT and open the selection. Borrows the holder through L2,
	// runs, and returns the L3 selection (ibDataQueryResult) whose dtor releases
	// the reservation. For a read query, run + open collapse here (no L2 cursor
	// leaks out). Move-only result.
	[[nodiscard]] ibDataQueryResult Execute(const ibReadPageRequest& request) const;

	// ⭐⭐ THE AGGREGATE, AS A RELATION INSTEAD OF ROWS — the non-terminal ending.
	//
	// Everything about the query is the same; what differs is that nothing runs. A reading that hands
	// this to `GetSourceRelation` becomes a DERIVED TABLE in whoever asked for it, so the join to it,
	// the filter over it and the paging stay ONE statement — instead of materialising the whole
	// result into RAM first and composing against a snapshot.
	//
	// ⚠ It is NOT a second way of building SQL. The relation is assembled by the same provider code
	// the execute path uses (`BuildAggregateQuery`), stopped one step earlier; a hand-rolled
	// `ibQueryRel` beside it would be a second lowering, free to disagree with the first about a
	// join, a spread or a HAVING.
	//
	// Null when this door cannot be composed with — a non-DB source, a join or a union one statement of
	// its base does not read. A query carrying an access POLICY is folded first, on a copy, as Execute
	// folds it: the relation carries its reader's rights, so nobody composes past them; refused, it
	// raises — or, read AS ALLOWED, it is the relation of no row (2026-11-24).
	[[nodiscard]] ibQueryRelPtr BuildRelation() const;
	// …and for a read of ONE source written as another statement's EXISTS (an IN (SELECT …) said as a semi-join), the
	// WHERE it is read under — its own, its reader's rights folded in as BuildRelation folds them. Refused, it raises;
	// read AS ALLOWED, it is the WHERE of no row. False — a role's filter joined a source of its own: no longer one
	// source's (2026-11-24).
	[[nodiscard]] bool BuildReadPredicate(ibQueryPredicatePtr& where) const;

	// Build-once overload: reuses `cache` when `signature` matches its last
	// build, otherwise resolves identity + builds IR + renders and refills the
	// cache. Only the external anchor is rebound per tick. `signature` MUST
	// capture every SQL-determining input (the caller owns that contract).
	[[nodiscard]] ibDataQueryResult Execute(const ibReadPageRequest& request,
	                                       ibRenderedPageCache& cache,
	                                       const ibPageSignature& signature) const;

	// Aggregated terminal — a FLAT GROUP BY built from GroupBy() + Sum()/Count()/… +
	// Where()/Having(). NOT paged: returns the full grouped set (one row per group). In
	// the result, group columns read through GetValue(attr); aggregate columns through
	// GetColumn(alias). Single-source = physical DB GROUP BY; multi-source = RAM.
	[[nodiscard]] ibDataQueryResult SelectAggregate() const;

	// Totals terminal (hierarchical totals) — returns the RAW totals TREE (ibSelectorTree), NOT a
	// flat group set and NOT a paged cursor. The GroupBy() columns are the LEVELS in order
	// (TOTALS field1, field2), Sum()/… the folded aggregates (BY sum1, sum2); the
	// root is the grand total, each level a subtotal node. L3 stops at the tree —
	// flat-vs-hierarchical rendering is the runtime's call (it walks Root()/Node and
	// builds its own model; L3 names no runtime type but ibValue). (docs §22.1b)
	[[nodiscard]] ibSelectorTree SelectTotals() const;

	// The same totals, pushed down to the DBMS and handed back as a RESULT — true when the shape and
	// the driver allow it (see the definition). False = read and fold as before; same tree either
	// way, so this decides cost, not the answer.
	bool TryTotalsPushdown(ibDataQueryResult& out) const;
	// …AND A PAGE OF ONE LEVEL'S GROUPS, when a list drills one (docs: group-level paging): past the anchor group,
	// `page.m_count` of them, in the order the fold gives them. `paged` says which came back — true = the page asked
	// for, false = the whole level (a shape the provider folds whole). A reader that takes a page for the level stops
	// at its end; one that takes the level for a page reads the same groups again.
	bool TryTotalsPushdown(const ibReadPageRequest& page, ibDataQueryResult& out, bool& paged) const;

	// --- introspection (a nested subquery reads its inner query's shape) -----
	// The explicit Select(col, alias) output list (empty = SELECT *), and the PRIMARY
	// source (.From()). A subquery-as-source derives its columns from these: the select
	// list when given, else the primary source's full column set. (docs §22 nested subquery)
	const std::vector<std::pair<std::shared_ptr<const ibBackendQueryColumn>, ibString>>& GetSelectColumns() const { return m_spec.m_selectCols; }
	// …AND THE DOT-WALKED ONES. `SelectPath({Attribute1, Code}, "Attribute1Code")` does not go into
	// the select list — it is recorded here and read back BY ALIAS — so a subquery-as-source that
	// looked only at the list above published none of them, and the outer query naming one was told
	// there is no such attribute. A nested table's columns are its whole output, both kinds.
	const std::vector<ibDotWalkColumn>& GetDotWalks() const { return m_spec.m_dotWalks; }
	bool HasDotWalk(const ibString& alias) const {
		return std::any_of(m_spec.m_dotWalks.begin(), m_spec.m_dotWalks.end(), [&alias](const ibDotWalkColumn& walk) { return walk.m_alias == alias; });
	}
	// …AND THE COMPUTED ONES (arithmetic, CASE), for the same reason: a nested table publishes every
	// kind of projection its inner query names, not just the ones that happen to be plain columns.
	const std::vector<ibQueryColumnSelect>& GetSelectExprs() const { return m_spec.m_selectExprs; }
	std::shared_ptr<const ibBackendQueryable> GetPrimarySource() const { return m_spec.m_queryable; }

	// Every source LEAF the query reads — the primary From plus every Join / Union branch,
	// in tree order. Access enforcement (RLS) restricts each of them, so the walk must see
	// them all, not just GetPrimarySource(). Fills `sources` (cleared first) and returns
	// whether any were found. (walks the ibQueryNode tree)
	bool GetSources(std::vector<std::shared_ptr<const ibBackendQueryable>>& sources) const;

	// ⭐ WHAT TELLS A ROW OF THIS QUERY FROM ANOTHER, in its own columns — asked by whatever reads it as a table, declared or
	// in memory alike. As its reader says (RowKey); else of a fold what it groups by, of a read of one source that source's
	// key. Of a join or a union nothing: a row of the first source stands there as many times as it is met. Answered with
	// that source's key whatever the query did, a fold of goods and documents had its rows told by the goods alone, and
	// totals by them in a hierarchy kept one document of each (#1033).
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const;
	ibDataQueryBuilder& RowKey(std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns) { m_spec.m_rowKey = std::move(columns); return *this; }

	// ⭐ A SOURCE'S RIGHTS ARE ITS OWN, NOT THE RESULT'S. Laid in the WHERE, the restriction of the joined side of a LEFT
	// JOIN is asked of the row the join made: a company none of whose warehouses its reader may see has NULLs there,
	// meets no condition, and went from the answer with the warehouses. So a source an outer join may fill (IsNullable)
	// is restricted where it is read, before the join; any other in the WHERE, as it was.
	bool IsNullable(const std::shared_ptr<const ibBackendQueryable>& source) const;
	ibDataQueryBuilder& Restrict(const std::shared_ptr<const ibBackendQueryable>& source, const ibQueryPredicatePtr& condition);
	// …and one its reader has no right to, in a read AS ALLOWED: no row of it, and the rows it was joined to stay. False —
	// the refusal is the whole read's: it is not read so, or no outer join fills the source.
	bool LeaveEmpty(const std::shared_ptr<const ibBackendQueryable>& source);
	bool IsAllowed() const { return m_allowed; }   // …and whether it is read AS ALLOWED at all

	// The accumulated WHERE as ONE predicate tree — the .Where(col,op,val) conditions AND-folded with
	// the .Where(tree) predicate (null = no WHERE). Lets a policy OR several roles' restrictions.
	ibQueryPredicatePtr GetWherePredicate() const;

	// RLS `restrict … join …` — attach a SEMI-JOIN restriction (the row passes iff a permitting row EXISTS
	// in the inner). Folded into the WHERE PREDICATE TREE as a payload-carrying leaf — NOT m_conditions —
	// because the write UPDATE / CREATE paths render only m_predicate; the tree rides EVERY WHERE path (read
	// single / co-located / DELETE / UPDATE / CREATE / aggregate) through BuildConditionExpr, so no site can
	// leave a write or a join-query unrestricted. Never a multiplying JOIN, never a separate pre-query.
	void AddSemiJoin(const ibSemiJoinExists& spec) {
		ibQueryCondition c;
		c.m_semiJoin = std::make_shared<ibSemiJoinExists>(spec);
		ibQueryPredicatePtr leaf = ibQueryPredicate::Leaf(c);
		m_spec.m_predicate = m_spec.m_predicate
			? ibQueryPredicate::Compose(ibQueryPredicateKind::And, m_spec.m_predicate, leaf)
			: leaf;
	}
	// …and over a COMPUTED inner (a value table, a set built in memory): EXISTS needs a table the server can scan, so
	// the inner's rows are carried onto THIS builder's connection as a temp table — held by the condition, dropped
	// with the last copy of it — and the semi-join is written over it (`innerKey` its column of that name). False — the
	// engine holds no temp table here (Firebird), nothing was added: the caller joins in memory. Defined by the
	// composer (provider/queryComposer.cpp), which owns the temp tables.
	bool TrySemiJoin(const std::shared_ptr<const ibBackendQueryable>& inner,
	                 const std::shared_ptr<const ibBackendQueryColumn>& outerKey, const ibString& innerKey, ibQueryFilterOp op);


	// The session connection this builder executes on (default ctor pulls it from ibSession::Current) — the one a
	// statement that joins its sources must be written on (CanJoinOn).
	ibDatabaseConnectionHolder* GetHolder() const { return m_spec.m_holder; }

	// Override the RLS policy (the default ctor already pulls it from the session).
	// Pass nullptr for a TRUSTED / internal read that must bypass enforcement — e.g.
	// a policy's own set-computation query (this is what dissolves re-entrancy).
	ibDataQueryBuilder& WithAccessPolicy(const ibAccessPolicy* policy) { m_policy = policy; return *this; }
	// Hold what this read or write touches, in `mode`, until the transaction it runs in ends — a read the values its
	// conditions name, a write each row it writes, a delete each row it deletes. The caller says how; how it is held is
	// the source's provider's (ExecuteLock). Outside a transaction nothing is held: a statement is whole by itself.
	ibDataQueryBuilder& WithLock(ibLockMode mode) { m_spec.m_lock = mode; return *this; }
	// Aggregate-shape introspection — an AGGREGATE subquery (FROM (SELECT …, SUM(x) … GROUP BY …))
	// derives its exposed columns from these: the GROUP BY keys + one synthetic column per aggregate
	// alias; its ComputeRows runs SelectAggregate instead of a plain read. (docs §23 — agg subquery)
	const std::vector<AggregateItem>&                GetAggregates() const { return m_spec.m_aggregates; }
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>>&  GetGroupBy()    const { return m_spec.m_groupBy; }
	// The column itself is a key of the grouping: not the leaf of a walk, which is a column of another row, nor an expression.
	bool IsGroupedBy(const std::shared_ptr<const ibBackendQueryColumn>& col) const;

	// Factory for the opaque build-once cache — the list model owns the result via
	// shared_ptr. Defined in the .cpp where ibRenderedPageCache is complete, so
	// callers never need its layout (header purity).
	static std::shared_ptr<ibRenderedPageCache> NewPageCache();

	// Write terminals — NO arguments: the target row's identity is already in the builder state
	// (the key columns SetValue()'d for INSERT/UPSERT; the Where() conditions for DELETE), and
	// the UPSERT match is the queryable's uniqueness key. Mirrors L2's fluent
	// ibDatabaseQueryBuilder, at the metadata level. False on a DB error.
	//   Insert — INSERT the row from ALL SetValue() assignments (key columns included).
	//   Upsert — INSERT-or-update (the dialect closes the UPSERT spelling); match on the key.
	//   Delete — DELETE the row(s) WHERE the primary key matches (row-key value / key attrs).
	bool Insert() const;
	bool Upsert() const;
	bool Update() const;
	bool Delete() const;
	// A LOCK's keys over the source, held its provider's way (ExecuteLock): what comes back is the caller's, held while
	// its query runs; with WithLock the open transaction keeps them too, to its end. Null: the source holds nothing
	// another session writes (a temporary table). It reads no row: no policy asks.
	std::shared_ptr<void> Lock(const std::vector<ibLockItem>& keys) const;

	// A key-only rewrite that touched no row missed its key — raise. A narrowed one (.Where) may
	// legitimately match nothing and stays quiet. See the body for the case that made this necessary.
	void RaiseIfKeyedRewriteMissed(long affected) const;

	// L3-native write kind — the public surface never names the L2 statement
	// (ibQueryStatement::Kind is translated to this only inside the .cpp).
	enum class WriteKind { Insert, Upsert, Update, Delete };

protected:
	// The policy it holds FOLDED INTO IT — the table stage asked, its roles' row filter in the WHERE — so it holds none
	// after. The step a copy takes as it is made, and only then (ibGuardedDataQueryBuilder, the .cpp): every read written
	// into another statement is one (With, BuildRelation, BuildReadPredicate).
	void FoldPolicy();

private:
	// The ONE point that appends a left-deep JOIN node carrying `on`; the public Join / CrossJoin overloads
	// assemble an ibJoinOn and route here (no per-overload node-building dance).
	ibDataQueryBuilder& JoinNode(const std::shared_ptr<const ibBackendQueryable>& queryable, ibQueryJoinKind kind,
	                             const ibString& alias, const ibJoinOn& on);

	// The read lowering (IR build + anchor binds) lives in the DB provider now
	// (ibDbTableProvider in the .cpp), built from this state per Select. The
	// querybuilder holds only the metadata query; see docs/private/query-language-arc.md §22.
	//
	// ⭐ WHAT THE DOOR ACCUMULATES IS THE SPEC ITSELF. Each terminal hands it to the provider by reference —
	// so the door names no L2 and the provider never reaches into the door. It used to be a view of
	// pointers into fields kept here, rebuilt by every terminal (BuildSpec), and a provider that narrowed
	// one pointed it at locals it had to keep alive beside it.
	ibDataQuerySpec               m_spec;
	const ibAccessPolicy*        m_policy = nullptr; // RLS — pulled from the session in the default ctor; null = no enforcement
	std::vector<ibDerivedAggregate> m_totalDerived; // .AggregateDerived() — the figures made of those
	bool                          m_totalsOverall = false;   // .TotalsOverall() — the level above every dimension
	bool                          m_aggInTotals = false;  // routing flag: .Aggregate → totals set when Totals() active
	bool                          m_allowed     = false;  // .Allowed() — a policy refusal yields an EMPTY read instead of throwing
	// The dot-walk dimensions whose leaf is NOT one field: {dimension column id, alias prefix, leaf}.
	// Stamped onto the result (SetObjectRead) so the snapshot reassembles the value instead of asking
	// for a field that was never projected on its own.
	struct ibDimObjectRead { ibQueryId m_dimColumnId; ibString m_alias; std::shared_ptr<const ibBackendQueryColumn> m_leaf; };
	std::vector<ibDimObjectRead>  m_dimObjectReads;

	// ⚠ ONE EXCEPTION, and it is the NAMED QUERY. A `.With(name, inner)` declaration is a whole door
	// the statement carries, and the provider lowers it into the SAME statement — so it reads that
	// inner door's spec exactly as the outer one was handed. Friendship rather than a public spec:
	// the rule ("the door hands its own spec over, nobody takes one") still holds for everybody else.
	friend class ibDbTableProvider;

	// Columns a later result.Select(mode) drains into its snapshot (Select() list + agg inputs + TotalBy fields).
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> MaterialiseColumns() const;
	// Stamp the materialise-columns + totals config onto a freshly executed result.
	void StampResult(ibDataQueryResult& r) const;

	// ⭐ THE COMPOSER, ONE VERB PER TERMINAL — what a terminal runs with this door's own spec once the policy has let
	// it through. Declared here so the door names no provider; defined in provider/queryComposer.cpp, beside the
	// engine that answers.
	ibDataQueryResult ExecuteRead(const ibReadPageRequest& page) const;
	ibDataQueryResult ExecuteReadCached(const ibReadPageRequest& page, ibRenderedPageCache& cache,
	                                    const ibPageSignature& signature) const;
	ibDataQueryResult ExecuteAggregate() const;
	bool              TryFoldTotalsInDbms(const ibReadPageRequest& page, ibSelectorTree& out, bool& paged) const;
	long              ExecuteWrite(WriteKind kind) const;
};

// An EMPTY selection — a temp table with nothing in it, handed back as an ordinary result.
// The ONE thing L3 vends for a caller that has to answer "there is nothing here" (an ALLOWED
// read whose source the policy closed): building one by hand up there would mean a second
// opinion about what an empty result IS, and there is only room for one.
BACKEND_API [[nodiscard]] ibDataQueryResult ibMakeEmptyQueryResult(const std::shared_ptr<const ibBackendQueryable>& queryable = nullptr);

#endif
