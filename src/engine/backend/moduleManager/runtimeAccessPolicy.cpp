////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : what the roles of a session's user let it read and write
////////////////////////////////////////////////////////////////////////////

#include "runtimeAccessPolicy.h"

#include "backend/appData.h"
#include "backend/backend_exception.h"               // ibBackendAccessException
#include "backend/compiler/procUnit.h"
#include "backend/metaCollection/genericData.h"      // AccessRight_Show / _Modify / _Erase — the rights, as the metadata already answers them
#include "backend/metaCollection/metaRoleObject.h"   // ibValueMetaObjectRole — GetRoleModule()
#include "backend/metadataApplication.h"
#include "backend/moduleManager/moduleManager.h"
#include "backend/query/dataQueryBuilder.h"          // ibAccessPolicy / ibDataQueryBuilder
#include "backend/query/queryable.h"
#include "backend/query/queryableFactory.h"          // ibQueryableSourceDescriptor — the table a tabular section lives in
#include "backend/query/rolePolicyFold.h"            // ibFoldRolePolicy — how the roles combine
#include "backend/session/session.h"
#include "backend/system/value/valueQueryable.h"     // ibValueQueryDecorator — the source as a role's module is given it

#include <algorithm>
#include <functional>
#include <mutex>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// ibRuntimeAccessPolicy — the concrete RLS policy the L3 door
// consults opaquely. For a metadata-backed source it walks the current user's
// role modules and lets each AUGMENT the query: the module's handler runs at
// POLICY time (breakpointable). First slice — the handler returns a Boolean
// gate (False DENIES → throw; absent / non-False = allow). Next slice — it
// receives a query handle and ADDS a restricting semi-join so the query returns
// only the rows the role's keys permit (the row filter, on the SUBD side).
//
// ---------------------------------------------------------------------------
// WHICH right answers for a stage — a pointer to the metaobject predicate that already knows how
// to answer it (IsFullAccess, the roles, the object's own mapping are all inside it). The policy
// names the right; it does not re-implement it.
typedef bool (ibValueMetaObjectGenericData::*RightPredicate)() const;

// WHAT IS DONE TO A SOURCE: the word a role's module is told of it (its `Operation`), the right that answers for it, the handler of
// the module asked, and what a refusal calls it.
struct ibAccessOperation {
	const ibChar*  m_name;
	RightPredicate m_right;
	const ibChar*  m_handler;
	const char*    m_refusal;   // translated where it is said
};

const ibAccessOperation s_read   = { ibT("Read"),   &ibValueMetaObjectGenericData::AccessRight_Show,   ibT("OnAccessRead"),  ibTRANSLATE("reading '%s'") };
const ibAccessOperation s_create = { ibT("Create"), &ibValueMetaObjectGenericData::AccessRight_Modify, ibT("OnAccessWrite"), ibTRANSLATE("creating a record of '%s'") };
const ibAccessOperation s_write  = { ibT("Write"),  &ibValueMetaObjectGenericData::AccessRight_Modify, ibT("OnAccessWrite"), ibTRANSLATE("changing a record of '%s'") };
const ibAccessOperation s_delete = { ibT("Delete"), &ibValueMetaObjectGenericData::AccessRight_Erase,  ibT("OnAccessWrite"), ibTRANSLATE("deleting a record of '%s'") };

// One of the user's roles as the policy needs it: the module's procUnit and HOW the role combines
// with the others. A union role ADDS to what is permitted (one admitting the row is enough); an
// intersection role GRANTS NOTHING and SUBTRACTS (its restriction must hold whatever the others
// admitted) — see ibRoleCompositionMode in metaRoleObject.h.
struct ibRolePolicyUnit {
	std::shared_ptr<ibProcUnit> m_proc;
	ibRoleCompositionMode m_mode = ibRoleCompositionMode_Union;
};

