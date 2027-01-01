#ifndef __QUERY_LOWERING_H__
#define __QUERY_LOWERING_H__

// L4 — lowering: AST + parameter values -> the L3 door (ibDataQueryBuilder),
// executed. This is the metadata layer §14 calls for: it resolves metaobject /
// attribute NAMES against activeMetaData into queryables / columns, maps AST verbs
// onto the door, runs it, and returns the selection plus an OUTPUT SCHEMA (what the
// script sees) for the result wrapper. Runs at EXECUTE time (the &parameter values
// must be known), so one parse feeds many executes.
//
// BOTH L4 front-ends lower through here: L4-1 (the text query language — the parser's
// ibQuerySelect AST via Execute / ExecuteTotals) and L4-2 (LINQ push-down — the lambda
// recorder's ibQueryAstExpr via LowerLambdaPredicate / LowerLambdaColumnPath, reusing
// the same builders; bail = empty, the fold falls back to RAM). L5 (the data composer)
// reaches it only THROUGH rendered L4-1 text — never as a third entry.
//
// The executable subset has long outgrown the MVP: full boolean WHERE (OR / IN /
// IS NULL / NOT, predicate tree), JOIN / subquery sources / UNION, register virtual
// tables with source args, dot-walk across projection / WHERE / ORDER / aggregates,
// flat GROUP BY + HAVING, hierarchical TOTALS, TOP, and the optimizer rewrite pass.
// The realized state lives in docs/private/query-language-arc.md §23.4 / §23.8 / §23.9 —
// grow that doc, not this list.
//
// See docs/private/query-language-arc.md §14 / §22 / §23.

#include "core/query/queryAST.h"
#include "dataQueryBuilder.h"   // ibDataQueryResult / ibDataQueryBuilder
#include "queryable.h"          // ibBackendQueryColumn

#include <map>
#include <memory>
#include <vector>

class ibQueryLowering
{
public:
	// ⭐ WHAT A COLUMN IS FOR, said out loud rather than left to be guessed downstream. The lowering
	// KNOWS: a TOTALS dimension is built from `TOTALS BY`, a measure from the aggregate list, and
	// everything else is a plain projected field. A report lays these out in three different ways —
	// dimensions stack into ONE column read down the page, measures get a column each with their
	// numbers to the right, details sit under their group — so a consumer that is handed only names
	// has to re-derive the roles by position or by type, and gets it wrong the first time a query
	// projects a number that is not a measure.
	enum class ibColumnRole {
		Detail,      // a projected field — the ordinary SELECT output
		Dimension,   // a TOTALS BY level, in the order the levels nest
		Measure,     // a TOTALS aggregate — the report's resource
	};

	// One output column the script reads back. A plain / dot-walk / aggregate column
	// is read either by source column (GetValue) or by door alias (GetColumn).
	struct ibQueryOutputColumn
	{
		ibString                    m_name;             // script-visible output name
		// (⚠ AND NO TITLE HERE. What a column is CALLED belongs to the composition, not to the query:
		//  this tier names columns so they can be READ BACK — uniquely, in one word — while a title
		//  is written for a person, may repeat, and is a setting an author edits. It is held in the
		//  composition's own description and answered by ibCompositionOutputInfo::TitleOf.)
		// ⭐ WHICH LEVEL A DIMENSION BELONGS TO — 0 for the first `BY` level, 1 for the next, and -1
		// for anything that is not a dimension.
		//
		// A level may group by SEVERAL fields, so "the n-th dimension column" and "the n-th level"
		// stopped being the same number the day a level could hold two: a printer counting columns
		// put the second field of level 2 where level 3 belonged, and the last level fell off the
		// page entirely. The level is stated here rather than counted there.
		int                         m_level = -1;
		// source column (GetValue) — null when by-alias. Held: a synthetic one (a computed TOTALS measure) the
		// lowering built outlives the door AND the result in this, since the schema travels with the selection.
		std::shared_ptr<const ibBackendQueryColumn> m_col;
		ibString                    m_alias;            // door alias (GetColumn) — dot-walk / aggregate / explicit
		bool                        m_byAlias = false;  // read via GetColumn(alias) vs GetValue(col)

