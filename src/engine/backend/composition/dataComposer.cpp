////////////////////////////////////////////////////////////////////////////
//	L5-1 — the data composer: schema -> rendered L4-1 text -> driver (dataComposer.h)
////////////////////////////////////////////////////////////////////////////

#include "dataComposerInternal.h"
#include "backend/query/queryException.h"   // ibBackendQuerySyntaxException::Raise — the engine's door for the core parser

#include "core/query/queryParser.h"        // ibQueryParser — text -> AST
#include "backend/query/queryable.h"          // ibBackendQueryable / ibBackendQueryColumn
#include "backend/query/queryableFactory.h"   // the source factory — the column dictionary
#include "backend/query/dataQueryBuilder.h"   // ibDataQueryResult / ibSelectKind
#include "backend/query/querySelector.h"      // ibSelector — the TOTALS pre-order walk
#include "backend/appData.h"                  // ibApplicationInstance::GetQueryableFactory
#include "backend/metaData.h"                 // ibMetaData::GetSourceFactory — resolve by-name sources per-application
#include "backend/backend_exception.h"        // ibBackendException
#include "backend/query/queryReadState.h"  // ibQueryReadState — one build, one state of the data
#include "core/query/queryRender.h"        // ibQueryColumnFromPath — a dotted path becomes a column, once
#include "core/query/queryRewrite.h"       // ibQueryRewrite::PlacePackageLinks — a linked package's FROM
#include "core/query/queryKeywords.h"         // ibQueryKeywordText — a grouping line is written in the query's own words
#include "core/query/queryLexer.h"         // ibQueryLexer::IsIdentifier — what a NAME is, asked of the tier that defines it
#include "backend/query/queryConstructorModel.h"   // ibQueryFieldsOfText / WalkPath — the author's fields and a path's walk, as the pickers read them
#include "backend/featureOption/featureOptionGate.h"   // AnyUnavailable, AsApplication — a run shows what the base uses
#include "backend/system/value/valueType.h"   // ibValueTypeDescription::AdjustValue — the empty value of a type, for «filled»
#include "backend/backend_localization.h"     // a group's title written in several languages, read in the reader's
#include "backend/system/value/valueList.h"   // ibValueListOf — several values of a condition, as the list it keeps

//////////////////////////////////////////////////////////////////////
// sources
//////////////////////////////////////////////////////////////////////

// The marker namespace any FromSource(queryable) source renders under ("Temp.t0"). Not a real
// metaobject kind — the factory never resolves it; the auxiliary registry (ibTempSourceScope) catches
// the name first and returns the registered queryable directly. Kept opaque on purpose: the value is
// irrelevant to resolution (ResolveSource keys on the name alone), it only has to parse as <ns>.<name>.
static const ibChar* const s_tempSourceNamespace = ibT("Temp");

ibDataDBComposer& ibDataDBComposer::FromSource(const ibString& ns, const ibString& name)
{
	// SET the single FROM source (symmetric with FromText, which clears too). Append-WITHOUT-clear made the
	// persistent model composer ACCUMULATE one duplicate source per fetch — RunComposerPage rebinds the source
	// every page over the SAME composer, and ClearSettings does not touch m_sources — which renders as a growing
	// self-JOIN (m_sources: [0]=FROM, [1..]=JOIN). Multi-source JOINs are built on the query BUILDER (.Join),
	// not by repeated FromSource, so resetting here is safe.
	m_sourceText.Clear();
	m_rowKey.clear();
	m_sources.clear();
	m_directSources.clear();   // a transient registry belongs to ONE source set — reset it in lock-step
	m_prepared.Forget();
	m_sources.push_back({ ns, name });
	RefreshSourceFields();
	return *this;
}

ibDataDBComposer& ibDataDBComposer::FromSource(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	if (queryable == nullptr)
		ibBackendException::Error(_("Composer: a null queryable was given as the source"));

	// FROM resets the source set — the verbatim text, the factory sources, AND the transient registry.
	m_sourceText.Clear();
	m_rowKey.clear();
	m_sources.clear();
	m_directSources.clear();
	m_prepared.Forget();

	// Source the LIVE queryable DIRECTLY through the auxiliary per-query registry: register it under an
	// auto-numbered per-query name (t0, t1, …) and render "FROM Temp.t0"; ResolveSource hands it straight
	// back, unchanged. The NUMBER is how the query tells transient sources apart — a future JOIN of a second
	// temp table just takes the next slot (t1, t2) over the same registry.
	//
	// NO metadata round-trip. The caller was JUST handed a complete L3 queryable — it carries its own
	// columns + provider + reconstruction context — so the composer has no business searching the metadata
	// to recover a metaobject identity for it, then converting that to a "kind.name" the lowering only
	// re-resolves to the very same queryable. Worse, the old recovery used ibValue::GetNameObjectFromId, a
	// STATIC-registry lookup that returns nothing for a class registered in the METADATA (every dynamic
	// catalog / document) — so it was outright broken for those. A named metaobject source, when one is
	// genuinely wanted (readable text), is requested via FromSource(ns, name).
	const ibString name = ibString::Format(ibT("t%u"), static_cast<unsigned int>(m_directSources.size()));
	m_directSources[name] = queryable;
	m_sources.push_back({ s_tempSourceNamespace, name });
	RefreshSourceFields();
	return *this;
}

ibDataDBComposer& ibDataDBComposer::FromText(const ibString& text, const std::vector<ibString>& rowKey)
{
	// ⭐ WITHOUT THE ROLES IT SAYS — a field's role is the composition's word (its Fields page, RoleSaidFor),
	// and a `ROLE` in the author's query would be a second place to say it (Max, 2026-09-29).
	m_sourceText = ibQueryTextWithoutRoles(text);
	m_rowKey = rowKey;
	m_sources.clear();
	// ⭐ AND THIS IS WHERE A RUN STARTS. Every compose calls it, so it is the honest moment to let go
	// of what the LAST run prepared: a temp table holds ROWS, and rows read a minute ago are not an
	// answer to a report being asked again now. (Handing the same text back does not save them — the
	// question is not "is it the same query" but "is it the same reading of the data".)
	m_prepared.Forget();
	RefreshSourceFields();
	return *this;
}

// ⭐ THE SOURCE'S FIELDS — see the header. Asked of what the source IS, the way the settings pickers ask it: the
// author's query through the constructor model (a computed output for everything it reads, a temp table's field
// for the select that made it), a bound queryable through its own columns, a named source through its
// descriptor's explorer. Each field carries what the source says of it: whether this base's options leave it
// available, what it is called, and what it is in a balance.
void ibDataDBComposer::RefreshSourceFields()
{
	// ⭐ A RUN SHOWS WHAT THE BASE USES, WHOEVER RUNS IT — the application, or the studio answering for what a
	// person sees (compose_run). The studio's own rule ("it sees everything") is for what an author EDITS, not
	// for what a composition produces, so the composer works this out as the application does, by itself — no
	// caller asks for it (2026-09-28: warehouses printed through the studio).
	const ibFeatureOptionGate::AsApplication asTheApplication;

	m_sourceFields.reset();
	DropMemos();   // a new source answers anew
	// (Read whether or not anything is off in this base: the captions and the balance roles are asked on every
	//  run — IsAvailable keeps its own fast answer for a base that switched nothing off.)

	std::vector<ibQueryConstructorField> fields;
	if (!m_sourceText.IsEmpty()) {
		fields = ibQueryFieldsOfText(m_sourceText, m_metaData);
	}
	else {
		// …THE SAME FIELDS THE CONSTRUCTOR OFFERS for these columns (ibQueryFieldsOfColumns), the synonym among them.
		// Built here by hand they carried none, and a list output to a sheet was headed by the field names.
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> columns;
		for (const auto& direct : m_directSources) {
			if (direct.second == nullptr)
				continue;
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : direct.second->GetQueryColumns())
				columns.push_back(column);
		}

		const ibSourceMetaDataScope application(m_metaData);
		const ibQueryableFactory* const factory = ibSourceMetaDataScope::GetFactory();
		for (const Source& source : m_sources) {
			ibQueryableSourceDescriptor* const descriptor = factory != nullptr
				? factory->FindDescriptor(source.m_namespace, source.m_name) : nullptr;
			if (descriptor == nullptr)
				continue;   // a direct source (above), or a name nothing answers to
			for (const std::shared_ptr<const ibBackendQueryColumn>& column : descriptor->GetQueryColumns({}))
				columns.push_back(column);
		}
		fields = ibQueryFieldsOfColumns(columns, m_metaData);
	}
	m_sourceFields = std::make_shared<const std::vector<ibQueryConstructorField>>(std::move(fields));
}

// WHAT THE SOURCE SAYS OF ONE FIELD — the field its list publishes under that name, or null.
const ibQueryConstructorField* ibDataDBComposer::SourceField(const ibString& path) const
{
	if (!m_sourceFields)
		return nullptr;
	for (const ibQueryConstructorField& field : *m_sourceFields)
		if (field.m_name.IsSameAs(path, false))
			return &field;
	return nullptr;
}

// ` ROLE <word> [n]` for a field whose role a person set in the composition (ibFieldDescription::m_useRole), or
// nothing. The entry is found by its PATH, whole: a walk (`Item.Code`) is another field than `Code`.
ibString ibDataDBComposer::RoleSaidFor(const ibString& path) const
{
	for (const ibSelectDescription& select : Selects())
		for (const ibFieldDescription& field : select.m_fields)
			if (field.m_useRole && field.m_path.IsSameAs(path, false))
				return ibString(ibT(" ROLE ")) + ibBalanceRoleWord(field.m_role)
					+ (field.m_periodRank > 0 ? ibString::Format(ibT(" %d"), field.m_periodRank) : ibString());
	return ibString();
}

ibString ibDataDBComposer::SourceCaptionOf(const ibString& path) const
{
	const ibQueryConstructorField* field = SourceField(path);
	return field != nullptr ? field->m_caption : ibString();
}

bool ibDataComposer::IsAvailable(const ibString& path) const
{
	if (path.IsEmpty())
		return true;
	const auto known = m_availablePaths.find(path);   // asked before in this run — see m_availablePaths
	if (known != m_availablePaths.end())
		return known->second;

	// The hops are asked the way the fields were — as the application (see RefreshSourceFields).
	const ibFeatureOptionGate::AsApplication asTheApplication;
	bool available = true;   // nothing is off in this base — no path is laid out, no walk is made
	if (ibFeatureOptionGate::AnyUnavailable(m_metaData)) {
		// THE PATH AS HOPS — laid out the way the query carries it (ibQueryColumnFromPath), not by hand.
		const ibQueryAstExprPtr column = ibQueryColumnFromPath(path);
		available = !column || column->m_path.empty() || WalkPath(column->m_path).m_available;
	}
	m_availablePaths.emplace(path, available);
	return available;
}

ibQueryConstructorField ibDataComposer::WalkPath(const std::vector<ibString>& /*hops*/) const
{
	return ibQueryConstructorField();
}

// Walked from the source's fields as every holder of fields walks a path: where it starts (a linked package's
// `Sales.Qty` included), then each hop by its TYPE, one hidden hop hiding the walk. A name the source does not
// have is not this question.
ibQueryConstructorField ibDataDBComposer::WalkPath(const std::vector<ibString>& hops) const
{
	return m_sourceFields ? ibQueryConstructorModel(m_metaData).WalkPath(*m_sourceFields, hops) : ibQueryConstructorField();
}

// (Comparing a value and reading a condition against a row in hand — the evaluator — live in
//  compositionCondition.cpp, with what a composer tells it; both composers call it the same way.)

//////////////////////////////////////////////////////////////////////
// settings
//////////////////////////////////////////////////////////////////////

ibDataComposer& ibDataComposer::Select(const ibString& nameOrPath)
{
	if (!nameOrPath.IsEmpty())
		m_commonSelected.push_back(ibSelectedFieldDescription::Field(nameOrPath));
	return *this;
}

ibString ibDataComposer::AddParam(const ibValue& value)
{
	// The value travels as an auto-named &parameter — never inlined into the
	// text. That is what keeps a string value from being read as syntax and a
	// date from being read in somebody's locale.
	const ibString param = ibString::Format(ibT("__f%d"), m_autoParam++);
	m_params[param] = value;
	return param;
}

// ⭐⭐ A SETTING WITH NO FIELD IS NOT A SETTING — IT IS THE ABSENCE OF ONE, and it stops here.
//
// These three verbs write a PATH into the rendered text, and an empty one renders a clause with a hole
// in it: `ORDER BY ` (nothing after it), `WHERE  = &p0`, `TOTALS BY `. The parser then refuses the whole
// query — correctly, it is not a query — and the list that asked shows the same blank a source with no
// rows shows. That is how one unset field turned an ENUM's choice list into an empty window: its default
// sort named a presentation column the enum has no physical field for, so the path arrived empty, and
// `SELECT Ref FROM Temp.t0 ORDER BY ` died at the space after BY.
//
// Dropping is the right answer rather than raising: "sort by nothing" HAS a meaning — the source's own
// order — while a refusal would only trade an empty list for an error on lists that are otherwise fine.
// The façade already guarded one of its two doors this way (ibValueSortList::Add writes the composer
// only `if (!field.IsEmpty())`, while its buffer branch stored the empty item that later came here), and
// a guard living in one of two doors is the shape of this defect, not its fix.
// THE COMPARISON A SPELLING MEANS. The imperative door takes the operator as TEXT — it is what a
// script writes and what the old flat store rendered straight into the query — while a filter line
// holds the comparison as a KIND. One place says which is which, so a spelling nobody mapped falls
// back to equality rather than reaching the renderer as a word it cannot spell.
static ibComparisonKind ibComparisonFromOpText(const ibString& op)
{
	const ibString t = op.Strip(ibString::both).Upper();
	if (t == ibT("<>") || t == ibT("!=")) return ibComparisonKind_NotEqual;
	if (t == ibT(">"))                    return ibComparisonKind_Greater;
	if (t == ibT("<"))                    return ibComparisonKind_Less;
	if (t == ibT(">="))                   return ibComparisonKind_GreaterEqual;
	if (t == ibT("<="))                   return ibComparisonKind_LessEqual;
	if (t == ibT("LIKE"))                 return ibComparisonKind_Contains;
	if (t == ibT("IN"))                   return ibComparisonKind_In;
	if (t == ibT("NOT IN"))               return ibComparisonKind_NotIn;
	if (t == ibT("IN HIERARCHY"))         return ibComparisonKind_InHierarchy;
	if (t == ibT("NOT IN HIERARCHY"))     return ibComparisonKind_NotInHierarchy;
	return ibComparisonKind_Equal;
}