class ibRuntimeAccessPolicy : public ibAccessPolicy
{
public:
	ibRuntimeAccessPolicy(ibSession* session, const ibMetaData* metaData)
		: m_session(session), m_metaData(metaData)
	{
		// Resolve the current user's role-module procUnits ONCE, right here. The policy is built in
		// CompileRoot right AFTER AttachRuntime, so the role modules are attached (as shared modules) and
		// their procUnits are LIVE — yet no query has fired yet, so the policy is in place before anything
		// it must guard. Roles are fixed while the session lives, so this vector is valid for the whole
		// life; re-resolving it per query would only cost (hot path) and risk a desync. Empty = no
		// restricting role (default-allow); a role with no module adds no restriction.
		ibValueModuleManagerRuntimeApplication* mm = m_session != nullptr ? m_session->GetManagerModule() : nullptr;
		if (mm == nullptr || m_metaData == nullptr)
			return;
		for (const ibUserInfo::ibUserRole& userRole : appData->GetUserRoleArray()) {
			const ibValueMetaObjectRole* role =
				m_metaData->FindAnyObjectByFilter<ibValueMetaObjectRole>(userRole.m_miRoleId);
			if (role == nullptr)
				continue;
			const ibValueMetaObjectManagerModule* roleModule = role->GetRoleModule();
			if (roleModule == nullptr)
				continue;                                 // no RLS module on this role
			ibValueModuleManager::ibValueModuleUnit* unit = mm->FindSharedModule(roleModule);
			if (unit == nullptr)
				continue;
			if (const std::shared_ptr<ibProcUnit> proc = unit->GetProcUnit())
				m_roleProcs.push_back(ibRolePolicyUnit{ proc, userRole.m_mode });   // the membership says how to compare
		}
	}

	// ONE METHOD PER OPERATION; the stage picks which of the two questions. Creating asks the Write
	// right — creating IS writing — and stays its own method because its restriction checks the row
	// being made rather than filtering rows that already exist.
	bool CheckSelect(ibDataQueryBuilder& query, const ibAccessStage& stage, long affected) const override
	{ return Check(query, s_read, stage, affected); }

	bool CheckCreate(ibDataQueryBuilder& query, const ibAccessStage& stage, long affected) const override
	{ return Check(query, s_create, stage, affected); }

	bool CheckUpdate(ibDataQueryBuilder& query, const ibAccessStage& stage, long affected) const override
	{ return Check(query, s_write, stage, affected); }

	bool CheckDelete(ibDataQueryBuilder& query, const ibAccessStage& stage, long affected) const override
	{ return Check(query, s_delete, stage, affected); }

private:
	// What the four share: the stage decides which question, the operation decides which right answers.
	bool Check(ibDataQueryBuilder& query, const ibAccessOperation& operation, const ibAccessStage& stage, long affected) const
	{
		if (stage == ibAccessStage::Table)
			return Gate(query, operation);
		Verdict(query, operation, affected);
		return true;
	}

	// THE TABLE A SOURCE'S ROWS BELONG TO, as its descriptor says it (ibQueryableSourceDescriptor::GetOwnerQueryable) — a tabular
	// section's, its object's. None — a source whose rows are of a type (GetClassType): an object's, a register's, a register's marks
	// answer for themselves; and one no table is behind — a temp, computed, nested one.
	static std::shared_ptr<const ibBackendQueryable> GetOwnerQueryable(const ibBackendQueryable& source)
	{
		const ibMetaData* const metaData = source.GetMetaData();
		const ibQueryableFactory* const factory = metaData != nullptr && source.GetClassType() == 0 ? metaData->GetSourceFactory() : nullptr;
		const ibQueryableSourceDescriptor* const descriptor = factory != nullptr ? factory->ResolveDescriptorById(source.GetQueryTableId()) : nullptr;
		return descriptor != nullptr ? descriptor->GetOwnerQueryable() : nullptr;
	}