		// ⭐ WHAT THIS COLUMN HOLDS — carried even when the value is read BY ALIAS.
		//
		// The three fields above say HOW to read the value; this one says WHAT it is, and the two are
		// different questions. They were the same field until a temp table proved otherwise: a
		// `SELECT … INTO Tmp` over a JOIN projects every column by alias, so m_col was null, so the
		// snapshot's columns were built with no type at all — and a REFERENCE with no type is not a
		// reference. `Tmp.Supplier.Region` then had nothing to walk into, which is exactly what "the
		// temp table does not inherit the type" looks like from the outside.
		//
		// Empty (no clsids) where a type cannot honestly be given: a computed column, a CASE, a
		// literal. Empty means "unknown", never "no type" — a consumer that needs one asks the value.
		ibTypeDescription           m_type;
		// Non-empty for a dot-walk leaf that is a reference / enum / composite: read via
		// GetColumn(m_objectPrefix, m_col), which reassembles the object from its prefixed field spread
		// (the provider projects it so). Empty => a plain scalar leaf / aggregate / column read by alias.
		ibString                    m_objectPrefix;
		// WHAT IT IS FOR — see ibColumnRole. Detail unless the totals path says otherwise.
		ibColumnRole                m_role = ibColumnRole::Detail;
		// ⭐ WHETHER WHAT IT READS MAY BE SHOWN (feature options) — every column its expression reads,
		// every hop of every walk (IsExprAvailable), and for a star each column it stands for. Its own:
		// `m_col` may be a walk's LEAF, which answers for itself alone, so a nested query, a temp table
		// and the shown columns of a run ask this rather than the column.
		bool                        m_available = true;

		// ⭐ WHAT IT HOLDS, ASKED HERE — not worked out by each reader: m_type where the query states one (a
		// fold's is the fold's — TypeOfFold), else what the column it is read from holds; empty = unknown. A report, a
		// field picker and a temp table's snapshot all ask it. Read off m_col alone, a resource is typed as
		// what it FOLDS — COUNT(Amount) as an amount.
		const ibTypeDescription& GetTypeDesc() const {
			return m_type.IsOk() || m_col == nullptr ? m_type : m_col->GetTypeValueDesc();
		}

		// ⭐ …AND WHAT IT IS IN A BALANCE, ASKED HERE for the same reason: the query's own `ROLE` where it said
		// one (m_roleSaid), else the column it is read from. What publishes this output one level up — a
		// nested query, a declaration — hands it on, so totals over it fold a balance as one.
		bool          m_roleSaid    = false;
		ibBalanceRole m_balanceRole = ibBalanceRole::None;
		int           m_periodRank  = 0;   // a PERIOD's seniority, when the ROLE said one
		ibBalanceRole GetBalanceRole() const {
			return m_roleSaid || m_col == nullptr ? m_balanceRole : m_col->GetBalanceRole();
		}
		int GetPeriodRank() const {
			return m_roleSaid || m_col == nullptr ? m_periodRank : m_col->GetPeriodRank();
		}
	};

	// Resolve + build + run. Fills outSchema (in projection order). Throws
	// ibBackendException on a resolution failure, a missing &parameter, or an
	// unsupported construct (with the AST source span). Returns the move-only selection.
	static ibDataQueryResult Execute(const ibQuerySelect& ast,
	                                 const std::map<ibString, ibValue>& params,
	                                 std::vector<ibQueryOutputColumn>& outSchema);