// ⭐⭐ SETTING A FILTER IS SETTING THE READER'S SETTING (Max, 2026-08-24). Not a store of its own:
// what a script asks for, what a metaobject declares at creation and what a person types in the
// settings window are the same fact, and they now live in the same place — so the window shows a
// declared line, and a declared line cannot be silently outranked by a saved one.
ibDataComposer& ibDataComposer::Filter(const ibString& path, const ibString& op, const ibValue& value)
{
	if (path.IsEmpty())
		return *this;
	UserSettings().m_filter.Append(path, ibComparisonFromOpText(op), ibStoreValue(ibValueListOf(value)));
	return *this;
}

// …AND SCOPING A READ IS NOT. See ScopeTo in the header: the engine's own condition for ONE fetch,
// ANDed with the setting in force and popped when the fetch is done.
ibDataComposer& ibDataComposer::ScopeTo(const ibString& path, const ibString& op, const ibValue& value)
{
	if (path.IsEmpty())
		return *this;
	m_scopeConditions.push_back({ path, op, AddParam(value) });
	return *this;
}

// …a tree, the same act: held as the node it is, and joined to the filter where the read builds its condition.
ibDataComposer& ibDataComposer::ScopeTo(const ibFilterNodeDescription& node)
{
	m_scopeNodes.push_back(node);
	return *this;
}

ibFilterDescription ibDataComposer::GetScopedFilterDesc() const
{
	ibFilterDescription scoped = GetCurrentFilterDesc();
	scoped.Append(m_scopeNodes);
	return scoped;
}

// ===========================================================================
//  A FILTER DESCRIPTION → THE CONDITION IT MEANS
// ===========================================================================
namespace {
// A SIDE is a field or a value. A field becomes a column (its path travels as SEGMENTS — that is
// what the lowering dot-walks to build its joins; one glued string would have to be split again);
// a value becomes a named parameter, which is why this needs the composer at all.
ibQueryAstExprPtr ibBuildFilterSide(ibDataComposer& composer, const ibFilterOperandDescription& side)
{
	if (side.IsField())
		return ibQueryColumnFromPath(side.m_path);

	ibQueryAstExprPtr e = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
	e->m_paramName = composer.AddParam(ibStoredValue(side.m_value, composer.GetMetaData()));
	return e;
}

ibQueryAstExprPtr ibBuildFilterNodes(ibDataComposer& composer,
	const std::vector<ibFilterNodeDescription>& nodes, ibFilterGroupKind kind);

// ⭐ WHETHER THERE IS A VALUE, AS THE QUERY ASKS IT — `f IS NULL OR f IN (<the empty value of each of its types>)`,
// turned over for «filled». NULL alone is not the question: a stored attribute is never NULL — a supplier nobody
// chose is an EMPTY REFERENCE — and the row's reading (ibValue::IsEmpty) counts both, so the query must too, or one
// condition would select one set of rows and paint another. The types are the field's own (WalkPath), a composite
// giving one empty reference per kind; a field whose type cannot be read is asked for NULL alone.
ibQueryAstExprPtr ibBuildFilledCondition(ibDataComposer& composer, const ibFilterNodeDescription& item)
{
	ibQueryAstExprPtr notFilled = ibQueryAstExpr::Make(ibQueryAstExprKind::IsNull);
	notFilled->m_lhs = ibBuildFilterSide(composer, item.m_left);

	const ibQueryAstExprPtr column = item.m_left.IsField() ? ibQueryColumnFromPath(item.m_left.m_path) : nullptr;
	const ibTypeDescription type = column && !column->m_path.empty()
		? composer.WalkPath(column->m_path).m_type : ibTypeDescription();
	ibQueryAstExprPtr empty = ibQueryAstExpr::Make(ibQueryAstExprKind::In);
	empty->m_lhs = ibBuildFilterSide(composer, item.m_left);
	for (const ibClassId& clsid : type.GetClsidList()) {
		const ibValue emptyOfType = ibValueTypeDescription::AdjustValue(
			ibTypeDescription(clsid, type.GetTypeData()), composer.GetMetaData());
		if (emptyOfType.m_typeClass == ibValueTypes::TYPE_EMPTY)
			continue;   // a class nothing can make here — NULL still answers for it
		ibQueryAstExprPtr param = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
		param->m_paramName = composer.AddParam(emptyOfType);
		empty->m_list.push_back(param);
	}
	if (!empty->m_list.empty()) {
		ibQueryAstExprPtr either = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		either->m_isOr = true;
		either->m_lhs = notFilled;
		either->m_rhs = empty;
		notFilled = either;
	}
	if (item.m_comparison == ibComparisonKind_NotFilled)
		return notFilled;
	ibQueryAstExprPtr filled = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
	filled->m_lhs = notFilled;
	return filled;
}

// ⭐ «CONTAINS» IS A SUBSTRING — the value becomes the pattern `%value%` HERE, where the comparison is
// still known, and not in the lowering's LIKE: the query language's own `LIKE` takes the pattern its
// author wrote, literally. The row-side reading (ibCompositionCompare) wraps it with the same function
// (ibComposerContainsPattern), so a list read from the base and the same list filtered in memory
// select the same rows. A value holding a `%` is a pattern already — `value%` looks from the start.
//
// 🛑 THIS USED TO REACH THE BASE AS `LIKE 'value'` — an exact match — so "Comment contains Оплат" found
// nothing while "%Оплат%" found the rows, and only somebody who knew SQL could filter a list at all.
//
// A `%` or `_` the person typed is NOT escaped: it stays a wildcard, as it does in memory, and a filter
// somebody already wrote as "%Оплат%" keeps selecting what it selected.
ibQueryAstExprPtr ibBuildContainsPattern(ibDataComposer& composer, const ibFilterOperandDescription& side)
{
	const ibValue value = ibStoredValue(side.m_value, composer.GetMetaData());
	ibQueryAstExprPtr e = ibQueryAstExpr::Make(ibQueryAstExprKind::Param);
	e->m_paramName = composer.AddParam(ibValue(ibComposerContainsPattern(value.GetString())));
	return e;
}

ibQueryAstExprPtr ibBuildFilterCondition(ibDataComposer& composer, const ibFilterNodeDescription& item)
{
	// «FILLED» HAS NO RIGHT SIDE and is not one comparison but a question about the value — see above.
	if (!ibComparisonTakesValue(item.m_comparison))
		return ibBuildFilledCondition(composer, item);

	// …and a Not… is the comparison it denies, turned over.
	const ibComparisonKind comparison = ibComparisonDenied(item.m_comparison);
	if (comparison != item.m_comparison) {
		ibFilterNodeDescription denied = item;
		denied.m_comparison = comparison;
		ibQueryAstExprPtr negated = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
		negated->m_lhs = ibBuildFilterCondition(composer, denied);
		return negated;
	}

	// ⭐⭐ EVERYTHING THAT WAS PASSED IS SUBSTITUTED, AND THE ONLY SWITCH IS THE LINE'S OWN (Max,
	// 2026-08-29: *"whatever value we pass must be substituted — the one exception is the `use` flag
	// standing at false. Empty or not empty makes no difference: we can filter BY an empty value"*, and
	// then: *"Undefined can be in a filter too — you substitute everything"*). `m_use` is read by the
	// caller (ibBuildFilterNodes); nothing here judges what somebody chose.
	//
	// 🛑 THIS USED TO THROW LINES AWAY BY THE VALUE, and by the wrong predicate at that: it asked
	// `IsEmpty()`, which for a BOOLEAN is `false`, for a NUMBER is zero and for a STRING is the empty one
	// (value.cpp). So `Flag = False`, `Quantity = 0`, `Description = ""` and `Counterparty = <empty>` were
	// all discarded as unwritten — everywhere in the product, silently, and indistinguishable from a
	// filter that simply matched nothing. Two questions had one answer: "did somebody write this line"
	// and "is the value they wrote falsy". Only the first one is anybody's business here, and the line
	// answers it itself.

	// CONTAINS IS A LIKE, not a comparison — its own node kind, so the lowering can do what a LIKE
	// needs instead of being handed an operator it has no meaning for.
	const bool isLike = (item.m_comparison == ibComparisonKind_Contains);

	// ⭐⭐ «IN HIERARCHY» IS AN *IN* CARRYING A WORD — one node kind, two comparisons.
	//
	// The AST already holds the unfold word on the In node (queryAST.h: `m_unfold`), and L4 resolves
	// the subtree into the values it stands for before anything below sees it — so both comparisons
	// reuse the whole mechanism by choosing that node, and «in hierarchy» differs from «in» by the
	// word alone. An operator of its own would have been a second way to ask what the language asks.
	const bool isHierarchy = (item.m_comparison == ibComparisonKind_InHierarchy
	                       || item.m_comparison == ibComparisonKind_InListHierarchy);
	const bool isIn = (item.m_comparison == ibComparisonKind_In || isHierarchy);

	// …and a NULL is equal to nothing: a line asking for it asks which rows have no value (a heading opened from a sheet).
	if ((item.m_comparison == ibComparisonKind_Equal || item.m_comparison == ibComparisonKind_NotEqual)
	    && !item.m_right.IsField() && ibStoredValue(item.m_right.m_value, composer.GetMetaData()).IsNull()) {
		ibQueryAstExprPtr none = ibQueryAstExpr::Make(ibQueryAstExprKind::IsNull);
		none->m_lhs     = ibBuildFilterSide(composer, item.m_left);
		none->m_negated = item.m_comparison == ibComparisonKind_NotEqual;
		return none;
	}

	ibQueryAstExprPtr e = ibQueryAstExpr::Make(isLike ? ibQueryAstExprKind::Like
	                                            : isIn ? ibQueryAstExprKind::In
	                                                   : ibQueryAstExprKind::Compare);
	if (isHierarchy)
		e->m_unfold = ibQueryDimUnfold::Hierarchy;

	if (!isLike && !isIn) {
		switch (item.m_comparison) {
		case ibComparisonKind_NotEqual:     e->m_cmp = ibQueryCompareOp::Ne; break;
		case ibComparisonKind_Greater:      e->m_cmp = ibQueryCompareOp::Gt; break;
		case ibComparisonKind_Less:         e->m_cmp = ibQueryCompareOp::Lt; break;
		case ibComparisonKind_GreaterEqual: e->m_cmp = ibQueryCompareOp::Ge; break;
		case ibComparisonKind_LessEqual:    e->m_cmp = ibQueryCompareOp::Le; break;
		default:                            e->m_cmp = ibQueryCompareOp::Eq; break;
		}
	}

	e->m_lhs = ibBuildFilterSide(composer, item.m_left);

	// An IN takes a LIST, not a right-hand operand: one entry here, because a filter line holds one
	// value. Where that value is itself a list (an array chosen in the cell) the lowering flattens it
	// — the node is already the set-valued one.
	if (isIn)
		e->m_list.push_back(ibBuildFilterSide(composer, item.m_right));
	else if (isLike && !item.m_right.IsField())
		e->m_rhs = ibBuildContainsPattern(composer, item.m_right);
	else
		e->m_rhs = ibBuildFilterSide(composer, item.m_right);
	return e;
}

ibQueryAstExprPtr ibBuildFilterNodes(ibDataComposer& composer,
	const std::vector<ibFilterNodeDescription>& nodes, ibFilterGroupKind kind)
{
	// LEFT-FOLDED into binary Logical nodes — the AST has no n-ary AND, and the fold is what a
	// reader expects: `a AND b AND c` groups as `(a AND b) AND c`.
	ibQueryAstExprPtr acc;
	for (const ibFilterNodeDescription& item : nodes) {
		if (!item.m_use)
			continue;   // switched off — as if it were not written
		ibQueryAstExprPtr child = item.m_kind == ibFilterNodeKind_Group
			? ibBuildFilterNodes(composer, item.m_children, item.m_groupKind)
			: ibBuildFilterCondition(composer, item);
		if (!child)
			continue;
		if (!acc) {
			acc = child;
			continue;
		}
		ibQueryAstExprPtr joined = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
		joined->m_isOr = (kind == ibFilterGroupKind_Or);
		joined->m_lhs = acc;
		joined->m_rhs = child;
		acc = joined;
	}

	if (!acc || kind != ibFilterGroupKind_Not)
		return acc;

	// NOT negates the WHOLE group, not its first child.
	ibQueryAstExprPtr negated = ibQueryAstExpr::Make(ibQueryAstExprKind::Not);
	negated->m_lhs = acc;
	return negated;
}
} // namespace

ibQueryAstExprPtr ibDataComposer::BuildFilterAst(const ibFilterDescription& filter)
{
	return ibBuildFilterNodes(*this, filter.m_nodes, filter.m_rootKind);
}

// ⭐⭐ AN ASSIGNMENT, AND THAT IS THE WHOLE OF IT (Max, 2026-08-23, more than once: "we apply a
// setting by plain assignment — you set the section's value, and everything that was in it before is
// dropped by the fact that you wrote `=`").
//
// Nothing is cleared because there is nothing to clear: the filter, the sort and the grouping are
// not stored twice. They ARE this setting, and the render reads them from here. A door that
// translated a setting into some other shape is what made "clear first" necessary in the first
// place — and the moment between the clearing and the re-filling is exactly where half of one
// setting stood beside half of another.
ibDataComposer& ibDataComposer::SetUserSettingsDesc(const ibSettingsDescription& settings)
{
	m_userSettings = settings;
	m_readerHasSetting   = true;   // …and from now on this setting answers for every part, empty ones included
	return *this;
}

// …AND DROPPING IT IS THE RESET. `m_variants[0]`'s setting composes again, and nothing had to be
// remembered to make that happen.
ibDataComposer& ibDataComposer::ClearUserSettings()
{
	// …EMPTIED, which IS the reset: with nothing in it, every part comes from the zeroth again.
	// Nothing is remembered to undo, and there is no second mechanism.
	m_userSettings.Clear();
	m_readerHasSetting = false;   // …and there is no reader's setting again, which is what "reset" means
	return *this;
}

// ⭐⭐ THE VARIANTS COME IN AS A COPY, AND THEY ONLY EVER GO OUT AS CONST (Max, 2026-08-24: *"the
// variants are not changed through the settings — you hand them out as a constant, they are only
// copied; the user setting is the one you take and set"*). That is why there is no mutable door to
// an element of this array anywhere on this class: a settings window COPIES what composes, edits the
// copy, and hands it back as the READER's setting. The author's array changes in the studio, on
// the description, and reaches a composer only through here.
//
// A record can say anything; the invariant that `[0]` exists is ours.
ibDataComposer& ibDataComposer::LoadVariants(const std::vector<ibVariantDescription>& variants)
{
	m_variants = variants;
	if (m_variants.empty())
		m_variants.emplace_back();
	return *this;
}

