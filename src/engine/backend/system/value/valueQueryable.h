#ifndef __VALUE_QUERYABLE_H__
#define __VALUE_QUERYABLE_H__

// L4-2 — ibValueQueryable (script "Queryable"): a DATA SOURCE as a script value.
//
// Vended by the `Data` global (Data.Catalogs.Goods — see
// moduleManager/moduleManagerDataUnit.cpp); never constructed with New. Wraps the
// metaobject's ibBackendQueryable — the SAME object the text query language reads
// through, so the script surface and `FROM Catalogs.X` are one world by
// construction.
//
// LINQ speaks to it — the pipeline verbs it NAMES for the editor (ibBindLinqMethods below, shared with the
// RAM tail), the LINQ dispatch (DispatchLinqMethod override) and the iteration protocol (CreateIterator —
// what Foreach uses). Its only other members are THE TABLES THAT LIVE IN IT, found when it is made: a
// register's virtual tables (`.Balance`, `.Turnovers(Begin, End)` — a property, and a method taking the
// arguments a query gives them), a document's tabular sections (`.Goods`), each a Queryable of its own:
//
//   - a TRANSLATABLE pipeline op FOLDS into the accumulated L3 door builder and
//     returns a NEW Queryable (the chain is lazy):
//       Where(λ)  — the lambda's recorded AST (compiler/lambdaQueryAST.*)
//                   lowers to a predicate tree; captured outer locals resolve
//                   BY NAME from the lambda's captured frames AT FOLD TIME;
//       OrderBy / OrderByDescending(λ) — a pure member-path selector;
//       Take(n)   — the row limit;
//   - a TERMINAL executes through the door: Count / Any (server-side
//     aggregate), First / FirstOrDefault (page of 1), ToArray (stream rows as
//     row-reference objects);
//   - ANYTHING untranslatable (no recorded AST, an unresolvable capture, any
//     other op) MATERIALISES the accumulated query into an Array of references
//     and re-dispatches the op there — the RAM floor, always correct;
//   - Foreach streams the selection row by row (references), no Array built.
//
// LAZY BY CONTRACT: holding the value reads nothing; the debugger / watch shows
// a DESCRIPTION (GetString = "Queryable(Catalogs.X | Where, Take 20)"), never
// data — no implicit execution from looking at the value.
//
// Row identity: sources with a single-reference primary key (catalogs /
// documents / charts / enums) stream their rows AS REFERENCE OBJECTS. Sources
// without one (registers / Data.From collections) stream rows as STRUCTURES
// of their columns — same chain, different row shape.
//
// Data.From(table) wraps an in-memory value table through ibTempTableQueryable. The
// wrapper and a metaobject's own table are held alike (m_queryable) — every chain link
// shares the one reading.
//
// See docs/private/query-language-arc.md §23.5 (L4-2) and the naming canon notes.

#include "backend/compiler/value.h"
#include "backend/query/dataQueryBuilder.h"   // ibDataQueryBuilder (accumulated, by value)

#include <memory>

class ibBackendQueryable;
class ibQueryableSourceDescriptor;
enum class ibQueryLockModeAst;   // core/query/queryAST.h — the block's `lock` and the query's LOCK hold alike

// ⭐⭐ THE PIPELINE SURFACE, DECLARED ONCE FOR BOTH VENDORS OF IT. A LINQ chain has two carriers —
// this one (a DB-backed source and every fold over it) and `ibValueQuery` (the RAM pipeline tail in
// procUnitLINQ.cpp) — and only the second one used to name its operations, so `q.Where(…).` offered
// the full list while `Data.Catalogs.Goods.` offered NOTHING. Same verbs, same dispatch, two answers:
// the second road, not a missing feature. It lives in this header because it is the one both
// carriers already include.
//
// Name and help only, and no dispatch number: a pipeline op is invoked through OPER_CALL_LINQ by
// ENUM ID off the operand, never through CallAsFunc — a method number here would be a promise
// neither value keeps. The list comes from the same table the emitter resolves against, so a new op
// appears here by itself.
inline void ibBindLinqMethods(ibValue::ibMemberTable& helper, const ibValue*)
{
	for (const ibValue::ibLinqMethodInfo& info : ibValue::GetLinqMethodTable())
		helper.AppendFunc(ibString(info.name), ibString(info.helper));
}