	// RESOLVE THE NAMES, RUN NOTHING. Parsing this language cannot tell a field that exists from one
	// that does not — `DataVersionPredefinedName` is a perfectly legal identifier — because names are
	// resolved against metadata HERE, at execution. So "the query parses" and "the query is sound"
	// are two different statements, and a constructor that reports the first as the second lies
	// quietly until the query is run.
	//
	// This asks the SAME resolver the execution uses (ResolvePath / ResolveColumnSingle) and throws
	// the SAME ibBackendException it would ("unknown attribute 'X'", "ambiguous attribute 'X'"), so
	// there is no second opinion here about what a valid name is.
	//
	// ⚠ It NEVER reports a false error. A source it cannot resolve without running (a package's temp
	// table, a nested query) makes the columns of THAT select unverifiable, and unverifiable is
	// silence — the check descends into the nested query on its own terms instead. A wrong "field not
	// found" would be worse than the gap it closes.
	// BACKEND_API on the method, not the class: this is the first member reached from OUTSIDE the
	// backend DLL (the constructor's verdict line), and exporting the whole class would drag its
	// nested ibQueryPackageResult — a move-only type holding unique_ptr — across the boundary for nothing.
	BACKEND_API static void CheckNames(const ibQueryPackage& package,
	                                   const std::map<ibString, ibValue>& params);

	// DROP WHAT NO LONGER RESOLVES, and answer how much went. The other half of the same idea: a
	// path is not chased down and deleted when its table is removed — removal simply BREAKS it, and
	// this pass, run whenever the query is refreshed, does not reach it and takes it out.
	//
	// One rule driven by RESOLUTION covers every way a path can break: a table removed, an attribute
	// renamed in the application, a metaobject deleted, a temp table no longer made. A cleanup
	// hung off the delete button covers exactly one of them.
	//
	// ⚠ Same promise as CheckNames: what cannot be VERIFIED is never touched. A select whose source
	// cannot be resolved without running (a package temp table, a nested query) is left whole.
	BACKEND_API static int PruneUnresolved(ibQueryPackage& package,
	                                       const std::map<ibString, ibValue>& params);

	// WHICH PROJECTIONS THIS QUERY STILL HAS TO GROUP BY — the ONE door for "can this be grouped".
	//
	// Once a query groups (a GROUP BY, or an aggregate anywhere in the projection list) every
	// projected column must be a group key or live inside an aggregate. Returns the ones that are
	// neither, as the AST nodes they are; EMPTY when the query does not group at all, when it is
	// already sound, or when it cannot be verified without running.
	//
	// ⚠ ONE DOOR, TWO READINGS, and that is the point of it being here rather than in a dialog:
	//   * CheckNames READS IT AS A REFUSAL — the query is wrong, and it says which field;
	//   * a host that ASSEMBLES a query reads it as the work still to do — the constructor appends
	//     exactly these when the author groups by one field of several.
	// Written twice, the two would drift, and the drift would be a window that offers a query its
	// own engine then rejects.
	//
	// Why refuse at all, rather than let the database complain: the aggregate terminal builds its
	// SELECT list from the group keys and the aggregates ALONE, so a column that is neither never
	// reaches the database. The schema still declares it, and the caller gets a column with no
	// values and nothing said.
	//
	// Matching is on the RESOLVED leaf, not on the text: `Products.Code` and `Code` are one column
	// when one table owns it.
	BACKEND_API static std::vector<ibQueryAstExprPtr> UngroupedProjections(
		const ibQuerySelect& ast, const std::map<ibString, ibValue>& params);

	// (Its mirror — the columns the query already FOLDS — needs no sources, so it is the core's:
	//  ibQueryAggregatedColumns, queryRewrite.h. CheckNames reads it as a refusal, a host as "do not
	//  offer this one".)

	// WHAT COLUMNS DOES THIS QUERY PRODUCE — resolved, and NOT RUN.
	//
	// The third question in the same family. `CheckNames` asks whether the names resolve,
	// `PruneUnresolved` drops the ones that stopped, and this one hands back what is left: the output
	// schema, in projection order, exactly as `Execute` would fill it.
	//
	// It matters because a query is a SOURCE before it is a result. A dynamic list over an author's
	// query has to offer those columns in its filters, its sorts, its grouping and its column
	// chooser — and offering them by running the query would mean reading the table to find out what
	// the table is called. The schema is decided by the BUILD, not by the read: the door is populated
	// (which is where names become columns) and then simply not asked for rows.
	//
	// A UNION is described by its FIRST branch, which is not an approximation: the lowering lines the
	// branches up BY NAME, so the first branch names the result. Describing it that way also avoids
	// materialising the others, which is what running the union would do.
	//
	// TOTALS is described by its DETAIL — the clause is set aside and the select underneath answers.
	// The levels of a totals tree are made at the FOLD, and they are not what this is asked for: a
	// host asks "which fields does this query put in front of me", and those are the fields a filter,
	// a sort or a grouping can name.
	//
	// Throws exactly what Execute throws, with the same words and the same source span — so a host
	// showing the query's fields and a host running it cannot disagree about whether it is sound.
	BACKEND_API static void DescribeOutput(const ibQuerySelect& ast,
	                                       const std::map<ibString, ibValue>& params,
	                                       std::vector<ibQueryOutputColumn>& outSchema);