// ⭐⭐ STATING THE ORDER IS SETTING THE READER'S SORT. A column heading clicked, `Sort()` from a
// script, a value table asked to sort — all three are somebody saying "order it this way, now", and
// that is the reader's section by definition. It used to be a flat store the render preferred the
// setting over, so all three did nothing at all on a list that had one (see ClearSorts).
ibDataComposer& ibDataComposer::Sort(const ibString& path, bool ascending)
{
	if (path.IsEmpty())
		return *this;   // see the note above Filter
	UserSettings().m_sort.Append(path, ascending);
	return *this;
}

ibDataComposer& ibDataComposer::Resource(const ibString& func, const ibString& path)
{
	// A RESOURCE WITH NOTHING TO AGGREGATE is the absence of one — the same rule the sort and the
	// filter follow above. It would render `SUM()` (or a bare comma with the expression form) and
	// the parser would refuse the whole query, which the caller then sees as an empty result
	// rather than as the empty setting it actually was.
	if (path.IsEmpty())
		return *this;
	m_resources.push_back({ func, path });
	return *this;
}

ibDataComposer& ibDataComposer::Resource(const ibResourceDescription& resource)
{
	if (resource.m_path.IsEmpty())
		return *this;   // the same absence as above
	m_resources.push_back(resource);
	return *this;
}

ibDataComposer& ibDataComposer::TotalBy(const ibString& path, ibQueryDimUnfold kind)
{
	if (path.IsEmpty())
		return *this;   // see the note above Filter
	// A LEVEL, not a field: "group by this, then by that". Welding several fields into ONE heading
	// is the report's own act and it happens in the grouping form, over the level's field list.
	AppendLevel(path, kind);
	return *this;
}

ibDataComposer& ibDataComposer::Parameter(const ibString& name, const ibValue& value)
{
	m_params[name] = value;
	return *this;
}

ibDataComposer& ibDataComposer::ClearSettings()
{
	m_commonSelected.clear();
	ClearScope();
	// THE FILTER AND THE ORDER ARE THE READER'S — see Filter() and Sort(). Dropping their setting
	// altogether is what "back to the defaults" means: `m_variants[0]` composes again.
	ClearUserSettings();
	m_resources.clear();
	TrimLevels(0);
	return *this;
}

bool ibDataComposer::GetParameter(const ibString& name, ibValue& value) const
{
	const auto it = m_params.find(name);
	if (it == m_params.end())
		return false;
	value = it->second;
	return true;
}

//////////////////////////////////////////////////////////////////////
// render
//////////////////////////////////////////////////////////////////////

// The nested source's alias when the settings are written over an author's query. ASCII, a legal
// identifier, and unlikely to collide with anything a person names a table.
static const ibChar* kAuthorQuerySource = ibT("AuthorQuery");

const ibChar* ibDataDBComposer::AuthorQuerySourceName() { return kAuthorQuerySource; }

// ⭐⭐ WHAT THE SELECT LIST IS WHEN NOBODY HAS CHOSEN A FIELD — and the answer is not one answer,
// because it is not one question (see ibDataComposer::ReadsEveryField).
//
//   * a LIST reads everything: its columns ARE its source's. Over one source that is a star; over a
//     LINK's join tree it is the qualified list worked out with the split, because a star there
//     publishes two selections' columns under one set of BARE names and two `Qty` answer to one.
//   * a REPORT reads what it folds BY, and nothing else. "Nothing selected" means nothing is shown
//     beside the groupings, and the fields nobody named do not travel at all — which is where the
//     query gets smaller (Max, 2026-08-28).
//
// ⚠ A REPORT WITH NO GROUPINGS EITHER falls back to the star, and does not have to be guarded: a
// composition that names no field, folds by nothing and states no resource has no settings at all,
// so the verbatim road above is taken and this is never reached.
ibString ibDataDBComposer::WhenNothingChosen(const Output& output) const
{
	if (!ReadsEveryField()) {
		ibString grouped;
		for (const ibString& name : ibComposerGroupingFieldsOf(output)) {
			if (!grouped.IsEmpty())
				grouped += ibT(", ");
			grouped += name;
		}
		if (!grouped.IsEmpty())
			return grouped;
	}
	return m_resolved.m_allFields.IsEmpty() ? ibString(ibT("*")) : m_resolved.m_allFields;
}

// ===========================================================================
//  WHAT IS SHOWN — the selected-fields table, resolved
// ===========================================================================
//
// ⭐ THE BODIES LIVE HERE, NOT IN THE HEADER (Max, 2026-08-28). dataComposer.h is included by the
// whole backend and by the frontend, so a static helper only this file uses cost every one of them a
// full rebuild each time a line of it changed — four in one evening. What the header states is what
// other TIERS ask for; the machinery of an answer belongs beside the answer.
// (NOT anonymous any more: these are the module.s own vocabulary and the aspect files below call
//  them — see dataComposerInternal.h, where they are stated.)

// ⭐⭐ DOES THIS COLUMN ANSWER TO THIS PATH — and the two are NOT spelled the same.
//
// A path is what a person picked: `Ref.Date`, `Sales.Qty`. The OUTPUT NAME the engine gives it drops
// a leading source qualifier and CONCATENATES the walk (`ibQueryProposedName`): `RefDate`, `Qty`.
// Comparing the two as strings therefore misses every dot-walk — and a row whose every cell was
// blanked is a row the printer does not draw at all, so a detail level printed nothing while its
// fields were plainly in the list (found live, 2026-08-28).
//
// ⚠ BOTH READINGS ARE ACCEPTED because the composer cannot tell here which segment named a source:
// `Sales.Qty` over a linked package drops `Sales`, while `Ref.Date` over one source keeps `Ref`.
// Asking the query tier would mean holding its select; accepting both spellings of one name costs
// nothing and cannot say yes to a different field — the segments are the same words in the same
// order either way.
bool ibComposerColumnAnswersTo(const ibQueryLowering::ibQueryOutputColumn& oc, const ibString& path)
{
	if (path.IsEmpty())
		return false;
	if (oc.m_name.IsSameAs(path, false) || oc.m_alias.IsSameAs(path, false))
		return true;

	ibString joined, tail;
	bool afterFirst = false;
	for (size_t at = 0; at < path.length(); ) {
		const size_t dot  = path.find(ibT('.'), at);
		const size_t stop = dot == ibString::npos ? path.length() : dot;
		const ibString segment = path.Mid(at, stop - at);
		joined += segment;
		if (afterFirst)
			tail += segment;
		afterFirst = true;
		at = stop + 1;
	}
	return oc.m_name.IsSameAs(joined, false) || oc.m_alias.IsSameAs(joined, false)
	    || (!tail.IsEmpty() && (oc.m_name.IsSameAs(tail, false) || oc.m_alias.IsSameAs(tail, false)));
}

// ⭐⭐ ONE TABLE, RESOLVED AGAINST WHAT IS IN FORCE ABOVE IT — the whole of the inheritance rule.
//
//   * an EMPTY table inherits — a node nobody has touched shows what the storey above shows, and
//     that is the state every node starts in;
//   * an `Auto` row is WHERE the inherited set lands, so a node may put its own fields before it,
//     after it, or on both sides;
//   * a table with NO `Auto` row states this node's composition whole — and its children then
//     inherit THAT, because it is the storey above them (Max, 2026-08-28: "the children further down
//     will now take from THIS element"). Refusing to inherit does not break the chain; it makes this
//     node its new beginning.
//
// ⭐⭐ ON ROWS, AND A GROUP STAYS A GROUP (docs/private/selected-field-groups.md). The same three sentences, applied to a
// tree: an `Auto` inside a group lands the inherited rows in that group; a field already placed — earlier in this
// table, or in what `into` already holds — keeps its first place, as AppendFields keeps a path's; a group left with
// nothing keeps no place, since a heading over no column is a heading over nothing.
//
// ⚠ "EMPTY INHERITS" IS THE TABLE'S RULE, NOT A GROUP'S. A group nobody filled holds nothing; only a table that says
// nothing at all stands for the storey above.

// Each row where it stands: `Auto` brings the inherited rows in (resolved already — no `Auto` in them), a group is
// resolved inside itself, a field placed before keeps that place. `placed` runs across the groups.
static void ibComposerResolveSelected(std::vector<ibSelectedFieldDescription>& into,
                                      const std::vector<ibSelectedFieldDescription>& rows,
                                      const std::vector<ibSelectedFieldDescription>& inherited,
                                      std::vector<ibString>& placed)
{
	for (const ibSelectedFieldDescription& row : rows) {
		if (!row.m_use)
			continue;   // switched off — as if it were not written: a field not shown, an Auto inheriting nothing
		if (row.IsAuto())
			ibComposerResolveSelected(into, inherited, {}, placed);
		else if (row.IsGroup()) {
			ibSelectedFieldDescription group = ibSelectedFieldDescription::Group(row.m_title, row.m_placement);
			ibComposerResolveSelected(group.m_children, row.m_children, inherited, placed);
			if (!group.m_children.empty())
				into.push_back(std::move(group));
		}
		else if (!row.m_path.IsEmpty() && std::find(placed.begin(), placed.end(), row.m_path) == placed.end()) {
			placed.push_back(row.m_path);
			into.push_back(row);
		}
	}
}

void ibComposerResolveSelected(std::vector<ibSelectedFieldDescription>& into,
                               const std::vector<ibSelectedFieldDescription>& rows,
                               const std::vector<ibSelectedFieldDescription>& inherited)
{
	std::vector<ibString> placed = ibSelectedPathsOf(into);
	// A table whose every row is switched off says what an empty one says — what is above it.
	const bool said = std::any_of(rows.begin(), rows.end(),
		[](const ibSelectedFieldDescription& row) { return row.m_use; });
	ibComposerResolveSelected(into, said ? rows : inherited, inherited, placed);
}

// ⭐ WHAT A REPORT READS WHEN NOBODY HAS CHOSEN A FIELD — the fields it groups BY, and nothing else.
// Not a star: the whole point of an empty selection is that nothing extra is shown, and a report
// still has to read what it folds by.
//
// (The RESOURCES are not here and do not need to be: an aggregate is resolved against the SOURCES,
//  not against this list, so `TOTALS SUM(Amount)` folds a column the projection never names. What
//  must be here is what the fold groups by, because a heading prints its key.)
static void AppendGroupingFields(std::vector<ibString>& into, const ibDataComposer::GroupNode& level)
{
	for (const ibGroupLineDescription& line : level.m_settings.m_group.m_lines)
		if (!line.m_path.IsEmpty())
			ibDataComposer::AppendFields(into, { line.m_path });
	for (const ibDataComposer::GroupNode& child : level.m_children)
		AppendGroupingFields(into, child);
}

std::vector<ibString> ibComposerGroupingFieldsOf(const ibDataComposer::Output& output)
{
	std::vector<ibString> fields;
	for (const std::vector<ibDataComposer::GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const ibDataComposer::GroupNode& level : *axis)
			AppendGroupingFields(fields, level);
	return fields;
}

// Each row where it stands: a field takes the first column not placed yet that answers to it — as the schema was put in
// order (dataComposerRun), so the leaves stand in the schema's order — and a group holds what its rows took; a group
// that took nothing is not one.
static void ibComposerColumnTreeOf(std::vector<ibCompositionColumnNode>& into, const ibCompositionOutputInfo& info,
                                   const std::vector<ibSelectedFieldDescription>& rows, std::vector<bool>& placed)
{
	for (const ibSelectedFieldDescription& row : rows) {
		if (row.IsGroup()) {
			ibCompositionColumnNode group;
			// …its title read in the reader's language, as a column's is (dataComposerRun) — written in one, it is itself.
			group.m_title     = ibBackendLocalization::GetTranslateGetRawLocText(row.m_title);
			group.m_placement = row.m_placement;
			ibComposerColumnTreeOf(group.m_children, info, row.m_children, placed);
			if (!group.m_children.empty())
				into.push_back(std::move(group));
			continue;
		}
		for (size_t i = 0; i < info.m_schema.size(); ++i)
			if (!placed[i] && ibComposerColumnAnswersTo(info.m_schema[i], row.m_path)) {
				placed[i] = true;
				ibCompositionColumnNode leaf;
				leaf.m_column = i;
				into.push_back(std::move(leaf));
				break;
			}
	}
}

std::vector<ibCompositionColumnNode> ibComposerColumnTreeOf(const ibCompositionOutputInfo& info,
                                                            const std::vector<ibSelectedFieldDescription>& shown)
{
	// What the tree never holds counts as placed from the start: a heading's key — the dimension area prints it —
	// and a column nobody shows.
	std::vector<bool> placed(info.m_schema.size(), false);
	for (size_t i = 0; i < info.m_schema.size(); ++i)
		placed[i] = info.m_schema[i].m_role == ibQueryLowering::ibColumnRole::Dimension || !info.ShowsColumn(i);

	std::vector<ibCompositionColumnNode> tree;
	ibComposerColumnTreeOf(tree, info, shown, placed);
	for (size_t i = 0; i < placed.size(); ++i)
		if (!placed[i]) {
			ibCompositionColumnNode leaf;
			leaf.m_column = i;
			tree.push_back(std::move(leaf));
		}
	// ⭐⭐ …AND THE RESOURCES STAND LAST, as a sheet has always put them (Max, 2026-08-28): a sheet reads "what this row
	// is", then "what it adds up to". A figure a group holds stays in its group — that is where somebody put it.
	//
	// A GROUP OF FIGURES IS A FIGURE: it stands among them, in the order it was put. Read as "what this row is", it went
	// in front of them all — a trial balance's closing balances, grouped after the opening ones and the turnovers,
	// printed first (2026-11-23). A group that holds a field as well says what the row is, and stands in front.
	const std::function<bool(const ibCompositionColumnNode&)> figure = [&](const ibCompositionColumnNode& node) {
		return node.IsGroup()
			? std::all_of(node.m_children.begin(), node.m_children.end(), figure)
			: info.m_schema[node.m_column].m_role == ibQueryLowering::ibColumnRole::Measure;
	};
	std::stable_partition(tree.begin(), tree.end(), [&figure](const ibCompositionColumnNode& node) {
		return !figure(node);
	});
	return tree;
}