class BACKEND_API ibValueQueryable : public ibValueDynamicMembers
{
	enum helperAlias {
		eTable   // a table living in this one; its data is its position in m_children
	};

	std::shared_ptr<const ibBackendQueryable>   m_queryable;
	ibString                                    m_sourceName;   // "Catalog.Goods", as a query names it — watch, diagnostics, `lock`
	// The tables living in this one — the sources whose owner it is (GetOwnerQueryable): a register's `Balance`,
	// a document's `Goods`. Found by the constructor; a chain link has none.
	std::vector<ibQueryableSourceDescriptor*>   m_children;
	ibDataQueryBuilder                          m_builder;      // accumulated door verbs (From set at vend)
	long                                        m_take = 0;     // Take(n) — page limit at execute (0 = all)
	// Select(x => x.Field) — a single-column SCALAR projection: the read yields THIS column's
	// value per row instead of the whole row. null = full row (reference / structure).
	// A plain column reads by pointer (m_projectCol); a DOT-WALK leaf (x => x.Ref.Field) is
	// projected onto the builder as SelectPath(...) AS m_projectAlias and read back by that name.
	std::shared_ptr<const ibBackendQueryColumn> m_projectCol;
	ibString                                    m_projectAlias;
	std::vector<ibString>                       m_ops;          // folded-op labels — the watch string only

	// The pipeline verbs, then a property per table in m_children — and a method beside it for one taking arguments.
	void FillMembers(ibMemberTable& helper) const;

	// Fresh chain link: same source, the caller mutates the copy's builder/take.
	ibValueQueryable* CloneLink() const;

	// The row-reference column (single-key sources) — null for registers / constants.
	std::shared_ptr<const ibBackendQueryColumn> RowReferenceColumn() const;

	// Execute the accumulated query (honouring m_take) — the implicit execution
	// every terminal / iteration funnels through.
	ibDataQueryResult ExecuteAccumulated() const;

	// The RAM floor: materialise into an Array of references and re-dispatch.
	// ⭐⭐ THE ONE DOOR TO THE RAM FLOOR — and it now takes the REASON. Five call sites reach it, each
	// for a different cause, and until now all five were silent: the step simply stopped being a
	// server-side query and started streaming every row, with nothing anywhere saying so. `why` is
	// said by the caller because only the caller knows; it is REPORTED here, once, because that is
	// the one place every fallback passes through.
	void MaterialiseThenRam(ibLinqMethod method, ibValue& ret, ibValue** args, long n,
		const ibChar* why);