	// …AND OF A PACKAGE: its last statement's, over the tables the ones before it would make — each stands with its columns
	// and no rows, a LOCK holds nothing, a LINK removes nothing. A package whose last word is no selection has no outputs.
	BACKEND_API static void DescribeOutput(const ibQueryPackage& package,
	                                       const std::map<ibString, ibValue>& params,
	                                       std::vector<ibQueryOutputColumn>& outSchema);

	// === A PACKAGE — several statements as ONE trip (docs/private/query-constructor.md §5) ===
	//
	// One entry per statement, IN WRITTEN ORDER, and the array is deliberately
	// HETEROGENEOUS by position, because the statements are:
	//
	//   * a plain select      -> m_result + m_schema (its table)
	//   * a select INTO temp  -> m_rowCount (there is no table to hand back — it went into the
	//                            temp, and the following statements select FROM that name)
	//   * a DROP              -> nothing but the fact that it ran
	//   * a LINK / a LOCK     -> m_result: one row, `Count` — the rows it removed / the keys it holds
	//
	// The temp tables live for the WHOLE package (not one execution, as a single query's scope
	// does): that is what lets statement 3 read what statement 2 left, and it is why DROP exists
	// — releasing early inside a long package has to be sayable rather than left to scope.
	struct ibQueryPackageResult
	{
		// ONTO <name> — what this statement called its result. Empty for the ordinary unnamed one.
		// It is the whole reason ONTO exists: a caller asks for "Sales" instead of "the third
		// statement", and a position is exactly the thing that changes when somebody inserts a
		// statement above it.
		ibString m_name;
		ibString m_intoTemp;                                 // non-empty: this statement materialised that temp table
		ibString m_dropTemp;                                 // non-empty: this statement released that temp table
		long     m_rowCount = -1;                            // rows materialised by an INTO statement (-1 = not one)
		bool     m_hasTotals = false;                        // the statement had a TOTALS clause (the result folds)
		// ⛔ THERE IS NO "FINAL" RESULT ANY MORE, and the flag that marked one is gone with it. The
		// package's LINKS used to be assembled into an extra query appended here — a result standing
		// at a position nobody wrote, in an array whose contract is one entry per statement, while the
		// selections it related stayed untouched beside it. A LINK is a STATEMENT now: it reconciles
		// the two named selections IN PLACE and answers with the number of rows it removed.
		std::unique_ptr<ibDataQueryResult> m_result;         // the table of a plain select (null otherwise)
		std::vector<ibQueryOutputColumn>          m_schema;         // its output columns, in projection order

		// ⭐⭐ WHO KEEPS THE TEMP TABLES ALIVE WHILE THIS RESULT IS READ. A package's own store used to
		// be a LOCAL of ExecutePackage, on the reasoning that "a temp table nobody is keeping dies
		// with the call" — true of the TABLES and false of the ROWS: the result and its schema point
		// straight at that store's columns, and a script reads them long after the call returned.
		//
		// 🛑 So `SELECT … INTO T …; SELECT … FROM T` CRASHED the process on the first field read —
		// `ibRamTableResultSource::Value` on a column at 0xdddddddd, the Debug CRT's freed-memory fill
		// (dump 2026-09-04). Not an error, not an empty value: a dead process.
		//
		// The fix is the one this engine already settled on for the query skeleton: OWNERSHIP, not
		// tracking — everyone who reads it holds a share, and the last one out takes it with them
		// (docs, and the note beside ibDataQueryResult's own source share). Null when a caller's
		// TempDataManager owns the store instead; then IT is the keeper and nothing here need be.
		std::shared_ptr<class ibQueryTempDataStore> m_temps;
	};