	// WHOSE RIGHTS A SOURCE IS READ BY — the metaobject behind it, and a tabular section's, its object's: the lines of a document
	// were read by whoever asked for them, the document itself refused to them (2026-12-27). None — a temp, computed, nested one.
	static const ibValueMetaObjectGenericData* GetAccessObject(const ibBackendQueryable& source)
	{
		if (const ibValueMetaObjectGenericData* const srcMeta = source.GetSourceMetaObject())
			return srcMeta;
		const std::shared_ptr<const ibBackendQueryable> owner = GetOwnerQueryable(source);
		return owner != nullptr ? owner->GetSourceMetaObject() : nullptr;
	}

	// THE SUBJECT OF A REFUSAL (ibBackendAccessException) — what was being done, and to which table. Which one refused is known here and
	// nowhere else: the door says what it was doing, and "deleting a record" left whoever sets the roles to guess whose (2026-12-26).
	static ibString GetAccessSubject(const std::shared_ptr<const ibBackendQueryable>& source, const ibAccessOperation& operation)
	{
		return ibString::Format(ibGetTranslation(ibString(operation.m_refusal)), source->GetQuerySynonym());
	}

	// The tables of this query that may not be touched this way. The right itself answers — the
	// metaobject predicate already folds in full access and the roles behind it.
	//
	// Not cached. It is a hot path and the answer is a session constant, so caching is tempting, but
	// nothing here has been measured yet and a cache brings a staleness question with it. The place
	// to put one is exactly here, when there is a number saying it is needed.
	// A source no metaobject stands behind (the registration journal) answers for itself — and only ever for
	// reading, which is all that is done to it whatever the operation.
	std::vector<std::shared_ptr<const ibBackendQueryable>> RefusedTables(const ibDataQueryBuilder& query, RightPredicate right) const
	{
		std::vector<std::shared_ptr<const ibBackendQueryable>> refused;
		Unwind(query, [&](const std::shared_ptr<const ibBackendQueryable>& source, const ibValueMetaObjectGenericData* srcMeta) {
			if (srcMeta != nullptr ? !(srcMeta->*right)() : !source->CanRead())
				refused.push_back(source);
			return true;
		});
		return refused;
	}

	// THE UNWINDER — the one procedure that turns a query into the tables it actually touches, and
	// the only walk in this class. Both sides of every Join, every branch of every Union (that is
	// what GetSources does), each handed over as what carries its RIGHTS. A table joined to itself is two
	// readings and is visited twice: the second has columns of its own (ibAliasQueryable), and a restriction
	// laid on the first says nothing of them - visited once, `Warehouses AS A JOIN Warehouses AS B` showed
	// through B every warehouse the role keeps out (2026-12-22).
	//
	// A source with nothing behind it — temp, computed, subquery, the registration journal — is handed over too, with NO metaobject: it answers for itself (CanRead,
	// the table stage — a register's reading as its register), and the row filter asks it only when its
	// rows are of a type (GetClassType — a reading's are its register's). Each such source is its own (no
	// table id to tell two of them apart by).
	//
	// All four operations and both stages go through here. Nobody else walks sources.
	// `visit` returns false to STOP: the first table that refuses ends the walk. There is nothing to
	// learn from the rest — the query is not going to run either way, and the user gets the error
	// and fixes it.
	void Unwind(const ibDataQueryBuilder& query,
	            const std::function<bool(const std::shared_ptr<const ibBackendQueryable>&,
	                                     const ibValueMetaObjectGenericData*)>& visit) const
	{
		std::vector<std::shared_ptr<const ibBackendQueryable>> sources;
		query.GetSources(sources);
		std::vector<std::shared_ptr<const ibBackendQueryable>> seen;
		for (const std::shared_ptr<const ibBackendQueryable>& source : sources) {
			if (source == nullptr || std::find(seen.begin(), seen.end(), source) != seen.end())
				continue;
			seen.push_back(source);
			const ibValueMetaObjectGenericData* srcMeta = GetAccessObject(*source);
			if (!visit(source, srcMeta))
				return;
		}
	}