// WHAT IS IN FORCE UNDER A NODE, given what was in force above it. The chain is CARRIED by whoever
// walks the tree — it is not worked out by climbing back up, for the same reason a branch is a fact
// about the node rather than a state of the walker: the walk already holds it.
std::vector<ibSelectedFieldDescription> ibComposerSelectedUnder(const std::vector<ibSelectedFieldDescription>& above,
                                                                const ibDataComposer::GroupNode& level)
{
	std::vector<ibSelectedFieldDescription> here;
	ibComposerResolveSelected(here, level.m_selected, above);
	return here;
}

// ONE NODE AND EVERYTHING UNDER IT — what it shows, what it hides on, what it orders by, and the
// same three of every node beneath. `above` is the set in force where this node stands.
//
// 🛑 THE CHILDREN WERE NOT WALKED AT ALL. Only the top level of each axis was read, so a field
// selected on a nested grouping — or its filter's column, or its sort key — never reached the query.
// The setting saved, travelled through variants and meant nothing.
static void CollectProjection(std::vector<ibString>& into, const std::vector<ibSelectedFieldDescription>& above,
                       const ibDataComposer::GroupNode& level)
{
	const std::vector<ibSelectedFieldDescription> here = ibComposerSelectedUnder(above, level);
	ibDataComposer::AppendFields(into, ibSelectedPathsOf(here));
	for (const ibFilterNodeDescription& node : level.m_settings.m_filter.m_nodes)
		ibDataComposer::AppendFilterFields(into, node);
	for (const ibSortLineDescription& line : level.m_settings.m_sort.m_lines)
		if (!line.m_path.IsEmpty())
			ibDataComposer::AppendFields(into, { line.m_path });
	for (const ibDataComposer::GroupNode& child : level.m_children)
		CollectProjection(into, here, child);
}

// ⭐ WHAT A CONDITIONAL APPEARANCE'S CONDITIONS NAME is fetched though nobody shows it — a rule that cannot see its
// field cannot hold (AttrFor asks it with "unknown = no").
static void AppendRuleFields(std::vector<ibString>& into, const ibConditionalAppearanceDescription& rules)
{
	for (const ibConditionalAppearanceRuleDescription& rule : rules.m_rules)
		if (rule.m_use)
			for (const ibFilterNodeDescription& node : rule.m_condition.m_nodes)
				ibDataComposer::AppendFilterFields(into, node);
}

static void AppendNodeRuleFields(std::vector<ibString>& into, const ibDataComposer::GroupNode& level)
{
	AppendRuleFields(into, level.m_settings.m_conditionalAppearance);
	for (const ibDataComposer::GroupNode& child : level.m_children)
		AppendNodeRuleFields(into, child);
}

std::vector<ibString> ibComposerRuleFieldsOf(const ibDataComposer::Output& output,
                                             const ibConditionalAppearanceDescription& setting)
{
	std::vector<ibString> fields;
	AppendRuleFields(fields, setting);
	AppendRuleFields(fields, output.m_settings.m_conditionalAppearance);
	for (const std::vector<ibDataComposer::GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const ibDataComposer::GroupNode& level : *axis)
			AppendNodeRuleFields(fields, level);
	return fields;
}



// ⭐ WHICH WAY THE RECORDS READ. A record declared on the COLUMN axis is a column of its own —
// "exactly as a detail record is in the rows, so in the columns" (Max, 2026-08-26) — and the fold
// has to be told, because the level itself is written last either way. Rows when nobody declared
// one: the records are read regardless, and down the page is where a report puts them.
// ⭐⭐ THE LADDER, DERIVED FROM THE SETTING — see the declaration for why it lives here and not in the
// widget that used to build it.
void ibDataComposer::BuildPrintLevels(bool tree, const std::shared_ptr<const ibBackendQueryable>& source)
{
	if (!tree) {
		// A FLAT VIEW IS A FLAT READ, and it wins over a stored grouping — the same rule the model's
		// own paging follows (a flat List view passes the ignore-parent sentinel and the grouping is
		// off). Said once, here, so the two roads cannot answer it differently.
		ibSettingsDescription flat = GetCurrentSettingsDesc();
		flat.m_group.Clear();
		SetUserSettingsDesc(flat);
		TrimLevels(0);
		return;
	}

	// AN AUTHOR'S LADDER STANDS AS IT IS. A report declares its levels; this is for a composition
	// whose structure lives in a SETTING, which is what a list is.
	if (!LevelChain().empty())
		return;

	// WHAT THE SOURCE CALLS ITS OWN ROW, and whether it has a tree at all. Both are facts about the
	// source, so both are asked of it — a widget cannot know them and should never have been asked.
	ibString identity;
	bool     hasTree = false;
	if (source != nullptr) {
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = source->GetPrimaryKeyColumns();
		if (key.size() == 1 && key.front() != nullptr) {
			identity = key.front()->GetName();
			// ⚠ A LIST WALKS A TREE ONLY WHERE THE ARRANGEMENT IS ONE (queryable.h, GetHierarchyType): folders,
			// or items — a chart of accounts, an account under an account. Asked as "is there a parent column", a
			// source whose parent builds no hierarchy (ParentOnly) would get a tree rung here that the list's own
			// model does not browse, served as a grouping: every row a heading of itself.
			const ibHierarchyType arrangement = source->GetHierarchyType();
			hasTree  = arrangement == ibHierarchyType::eItems || arrangement == ibHierarchyType::eFolders;
		}
	}

	// ⭐⭐ A TREE RUNG IS A RUNG — ANY NUMBER OF THEM, IN ANY ORDER. A rung unfolds ITS OWN reference, so
	// a counterparty tree with a goods tree inside each of them is two recursions that never meet: each
	// stands on a different field (Max, 2026-08-29: *"we can output several hierarchies, and the order does
	// not matter"*).
	//
	// 🛑 TWO RULES WERE PROPOSED HERE AND BOTH ARE WRONG, which is worth keeping so neither comes back:
	//   * "the tree is always LAST" — a working report of the same shape refutes it: counterparty → goods
	//     (tree) → period, the tree in the MIDDLE with an ordinary grouping hanging off its concrete elements.
	//   * "there is only ONE tree" — I argued it from "a row nests one way", which is true only of two rungs
	//     over the SAME field. Over two different references there is no conflict at all.
	// What is genuinely impossible is the same field twice — a level repeated is a fold repeated — and that
	// is checked below, where the source's own tree is offered.
	bool identityNamed = false;
	for (const ibGroupLineDescription& line : GetAvailableGroupDesc().m_lines) {
		if (line.m_path.IsEmpty())
			continue;
		AppendLevel(line.m_path, line.m_kind);
		identityNamed = identityNamed || (!identity.IsEmpty() && line.m_path == identity);
	}

	// ⭐ THE TREE IS A LEVEL OVER THE ROW'S OWN REFERENCE — the source's own, offered where a person set no
	// grouping. Under a grouping it is theirs to name (the row's reference, Hierarchy), and a tree rung under a
	// heading stays SAYABLE that way (2026-08-29). Offered under every heading unasked, a list grouped by a
	// name opened each heading onto the catalog's ROOTS of that name — empty for an element in a folder —
	// while the sheet walked its folders to it (2026-11-13, Max: "grouped by name: a group and the value
	// inside"). …only where there IS a tree, and only if that field is not already a level — a level
	// repeated is a fold repeated.
	if (hasTree && !identityNamed && !identity.IsEmpty() && LevelChain().empty())
		AppendLevel(identity, ibQueryDimUnfold::Hierarchy);

	if (LevelChain().empty())
		return;   // nothing folded — every row is a record already, and a ladder of one records level is not one

	// ⭐⭐ …AND A LEVEL OF RECORDS AT THE BOTTOM. Headings are what a fold is FOR, so an output always
	// writes them; ROWS are written only by an output whose ladder NAMES them.
	//
	// 🛑 A RULE OF MY OWN STOOD HERE AND IS REMOVED. It skipped this level whenever the deepest rung
	// grouped by the row's identity, reasoning that such a node IS the row and a record under it prints
	// the same line twice. The reasoning is right and the PLACE is wrong: the fold already states it,
	// per level, where it can SEE the level's key (`keyIsTheRow`, queryComposer.cpp). Being a second
	// answer it was also a worse one — it fired on spellings the fold does not, and emptied every
	// heading of its own fields. Two builds, two wrong shapes, no gain (Max, 2026-08-29: *"roll them
	// back, they carry no value"*).
	GroupNode records;
	records.m_kind = ibCompositionLevelKind::Details;
	LevelChain().push_back(std::move(records));
}

ibTotalsAxis ibDataComposer::DetailAxisOf(const Output& output)
{
	for (const GroupNode& level : output.m_columnGroups)
		if (level.IsDetailRecords())     // …asked the one way — see IsDetailLevel
			return ibTotalsAxis::Columns;
	return ibTotalsAxis::Rows;
}

const ibDataComposer::GroupNode* ibDataComposer::DetailLevelOf(const Output& output)
{
	for (const std::vector<GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const GroupNode& level : *axis)
			if (level.IsDetailRecords())
				return &level;
	return nullptr;
}

// ⭐ SWITCHED OFF READS AS NOT WRITTEN — a line a person switched off without taking it out (m_use) stays in the
// setting and goes from what is run, in the same sieves that take out what this base does not use.
template <typename TLine>
static void ibDropSwitchedOff(std::vector<TLine>& lines)
{
	std::erase_if(lines, [](const TLine& line) { return !line.m_use; });
}

ibGroupDescription ibDataComposer::GetAvailableGroupDesc() const
{
	ibGroupDescription group = GetCurrentGroupDesc();
	ibDropSwitchedOff(group.m_lines);
	std::erase_if(group.m_lines,
		[this](const ibGroupLineDescription& line) { return !IsAvailable(line.m_path); });
	return group;
}

ibSortDescription ibDataComposer::GetAvailableSortDesc() const
{
	ibSortDescription sort = GetCurrentSortDesc();
	ibDropSwitchedOff(sort.m_lines);
	return sort;
}

bool ibDataComposer::IsArranged(const ibString& field) const
{
	if (GroupCount() != 0 || GetCurrentFilterDesc().IsOk())
		return true;
	const ibSortDescription sort = GetAvailableSortDesc();
	return std::any_of(sort.m_lines.begin(), sort.m_lines.end(), [&field](const ibSortLineDescription& line) {
		return field.IsEmpty() || line.m_path.BeforeFirst(ibT('.')).IsSameAs(field, false);
	});
}

// A selected-fields table less its rows switched off and its rows on a field this base does not use (`Auto` names no
// field and stays), inside its groups too — and a group that held only such rows goes with them: a heading over no
// column heads nothing.
static void ibDropUnavailableRows(std::vector<ibSelectedFieldDescription>& rows, const ibDataComposer& composer)
{
	std::erase_if(rows, [&composer](ibSelectedFieldDescription& row) {
		if (!row.m_use)
			return true;
		if (row.IsGroup()) {
			const bool held = !row.m_children.empty();
			ibDropUnavailableRows(row.m_children, composer);
			return held && row.m_children.empty();
		}
		return !row.IsAuto() && !composer.IsAvailable(row.m_path);
	});
}

// A ladder of levels less what is switched off and what this base does not use. A level switched off goes with all
// under it, as if taken out; a grouping or sort line switched off goes as if not written — a level left with no
// grouping line so is the detail records, as one whose lines were deleted. A grouping line on an unavailable field
// goes, and a level it leaves with no line goes too — its children take its place, so what it held still prints, one
// storey up.
static void ibDropUnavailableLevels(std::vector<ibLevelDescription>& levels, const ibDataComposer& composer)
{
	std::vector<ibLevelDescription> kept;
	kept.reserve(levels.size());
	for (ibLevelDescription& level : levels) {
		if (!level.m_use)
			continue;
		ibDropUnavailableLevels(level.m_children, composer);
		ibDropUnavailableRows(level.m_selected, composer);
		ibDropUnavailableRows(level.m_settings.m_selected, composer);
		ibDropSwitchedOff(level.m_settings.m_sort.m_lines);

		std::vector<ibGroupLineDescription>& lines = level.m_settings.m_group.m_lines;
		ibDropSwitchedOff(lines);
		const bool grouped = !lines.empty();
		std::erase_if(lines, [&composer](const ibGroupLineDescription& line) {
			return !composer.IsAvailable(line.m_path);
		});
		if (grouped && lines.empty()) {
			for (ibLevelDescription& child : level.m_children)
				kept.push_back(std::move(child));
			continue;
		}
		kept.push_back(std::move(level));
	}
	levels = std::move(kept);
}

void ibDataComposer::ApplyAvailableStructure()
{
	const ibFeatureOptionGate::AsApplication asTheApplication;   // one view of the options for the whole load
	DropMemos();   // a run reads the options — and the catalogs' trees — as they stand now

	const std::vector<ibOutputDescription>& stored = GetCurrentStructure();
	if (stored.empty())
		return;
	m_outputs.resize(stored.size());
	for (size_t i = 0; i < stored.size(); ++i) {
		ibOutputDescription& live = m_outputs[i];   // the base part — the driver each output has stays
		live = stored[i];   // switched off as a whole, it stays, and is not read (Declares)
		ibDropSwitchedOff(live.m_settings.m_sort.m_lines);
		ibDropUnavailableRows(live.m_selected, *this);
		ibDropUnavailableLevels(live.m_rowGroups, *this);
		ibDropUnavailableLevels(live.m_columnGroups, *this);
	}
}

std::vector<ibSelectedFieldDescription> ibDataComposer::SelectedFor(const Output& output) const
{
	// 🛑 THE BASE GOES THROUGH THE SAME SIEVE. Taking it as it stands let a duplicate that was
	// already inside it reach the SELECT list, and a derived table refuses two columns of one name:
	// "column FLD1022_TYPE was specified multiple times for derived table Q_SUB0" (Firebird -104,
	// measured 2026-08-24). A field named twice is named once.
	//
	// ⭐⭐ FOUR STOREYS, AND EACH ONE RESOLVES AGAINST THE ONE ABOVE IT:
	//
	//   composition (the AUTHOR) → the setting in force (the READER) → output → node
	//
	// The reader's storey is what makes "I want to see these columns" a setting rather than a change
	// to the report — the same division the filter and the sort already have.
	//
	// THE COMPOSITION SPEAKS FIRST, and it has nothing above it: an `Auto` row there stands for
	// nothing and simply contributes nothing.
	// ⚠ …AND THE AUTHOR'S OWN TABLE IS THE SAFETY NET, NOT A FLOOR UNDER THE READER. While nobody has
	// set anything it is what the report shows; once a reader HAS a setting, theirs answers — and an
	// empty table of theirs means empty. Seeding the pile with the author's rows made "I removed the
	// columns" unsayable: an empty reader storey inherits what it is piled on (Max, 2026-08-29).
	std::vector<ibSelectedFieldDescription> base;
	if (!ReaderHasSetting())
		ibComposerResolveSelected(base, m_commonSelected, {});

	// ⚠ ASKED OF THE PART, not of the whole setting: GetCurrentSettingsDesc assembles a COPY of every
	// section, and this is called once per output and again for the projection.
	std::vector<ibSelectedFieldDescription> byReader;
	ibComposerResolveSelected(byReader, GetCurrentSelectedDesc(), base);

	std::vector<ibSelectedFieldDescription> selected;
	ibComposerResolveSelected(selected, output.m_selected, byReader);
	// …and what this base does not use is not shown, whichever storey named it (IsAvailable).
	ibDropUnavailableRows(selected, *this);
	// WHAT A NODE NAMES IS **NOT** HERE — deliberately. This is what the report SHOWS down to the
	// output, and a node's own fields are what IT shows.
	return selected;
}