	// Run every statement of `package` in order and return the results by position. Throws
	// exactly as Execute does — a package fails at the statement that failed, with that
	// statement's own message.
	//
	// `store` — WHO KEEPS THE TEMP TABLES AND THE LOCKS ALIVE. Null: this package owns the tables for
	// its own run and they die with the call; its locks are the transaction's, to its end. Non-null (a
	// script's `TempDataManager`): both outlive it, so a LATER query attached to the same store reads
	// what this one left and is read under what it locked — the manager alone holds a lock, past the
	// transaction, until it is closed or gone. Same mechanism, different holder — which is the whole
	// difference between "a batch" and "a set of tables and locks I am keeping".
	BACKEND_API static std::vector<ibQueryPackageResult> ExecutePackage(const ibQueryPackage& package,
	                                                             const std::map<ibString, ibValue>& params,
	                                                             class ibQueryTempDataStore* store = nullptr);

	// ⭐⭐ A PACKAGE AS ITS LAST STATEMENT READS IT (docs/private/query-builder.md § 4.2) — its reader's filter put where
	// the fields come from (ibQuerySelect::m_filter), each table and each named result it stands on made under the
	// conditions its readers put on it (ibQueryRewrite::PassConditionsDown), and a table without the outputs none of them
	// names. The answer is the same; what is read for it is not. For the COMPOSER, whose results nobody else sees: a
	// script is told a table's row count and handed a named result's rows.
	BACKEND_API static ibQueryPackage NarrowPackage(const ibQueryPackage& package,
	                                                const std::map<ibString, ibValue>& params);

	// ⭐⭐ RUN WHAT PREPARES, AND ONLY THAT — every `INTO` statement of this package, in order, into
	// `store`. Nothing else is executed and nothing is returned.
	//
	// It exists for the COMPOSER, which does not run a package: it lowers ONE statement (its own,
	// carrying the settings) and needs whatever the statements before it MAKE to be there when it
	// does. A named result (`ONTO`) needs no run at all — the lowering declares it to the server —
	// but a temp table is rows, and rows have to be drained before anybody can read them.
	//
	// `sources` — the registry an ibTempSourceScope is already installed over. Each table is added
	// to it as it is made (and a DROP takes one back out), so the statement after sees it, which is
	// the batch contract. The caller opens the scope; this fills it.
	BACKEND_API static void PreparePackage(const ibQueryPackage& package,
	                                       const std::map<ibString, ibValue>& params,
	                                       class ibQueryTempDataStore& store,
	                                       std::map<ibString, std::shared_ptr<const ibBackendQueryable>>& sources);

	// The PAGED read — the same lowering with an external page ENVELOPE (anchor /
	// direction / count) threaded into the door's terminal. This is how a paged
	// consumer (the L5 list driver) cursors a query WITHOUT any grammar change; a
	// `TOP n` in the text still caps the page (the smaller count wins). The envelope
	// applies to the plain SELECT path only — an aggregate / UNION read ignores it
	// (no row cursor to anchor).
	static ibDataQueryResult Execute(const ibQuerySelect& ast,
	                                 const std::map<ibString, ibValue>& params,
	                                 std::vector<ibQueryOutputColumn>& outSchema,
	                                 const ibReadPageRequest& page);

	// The paged read WITH the build-once page cache (Lever 1, docs §20): the door
	// reuses the rendered SQL keyed by `signature`, rebinding only the anchor.
	// The caller owns the cache and the signature (it must capture every
	// SQL-determining input — the L5 composer signs its rendered text + params).
	static ibDataQueryResult Execute(const ibQuerySelect& ast,
	                                 const std::map<ibString, ibValue>& params,
	                                 std::vector<ibQueryOutputColumn>& outSchema,
	                                 const ibReadPageRequest& page,
	                                 ibRenderedPageCache& cache, const ibPageSignature& signature);

private:
	// `cache` and `signature` go together: both null for a read that is not cached.
	static ibDataQueryResult ExecuteImpl(const ibQuerySelect& ast,
	                                     const std::map<ibString, ibValue>& params,
	                                     std::vector<ibQueryOutputColumn>& outSchema,
	                                     const ibReadPageRequest& page,
	                                     ibRenderedPageCache* cache, const ibPageSignature* signature);