	// AFTER the statement — the only question a result can answer: did the write happen? Zero rows
	// means one thing on a ROW-controlled source and another on a table-controlled one, and which
	// it is the OBJECT says (ibAccessObject::IsAccessPerRecord — row by default, table for a register):
	//
	//   row-controlled (a record) — the row exists as itself, so nothing written means the folded
	//                               filter kept the statement off a row that is there: REFUSED.
	//   table-controlled (a register) — its set is addressed by its recorder and may legitimately be
	//                               empty; the count carries no verdict, so it passes.
	//
	// A non-zero count passed; a negative one is the write having thrown — a database failure, not
	// an access decision, and the caller's own error path speaks for it.
	void Verdict(const ibDataQueryBuilder& query, const ibAccessOperation& operation, long affected) const
	{
		if (affected != 0)
			return;
		// Nothing was restricting this write in the first place, so nothing could have been kept
		// from it: an empty result is an empty result. Without these two, un-posting a document
		// that never had movements would report "not enough access rights" to a full-access user —
		// which is exactly the confusion this whole second stage exists to end.
		if (m_roleProcs.empty())
			return;                                       // no restricting role (or Studio)
		if (m_metaData != nullptr && m_metaData->IsFullAccess())
			return;                                       // Tier 0 — full access

		Unwind(query, [&](const std::shared_ptr<const ibBackendQueryable>& source, const ibValueMetaObjectGenericData* srcMeta) {
			if (srcMeta != nullptr && srcMeta->IsAccessPerRecord())
				ibBackendAccessException::Error(ibString::Format(
					_("%s - the restriction of the roles keeps this record out"), GetAccessSubject(source, operation)));
			return true;                                  // nothing behind it, or a set — its count says nothing; keep looking
		});
	}

	// The TABLE stage — the SAME unwind the row filter uses, run BEFORE it, on the query that is
	// waiting to go: every table it touches is asked for the right that guards this very action.
	// One table saying no is enough: it is refused by name, nothing is folded and nothing runs. FALSE is
	// left for a read AS ALLOWED, which the door answers with no row.
	//
	// It is asked even with no RLS module anywhere: a role can restrict nothing per-row and still
	// have a flag cleared on a table.
	bool Gate(ibDataQueryBuilder& query, const ibAccessOperation& operation) const
	{
		// …unless the query is read AS ALLOWED and the table is the side an outer join fills: that one is read for no
		// row, and what it was joined to is read (LeaveEmpty).
		const std::vector<std::shared_ptr<const ibBackendQueryable>> refused = RefusedTables(query, operation.m_right);
		for (const std::shared_ptr<const ibBackendQueryable>& source : refused)
			if (!query.LeaveEmpty(source)) {
				if (!query.IsAllowed())
					ibBackendAccessException::Error(GetAccessSubject(source, operation));
				return false;                             // refused on a table — the filter never runs
			}

		// Whether anything restricts at all is a property of the RUN, not of a table (Studio / no
		// restricting role / full access), so it is settled once, outside the walk.
		if (m_roleProcs.empty())
			return true;
		if (m_metaData != nullptr && m_metaData->IsFullAccess())
			return true;

		// The modules run one at a time: they belong to the host session's runtime and keep their
		// frame in the object, and a rented run borrows this very policy on another thread.
		std::lock_guard<std::mutex> lk(m_applyMtx);
		Unwind(query, [&](const std::shared_ptr<const ibBackendQueryable>& source, const ibValueMetaObjectGenericData* srcMeta) {
			// A role restricts rows of a type — a metaobject's, a register's reading's; nothing else has any. And a
			// reading that took the restriction inside its fold holds the allowed rows already.
			if ((srcMeta != nullptr || source->GetClassType() != 0) && !source->IsRestricted()
			    && std::find(refused.begin(), refused.end(), source) == refused.end())
				ApplyToSource(query, source, operation);
			return true;
		});
		return true;
	}

	// Outcome of running ONE role's OnAccess* handler. The door owns the safe default (fail-closed),
	// NOT the module's error handling: a handler that does not explicitly signal success is DENIED.
	enum class RoleOutcome {
		NoHandler,   // CallAsFunc found no such handler -> this role imposes no restriction -> ALLOW
		Failed,      // handler threw / swallowed / did not set Allowed=True -> DENY (fail-closed)
		Succeeded,   // handler set Allowed=True -> trust what it folded (restriction or full-allow)
	};