std::vector<ibSelectedFieldDescription> ibDataComposer::SelectedFor(const Output& output, const GroupNode& level) const
{
	return ibComposerSelectedUnder(SelectedFor(output), level);
}

// ⭐ WHAT IS SHOWN — the same walk as the projection below, minus what is only READ. A filter and a
// sort name fields the query must fetch; a report does not print them for that. A node's own rows hang after what
// the output shows, groups and all, a field shown already keeping its first place.
static void CollectShown(std::vector<ibSelectedFieldDescription>& into,
                         const std::vector<ibSelectedFieldDescription>& above,
                         const ibDataComposer::GroupNode& level)
{
	const std::vector<ibSelectedFieldDescription> here = ibComposerSelectedUnder(above, level);
	ibComposerResolveSelected(into, here, {});   // resolved already — copied in, what is placed staying where it is
	for (const ibDataComposer::GroupNode& child : level.m_children)
		CollectShown(into, here, child);
}

std::vector<ibSelectedFieldDescription> ibDataComposer::ShownFor(const Output& output) const
{
	const std::vector<ibSelectedFieldDescription> atOutput = SelectedFor(output);
	std::vector<ibSelectedFieldDescription> shown = atOutput;
	for (const std::vector<GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const GroupNode& level : *axis)
			CollectShown(shown, atOutput, level);
	return shown;
}

// ⭐⭐ A DETAIL RECORD SHOWS WHAT IS LEFT UNDER THE HEADINGS — so where nothing is left, there is none.
//
// "Where the groupings end, the detail record follows, showing what is left under the headings above"
// (Max, 2026-08-22). What is left is the fields the output SHOWS that no heading above it printed and
// that are not its figures. An output that shows only its grouping fields and its resources has nothing
// left — a record under the deepest heading would repeat that heading's key with the same figure beside
// it — so there are no records to read (Max, 2026-09-12: *"if you added only the grouping columns to the
// selection and no others, there can be no detail records by definition — the groups above printed
// them"*).
//
// What it cost to read them anyway: the payroll sheet (rows department → employee, a column per
// calculation kind, the amount as its only selected field) folded 126 thousand records and a cell
// across each of them — 252 thousand of its 419 thousand nodes — that no line of it prints, and its
// fold and its walk spent most of themselves on them (MEASURED 2026-09-12, Debug).
//
// ⚠ ASKED OF WHAT IS SHOWN, NOT OF WHAT IS READ. A filter or a sort fetches a field nobody shows, and
// such a field gives a record nothing to print.
// ⚠ AN EMPTY SELECTION IS ANSWERED THE WAY THE READ ANSWERS IT (WhenNothingChosen): a report that
// groups reads its grouping fields alone — nothing left — while a list, or an output that groups by
// nothing, reads every field, and there the records are the point.
bool ibDataComposer::WantsDetails(const Output& output) const
{
	if (!HasGroupingFields(output) && DetailLevelOf(output) == nullptr)
		return false;   // no heading to stand under, and no records node asking for them

	const std::vector<ibString> shown = ibSelectedPathsOf(ShownFor(output));
	if (shown.empty())
		return ReadsEveryField() || !HasGroupingFields(output);

	// What the headings print — the output's ladder, and a reader's own grouping where one replaces it.
	std::vector<ibString> grouped = ibComposerGroupingFieldsOf(output);
	for (const ibGroupLineDescription& line : GetAvailableGroupDesc().m_lines)
		if (!line.m_path.IsEmpty())
			grouped.push_back(line.m_path);

	for (const ibString& name : shown) {
		bool printedAbove = false;
		for (const ibString& key : grouped)
			if (key.IsSameAs(name, false)) { printedAbove = true; break; }
		// A figure is picked by the name it answers to, or by the field it folds — see TOTALS below.
		for (size_t i = 0; !printedAbove && i < m_resources.size(); ++i)
			printedAbove = name.IsSameAs(m_resources[i].AnswersTo(), false) || name.IsSameAs(m_resources[i].m_path, false);
		if (!printedAbove)
			return true;   // a field no heading prints — the records are where it is shown
	}
	return false;
}

std::vector<ibString> ibDataComposer::ProjectionFor(const Output& output) const
{
	const std::vector<ibSelectedFieldDescription> atOutput = SelectedFor(output);
	std::vector<ibString> selected = ibSelectedPathsOf(atOutput);
	for (const std::vector<GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const GroupNode& level : *axis)
			CollectProjection(selected, atOutput, level);
	// ⭐ …AND WHAT THE CONDITIONAL APPEARANCE LOOKS AT, read IN ADDITION to the selection — never in its place. An
	// empty selection is not "nothing": it is answered by WhenNothingChosen, and a list answers it with EVERY field
	// (and its rules' walks beside them, RenderTextFor). Named alone they were read alone — a list with one rule on
	// AccountDr read that one column and blanked every other, on every row, the rule's or not (2026-09-30, the run:
	// 15 columns → 1).
	if (!selected.empty())
		AppendFields(selected, ibComposerRuleFieldsOf(output, GetCurrentConditionalAppearanceDesc()));
	return selected;
}

// ⭐ A RESOURCE IS PICKED BY ITS NAME AND READ BY WHAT IT FOLDS.
//
// The fields table offers a resource under the name it was given — `COUNT(Employee) AS People` is
// "People" to whoever ticks it — and that name exists only in TOTALS. Projected as it was, it went to
// the author's query as a column: `unknown attribute 'People' on source 'AuthorQuery'` (payroll demo,
// 2026-09-10), and the way round it — ticking `Employee` instead — printed the head count under the
// heading "Employee". So a name that is a resource's own (an alias its path does not share) is read as
// the fields the resource folds: its path, or the columns its expression mentions. A resource whose
// alias IS its path (`SUM(Days) AS Days`) is also a column, and stays one.
static void AppendColumnsOf(const ibQueryAstExprPtr& e, std::vector<ibString>& into)
{
	if (!e)
		return;
	if (e->m_kind == ibQueryAstExprKind::Column) {
		ibString path;
		for (const ibString& segment : e->m_path)
			path += (path.IsEmpty() ? ibString() : ibString(ibT("."))) + segment;
		if (!path.IsEmpty())
			ibDataComposer::AppendFields(into, { path });
		return;
	}
	ibQueryForEachOperand(*e, [&into](const ibQueryAstExprPtr& child) { AppendColumnsOf(child, into); });
}

// ⭐ …AND A FIGURE NAMED LIKE A FIELD THE SOURCE PUBLISHES READS THAT FIELD TOO (#737). `CASE WHEN SUM(Lines) = 0 THEN 0
// ELSE SUM(Ms) / SUM(Lines) END AS PerLine` over a query that publishes `PerLine` is one field shown two ways: the
// headings carry the figure, a detail row the query's own value — the selected field of that name IS the figure's
// column (lowerDerived). Read as the figure's columns alone, the field was gone from the rows.
static std::vector<ibString> ReadOf(const std::vector<ibString>& projected,
                                    const std::vector<ibResourceDescription>& resources,
                                    const std::function<bool(const ibString& path)>& publishes)
{
	std::vector<ibString> read;
	for (const ibString& name : projected) {
		const ibResourceDescription* named = nullptr;
		for (const ibResourceDescription& resource : resources)
			if (!resource.m_alias.IsEmpty() && resource.m_alias.IsSameAs(name, false)
			    && !resource.m_alias.IsSameAs(resource.m_path, false)) {
				named = &resource;
				break;
			}
		if (named == nullptr) {
			ibDataComposer::AppendFields(read, { name });
			continue;
		}
		if (!named->m_func.IsEmpty()) {
			if (named->m_path != ibT("*"))
				ibDataComposer::AppendFields(read, { named->m_path });
			continue;
		}
		// NO FUNCTION: the path is the expression (see the TOTALS writer below), and what it folds is
		// every column it names. Read by the query's own parser; a text that does not parse reads
		// nothing here and is refused where TOTALS is parsed, in the parser's words.
		if (publishes(name))
			ibDataComposer::AppendFields(read, { name });
		try { AppendColumnsOf(ibQueryParser().ParseExpression(named->m_path), read); }
		catch (const ibCoreException&) {}
	}
	return read;
}

ibString ibDataDBComposer::RenderText() const
{
	// THE FIRST OUTPUT is what "the composer's query" has always meant — a list has exactly one.
	return RenderTextFor(Root());
}

// RENDER ONE OUTPUT: its own levels, its own filter and sort, its own selected fields. The
// RESOURCES are the composition's and every output rolls the same ones, which is why they are read
// off `m_resources` here rather than off the output.
ibString ibDataDBComposer::RenderTextFor(const std::vector<const Output*>& outputs) const
{
	// The settings that are not a ladder belong to all of them alike — see AppendSettingsClauses.
	const Output& output = *outputs.front();

	// ⭐ EVERY BRANCH'S FIELDS, ONCE. One read has one projection, so what it publishes is the UNION
	// of what the branches asked for; each of them prints its own out of that (SchemaFor). Deduped by
	// NAME, because two outputs naming the same field are naming one column — projecting it twice
	// would publish two columns answering to one name, and a reader would get whichever came first.
	const auto publishes = [this](const ibString& name) { return SourceField(name) != nullptr; };
	std::vector<ibString> projected;
	for (const Output* out : outputs) {
		for (const ibString& name : ReadOf(ProjectionFor(*out), m_resources, publishes)) {
			bool already = false;
			for (const ibString& have : projected)
				if (have.IsSameAs(name, false)) { already = true; break; }
			if (!already)
				projected.push_back(name);
		}
	}
	// Anything asked of this read — by the composition above it or by the output itself. Miss one
	// and the author's verbatim text is handed back unchanged, with the setting silently dropped.
	const bool hasSettings = !ProjectionFor(output).empty()
	                       || output.m_settings.m_filter.IsOk() || output.m_settings.m_sort.IsOk()
	                       || !m_scopeConditions.empty() || !m_scopeNodes.empty()
	                       || !m_resources.empty() || !ChainFrom(output).empty()
	                       || GetCurrentSettingsDesc().IsOk();   // …and whatever composes

	// ⚠ THE VERBATIM ROAD IS FOR ONE QUERY ONLY. Handing a PACKAGE back untouched reads as "nothing
	// was asked of it", and something was: the `LINK` section is not a statement, so whoever parses
	// the text afterwards takes its last SELECT and the relations are silently gone — a smaller
	// answer, quietly. A package is therefore always stood on (SplitSourceText), settings or not.
	if (!m_sourceText.IsEmpty()) {
		SplitSourceText();
		if (!hasSettings && m_resolved.m_preamble.IsEmpty())
			return m_sourceText;   // the author's text, verbatim — nothing is being asked of it
	}

	// ⭐ SETTINGS OVER AN AUTHOR'S QUERY — the seam this used to refuse.
	//
	// The author's query is not edited. It becomes a NESTED SOURCE, and the filter, the sort and the
	// grouping are written OVER it:
	//
	//     SELECT * FROM (<the author's query>) AS AuthorQuery WHERE … ORDER BY … TOTALS …
	//
	// which is the only reading that is right in every case: a WHERE injected INTO the author's text
	// would run before their own aggregates, their DISTINCT and their TOP, and would quietly answer a
	// different question than the one the user typed into the filter.
	//
	// Nothing new was needed for it. A subquery source round-trips (queryRender / queryParser), the
	// lowering realises it (WrapSelectAsQueryable), and the optimizer's FROM-subquery flattening folds
	// the plain case straight back into ONE server-side SELECT — so a simple author query with a
	// filter costs exactly what it did before there was a filter. (queryRewrite.h rule 2.)
	//
	// The paths the settings name are the query's OUTPUT names, which is what a host offers a person
	// to pick from (a dynamic list vends them as its column collection) — the same names, both sides.
	if (!m_sourceText.IsEmpty()) {
		ibString authorProj;
		for (const ibString& name : ReadOf(ProjectionFor(output), m_resources, publishes)) {
			if (!authorProj.IsEmpty())
				authorProj += ibT(", ");
			authorProj += name;
			// ⭐ …AND WHAT A PERSON SAID IT IS IN A BALANCE — the Fields page's word, written the way the query
			// says it (`Opening ROLE OPENING`). What the source says needs no word: it travels with the column.
			authorProj += RoleSaidFor(name);
		}
		// ⭐ …AND A PACKAGE IS NOT WRAPPED, IT IS STOOD ON. `(SELECT …; SELECT …)` is not a query, so
		// the statements that PREPARE stay ahead of the composer's own select and what it reads FROM
		// is what the package produces — the linked selections, or its last statement. See
		// SplitSourceText: this is the only line that has to know there is a difference.
		SplitSourceText();

		// No explicit selection: everything the nested query yields. `*` and not a reflected list,
		// because the nested query's columns are ITS business — asking what they are would mean
		// resolving the text here, and the lowering is about to do that anyway.
		ibString text;
		if (!m_resolved.m_preamble.IsEmpty())
			text = m_resolved.m_preamble + ibT("\n;\n");
		text += ibT("SELECT ") + (authorProj.IsEmpty() ? WhenNothingChosen(output) : authorProj)
			+ ibT("\nFROM ") + m_resolved.m_from;
		AppendSettingsClauses(text, outputs);
		return text;
	}

	if (m_sources.empty())
		ibBackendException::Error(_("Composer: no source is set"));
	// (RESOURCES WITH NO GROUPING ARE NO LONGER REFUSED. They are a grand total, and the clause
	//  writer says so with `BY OVERALL` — see AppendSettingsClauses. Refusing them was a rule about
	//  what the RENDERER could write, stated as if it were a rule about what a report may ask for.)
	//
	// NB: TotalBy WITHOUT an aggregate is valid — "TOTALS BY <dim>" is a pure grouping
	// / hierarchy with no rolled aggregate (a list grouped by a field).

	// --- the projection -------------------------------------------------------
	// (`projected` was worked out at the top: the UNION of what every branch asks for, deduped by
	//  name. One read has one projection, whether it serves one output or several.)
	ibString proj;
	if (!projected.empty()) {
		for (const ibString& name : projected) {
			if (!proj.IsEmpty())
				proj += ibT(", ");
			proj += name;
		}
	}
	else {
		// ⭐ A REPORT READS WHAT IT FOLDS BY, not the whole table. The reflection below is the LIST's
		// answer — its columns are its source's — and asking the factory for every column of a table
		// nobody chose from is exactly the waste the selected-fields table exists to remove.
		//
		// It fills the same `proj` the branch above fills, so the FROM and the joins below are built
		// once, by the code that already knows how.
		if (!ReadsEveryField()) {
			for (const ibString& name : ibComposerGroupingFieldsOf(output)) {
				if (!proj.IsEmpty())
					proj += ibT(", ");
				proj += name;
			}
		}

		// No explicit selection: ALL the (single) source's columns — READ-ONLY
		// reflection through the factory; execution still flows through the text.
		if (proj.IsEmpty() && m_sources.size() > 1)
			ibBackendException::Error(_("Composer: joined sources need an explicit Select list"));

		const Source& s0 = m_sources.front();

		// THE FIELDS OF THE SOURCE, asked of the door its field list asks (RefreshSourceFields): a TRANSIENT
		// (RAM / temp) source registered via FromSource(queryable) answers off the live queryable (the factory
		// carries no descriptor for it); a metaobject source's DESCRIPTOR answers by name (READ-ONLY dictionary),
		// with no arguments — the text below names the source with none.
		// …and the source is only asked when the groupings above did not answer: a report that folds
		// by something has already said what it reads.
		if (proj.IsEmpty()) {
		const auto dit = m_directSources.find(s0.m_name);
		const std::shared_ptr<const ibBackendQueryable> direct = dit != m_directSources.end() ? dit->second : nullptr;
		const ibQueryableSourceDescriptor* descriptor = nullptr;
		if (dit == m_directSources.end()) {
			const ibSourceMetaDataScope application(m_metaData);
			const ibQueryableFactory* const factory = ibSourceMetaDataScope::GetFactory();
			if (factory == nullptr)
				ibBackendException::Error(_("Composer: the query engine is not available (no application data)"));
			descriptor = factory->FindDescriptor(s0.m_namespace, s0.m_name);
		}
		if (direct == nullptr && descriptor == nullptr)
			ibBackendException::Error(_("Composer: unknown source '%s.%s'"), s0.m_namespace, s0.m_name);

		// ⚠ A SWITCHED-OFF FIELD IS NOT READ. The source still vends it (the record's own load asks for it),
		// but the find by name does not answer it — so spelling it here refused the whole read: a chart of
		// accounts has no IsFolder, and its list would not open. The same gate the query seed and the field
		// catalogue ask.
		for (const std::shared_ptr<const ibBackendQueryColumn>& col : direct != nullptr ? direct->GetQueryColumns() : descriptor->GetQueryColumns({})) {
			if (col == nullptr || col->GetName().IsEmpty() || !col->IsAllowed())
				continue;
			if (!proj.IsEmpty())
				proj += ibT(", ");
			proj += col->GetName();
		}
		if (proj.IsEmpty())
			ibBackendException::Error(_("Composer: source '%s.%s' exposes no columns"), s0.m_namespace, s0.m_name);

		// ⭐ …AND WHAT A RULE LOOKS AT THROUGH A REFERENCE (`Recorder.Supplier`). Every field of the source is read here,
		// a walk from one is not — and a rule that cannot see its field cannot hold: a list's rule on a document's
		// supplier painted nothing (2026-09-30). A plain name is one of the columns above (or switched off, and not to
		// be spelled); a path this source cannot walk is left out, so a stale rule never takes the list down with it.
		std::vector<ibString> walked;
		for (const Output* out : outputs)
			for (const ibString& path : ibComposerRuleFieldsOf(*out, GetCurrentConditionalAppearanceDesc())) {
				if (path.Find(ibT('.')) == ibNOT_FOUND)
					continue;
				const ibQueryAstExprPtr column = ibQueryColumnFromPath(path);
				if (column && !column->m_path.empty() && !WalkPath(column->m_path).m_name.IsEmpty())
					AppendFields(walked, { path });
			}
		for (const ibString& path : walked)
			proj += ibT(", ") + path;
		}
	}

	// --- the clauses ----------------------------------------------------------
	ibString text = ibT("SELECT ") + proj
		+ ibT(" FROM ") + m_sources[0].m_namespace + ibT(".") + m_sources[0].m_name;

	// Additional sources: the language's auto-join-by-reference (ON omitted).
	for (size_t i = 1; i < m_sources.size(); ++i)
		text += ibT(" JOIN ") + m_sources[i].m_namespace + ibT(".") + m_sources[i].m_name;

	AppendSettingsClauses(text, outputs);
	return text;
}