	// L4-2 JOIN push-down: when the inner argument is ALSO a queryable and the two key
	// selectors each lower to one column, build the JOIN on the L3 door and run the
	// (outer, inner) result-selector in RAM over the reconstructed rows. The door decides
	// HOW the join runs — one server-side SELECT (DB ⋈ DB), or, with a computed side (e.g.
	// Data.From), one statement of a base in memory the sides are copied into — both
	// transparent here. Each side's row is reconstructed to match the RAM
	// path's shape: a reference object for a single-reference-keyed source (catalog /
	// document), a structure of columns otherwise (register / Data.From) — so no single-PK
	// requirement. Returns true when it handled the op; false on anything outside the slice
	// (the caller then falls to MaterialiseThenRam — the RAM floor / ibValueJoinState,
	// always correct). Unifies the two LINQ join paths from the queryable side without
	// removing the RAM fallback. (docs/private/query-language-arc.md)
	bool JoinPushDown(ibValue& ret, ibValue** args, long n);

public:
	ibValueQueryable() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE) { m_members.Bind(this, &ibValueQueryable::FillMembers); }
	// A metaobject's table or Data.From's wrapper — held, so it lives while the last chain link does.
	ibValueQueryable(const std::shared_ptr<const ibBackendQueryable>& queryable, const ibString& sourceName);

	std::shared_ptr<const ibBackendQueryable> GetQueryable()  const { return m_queryable; }
	const ibString&                           GetSourceName() const { return m_sourceName; }

	// RLS semi-join — the inner's ACCUMULATED WHERE (its own .Where() folds, incl. dot-walk + captured
	// runtime Params). Lets `restrict s in Source join a in Data.Registers.X.Where(…) on …` render as a
	// correlated EXISTS that carries the inner register's conditions (see valueQueryable.cpp Join). The base
	// table is GetQueryable(); the correlation keys come from the ON.
	ibQueryPredicatePtr GetWherePredicate() const { return m_builder.GetWherePredicate(); }

	// SINGLE source (just From + Where — no folded Join / Union)? The RLS register-direct semi-join fast path
	// (GetQueryable() + GetWherePredicate()) captures ONLY the primary + its Where — a MULTI-source inner's
	// own Join/Union is NOT in GetWherePredicate, so dropping to that path would WEAKEN the restriction (a
	// leak). A multi-source inner must go the full-subquery / temp path instead. (GetSources walks the tree.)
	bool IsSingleSource() const {
		std::vector<std::shared_ptr<const ibBackendQueryable>> s;
		m_builder.GetSources(s);
		return s.size() <= 1;
	}

	// RLS — present this queryable's ACCUMULATED chain (From / Join / Where) as an ibBackendQueryable
	// SOURCE (a subquery over the restricted rows). A role's restriction (From(source).Join(ACL).Where(…))
	// is grafted by making the query read FROM this — it carries ALL the source's columns, so the
	// downstream query needs no key. Owns the wrapped builder.
	std::shared_ptr<const ibBackendQueryable> AsSource() const;

	// L4-2 JOIN unification (Layer 2) — the RAM-side entry. When `.Join()` is dispatched
	// on a NON-queryable receiver (a value table) but the inner argument IS a real DB
	// queryable, wrap the receiver as a computed leaf and run it through JoinPushDown (the
	// composer reads both into a base in memory, the table only for the keys the receiver
	// holds). Returns
	// true when handled; false -> the caller stays on the RAM hash-join (ibValueJoinState),
	// always correct. Called from the base LINQ dispatch (procUnitLINQ.cpp, case Join), so
	// BOTH receiver kinds (queryable / RAM table) reach the one L3 join executor.
	static bool TryJoinThroughL3(ibValue& receiver, ibValue& ret, ibValue** args, long n);

	virtual bool IsEmpty() const override { return m_queryable == nullptr; }

	// Watch-safe: a DESCRIPTION of the source + folded ops, never the data.
	virtual ibString GetString() const override;

	// The single consumer surface — LINQ ops fold / execute (see the header note).
	virtual void DispatchLinqMethod(ibLinqMethod method, ibValue& ret,
	                                ibValue** args, long n) override;

	// A table living in this one — read whole as a property, or with its arguments as a method.
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	// ⭐⭐ TAKE THE LOOP'S PREDICATE, IF YOU CAN RUN IT. A chain compiled as a loop (compileCode.cpp)
	// would otherwise stream every row here to filter it in the client; this is the instruction that
	// keeps the filter on the server without the chain having to build state objects for it.
	//
	// The tree is READ off the instructions of the loop itself — the same def-use walk the caret
	// answer uses (lambdaQueryAST.h, ibBuildQueryAstFromRange) — so nothing is stored, serialised or
	// versioned for it. `from`/`to` bound the predicate, `rowSlot` says which cell the row arrives
	// in, `resultSlot` which cell its answer lands in.
	//
	// `frame` is the RUNNING frame the loop is in — how a cell the predicate reads but does not
	// compute (a variable from around the query) is turned into the value it holds. Without it such
	// a predicate can only be refused, which is correct but slower.
	//
	// Refusing is ordinary and costs nothing: the loop filters exactly as it would have. True means
	// this value has NARROWED ITSELF and will hand out fewer rows.
	bool NarrowByInstructions(const struct ibByteCode& byteCode, long from, long to,
		const struct ibParamRunUnit& rowSlot, const struct ibParamRunUnit& resultSlot,
		const struct ibRunContext* frame);

	// ⭐⭐ …AND HOLD THIS SOURCE'S RECORDS, keyed by that predicate — the block's `lock` (OPER_LINQ_LOCK). The
	// tree is read the same way; here a predicate that does not read is REFUSED, never stepped round: a lock
	// that quietly covered more, or less, than the `where` before it says is a lock nobody can reason about.
	// `from == to` — no `where`: the table is held whole. Raises as the query's LOCK does: outside a
	// transaction, on a source that is no table of the base, on a condition no key can hold.
	void LockByInstructions(const struct ibByteCode& byteCode, long from, long to,
		const struct ibParamRunUnit& rowSlot, const struct ibParamRunUnit& resultSlot,
		ibQueryLockModeAst mode, const struct ibRunContext* frame);

	// Foreach — stream the selection as row references (no materialised Array).
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;

	// Identity — two Queryables over the same source compare equal.
	virtual bool CompareValueEQ(const ibVariant& cParam) const override {
		const ibValueQueryable* other = dynamic_cast<ibValueQueryable*>(cParam.GetRef());
		return other != nullptr && other->m_queryable == m_queryable;
	}
	virtual bool CompareValueNE(const ibVariant& cParam) const override {
		return !CompareValueEQ(cParam);
	}
};