	// One table, EVERY query (no cache — real-time). The module gets the SOURCE as a base decorator over
	// `target`; its Source.Join(…) / Source.Where(…) (or the `restrict` keyword) fold the restriction
	// STRAIGHT into `target` as a SIDE EFFECT — one builder, no subquery wrap. The real source stays the
	// query's From, so the query still PAGES and PUSHES DOWN and register aggregates auto-restrict. The
	// module runs ONCE per query to BUILD the join (breakpointable), NEVER per row.
	//
	// FAIL-CLOSED: the door owns the safe default, NOT the module's error handling. The handler must set
	// its by-ref `Allowed` arg to True to be trusted; if it does not (fell through, swallowed its own
	// exception, or Allowed=False) OR it throws, the role FAILED -> DENY. A handler that is ABSENT
	// (CallAsFunc returns false) is different — that role simply imposes no restriction -> ALLOW
	// (migration-safe). A mistake thus over-restricts (visible), never exposes.
	// Multi-role folds by the role's own COMPOSITION MODE (ibRoleCompositionMode, a property of the role):
	//
	//     (union1 OR union2 …) AND intersection1 AND intersection2 …
	//
	// A UNION role is an ordinary right — a user sees a row allowed by ANY of them: one granting full
	// access (succeeded with no restriction) opens the whole OR; a restricting one contributes its
	// predicate; a FAILED one contributes NOTHING (does not widen); ALL of them failing -> deny.
	// An INTERSECTION role grants nothing and SUBTRACTS: its restriction is AND-ed whatever the union
	// admitted, so it is the one shape a second role cannot widen past — a data separator (organisation /
	// division / clearance) declared ONCE instead of copied into every role. A failed intersection role
	// denies outright, because a requirement that could not be established must not relax into nothing.
	// The order roles are assigned in never changes the answer (OR commutes among the unions, AND among
	// the intersections, and the shape between the groups is fixed) — unlike an ACL with DENY.
	// TODO(perf): the module is a per-query template — JIT-compile it (hot path); do NOT cache its RESULT.
	void ApplyToSource(ibDataQueryBuilder& query, const std::shared_ptr<const ibBackendQueryable>& source,
	                   const ibAccessOperation& operation) const
	{
		// ⭐ OF A SECTION'S ROWS THOSE ARE READ WHOSE OBJECT THE ROLES LET THROUGH — a role restricts the object and never hears of the
		// section: the object is asked for as if it were read, and what was laid on it is asked of each line's owner.
		if (const std::shared_ptr<const ibBackendQueryable> owner = GetOwnerQueryable(*source)) {
			ibDataQueryBuilder scratch;
			scratch.From(owner).WithAccessPolicy(nullptr);
			ApplyToSource(scratch, owner, operation);
			if (const ibQueryPredicatePtr allowed = GetRestriction(scratch, owner, operation)) {
				ibSemiJoinExists ofOwner;
				ofOwner.m_inner    = owner;
				ofOwner.m_where    = allowed;
				ofOwner.m_innerKey = owner->GetPrimaryKeyColumns().front();
				ofOwner.m_outerKey = source->ResolveColumnByName(ofOwner.m_innerKey->GetName());   // the owner's row, by the owner's word for it
				ibQueryCondition exists;
				exists.m_semiJoin = std::make_shared<ibSemiJoinExists>(ofOwner);
				query.Restrict(source, ibQueryPredicate::Leaf(exists));
			}
			return;
		}

		// What a refusal says; the module branches on its type (Source.Type).
		const ibString sourceName = source->GetQuerySynonym();
		const ibString handler = operation.m_handler;

		// The restricting roles' module procUnits were resolved ONCE in the ctor (post-compile, pre-run)
		// and cached for the session's life; Apply already returned when the list is empty, so at least one
		// role restricts here.
		const std::vector<ibRolePolicyUnit>& procs = m_roleProcs;

		// Run one role's handler over a base decorator on `target`. The decorator folds Join/Where into
		// `target` as a SIDE EFFECT; the handler signals its verdict by setting the by-ref `Allowed` arg to
		// True. Args (by-ref): Source (the decorator), Operation, Allowed (default False = deny).
		const auto runRole = [&](const std::shared_ptr<ibProcUnit>& proc, ibDataQueryBuilder& target) -> RoleOutcome {
			ibValue src(new ibValueQueryDecorator(&target, source, sourceName));
			ibValue op(operation.m_name);
			ibValue allowed(false);            // the handler's VERDICT — a by-ref out-param (the OES idiom, like
			                                   // BeforeOpen's `Cancel`); default DENY, the handler sets it True.
			                                   // A grant-flag is more informative than a deny/cancel one — the
			                                   // positive `Allowed = True` says exactly what happened.
			try {
				// The handler runs PRIVILEGED: any query its body builds during this call sees a trusted
				// session (GetAccessPolicy -> null), so reading the very source it restricts does NOT re-enter
				// RLS. RAII restores enforcement on every exit, including the throw caught just below.
				ibAccessTrustScope trust(m_session);
				// OnAccessRead / OnAccessWrite may not ask the user. The scope names the handler so the
				// frame's doors refuse, in every build, before the handler can park with m_applyMtx
				// still held. SetSessionParameters is not wrapped here and may still ask.
				ibRoleHandlerScope asking(m_session, handler);
				// CallAsProc (comma-separated args) returns TRUE only if the procedure was FOUND and RAN; it
				// returns FALSE — WITHOUT throwing and WITHOUT running anything — when there is no such handler.
				// So absence is the bool, not an exception: no handler -> this role imposes no restriction ->
				// ALLOW. Only a PRESENT handler is held to the fail-closed verdict below.
				if (!proc->CallAsProc(handler, src, op, allowed))
					return RoleOutcome::NoHandler;
			}
			catch (const ibCoreException&) {
				return RoleOutcome::Failed;    // the handler body threw (e.g. "cannot be lowered") -> deny
			}
			return (allowed.GetType() == ibValueTypes::TYPE_BOOLEAN && allowed.GetBoolean())
				? RoleOutcome::Succeeded
				: RoleOutcome::Failed;         // ran but did not grant (swallowed / forgot / Allowed=False) -> deny
		};

		if (procs.size() == 1 && !query.IsNullable(source)) {
			// ONE restricting role — folds straight into the query (real source: pages + pushes down). A source an outer
			// join fills goes the road below: its restriction is wanted apart, to be asked before the join (Restrict).
			// The same for both composition modes: a lone union role IS the whole permission, and a lone
			// intersection role is a plain AND, which is what folding into the query already means.
			switch (runRole(procs.front().m_proc, query)) {
			case RoleOutcome::Failed:    // loud fail-closed deny — say which source and which operation
				ibBackendAccessException::Error(ibString::Format(_("%s on '%s' was refused by the role's access policy"),
					operation.m_name, sourceName));
			case RoleOutcome::NoHandler:                                     // no restriction -> allow
			case RoleOutcome::Succeeded: return;                            // fold (if any) already applied
			}
			return;
		}

		// SEVERAL roles — a user gains access via ANY of them, so their restrictions OR (not AND). Each role
		// folds into a per-role scratch; we OR the succeeding roles' restrictions into the main query, keeping
		// the real source (still pages). A WHERE-only role contributes its predicate; a role that JOINs a table
		// is reduced by MATERIALISING the source keys it admits into `key = v … OR` (the SQL IR has no
		// IN-subquery). A FAILED role contributes nothing (does not widen the OR).
		//
		// A role with NO handler for this op does NOT participate in RLS: it is NEUTRAL — it neither widens the
		// OR (a role that simply does not implement RLS must NOT silently OPEN everything for a user who also
		// holds a restricting role — the multi-role fail-open footgun) nor denies. Only an EXPLICIT full-grant
		// (a handler that runs, succeeds, and folds NO restriction) opens the OR. Terminal: if NO role
		// participated (all handler-less) there is no RLS here -> ALLOW (migration-safe, matches the single-role
		// NoHandler path); if roles participated but ALL failed -> fail-closed DENY.
		// ONE role, run against a per-role SCRATCH over the same source, reduced to the predicate it
		// folded. The scratch keeps the main query untouched while the role is being asked, which is what
		// lets the two buckets be combined differently without either seeing the other's fold. A null
		// predicate with a Succeeded outcome means the role folded NOTHING — an explicit full grant.
		const auto predicateOf = [&](const std::shared_ptr<ibProcUnit>& proc, RoleOutcome& outcome) -> ibQueryPredicatePtr {
			ibDataQueryBuilder scratch;
			scratch.From(source);
			scratch.WithAccessPolicy(nullptr);            // trusted: the scratch is only mined for its predicate
			outcome = runRole(proc, scratch);
			if (outcome != RoleOutcome::Succeeded)
				return nullptr;

			return GetRestriction(scratch, source, operation);
		};

		bool unionParticipated = false;                   // a UNION role RAN a handler (restrict / grant / fail)
		bool unionUnrestricted = false;                    // one of them granted with no restriction at all
		std::vector<ibQueryPredicatePtr> unionPredicates;
		std::vector<ibQueryPredicatePtr> intersectionPredicates;

		for (const ibRolePolicyUnit& roleUnit : procs) {
			RoleOutcome outcome = RoleOutcome::NoHandler;
			const ibQueryPredicatePtr pred = predicateOf(roleUnit.m_proc, outcome);

			// A role with NO handler for this op says nothing about this source and is NEUTRAL in EITHER
			// mode: it does not widen the OR (the multi-role fail-open footgun) and does not impose a
			// requirement. That neutrality is also what keeps a separator over "Organisation" from hiding
			// every catalogue that has no such attribute.
			if (outcome == RoleOutcome::NoHandler)
				continue;

			if (roleUnit.m_mode == ibRoleCompositionMode_Intersection) {
				// A requirement that could not be ESTABLISHED is not "no requirement". A handler that threw
				// or never granted must not RELAX the separator it stands for, so — unlike a failed union
				// role, which merely contributes nothing — a failed intersection role denies outright.
				if (outcome == RoleOutcome::Failed)
					ibBackendAccessException::Error(ibString::Format(
						_("%s on '%s' was refused by a restricting role's access policy"), operation.m_name, sourceName));
				if (pred)
					intersectionPredicates.push_back(pred);
				continue;                                 // succeeded, folded nothing -> requires nothing
			}

			unionParticipated = true;
			if (outcome == RoleOutcome::Failed)
				continue;    // fail-closed: a failed role admits no rows -> contributes NOTHING to the OR
			if (!pred) {
				unionUnrestricted = true;                 // EXPLICIT full grant -> the OR is unrestricted
				continue;                                 // …but the intersections below still apply
			}
			unionPredicates.push_back(pred);
		}

		// The UNION half narrows only when at least one permitting role SPOKE. If none did (all
		// handler-less), the table right granted at the gate is the whole permission and nothing is folded
		// here — migration-safe, and the same answer the single-role NoHandler path gives. Note this is why
		// an empty union is TRUE rather than the empty set: the door has a separate right-on-the-table
		// stage, so a union role narrows an already-permitted table instead of granting it.
		// ⭐ THE VERDICT IS ASKED, NOT COMPUTED HERE. Running the handlers needs a runtime, a
		// application and a live user; deciding what their answers ADD UP TO needs none of those,
		// and while the two lived in one body only the whole platform could exercise the rule — which
		// is why it shipped "compiles and starts, but the fold itself is unverified". The rule now
		// lives in `ibFoldRolePolicy` (query/rolePolicyFold.h), where a test can ask it directly, and
		// this stays what it always was: the place that runs the roles and applies what comes back.
		ibRolePolicyInput folded;
		folded.m_unionParticipated = unionParticipated;
		folded.m_unionUnrestricted = unionUnrestricted;
		folded.m_union             = unionPredicates;
		folded.m_intersection      = intersectionPredicates;

		const ibRolePolicyVerdict verdict = ibFoldRolePolicy(folded);

		// …and the refusal is worded HERE, because the names belong to this side. The fold answers
		// "every role that spoke refused"; only this frame knows which operation and which source to
		// say it about.
		if (verdict.m_failClosed)
			ibBackendAccessException::Error(ibString::Format(
				_("%s on '%s' was refused by every role's access policy"), operation.m_name, sourceName));

		if (verdict.m_union)
			query.Restrict(source, verdict.m_union);      // (role1 WHERE) OR (role2 WHERE) OR …

		// Restrict() AND-folds, so each restricting role narrows whatever survived the union half and
		// whatever the ones before it left.
		for (const ibQueryPredicatePtr& pred : verdict.m_intersection)
			query.Restrict(source, pred);
	}