// WHERE / ORDER BY / TOTALS — the settings, written the same way whichever source they stand over.
// A composed source and an author's query differ in their FROM and in nothing else: the filter a
// person set is the same filter, and two spellings of it would be two chances to drift.
// ⭐ ONE GROUPING LINE, WRITTEN AS THE QUERY SAYS IT — `<path> [HIERARCHY] [PERIODS(unit, from, to)]`.
//
// The FORM is `ibRenderTotalField`'s (queryRender.cpp) and this is the same sentence written from
// the stored side: a description holds the bounds as TEXT (a description goes to a file, an
// expression tree does not), so there is nothing to render them from — they are already what the
// author typed, usually `&Parameter`.
//
// ⚠ A BOUND LEFT OUT MEANS "FROM THE DATA" and keeps its position: `PERIODS(Month, , &To)`. Filling
// one in would be this writer answering a question the person left open.
static void ibAppendGroupLine(ibString& text, const ibGroupLineDescription& line)
{
	text += line.m_path;
	if (line.m_kind == ibQueryDimUnfold::Hierarchy)
		text += ibT(" ") + ibQueryKeywordText(ibQueryKeyword::Hierarchy);
	else if (line.m_kind == ibQueryDimUnfold::HierarchyOnly)
		text += ibT(" ") + ibQueryKeywordText(ibQueryKeyword::HierarchyOnly);

	if (!line.m_periods.IsOk())
		return;
	text += ibT(" ") + ibQueryKeywordText(ibQueryKeyword::Periods) + ibT("(") + line.m_periods.m_unit;
	if (!line.m_periods.m_from.IsEmpty())
		text += ibT(", ") + line.m_periods.m_from;
	if (!line.m_periods.m_to.IsEmpty())
		text += (line.m_periods.m_from.IsEmpty() ? ibT(", , ") : ibT(", ")) + line.m_periods.m_to;
	text += ibT(")");
}

// ⭐⭐ THE OUTPUTS THIS TEXT IS WRITTEN FOR — one of them in the ordinary case, several when they
// share the read as BRANCHES. ONE list and not "an output plus the others": the first output is not
// a different kind of thing from the rest, and saying it twice would leave two places to disagree
// about which of them the WHERE and the ORDER BY came from (Max, 2026-08-27, on the first shape of
// this: why does it take the array of outputs AND an output of its own?).
//
// Everything that is NOT a ladder — the scope filter, the order, the resources — is shared by
// construction: outputs only ever share a read when those already agree (BranchableOutputs), so
// they are read off the first and no branch can quietly carry its own.
// ⭐ ONE CONDITION INTO A QUERY — declared where the two roads a setting travels are described.
// A null condition is the ordinary case (nothing was filtered) and must read as "leave it alone",
// so every caller can hand over whatever BuildFilterAst gave it without asking first.
void ibDataDBComposer::AndWhere(ibQuerySelect& ast, const ibQueryAstExprPtr& condition)
{
	if (condition == nullptr)
		return;
	if (ast.m_where == nullptr) {
		ast.m_where = condition;
		return;
	}
	ibQueryAstExprPtr both = ibQueryAstExpr::Make(ibQueryAstExprKind::Logical);
	both->m_isOr = false;
	both->m_lhs  = ast.m_where;
	both->m_rhs  = condition;
	ast.m_where  = both;
}

// ⭐⭐ A RESOURCE NOBODY SELECTED IS NOT COMPUTED (Max, 2026-08-28: "resources are exactly the same — a resource that does
// not take part you throw out; it starts being used the moment you switch that field on in the settings"). A declared
// resource is an OFFER, and what a report shows is what somebody chose; folding a figure no cell prints costs the server
// an aggregate for nothing.
//
// ⚠ ASKED OF THE SELECTION IN FORCE FOR THESE OUTPUTS, by the name the resource answers to — its alias where it has one,
// its path where it does not, which is what a person picks in the fields table either way.
//
// 🛑 AND AN EMPTY TABLE EXCLUDES EVERYTHING — there is no "nobody said anything, so show it all" (Max, 2026-08-28: "there
// is nothing in the selected fields — that is the same as the report printing nothing"). The AUTHOR states the
// composition and the order at the ROOT of their variant; that is the work of laying a report down, and a report where it
// was never done shows nothing rather than guessing.
//
// The one composition this does not apply to is a LIST, which answers the other question (ReadsEveryField): its columns
// are its source's, so everything it declares is shown.
std::vector<const ibResourceDescription*> ibDataDBComposer::ResourcesFor(const std::vector<const Output*>& outputs) const
{
	std::vector<ibString> shown;
	for (const Output* out : outputs)
		for (const ibString& name : ProjectionFor(*out))
			if (std::find(shown.begin(), shown.end(), name) == shown.end())
				shown.push_back(name);
	std::vector<const ibResourceDescription*> folded;
	for (const ibResourceDescription& resource : m_resources)
		if (ReadsEveryField() || std::any_of(shown.begin(), shown.end(), [&resource](const ibString& name) {
			    return name.IsSameAs(resource.AnswersTo(), false) || name.IsSameAs(resource.m_path, false);
		    }))
			folded.push_back(&resource);
	return folded;
}