	// A SELECT WITH NO TABLE — `SELECT 1`, `SELECT &Param`. One row carrying the projected values,
	// built without opening the door at all: there is no source to open it on. A COLUMN in such a
	// query is refused with what is actually wrong ("this query reads no table"), not with "unknown
	// attribute" — the name is not unknown, there is nowhere to read it from.
	static ibDataQueryResult ExecuteSourceless(const ibQuerySelect& ast,
	                                           const std::map<ibString, ibValue>& params,
	                                           std::vector<ibQueryOutputColumn>& outSchema);

public:

	// ⭐ HOW A TOTALS READ CAME BACK — ExecuteTotals' answer to a paged list: whether the level it drills is all there
	// (a page past it is windowed out of it) or a page of its groups (the next is read on by its anchor).
	enum class ibTotalsRead {
		Fold,        // the level whole — whoever folded it, every group of it
		GroupPage,   // …one page of its groups, cut by the anchor and the count asked for
	};

	// Hierarchical TOTALS read — builds the door's Totals()/TotalBy()/aggregates and runs ONE read,
	// returning the result with the totals config STAMPED (the runtime's QueryResult.Select() folds it
	// into a grouped selection — ByGroupsHierarchy — no second query). Fills outSchema (dimension +
	// aggregate columns, in order) for Field / property lookup. Single source. (§22.1b)
	// `page` + `outRead`: a list drilling ONE level hands its page to the fold in the DBMS — the provider's GROUP BY
	// reads that page of the level's groups where it pages the shape (one plain field, no BY PERIODS, no hierarchy,
	// no measure the fold keeps in memory) and *outRead says so; the tree comes back as any fold's, the page its only
	// groups. Otherwise the level whole (docs: group-level paging). Defaults keep every non-paged / report /
	// multi-level caller on the whole fold.
	// ⭐ `withDetails` — HANG THE ROWS UNDER THE LAST LEVEL (the detail records). It is asked of the
	// READ rather than written in the query, because it is not about what to compute: the same
	// TOTALS query feeds a list that wants headings only and a report that prints every row under
	// them. Two things follow from it and nothing else does — the config gets one more level with NO
	// FIELDS (which is what the fold reads as "the rows themselves"), and the server-side fold is
	// refused, since `GROUP BY ROLLUP` returns aggregated rows and no detail to hang.
	// ⭐ `layout` — HOW THE CALLER IS LAYING THE LEVELS OUT (ibTotalsLayout): how many read down the
	// page, whether anything reads across it, and which way the records read. Everything past the
	// row levels is stamped as a column level (ibTotalsAxis) — which is what lets the fold hang the
	// cells under EVERY row heading instead of under the deepest one alone. Asked of the READ for
	// the same reason `withDetails` is: the text of a cross-table is an ordinary TOTALS whose keys
	// were written rows-first, and the shape belongs to whoever is laying it out.
	static ibDataQueryResult ExecuteTotals(const ibQuerySelect& ast,
	                                       const std::map<ibString, ibValue>& params,
	                                       std::vector<ibQueryOutputColumn>& outSchema,
	                                       const ibReadPageRequest& page = ibReadPageRequest{},
	                                       ibTotalsRead* outRead = nullptr,
	                                       bool withDetails = false,
	                                       const ibTotalsLayout& layout = ibTotalsLayout{});