	// WHAT WAS FOLDED INTO A SCRATCH over `source`, as one condition on it; null — nothing was, every row is allowed.
	static ibQueryPredicatePtr GetRestriction(ibDataQueryBuilder& scratch, const std::shared_ptr<const ibBackendQueryable>& source,
	                                          const ibAccessOperation& operation)
	{
		std::vector<std::shared_ptr<const ibBackendQueryable>> scratchSources;
		scratch.GetSources(scratchSources);
		if (scratchSources.size() <= 1)
			return scratch.GetWherePredicate();       // WHERE-only role (null = folded nothing)

		// JOIN-based role — a join can't be OR-folded as SQL, so MATERIALISE the rows it admits:
		// project the source key of the joined result and OR-fold `key = v` over those keys (mirrors
		// the query language's `key IN (subquery)` lowering). No key to reduce onto -> fail closed.
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols = source->GetPrimaryKeyColumns();
		if (keyCols.empty() || keyCols.front() == nullptr)
			ibBackendAccessException::Error(ibString::Format(
				_("%s on '%s': the role restricts it through a join, but the source has no key to reduce onto"),
				operation.m_name, source->GetQuerySynonym()));
		const std::shared_ptr<const ibBackendQueryColumn>& keyCol = keyCols.front();
		scratch.Select(keyCol, ibT("v"));
		ibDataQueryResult r = scratch.Execute(ibReadPageRequest{});
		ibQueryPredicatePtr admitted;
		while (r.Next()) {
			ibQueryCondition c;
			c.m_col = keyCol; c.m_value = r.GetColumn(ibT("v")); c.m_op = ibQueryFilterOp::Equal;
			ibQueryPredicatePtr eq = ibQueryPredicate::Leaf(c);
			admitted = admitted ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, admitted, eq) : eq;
		}
		if (!admitted)   // the role admits NO rows -> a contradiction, so its branch is FALSE
			admitted = ibQueryPredicate::Compose(ibQueryPredicateKind::And,
				ibQueryPredicate::Null(keyCol, false), ibQueryPredicate::Null(keyCol, true));
		return admitted;
	}

	ibSession*        m_session;
	const ibMetaData* m_metaData;   // the session's application metadata — resolves role metaobjects (application-level)
	// The current user's role-module procUnits, each with its composition mode — resolved ONCE in the
	// ctor (built post-compile, pre-run) and held for the session's whole life (roles are fixed while
	// it lives). Empty = no restricting role.
	std::vector<ibRolePolicyUnit> m_roleProcs;
	// Serialises the role-module run — see Apply. Mutable because applying a policy
	// is const from the door's side; the lock is what makes that true when a rented
	// run borrows this object onto another thread.
	mutable std::mutex m_applyMtx;
};

} // namespace

std::unique_ptr<ibAccessPolicy> ibCreateRuntimeAccessPolicy(ibSession* session, const ibMetaData* metaData)
{
	return std::make_unique<ibRuntimeAccessPolicy>(session, metaData);
}