void ibDataDBComposer::AppendSettingsClauses(ibString& text, const std::vector<const Output*>& outputs) const
{
	const Output& output = *outputs.front();
	// ⭐ WHERE A FILTER SITS DECIDES WHAT IT DOES (Max):
	//
	//   * ON THE OUTPUT — it REMOVES ROWS. This is the report's subject ("only this warehouse"), and
	//     everything, totals included, is computed over what is left. That is the WHERE below.
	//   * ON A LEVEL — it HIDES HEADINGS, and the rows keep counting. Deleting five rows three
	//     levels down would move the grand total, and a total that shifts because somebody tidied a
	//     sub-heading is a number nobody can defend. Applied on the WALK instead (see RunOutput).
	//
	// So a level's filter is deliberately NOT written here.
	// THE COMPOSITION'S OWN FILTER FIRST, then the output's. Both exclude; the first excludes for
	// every output there is, so no output can see more than it admits.
	bool wrote = false;
	auto appendFilters = [this, &text, &wrote](const std::vector<FilterItem>& filters) {
		for (const FilterItem& f : filters) {
			text += (wrote ? ibT(" AND ") : ibT(" WHERE "));
			// ⭐ A HEADING OF NO VALUE HOLDS THE ROWS THAT HAVE NONE — a NULL key, what a walk that reached nothing is filed
			// under — and those are found by IS NULL: a NULL is equal to nothing.
			const auto held = m_params.find(f.m_param);
			if (f.m_op == ibT("=") && held != m_params.end() && held->second.IsNull())
				text += f.m_path + ibT(" IS NULL");
			else
				text += f.m_path + ibT(" ") + f.m_op + ibT(" &") + f.m_param;
			wrote = true;
		}
	};
	appendFilters(m_scopeConditions);
	// (The output's OWN filter is a description now, and it is ANDed into the parsed AST rather than
	//  written into the text — see RunOutput. A tree condition is never rendered and re-parsed.)

	// THE ORDER: the output's own when it stated one, otherwise the one in force. A level's sort
	// orders that level's headings and is applied on the walk — it is not this clause.
	//
	// ⭐ AND WHICHEVER IT IS, IT REPLACES THE OTHER WHOLE. A setting is one thing; taking its sort
	// and somebody else's filter would be running on a setting nobody wrote. In force = the reader's
	// if they set one, else the author's.
	//
	// 🛑 THERE WAS A THIRD ANSWERER HERE — the flat `m_commonSorts`, reached only when neither
	// section said anything. Everything the imperative door wrote went there, so a click on a column
	// heading was ignored the moment the list had a sort setting (2026-08-24). One store now: the
	// door writes the reader's section, so the two cannot disagree.
	const ibSortDescription& order = output.m_settings.m_sort.IsOk()
		? output.m_settings.m_sort : GetAvailableSortDesc();
	size_t written = 0;
	std::vector<ibString> sorted;   // what this clause already names — a key written twice is refused
	auto writeKey = [&](const ibString& path, bool ascending) {
		if (path.IsEmpty())
			return;   // a line with no field is the absence of one — see Sort()
		for (const ibString& already : sorted)
			if (already.IsSameAs(path, false))
				return;
		sorted.push_back(path);
		text += (written++ == 0 ? ibT(" ORDER BY ") : ibT(", "));
		text += path;
		if (!ascending)
			text += ibT(" DESC");
	};
	// ⭐ A LIST'S HEADINGS STAND IN AN ORDER OF THEIR OWN — each rung by its field, the way the sort says where it names it —
	// and the rest of the sort orders the rows inside them; where no rows are read (a rung browsed) it orders nothing and
	// is not said. A register's list is sorted by its period, so headed by employee it stood by the day each was first
	// paid: a date the heading does not show, and an order no page of 42 can be cut from without folding every record -
	// 4.8 s a page over 1.7 million (Max, 2026-12-23). A report's headings go on following its author's sort.
	bool ordersRows = true;
	if (ReadsEveryField()) {
		std::vector<ibString> rungs;
		bool records = false;
		if (const ibGroupDescription reader = GetAvailableGroupDesc(); reader.IsOk()) {
			for (const ibGroupLineDescription& line : reader.m_lines)
				rungs.push_back(line.m_path);
			records = true;
		}
		else
			for (const GroupNode& level : output.m_rowGroups) {
				records = records || level.m_kind == ibCompositionLevelKind::Details;
				for (const ibGroupLineDescription& line : level.m_settings.m_group.m_lines)
					rungs.push_back(line.m_path);
			}
		for (const ibString& rung : rungs) {
			const auto named = std::find_if(order.m_lines.begin(), order.m_lines.end(),
				[&rung](const ibSortLineDescription& line) { return line.m_path.IsSameAs(rung, false); });
			writeKey(rung, named == order.m_lines.end() || named->m_ascending);
			ordersRows = records;
		}
	}
	if (ordersRows)
		for (const ibSortLineDescription& line : order.m_lines)
			writeKey(line.m_path, line.m_ascending);

	// ⭐⭐ AND A LEVEL'S OWN SORT COMES HERE TOO — when its key is a FIELD.
	//
	// 🛑 It was answered on the WALK, beside the level's filter, and for a filter that is right: the
	// fold has run, and hiding a heading changes nothing above it. A SORT is not like that. A heading
	// carries the level's key and the figures rolled into it — and nothing else — so ordering the
	// headings by an ordinary field (a document's date, its moment, `Ref.Anything`) had nothing to
	// read and left the order exactly as it was (Max, 2026-08-25, over documents in identifier
	// order: *"an ordinary date does not sort them either"*).
	//
	// The fold keeps a group where its FIRST ROW is, so the honest way to order headings by a field
	// of the rows is to order the ROWS by it. That is this clause. The levels' keys follow it
	// (queryLowering) as the tie-break, so the grouping still holds together.
	//
	// ⚠ IN LEVEL ORDER, outer first: the keys are read in the order they are written, so an outer
	// level's sort decides the sequence of its headings and an inner one only arranges what sits
	// under each of them — which is what a ladder of settings means.
	//
	// A key that names a RESOURCE stays out: an aggregate does not exist on the detail read, and it
	// is the one thing a heading DOES carry — so it is ordered on the walk instead (LevelOrder).
	//
	// BOTH AXES, in the order they fold: a column heading is ordered by a field exactly as a row
	// heading is, and it is the same read that has to come back sorted.
	for (const std::vector<GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups }) {
		for (const GroupNode& level : *axis) {
			for (const ibSortLineDescription& line : level.m_settings.m_sort.m_lines) {
				bool isResource = false;
				for (const ibResourceDescription& resource : m_resources)
					if (resource.m_path.IsSameAs(line.m_path, false)) { isResource = true; break; }
				if (!isResource)
					writeKey(line.m_path, line.m_ascending);
			}
		}
	}

	// TOTALS [agg(path), …] BY dim [HIERARCHY], … — the aggregate list may be empty
	// (pure grouping / hierarchy), so emit the block whenever there is either an
	// aggregate OR a BY dimension.
	// The reader's grouping as this base leaves it — one answer for the three questions below.
	const ibGroupDescription readerGroup = GetAvailableGroupDesc();
	if (!m_resources.empty() || HasGroupingFields(output) || readerGroup.IsOk()) {
		// A RESOURCE NOBODY SELECTED IS NOT COMPUTED — which ones are is ResourcesFor's.
		text += ibT(" TOTALS");
		bool wroteResource = false;
		for (const ibResourceDescription* resource : ResourcesFor(outputs)) {
			text += (!wroteResource ? ibT(" ") : ibT(", "));
			wroteResource = true;
			// NO FUNCTION MEANS THE TEXT IS THE EXPRESSION. `Resource("SUM", "Amount")` renders
			// `SUM(Amount)`; `Resource("", "SUM(Amount) / COUNT(DISTINCT Doc)")` renders itself.
			// One store, because the first is what the second would have been written as.
			// (And *this* is the tier that says TOTALS — it is the query's keyword. Everything above
			//  says resource; the two words used to meet in the middle of one function.)
			// …in brackets where it has an area of its own: OVER after them is the whole expression's (below).
			const bool whole = resource->m_func.IsEmpty() && !resource->m_scope.IsEmpty();
			text += !resource->m_func.IsEmpty() ? resource->m_func + ibT("(") + resource->m_path + ibT(")")
				: whole ? ibT("(") + resource->m_path + ibT(")") : resource->m_path;
			// ⭐ AND THE NAME IT WAS GIVEN, through the language rather than beside it. The query text
			// is the one seam between the composition and the engine (the composer is a tier ABOVE
			// this text), so a resource's name travels the way a level's does — as `AS name`. Nothing
			// downstream has to be told about resources at all.
			// ⭐ …AND OVER WHAT, written before the name exactly as the language reads it. A resource
			// with an area is the composition's answer to "evaluate this in the context of a
			// grouping": it names a level of this very report, and the engine folds the figure there
			// instead of at every heading.
			if (!resource->m_scope.IsEmpty())
				text += ibT(" OVER ") + (resource->m_scope.Contains(ibT(",")) ? ibT("(") + resource->m_scope + ibT(")") : resource->m_scope);
			if (!resource->m_alias.IsEmpty())
				text += ibT(" AS ") + resource->m_alias;
		}
		// ONE LEVEL PER OUTPUT IN THE CHAIN, and a level's own fields inside it. Several fields are
		// written in BRACKETS — `BY (Partner, Contract), Store` — which is what says they are one
		// heading; a single field keeps the bare spelling it always had.
		// ⚠ A LEVEL WITH NO FIELDS IS NOT A DIMENSION — it is the DETAIL records, and it has nothing
		// to write here. Writing it anyway produced `BY ` with nothing after it and the parser
		// refused the whole query, which the caller then saw as an empty report.
		// ⭐ THE USER'S GROUPING REPLACES THE LADDER, whole — the same rule the filter and the sort
		// follow, for the same reason: a setting is one thing. Their lines are one field each (a flat
		// list cannot say "one heading of two fields"), which is exactly what a user's grouping is.
		bool wroteBy = false;
		// A level written straight after `SPLIT` needs no separator — the word IS the separator, and
		// a comma there would read back as one more level of the ladder above.
		bool afterSplit = false;
		if (readerGroup.IsOk()) {
			for (const ibGroupLineDescription& line : readerGroup.m_lines) {
				if (line.m_path.IsEmpty())
					continue;   // a line with no field is the absence of one
				text += (wroteBy ? ibT(", ") : ibT(" BY "));
				wroteBy = true;
				ibAppendGroupLine(text, line);
			}
		}
		const auto writeAxis = [&](const std::vector<GroupNode>& axis) {
			for (size_t i = 0; i < axis.size(); ++i) {
				const std::vector<TotalByItem>& fields = axis[i].m_settings.m_group.m_lines;
				if (fields.empty())
					continue;
				if (afterSplit)  afterSplit = false;                    // the word already separated it
				else             text += (wroteBy ? ibT(", ") : ibT(" BY "));
				wroteBy = true;
				const bool bracketed = fields.size() > 1;
				if (bracketed)
					text += ibT("(");
				for (size_t f = 0; f < fields.size(); ++f) {
					if (f > 0)
						text += ibT(", ");
					ibAppendGroupLine(text, fields[f]);
				}
				if (bracketed)
					text += ibT(")");
			}
		};
		// ⭐⭐ A CROSS-TABLE IS ONE FOLD, NOT TWO. Both axes' keys go into the SAME `BY`, rows first
		// and columns under them, and the server returns one row per intersection — which is exactly
		// what a cell IS. Nothing here knows the word "cross": the shape appears because the keys
		// were written in an order, and the printer reads that order back off `m_rowGroups.size()`.
		//
		// ROWS FIRST because the fold nests: a cell stands where a row key has already been chosen,
		// so the row keys are the outer ones. Writing columns first would give a table transposed —
		// the same numbers, in the wrong place, with nothing to say which was meant.
		if (!readerGroup.IsOk()) {
			if (outputs.size() == 1) {
				writeAxis(output.m_rowGroups);
				writeAxis(output.m_columnGroups);
			}
			else {
				// ⭐⭐ EVERY OUTPUT IS A BRANCH OF ONE READ. A report's tables sit on the same source
				// and differ only in how they fold it — which is exactly what `SPLIT` says. Nothing
				// stands above them, so the branches fork at the grand total: the outputs are
				// siblings, not one nested inside another.
				//
				// ⚠ THE BRANCH IS NAMED AFTER THE OUTPUT, and there is no second name anywhere. The
				// walk asks for a branch by that name (RunOutputPass), so an output and its branch
				// cannot drift apart — there is only the one name to drift.
				for (size_t at = 0; at < outputs.size(); ++at) {
					const Output* branch = outputs[at];
					// `SPLIT <name> BY <levels>` — the node is named where it is opened, and the name
					// is the OUTPUT's (or the one derived from its position when it never got one).
					// Asked through BranchNameFor, which the WALK asks too, so the two cannot spell it
					// differently and an output can never lose its own branch.
					// ⚠ THE CLAUSE'S OWN `BY` COMES FIRST, even when the ladder opens with a node.
					// The grammar is `TOTALS <resources> BY <ladder>`, and a ladder may begin with a
					// SPLIT — but the `BY` that introduces the whole clause is still required. Writing
					// the first node without it produced `TOTALS COUNT(Number) SPLIT Output1 BY …`
					// and the parser stopped exactly there ("expected BY in TOTALS", live 2026-08-27).
					text += (wroteBy ? ibT(" ") : ibT(" BY "));
					text += ibQueryKeywordText(ibQueryKeyword::Split) + ibT(" ")
					      + BranchNameFor(*branch, at) + ibT(" ")
					      + ibQueryKeywordText(ibQueryKeyword::By) + ibT(" ");
					wroteBy    = true;
					afterSplit = true;
					writeAxis(branch->m_rowGroups);
					writeAxis(branch->m_columnGroups);
				}
			}
		}

		// ⭐⭐ RESOURCES WITH NO GROUPING ARE A GRAND TOTAL — `TOTALS COUNT(x) BY OVERALL`, which is
		// exactly "one row over everything" and is what the author asked for by declaring resources
		// and no level (Max, 2026-08-22: added the resources and composing refused).
		//
		// Written here rather than refused, because there is nothing wrong with the request. What
		// WAS wrong is what came out: `TOTALS COUNT(x)` with no BY at all — a query the engine's own
		// parser throws back ("expected BY in TOTALS"), on a composition nobody typed by hand. The
		// guard that catches this on the other road never runs for a composition over an AUTHOR'S
		// TEXT, which is what every report's composer is.
		if (!wroteBy)
			text += ibT(" BY OVERALL");
	}
}

//////////////////////////////////////////////////////////////////////
// execute / the driver walk
//////////////////////////////////////////////////////////////////////

namespace {

// Page-cache signature — a value the signature cannot compare exactly (a reference / an object orders by
// its presentation, and two of them can present alike) disables caching for that run; correctness over speed.
bool ValueSignable(const ibValue& v)
{
	switch (v.GetType()) {
	case TYPE_BOOLEAN: case TYPE_NUMBER: case TYPE_DATE:
	case TYPE_STRING:  case TYPE_NULL:   case TYPE_EMPTY:
		return true;
	default:
		return false;
	}
}

} // namespace