// ibValueQueryDecorator — the universal query DECORATOR (the base type). A policy hands THIS to a
// handler module, which folds Join / Where DIRECTLY into the query being executed — ONE builder, no
// separate template, no copy-merge. RLS (ibRuntimeAccessPolicy running role modules) is the FIRST
// user; multi-company / soft-delete / audit are other policies over the SAME decorator — so RLS is a
// policy, NOT a decorator subtype. Join and Where are the ONLY surface (a decorator NARROWS / shapes,
// nothing else) and write straight into the target ibDataQueryBuilder, so the composer runs ONE final
// SELECT with the real source kept (it PAGES and PUSHES DOWN). The target already had its policy nulled
// by copy-apply-execute, so folding + executing does NOT re-enter the policy. Constructed ONLY by a
// policy — unreachable elsewhere.
void ibValueQueryDecorator_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

class BACKEND_API ibValueQueryDecorator : public ibValueStaticMembers<&ibValueQueryDecorator_BindNames>
{
	ibDataQueryBuilder*                       m_target = nullptr;   // the query being decorated — Join/Where fold IN HERE
	std::shared_ptr<const ibBackendQueryable> m_source;             // the table being decorated (the .From leaf)
	ibString                                  m_sourceName;

public:
	ibValueQueryDecorator() : ibValueStaticMembers(ibValueTypes::TYPE_VALUE) {}
	ibValueQueryDecorator(ibDataQueryBuilder* target, const std::shared_ptr<const ibBackendQueryable>& source, const ibString& sourceName);

	virtual bool     IsEmpty()   const override { return m_source == nullptr; }
	virtual ibString GetString() const override;

	// The ONLY surface: Join(innerQueryable, leftKey, rightKey [, op]) and Where(predicate) — both fold
	// straight into the target query (never a separate builder).
	virtual void DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n) override;

	// ⭐ WHICH SOURCE, AS A TYPE — `Source.Type`: what one row of it is, a reference's type (CatalogRef.X,
	// DocumentRef.X), else a register's record key's (InformationRegisterRecordKey.X); a source with neither, an
	// empty type. A handler branches on it as on any type: `if (Source.Type == Type("DocumentRef.Receipt"))`.
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	// …and the source itself compared to anything is refused: a name a handler guessed, written wrong, matched
	// nothing and left the source unrestricted — the branch is on its type.
	virtual bool CompareValueEQ(const ibVariant& cParam) const override;
	virtual bool CompareValueNE(const ibVariant& cParam) const override { return !CompareValueEQ(cParam); }
};

#endif