	// === L4-2 (LINQ pushdown) — recorded-lambda lowering against ONE source ===
	// The lambda recorder (compiler/lambdaQueryAST.*) emits the same
	// ibQueryAstExpr the text parser does; these wrap the file-local builders so
	// the Queryable fold reuses them verbatim. `captured` maps the lambda's
	// captured outer locals (Param nodes) to their values — the &parameter
	// analogy. Both return EMPTY (null / {}) instead of throwing on anything
	// untranslatable: the fold then falls back to RAM (bail-out, not an error).
	// BACKEND_API: exported so the L4-2 lowering is unit-testable across the DLL (like the
	// ibDbTableProvider::Can* gates) — see tests/test_queryLINQExec.cpp.
	static BACKEND_API ibQueryPredicatePtr LowerLambdaPredicate(const std::shared_ptr<const ibBackendQueryable>& source,
	                                                const ibQueryAstExpr& expr,
	                                                const std::map<ibString, ibValue>& captured);
	// A pure column / dot-walk path lambda body (OrderBy / aggregate selectors).
	static std::vector<std::shared_ptr<const ibBackendQueryColumn>> LowerLambdaColumnPath(
	                                                const std::shared_ptr<const ibBackendQueryable>& source,
	                                                const ibQueryAstExpr& expr);
	// A computed (arithmetic / CASE) projection lambda body (x => x.A * 2, x => IIF(c, a, b)) —
	// lowered to a server-side output-column expr, read back by its alias. Returns null for a plain
	// column / dot-walk path / structure / chained projection (the caller handles those / falls to RAM).
	static BACKEND_API ibQueryColumnExprPtr LowerLambdaColumnExpr(
	                                                const std::shared_ptr<const ibBackendQueryable>& source,
	                                                const ibQueryAstExpr& expr,
	                                                const std::map<ibString, ibValue>& captured);
};

// ⭐⭐ A WALK NARROWED BY CAST. `CAST(Analytics AS Catalog.Goods).Description` walks into the goods and
// nowhere else: a counterparty in the same slot answers NULL, not its own description. The narrowing
// is carried by the walk itself — the field reached on the named type stands in the path as a column
// that knows the type (CastLeaf) — so every road that walks a path reads it where it forks, the lowering
// that resolves the path and the provider that writes it alike:
//   · CastTarget — the type a CAST named for the walk that continues with `next` (null: an ordinary walk);
//   · WalkEnters — may a reference with several types be walked into `target` on its way to `next`.
// The column answers every other question as the field it stands for, its id included, so a row filed
// under it and a projection reading it cannot tell the two apart. Words of the language, not of a base —
// defined in the lowering (queryLowering.cpp), beside the other scopes of one query.
std::shared_ptr<const ibBackendQueryColumn> CastLeaf(const std::shared_ptr<const ibBackendQueryable>& target,
                                                     const std::shared_ptr<const ibBackendQueryColumn>& leaf);
std::shared_ptr<const ibBackendQueryable>   CastTarget(const std::shared_ptr<const ibBackendQueryColumn>& next);
// …and the field an ordinary walk through several types ends on: `leaf`, holding the types of all the `ends` it may be read
// from (`leaf` itself when it holds them already).
std::shared_ptr<const ibBackendQueryColumn> WalkLeaf(const std::shared_ptr<const ibBackendQueryColumn>& leaf,
                                                     const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& ends);
bool                                        WalkEnters(const std::shared_ptr<const ibBackendQueryable>& target,
                                                       const std::shared_ptr<const ibBackendQueryColumn>& next);

// ⭐⭐ CAN AN ENGINE BE ASKED FOR THIS AT ALL? — one question, asked of the finished expression. Two kinds cannot be
// written into SQL, and for the same reason rather than two: they are not readings of a stored field. `ValueAsk` puts a
// question to the VALUE (what it shows, what type it is — answered by the metatype, off the loaded object); `OutputRef`
// reads a figure that does not exist until a fold has run. Asked of the whole tree: `ISNULL(PRESENTATION(x), "-")` is
// our side even though ISNULL is not. An output so made is answered over the row that came back (SetComputedOverRow), a
// condition over its source's rows in a base in memory (ibQueryComposer::OverMemorySpace) — whatever the source is.
bool                                        ExprIsAnsweredHere(const ibQueryColumnExprPtr& e);