// ⭐⭐ THE AUTHOR'S TEXT, SPLIT — see the header. This is the whole of what a composition over a
// PACKAGE needed: everything else was already built (the language names results and relates them,
// the lowering declares them to the server as `WITH`, the field list already reads the package).
// What was missing was one honest answer to "and where do the SETTINGS go", and it is: over what
// the package PRODUCES, with everything that prepares it left standing in front.
void ibDataDBComposer::SplitSourceText() const
{
	if (m_resolved.m_ofText == m_sourceText && !m_resolved.m_from.IsEmpty())
		return;

	// ⭐ THROWN AWAY WHOLE, not field by field. This used to clear five members by name, and the day
	// a sixth was added it had to be remembered — a rule that lives in somebody's head is a rule
	// that eventually is not followed.
	m_resolved = SourceResolution();
	m_resolved.m_ofText = m_sourceText;

	// THE TABLES BELONGED TO THE OLD TEXT. A split that has been worked out again is a different
	// query, and rows prepared for the previous one are not an answer to this one.
	m_prepared.Forget();
	// THE ONE-QUERY ROAD IS THE DEFAULT AND ALSO THE FALLBACK: half-typed text does not parse, and a
	// RENDER is not where a person is told about a syntax error. EnsureAst parses next and says it
	// there — at the position, in the parser's own words.
	m_resolved.m_from = ibT("(") + m_sourceText + ibT(") AS ") + kAuthorQuerySource;

	ibQueryPackage package;
	try { package = ibQueryParser().ParsePackage(m_sourceText); }
	catch (const ibCoreException&) { return; }

	if (package.m_statements.size() <= 1 && package.m_links.empty())
		return;   // one query and nothing related — a nested source, exactly as before

	// LINKS AND NO STATEMENTS AT ALL — a text somebody is halfway through. There is no result to
	// stand on, so nothing is split; the read parses the text and complains in the parser's words.
	if (package.m_statements.empty())
		return;

	// ⭐⭐ A TEMP TABLE IS PREPARATION, NOT A RIVAL TO A NAME (Max, 2026-08-27: *"INTO is not in the
	// link and should not be — INTO is for the ONTO selections, they can use it there"*). The two
	// words do different work and the package uses both at once: `INTO` makes rows the statements
	// after it READ, and the selections that read them are the ones a `LINK` relates. So nothing is
	// refused here — the preparing statements are run before the read (EnsureTempTables), and by the
	// time a named selection is declared to the server its table is standing.
	//
	// The statements stay in the text either way: what a person sees is the package they wrote plus
	// the one statement the composer adds.
	m_resolved.m_package = package;

	// EVERY STATEMENT THAT IS NOT PREPARATION HAS TO BE NAMED (Max, 2026-08-26: one query — a name
	// is optional; two and more — every one of them needs a name). Not a rule of style: a statement
	// nothing can address is never read, and a package quietly carrying one produces an answer with
	// a whole selection missing from it. An `INTO` statement is exempt BY DEFINITION — the name it
	// carries is its table's, and that is what the ones after it address it by.
	const size_t last = package.m_statements.size() - 1;
	for (size_t i = 0; i < package.m_statements.size(); ++i) {
		const ibQuerySelectPtr select = package.m_statements[i].m_select;
		if (select == nullptr || !select->m_ontoName.IsEmpty() || !select->m_intoTemp.IsEmpty())
			continue;
		if (i == last && package.m_links.empty())
			continue;   // …the one exception: with no links the LAST statement IS the result
		ibBackendException::Error(
			_("Composer: a query of several selections has one that is neither named nor a temporary "
			  "table. Name it with ONTO - without a name nothing can read it, and it is left out of "
			  "the answer."));
	}

	// A PACKAGE'S STATEMENTS ALL STAY IN FRONT when the links say how they meet: each of them is a
	// SOURCE of the composer's own select, resolved through the named-result scope (as `WITH` where
	// the engine reads a named query). Nothing is materialised and nothing is executed twice.
	if (!package.m_links.empty()) {
		std::vector<ibString> declared;
		for (const ibQueryAstStatement& statement : package.m_statements)
			if (statement.m_select != nullptr && !statement.m_select->m_ontoName.IsEmpty())
				declared.push_back(statement.m_select->m_ontoName);

		// ⭐ PLACED BY THE ENGINE'S OWN PLACER, not by a second reading of the links here. `LINK`
		// declares relations as a set; which of them stands where in the FROM is one question with
		// one answer, and ibQueryRewrite::PlacePackageLinks is it.
		ibQueryRewrite::ibQueryFromTree tree;
		try { tree = ibQueryRewrite::PlacePackageLinks(package.m_links, declared); }
		catch (const ibQueryRefusal& refusal) { ibBackendQuerySyntaxException::Raise(refusal); }

		// NOTHING USABLE WAS WRITTEN YET — every link is a row somebody opened and left. That is an
		// ordinary state of the window, so it falls through to the road below and the package reads
		// its last statement; it must NOT fall back to wrapping the whole text, which would put a
		// `LINK` section inside brackets and fail as a syntax error nobody caused.
		if (!tree.m_head.IsEmpty()) {
			m_resolved.m_from = tree.m_head;
			for (const ibQueryRewrite::ibQueryJoinStep& step : tree.m_steps) {
				ibString kind;
				switch (step.m_kind) {
				case ibQueryJoinKindAst::Left:  kind = ibQueryKeywordText(ibQueryKeyword::Left)  + ibT(" "); break;
				case ibQueryJoinKindAst::Right: kind = ibQueryKeywordText(ibQueryKeyword::Right) + ibT(" "); break;
				case ibQueryJoinKindAst::Full:  kind = ibQueryKeywordText(ibQueryKeyword::Full)  + ibT(" "); break;
				default: break;
				}
				m_resolved.m_from += ibT("\n\t") + kind + ibQueryKeywordText(ibQueryKeyword::Join)
				              + ibT(" ") + step.m_name
				              + ibT(" ") + ibQueryKeywordText(ibQueryKeyword::On)
				              + ibT(" ") + (step.m_on ? ibRenderQueryExpr(*step.m_on) : ibString());
			}
			// ⭐⭐ …AND WHAT THIS READS WHEN NOBODY HAS SELECTED ANYTHING — every placed selection's
			// fields, QUALIFIED. Not `*`: over a join a star publishes both sides under bare names,
			// and two selections that both project `Attribute2` then answer to one name.
			//
			// ⚠ ALL OR NOTHING, the same rule ExecutePackage follows: a selection that projects a
			// star of its own does not name its fields here, so there is nothing to qualify and the
			// honest fallback is the star — with the duplicate-name hazard then visible in the
			// author's own text.
			std::vector<ibString> placed{ tree.m_head };
			for (const ibQueryRewrite::ibQueryJoinStep& step : tree.m_steps)
				placed.push_back(step.m_name);

			ibString qualified;
			bool everyNameKnown = true;
			for (const ibString& name : placed) {
				ibQuerySelectPtr select;
				for (const ibQueryAstStatement& statement : package.m_statements)
					if (statement.m_select && statement.m_select->m_ontoName.IsSameAs(name, false)) {
						select = statement.m_select;
						break;
					}
				if (select == nullptr || select->m_selectAll || select->m_projections.empty()) {
					everyNameKnown = false;
					break;
				}
				for (const ibQueryProjection& projection : select->m_projections) {
					if (projection.m_star) {
						everyNameKnown = false;   // `T.*` — its fields are its source's, not named here
						break;
					}
					if (!projection.m_expr)
						continue;
					const ibString field = ibQueryOutputName(projection);
					if (field.IsEmpty())
						continue;
					if (!qualified.IsEmpty())
						qualified += ibT(", ");
					qualified += name + ibT(".") + field;
				}
				if (!everyNameKnown)
					break;
			}
			if (everyNameKnown)
				m_resolved.m_allFields = qualified;

			// EVERY STATEMENT STAYS IN FRONT: each is a SOURCE of the select above, resolved through
			// the named-result scope. Rendered from the package WITHOUT its links — they have just
			// become the FROM, and writing them twice would relate the selections a second time.
			// ⚠ AND WITHOUT THE LINK'S OWN STATEMENT EITHER. A link section takes a place in the
			// sequence (it runs there and answers with how many rows it removed), so it is a
			// statement as well as a relation — and here the relation has just become the FROM
			// above. Copying the statement while dropping the links it points at would render an
			// EMPTY statement: a bare `;` between two selections, which reads back as "expected
			// SELECT" (2026-09-04).
			ibQueryPackage related;
			for (const ibQueryAstStatement& statement : package.m_statements)
				if (!statement.IsLink())
					related.m_statements.push_back(statement);

			m_resolved.m_preamble = ibRenderQueryPackage(related);
			return;
		}
	}

	// THE LAST STATEMENT PRODUCES THE RESULT — not a new rule but the one already in force, since it
	// is the statement the field list offers a person to pick from (ibQueryFieldsOfText). It is read
	// as a nested source, exactly as a lone query is.
	const ibQuerySelectPtr result = package.m_statements[last].m_select;
	if (result == nullptr)
		return;

	ibQueryPackage prepared;
	prepared.m_statements.assign(package.m_statements.begin(), package.m_statements.begin() + last);
	m_resolved.m_preamble = ibRenderQueryPackage(prepared);

	// ⚠ WITHOUT ITS OWN `ONTO`. The name is what a LATER statement reads the result by, and there is
	// none: this select is about to stand inside the composer's FROM under the composer's own alias.
	ibQuerySelect readAsSource = *result;
	readAsSource.m_ontoName.Clear();
	m_resolved.m_from = ibT("(") + ibRenderQuery(readAsSource) + ibT(") AS ") + kAuthorQuerySource;
}

// EVERY STATEMENT BUT THE LAST IS A NAMED RESULT, or prepares one — the package is what THIS composer wrote
// (SplitSourceText): the preamble is exactly the selections the final statement reads, and the final statement is the
// one carrying the settings.
static std::map<ibString, ibQuerySelectPtr> ibNamedResultsOf(const ibQueryPackage& package)
{
	std::map<ibString, ibQuerySelectPtr> named;
	for (size_t i = 0; i + 1 < package.m_statements.size(); ++i) {
		const ibQuerySelectPtr select = package.m_statements[i].m_select;
		if (select != nullptr && !select->m_ontoName.IsEmpty())
			named.emplace(select->m_ontoName.Lower(), select);
	}
	return named;
}

// ⭐⭐ WHAT PREPARES, RUN ONCE — see the header.
ibQuerySelectPtr ibDataDBComposer::EnsureTempTables(const ibQueryPackage& composed) const
{
	if (m_resolved.m_package.m_statements.empty()) {   // one query, or a source: nothing prepares
		if (!m_prepared.m_ready) {
			m_prepared.m_sources = m_directSources;
			m_prepared.m_ready = true;
		}
		return composed.m_statements.back().m_select;
	}
	// The package as this read reads it; what is made before it is known by its text, the conditions put into it and all.
	ibSourceMetaDataScope mdScope(m_metaData);
	const ibQueryPackage package = ibQueryLowering::NarrowPackage(composed, m_params);
	ibQueryPackage preparing = package;
	preparing.m_statements.pop_back();
	const ibString text = ibRenderQueryPackage(preparing);
	std::vector<ibValue> values;
	for (const ibString& name : ibQueryLexer::ParamNames(m_sourceText)) {
		const auto given = std::find_if(m_params.begin(), m_params.end(),
			[&name](const auto& param) { return param.first.IsSameAs(name, false); });
		values.push_back(given != m_params.end() ? given->second : ibValue());
	}
	const ibQuerySelectPtr read = package.m_statements.back().m_select;
	if (m_prepared.m_ready && text == m_prepared.m_text && ibValueSeqEqual()(values, m_prepared.m_values))
		return read;
	m_prepared.Forget();
	m_prepared.m_text   = text;
	m_prepared.m_values = values;

	// The registry every read of this composer resolves through. Its OWN transient sources are
	// always in it (a RAM table handed in by the host); the prepared tables join them.
	m_prepared.m_sources = m_directSources;
	m_prepared.m_ready = true;
	m_prepared.m_named = ibNamedResultsOf(package);

	bool prepares = !m_prepared.m_named.empty();
	for (const ibQueryAstStatement& statement : m_resolved.m_package.m_statements)
		if (statement.IsLock()
			|| (statement.m_select != nullptr && !statement.m_select->m_intoTemp.IsEmpty())) {
			prepares = true;
			break;
		}
	if (!prepares)
		return read;   // nothing to make or hold — which is every composition that writes no INTO, no ONTO and no LOCK

	// The scope is opened HERE and holds a POINTER to the map, so each table is visible to the
	// statement after it — that is the batch contract, and PreparePackage fills the map as it goes.
	ibTempSourceScope     tempScope(m_prepared.m_sources);
	ibQueryLowering::PreparePackage(package, m_params, m_prepared.m_store, m_prepared.m_sources);
	return read;
}

// TEXT -> the statement that carries the settings, and the named results standing behind it.
ibQuerySelectPtr ibDataDBComposer::ParseComposed(const ibString& text, ibQueryPackage& package) const
{
	// The engine's door: the core parser's refusal is raised as the engine's (ibBackendQuerySyntaxException).
	try { package = ibQueryParser().ParsePackage(text); }
	catch (const ibQueryRefusal& refusal) { ibBackendQuerySyntaxException::Raise(refusal); }
	if (package.m_statements.empty())
		return nullptr;
	return package.m_statements.back().m_select;
}

void ibDataDBComposer::EnsureAst()
{
	// The cache key is the rendered text PLUS the tree condition's version: that
	// condition never becomes text, so the text alone would say "nothing changed"
	// after the user rewrote the whole filter.
	const ibString text = RenderText();
	// …and the condition is the filter WITH the read's tree scopes (a table's search): a scope pushed or popped is
	// another condition as surely as another filter is.
	const ibFilterDescription filter = GetScopedFilterDesc();
	if (m_rendered.m_ast != nullptr && text == m_rendered.m_text && filter == m_rendered.m_filter)
		return;   // same query, same condition — the cached parse stands

	// ⭐⭐ AND WHAT THE COMPOSER WROTE IS JOURNALLED HERE, WHERE IT IS BORN. The engine's own `query
	// run:` line is written far downstream, AFTER the lowering — so anything that refuses on the way
	// (an unknown attribute, a source that will not resolve) leaves a refusal in the journal with no
	// text beside it, and a person is asked to show a query nobody ever printed (Max, 2026-08-24:
	// *"you simply do not write the queries — an ordinary query reaches the log, a composer's does
	// not"*).
	//
	// A ROAD OF ITS OWN, because it answers a different question from the engine's: this is what the
	// SETTINGS produced, before anything rewrote or folded it. Reading the two together is what
	// tells a rendering fault from a lowering one.
	//
	// ⚠ WRITTEN AFTER THE CACHE GATE, so it costs one line per CHANGE and not one per fetch: a list
	// paging through a hundred screens renders the same text and says nothing.
	ibJournalInfo(ibT("composer.text"), ibT("rendered:\n%s"), text);

	m_rendered.m_ast = ParseComposed(text, m_rendered.m_package);
	if (m_rendered.m_ast == nullptr)
		ibBackendException::Error(_("Composer: the rendered query failed to parse"));
	// The author's query one level down is told which of its rows is which (FromText) — read by pages and folded alike: a
	// heading over that key is the row itself, and a folder a filter left out has its own fields from it. Told to a flat
	// read alone, the tree of a list over a join showed its folders with not a word in them (2026-12-26).
	//
	// …and a report's, whose rows have no key, is one it picks fields of: a dimension it does not show, group, order or
	// filter by does not split the balances under it (#986).
	if (m_rendered.m_ast->m_from.m_subquery) {
		m_rendered.m_ast->m_from.m_subquery->m_rowKey = m_rowKey;
		m_rendered.m_ast->m_from.m_subquery->m_picked = m_rowKey.empty();
	}

	// ⭐ THE USER'S FILTER IS BUILT HERE, out of the section they set — and it REPLACES the
	// composition's own condition rather than joining it. A setting is one thing: half of theirs
	// ANDed with half of the composition's is a filter nobody wrote.
	//
	// Built at the render, not when the setting was assigned: assigning is assigning (the old value
	// is thrown away by the fact of `=`), and what a query needs is made when a query is made.
	//
	// …and the values the last condition bound go with it: they are that condition's, which this one replaces
	// (RenderedQuery::m_filterParams).
	for (const ibString& param : m_rendered.m_filterParams)
		m_params.erase(param);
	m_rendered.m_filterParams.clear();
	std::vector<ibString> boundBefore;
	for (const auto& [name, value] : m_params)
		boundBefore.push_back(name);
	m_rendered.m_ast->m_filter = BuildFilterAst(GetCurrentFilterDesc());
	AndWhere(*m_rendered.m_ast, BuildFilterAst({ ibFilterGroupKind_And, m_scopeNodes }));
	for (const auto& [name, value] : m_params) {
		if (std::find(boundBefore.begin(), boundBefore.end(), name) == boundBefore.end())
			m_rendered.m_filterParams.push_back(name);
	}

	m_rendered.m_text = text;
	m_rendered.m_filter = filter;
}

bool ibDataDBComposer::BuildPageSignature(const ibReadPageRequest& page, ibPageSignature& signature) const
{
	// Cache the paged hot path only; the tree's parent filter is excluded (its
	// reference blob is not signable). An ANCHORED page is NOT cached: the anchor
	// keyset EMBEDS its values (a reference key renders as its _RRRef blob, not an
	// ibParam), so the SQL is per-anchor — a shared cached render would replay a
	// stale anchor. The unanchored first page still caches.
	if (page.m_count <= 0 || page.m_hierarchyFilter || page.m_hasAnchor)
		return false;
	for (const auto& p : m_params)
		if (!ValueSignable(p.second))
			return false;

	signature.m_text = m_rendered.m_text;
	signature.m_count = page.m_count;
	signature.m_direction = static_cast<int>(page.m_direction);
	signature.m_reverseSort = page.m_reverseSort;
	signature.m_names.reserve(m_params.size());
	signature.m_values.reserve(m_params.size());
	for (const auto& p : m_params) {
		signature.m_names.push_back(p.first);
		signature.m_values.push_back(p.second);
	}
	return true;
}