// ==========================================================================
// ⭐⭐ A TYPE, AS A VALUE — made and read WITHOUT naming the class that carries one.
//
// `TYPE(Catalog.Goods)`, `VALUETYPE(x)`, a type handed in through a parameter: three spellings of one
// thing — an ordinary value whose content is a type. The lowering has to MAKE one (a name written in
// a query) and the evaluator has to READ the clsid back out (a value that came home), and neither may
// name `ibValueType`: it lives in the runtime's value zoo, and a query tier that reaches in there has
// stopped being metadata-blind.
//
// 🛑 I reached in — `#include "backend/system/value/valueType.h"` in the lowering AND in the provider
// (Max, 2026-09-06, pointing at the line). And then put the doors in `typeDescription.h`, which is a
// narrow header a great many things include: closing a leak by widening a wall.
//
// DECLARED HERE, DEFINED BY THE DATABASE PROVIDER (dbTableProvider.cpp) — the face declares, the kitchen
// defines (2026-11-17). They stood in the provider's header, which made the lowering include the kitchen for
// them; here they sit beside the other words of a CAST, in the header the lowering, the composer and the
// provider all include.
//
// `ibTypeValueClsid` answers FALSE for a value that is not a type — a legitimate answer, and the one
// a query needs when the other side of a comparison turns out to be a number.
// ==========================================================================
BACKEND_API ibValue ibTypeValueOf(const ibClassId& clsid);
BACKEND_API ibValue ibTypeValueByName(const ibString& typeName);
BACKEND_API bool    ibTypeValueClsid(const ibValue& value, ibClassId& outClsid);

// ⭐ A VALUE AS A TYPE — what `CAST(x AS …)` answers, through the same door for the same reason. A primitive is
// CONVERTED as a typed field converts what is written into it (AdjustValue: `Number(15, 2)` rounds, `String(10)`
// cuts); a reference is NARROWED — it is of the type named or it is NULL, never an empty reference nobody wrote.
BACKEND_API ibValue ibValueAsType(const ibValue& value, const ibTypeDescription& type);

// ⭐ …AND A CONDITION THAT ASKS A FIELD ITS TYPE: `VALUETYPE(x) = TYPE(T)`, or `<>`. Unlike every other question put to a
// value it has SQL — the field's stored tag, or `_RTRef` for a reference — so the statement asks it where the field is.
// The field it tests, and the type in `type`; null for any other condition.
BACKEND_API std::shared_ptr<const ibBackendQueryColumn> ibTypeTestOf(const ibQueryCondition& c, ibClassId& type);

// ⭐ THE FIELDS A CAST NARROWED, KEPT FOR ONE QUERY. CastLeaf makes a (table, field) pair's column once in the open
// scope and hands the same one on every later ask, so a walk named twice in one query — grouped by and sorted by —
// is one column, and the paths compare as one. Every door of the lowering opens it (ibQueryLowering); a door
// reached from inside another joins the scope already open, and the leaves go with the outermost one — from then
// on they are held by whatever the query built of them. Outside a scope a leaf is made fresh on every ask.
//
// 🛑 It was a static map under a mutex, keyed by the table's ADDRESS and kept for the life of the process: a new
// table born at a dead one's address got a leaf whose target dangled, and keyed by the share instead it would
// have held every table it ever saw.
class ibCastLeafScope
{
public:
	ibCastLeafScope();
	~ibCastLeafScope();

	ibCastLeafScope(const ibCastLeafScope&) = delete;
	ibCastLeafScope& operator=(const ibCastLeafScope&) = delete;

private:
	friend std::shared_ptr<const ibBackendQueryColumn> CastLeaf(const std::shared_ptr<const ibBackendQueryable>& target,
	                                                            const std::shared_ptr<const ibBackendQueryColumn>& leaf);   // reads and fills the open scope's leaves
	friend std::shared_ptr<const ibBackendQueryColumn> WalkLeaf(const std::shared_ptr<const ibBackendQueryColumn>& leaf,
	                                                            const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& ends);

	std::map<std::pair<std::shared_ptr<const ibBackendQueryable>, std::shared_ptr<const ibBackendQueryColumn>>,
	         std::shared_ptr<const ibBackendQueryColumn>> m_leaves;
	std::map<std::pair<std::shared_ptr<const ibBackendQueryColumn>, std::vector<ibClassId>>,
	         std::shared_ptr<const ibBackendQueryColumn>> m_ends;   // …and the ones a walk of several types ends on (WalkLeaf)
	bool                                                    m_outermost = false;
};

#endif
