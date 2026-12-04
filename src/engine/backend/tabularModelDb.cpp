////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : DB value-model (L5-1 fetch)
////////////////////////////////////////////////////////////////////////////
//
// The DB half of the value-model, split out of tabularModel.cpp: ibValueModelCursor::RunComposerPage (render the
// settings → SQL → keyset page → walk → COPY nodes; hierarchy drill via GROUPING) + ibValueModel::ResolveAnchorByKey
// (the point lookup a FindRowValue restore stub positions on). A DB model reads dynamically from the cursor — no
// stored rows. The RAM half lives in tabularModelRam.cpp; the shared ibValueModel base + the node lives in tabularModel.cpp.

#include "tabularModel.h"

#include "backend/backend_exception.h"             // ibBackendException — the fetch's catch/restore-scope guard
#include "core/tabular/tabularModelView.h"         // s_constIgnoreParent / ibDataViewItem
#include "backend/composition/dataComposer.h"      // ibDataDBComposer — render → SQL
#include "backend/composition/drivers/listFetchDriver.h"   // ibListFetchDriver — the universal composer-fetch sink
#include "backend/query/dataQueryBuilder.h"        // ibReadPageRequest — the page envelope
#include "backend/query/queryProvider.h"           // ibBackendQueryProvider — GetProvider().ResolveReferenceTarget (dot-walk hop)
#include "backend/system/value/valueType.h"        // ibValueTypeDescription::AdjustValue — typed empty parent ref (hierarchy roots)
#include "backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject — drilled folder guid
#include "backend/uniqueKey.h"                      // ibUniqueKey — GetItemKey builds the row's reference key

// A level read whole as it came back — a group level's fold, or a level sorted by what no keyset follows — with the
// rung, where the reader stood on it, and the rows, served again to a scroll of the same level
// (ibValueModelCursor::m_foldedLevel, RunComposerPage).
struct ibValueModelCursor::FoldedLevel {
	uint32_t                            m_generation = 0;   // the view generation it was folded at
	std::vector<ibString>               m_dims;
	std::vector<ibQueryDimUnfold>       m_kinds;
	std::vector<ibValue>                m_path;
	std::vector<ibValue>                m_sub;
	ibValue                             m_hierarchyKey;     // the row a tree level is the children of (empty: the top)
	std::vector<ibListFetchDriver::Row> m_rows;

	bool Serves(uint32_t generation, const std::vector<ibString>& dims, const std::vector<ibQueryDimUnfold>& kinds,
	            const std::vector<ibValue>& path, const std::vector<ibValue>& sub, const ibValue& hierarchyKey) const {
		return m_generation == generation && m_dims == dims && m_kinds == kinds && m_path == path && m_sub == sub
		    && m_hierarchyKey == hierarchyKey;
	}
};

namespace {
// ⭐ A HEADING OF THE FOLD, PLACED AS THE LIST HOLDS IT — one rule for a page's headings (RunComposerPage) and a row's
// crumbs (BuildAncestorBreadcrumb), for a crumb is found among the rows read by it (ibComposerNode::IsEqualTo). A
// FOLDER of a tree rung — `chain` its folders down to it, itself last — stays on its rung's `path` and steps one further
// in; any other heading (a leaf of a tree rung, a grouping's value) ends the path with its key.
ibComposerNode* ibHeadingOf(ibListFetchDriver::Row& row, std::vector<ibValue> path, std::vector<ibValue> chain)
{
	if (chain.empty() && row.m_keyed)
		path.push_back(row.m_key);
	ibComposerNode* const heading = new ibComposerNode(std::move(row.m_values), path, /*container*/ row.m_keyed, std::move(chain));
	heading->TakeCompositionAttr(std::move(row.m_attr));      // …and what its conditional appearance draws it with, as it is
	return heading;
}
} // namespace

// ibValueModelCursor::EnsureSnapshot — DynamicRead OFF: materialise the WHOLE result set into m_snapshot ONCE, then
// every fetch / scroll / group serves from RAM (RunStoragePage). Re-materialises only when the view generation moved
// (a refresh / filter / sort change bumps it; a scroll does not). The SQL read applies the persistent FILTER + SORT
// but drops GROUPING + the page limit (the whole detail set in one shot); grouping is mirrored onto the snapshot
// composer and rebuilt IN RAM. `this` is const — the fill goes through the const-model storage ops, NO const_cast. A
// self-hierarchy source flattens here (RAM has no parent-ref tree — that is a live-cursor feature).
void ibValueModelCursor::EnsureSnapshot() const
{
	if (m_snapshotValid && m_snapshotGen == GetViewGeneration())
		return;                                           // snapshot current — reuse across scroll

	m_snapshot.Clear(this, false);                        // drop the previous materialisation (silent)

	const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable();
	if (q != nullptr) {
		// Read the WHOLE detail set in ONE unbounded flat SELECT (persistent filter + sort applied; grouping OUT).
		ibReadPageRequest page;
		page.m_direction  = ibFetchDirection::Reset;
		page.m_count      = 0;                            // 0 = unbounded (every row)
		page.m_flatScan   = true;
		page.m_isTopLevel = true;

		ibDataDBComposer& composer = m_composer;
		const ibDataComposer::SettingsScope scope = composer.MarkScope();
		const ibDataComposer::TakenGroups savedGroups = composer.TakeGroups();   // detail read
		ibListFetchDriver driver(page, [this](const ibString& name) { return GetColumnIDByName(name); });
		try {
			composer.Run(driver);
		}
		catch (const ibCoreException&) {
			composer.PutGroups(savedGroups);
			composer.RestoreScope(scope);
			throw;
		}
		composer.PutGroups(savedGroups);
		composer.RestoreScope(scope);

		// Mirror the persistent GROUPING onto the snapshot composer — RunStoragePage builds the group tree IN RAM
		// (the SQL read dropped it). Filter/sort are baked into the materialised order, so the snapshot composer
		// keeps none → ComputeOrder returns the rows in their SQL order. Its paths are walked in the same
		// application (ibDataRamComposer::IsAvailable).
		m_snapshotComposer.SetMetaData(composer.GetMetaData());
		m_snapshotComposer.PutGroups(savedGroups);

		// One DETAIL copy node per row (same shape as the DB detail fetch), adopted (silent) into the snapshot.
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols = q->GetPrimaryKeyColumns();
		std::shared_ptr<const ibBackendQueryColumn> folderCol = GetFolderDisplayColumn();
		m_snapshot.Reserve(static_cast<long>(driver.Rows().size()));
		for (ibListFetchDriver::Row& r : driver.Rows()) {
			if (r.m_level != 0)
				continue;                                 // a flat / detail read emits every row at level 0
			std::vector<ibValue> rowKey;
			rowKey.reserve(keyCols.size());
			for (const std::shared_ptr<const ibBackendQueryColumn>& kc : keyCols)
				if (kc != nullptr) rowKey.push_back(r.GetValue(kc->GetColumnId()));
			// A container = a FOLDER, or ANY element when the source nests element in element, or a row already
			// known to have children. The middle term is the hierarchy KIND, asked of the source.
			const bool isFolderRow = (folderCol != nullptr) && r.GetValue(folderCol->GetColumnId()).GetBoolean();
			const bool isContainer = isFolderRow
			                      || q->GetHierarchyType() == ibHierarchyType::eItems
			                      || r.m_expandable;
			ibComposerNode* node = new ibComposerNode(std::move(r.m_values), isContainer, std::move(rowKey));
			node->TakeCompositionAttr(std::move(r.m_attr));         // …and what its conditional appearance draws it with, as it is
			m_snapshot.AddValue(this, node, false);       // adopt (silent) — const-model op, no const_cast
		}
	}

	// Capture the generation AFTER the fill — the silent Clear / AddValue bump it per row, so recording it before
	// would leave m_snapshotGen != the current generation and re-materialise on every fetch.
	m_snapshotGen   = GetViewGeneration();
	m_snapshotValid = true;
}

// ibValueModelCursor::RunComposerPage — the DB fetch: render the composer → SQL → keyset page → walk → COPY nodes;
// hierarchy drill. NO stored row here — the DB reads dynamically from the cursor. When IsDynamicRead() is false it
// short-circuits to the whole-list RAM snapshot instead.
unsigned int ibValueModelCursor::RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
	int count, ibFetchDirection dir, ibDataViewItemArray& out) const
{
	// THE WHOLE LIST FROM THE RAM SNAPSHOT — materialised once, then paged + grouped IN MEMORY (RunStoragePage),
	// bypassing the keyset cursor entirely: what DynamicRead OFF (the safety fallback) asks for, and what a sort no
	// keyset can follow needs (below).
	const auto fromSnapshot = [&]() {
		// A RESET IS A RE-READ, and the snapshot must obey it. Its cheap re-check keys off the VIEW GENERATION,
		// which only a filter / sort / explicit RefetchAll bumps — a save does not touch it. So the one path that
		// matters most, "an object form wrote a row and the list re-pulls" (UpdateForm -> SchedulePagedRefresh ->
		// a Reset fetch), found the snapshot still valid and served the PRE-SAVE rows: with DynamicRead off a
		// created element never appeared and an edited one kept its old cells until the user happened to sort or
		// filter. Forward / Backward keep reusing the materialisation — a scroll is not a re-read, and paging in
		// RAM is the whole point of this mode.
		if (dir == ibFetchDirection::Reset)
			m_snapshotValid = false;
		EnsureSnapshot();
		return RunStoragePage(m_snapshot, m_snapshotComposer, parent, anchor, count, dir, out);
	};
	if (!IsDynamicRead())
		return fromSnapshot();

	const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable();   // held for the page
	if (q == nullptr)
		return 0;

	// A FLAT List view of a hierarchical source passes the ignore-parent SENTINEL (it is "ok" but is NOT a real
	// row node — never GetViewData it): "walk the WHOLE table, no parent scope". Empty parent = top-level.
	const bool flatView = (parent == s_constIgnoreParent);

	// Grouping dimensions (field paths) + their KIND (the VID: Elements / Hierarchy / HierarchyOnly) — read
	// from the COMPOSER (the committed store; set by the ctor / settings-dialog commit), skip empty lines. A
	// Hierarchy/HierarchyOnly dim makes that level unfold the reference's parent tree.
	//
	// The VIEW MODE decides flat-vs-grouped, exactly as the RAM half does (tabularModelRam.cpp): a flat LIST view
	// passes the ignore-parent SENTINEL → grouping is OFF (the user chose the Flat view → a flat table even with a
	// grouping configured, so the flat toggle always wins over a stored grouping); a TREE / Hierarchical view
	// passes an empty/real parent → grouping is ON. Populating dims in a flat view drove groupLevel=true there,
	// so a flat List of a grouped source ran a TOTALS read that returned the whole tree pre-order → level-0-only
	// trim left zero rows → "everything disappears". Gating on !flatView keeps the flat list flat.
	// ⭐⭐ THE RUNGS COME OFF THE LADDER — THE SAME ONE THE SHEET IS PRINTED BY (Max, 2026-08-29:
	// *"bring the two roads together"*). They used to be read straight off `GroupCount()`, which is the
	// SETTING, while the sheet read a LADDER built somewhere else — one state, two constructions, and
	// every difference downstream followed from that. `BuildPrintLevels` is now the only place a ladder
	// is made, and both roads ask it.
	//
	// ⚠ ONLY THE TREE BRANCH IS ASKED FOR HERE. Its flat branch CLEARS the reader's grouping, which is
	// right for a copy printed once and destructive on the live composer a list reads through — so a
	// flat view simply takes no rungs, exactly as it did before.
	std::vector<ibString>         dims;
	std::vector<ibQueryDimUnfold> dimKinds;
	if (!flatView) {
		// DERIVED, SO DERIVED AFRESH. The ladder is a reading of the setting, and the setting changes under a
		// list all the time — a person edits the grouping and fetches again. `BuildPrintLevels` leaves an
		// existing ladder alone (an author's report declares its own), so without the trim the first fetch's
		// ladder would outlive the setting it was read from and answer for a grouping nobody has any more.
		m_composer.TrimLevels(0);
		m_composer.BuildPrintLevels(true, q);
		for (const ibDataComposer::GroupNode& level : m_composer.LevelChain()) {
			// The records level ends the rungs — it names no field, and what stands under the last
			// heading is rows, not another level.
			if (level.m_settings.m_group.m_lines.empty())
				break;
			const ibGroupLineDescription& line = level.m_settings.m_group.m_lines.front();
			if (line.m_path.IsEmpty())
				break;
			dims.push_back(line.m_path);
			dimKinds.push_back(line.m_kind);
		}
	}

	// The already-drilled dimension values (the scope) — read from the browsed parent node's group path.
	// GetViewData is a static_cast, so guard on a real, ok parent node.
	std::vector<ibValue> parentPath;
	// ⭐⭐ …AND WHERE IT STANDS INSIDE THAT RUNG. A rung that unfolds a hierarchy recurses WITHIN itself:
	// a folder and its contents are the SAME rung and differ only by a step inwards. So "which rung" and
	// "how deep in its tree" are two questions, and the browsed node answers both separately.
	std::vector<ibValue> parentSub;
	if (!dims.empty() && parent.IsOk() && !flatView)
		if (const ibComposerNode* pnode = GetViewData<ibComposerNode>(parent)) {
			parentPath = pnode->GetGroupPath();
			parentSub  = pnode->GetSubPath();
		}
	const size_t depth      = parentPath.size();
	const bool   grouping   = !dims.empty();

	// ⭐ WALKING A TREE IS ASKED OF THE ARRANGEMENT, not of the parent column. `GetHierarchyColumn()`
	// answers "is there a parent to walk up", which a parent recorded without a hierarchy says yes to as
	// well (`eParentOnly`, no longer offered), and that list is meant to stay flat. The tree is FOLDERS,
	// and ITEMS — the same tree without a folder kind, every node a full element, an account under an
	// account (Max, 2026-09-29: "like the folders, only the folder here is a full element").
	const ibHierarchyType arrangement = q->GetHierarchyType();
	const bool browsable = arrangement == ibHierarchyType::eItems
	                    || arrangement == ibHierarchyType::eFolders;

	// ⭐⭐ WHICH RUNG IS BROWSED, AND HOW A PAGE OF IT IS SERVED — asked of the LADDER, not of two
	// mutually-exclusive flags.
	//
	// 🛑 THE PAIR IT REPLACES CARRIED A RULE THAT IS NOW WRONG: *"a user grouping REPLACES the inherent
	// folder tree — the tree shows ONLY when no grouping is configured"* (`hierarchy = … && !grouping`).
	// So "group by a field, and inside each group show the catalog's own tree" was not merely unbuilt,
	// it was UNSAYABLE — and the sheet, which builds a ladder, said it happily. That is the divergence
	// itself (Max, 2026-08-29: *"the list shows the hierarchy and the report does not — that is
	// nonsense"*).
	//
	// A rung unfolds a tree when it SAYS SO — `Hierarchy` / `HierarchyOnly` — over the row's own
	// identity. Anything else is an ordinary grouping rung. Nothing is mutually exclusive any more:
	// the tree is one rung among the others, and it may stand under them.
	//
	// ⚠ AND OVER THE IDENTITY, not over any reference a person happened to pick: the parent-scope
	// reader below walks the SOURCE's own hierarchy column, so a `Hierarchy` rung over some other
	// reference is not something it can serve — it stays an ordinary grouping rung.
	ibString identity;
	{
		const std::vector<std::shared_ptr<const ibBackendQueryColumn>> key = q->GetPrimaryKeyColumns();
		if (key.size() == 1 && key.front() != nullptr)
			identity = key.front()->GetName();
	}
	const bool atRung = depth < dims.size();
	const bool treeRung = atRung && !identity.IsEmpty() && dims[depth] == identity
	                   && (dimKinds[depth] == ibQueryDimUnfold::Hierarchy
	                    || dimKinds[depth] == ibQueryDimUnfold::HierarchyOnly);

	const bool hierarchy  = treeRung && browsable && q->GetHierarchyColumn() != nullptr && !flatView;
	const bool groupLevel = atRung && !hierarchy;

	ibValue hierParentKey;       // the browsed folder's self-reference (scope for its children)
	bool    hierHasParent = false;
	// ⚠ …AND ONLY FROM A ROW. Entering a GROUP heading puts the reader at the TOP of the tree inside that
	// group, not inside a folder — the heading has no reference of its own to scope children by, and reading
	// one off it would scope the tree by a dimension value. Drilling a FOLDER is the other case, and now that
	// a folder carries its group's scope the two are told apart by what the node IS.
	if (hierarchy && parent.IsOk())
		if (const ibComposerNode* pnode = GetViewData<ibComposerNode>(parent); pnode != nullptr && !pnode->IsGroup()) {
			const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols = q->GetPrimaryKeyColumns();
			if (!keyCols.empty() && keyCols.front() != nullptr) {
				pnode->GetValue(keyCols.front()->GetColumnId(), hierParentKey);
				hierHasParent = true;
			}
		}

	// KEYSET-vs-DOT-WALK-SORT incompatibility: when a sort field is a dot-walk (reference) path — e.g.
	// "Reference.DataVersion" — the ORDER BY rides the JOINED column, but the keyset predicate rides the main-
	// table PK (BuildAnchorPredicate deliberately skips a joined column, dbTableProvider.cpp) → the two diverge,
	// so `PK > anchorPk` returns rows already shown under the ORDER BY → the page windows OVERLAP (duplicate
	// rows). A joined column can't be a keyset key, so the level is read WHOLE, in its order, and handed out a
	// window at a time (below). (Detail-level only — a grouped read runs the TOTALS path.)
	//
	// ⚠ A REFERENCE COLUMN IS SUCH A SORT TOO, though it is found by name: the engine sorts it by its kind's
	// order (ResolveReferenceSortColumn) — through a join to the target, or by the row's own fields that the
	// node does not carry — so a keyset over its value would page in another order than the rows come.
	bool dotWalkSort = false;
	if (!groupLevel) {
		for (size_t i = 0; i < m_composer.SortCount(); ++i) {
			ibString f; bool a;
			if (!m_composer.GetSortAt(i, f, a)) continue;
			if (GetColumnIDByName(f) == ibNOT_FOUND
			 || q->GetProvider().ResolveReferenceSortColumn(q, q->ResolveColumnByName(f)) != nullptr) {
				dotWalkSort = true;
				break;
			}
		}
	}
	// ⭐ …AND A FLAT LIST SO SORTED IS SERVED AS THE SNAPSHOT IS: read whole once, handed out a page at a time. Read
	// whole and handed out WHOLE, it was one page of every row — 100 thousand register lines sorted by their product
	// went to the client in one frame: over a minute, 130 MB, and the connection dropped (2026-11-14). The read is
	// the same one; what the client is given is a page, and the next one a window over rows already in memory. The
	// snapshot flattens a tree, so a tree and a grouped read take the other road a level read whole already has: the
	// group level's (`wholeLevel`, below).
	if (dotWalkSort && !grouping && !hierarchy)
		return fromSnapshot();
	// …and once the sort is one a keyset follows again, the rows held for it go with the next re-read.
	if (m_snapshotValid && dir == ibFetchDirection::Reset) {
		m_snapshot.Clear(this, false);
		m_snapshotValid = false;
	}
	// ⭐ A LEVEL READ WHOLE IS HANDED OUT A WINDOW AT A TIME — a group level the fold read whole and a level sorted by
	// what no keyset follows alike: kept once read, served again to a scroll of it, windowed by the anchor. A tree
	// level so sorted was one page of every row it held — and a catalog with no folders holds its whole content at the
	// top: 1587 elements in one frame, and the level's last row lost to the probe trim of a page that had none
	// (2026-11-14). (Whether a level DID come back whole is the read's answer — `wholeLevel`, after it.)

	// Build the page envelope from (anchor, count, direction) — same shape the
	// dynamic list builds. +1 probe row -> the buffer learns there is more.
	ibReadPageRequest page;
	page.m_direction   = dotWalkSort ? ibFetchDirection::Reset : dir;
	page.m_count       = dotWalkSort ? 0 : ((count > 0 ? count : defaultCountPerPage) + 1);   // 0 = unbounded; else +1 probe
	page.m_reverseSort = (page.m_direction == ibFetchDirection::Backward);
	page.m_flatScan   = true;
	page.m_isTopLevel = true;
	// HIERARCHY = a property of the QUERYABLE: a source with a parent column (GetHierarchyColumn — the default,
	// non-removable hierarchy column) IS hierarchical. In hierarchy view we drive the level fetch through the
	// page envelope's PARENT SCOPE — the provider fetches ONE level (the roots when top-level, a folder's
	// children when scoped) off that column, marks hasChildren, and resolves the empty-parent roots NATIVELY
	// at L3 (no empty reference to construct). This is the mechanism the dynamic list used before the arc; a
	// user grouping (Elements) still layers ON TOP through the composer below; a flat view keeps m_flatScan.
	if (hierarchy && q->GetHierarchyColumn() != nullptr) {
		page.m_hierarchyFilter = true;
		page.m_hierarchyCol    = q->GetHierarchyColumn();
		page.m_flatScan        = false;
		page.m_isTopLevel      = !hierHasParent;
		// DRILL scope = the browsed folder's own PK reference (its children = rows whose parent == it). Pass the
		// KEY value WHOLE — the provider encodes it (a reference → its pure _RRRef guid blob). Empty
		// when top-level → the provider filters the empty-parent roots. (Was: decompose to a bare guid + rebuild
		// the blob from the queryable's table id — a crutch that assumed guid-keying AND a self-hierarchy.)
		if (hierHasParent)
			page.m_hierarchyKey = hierParentKey;
	}
	// (A level sorted by what no keyset follows takes no anchor into the read: it is read whole, and its anchor is the
	// window's — below.)
	// ⚠ …NOR DOES AN ANCHOR THAT IS THE PARENT ITSELF. Opening the current row asks for its children at that row, and
	// a heading carries no values of the rows under it: its own read as their keyset bound bytes of a reference to the
	// period — "empty pointer to data at SQLVAR index 13", a ledger grouped by its dimensions opened at a heading
	// (Max, 2026-11-19). Not one of its own children, it starts their window at the top, as the RAM half's does.
	if (anchor.IsOk() && !(anchor == parent) && !dotWalkSort) {
		page.m_hasAnchor = true;
		ibValueModel::ibComposerNode* a = GetViewData<ibValueModel::ibComposerNode>(anchor);
		// A GROUP-LEVEL keyset page names its anchor group by the group's OWN dim value (the tail of its group path),
		// the one value a group's dim keeps unique. The server GROUP-BY page folds that group again for the keys the
		// groups are ordered by and cuts past them (RunRollupTotals); the detail sort/PK tail (else) is a detail-read
		// cursor. (docs: group-level paging)
		if (groupLevel) {
			// ⭐ AND ON A NESTED RUNG THE ANCHOR IS ITS STEP, NOT ITS RUNG. A folder INSIDE a rung does not
			// extend the rung's path — its place is the sub-chain — so looking for it in the group path
			// found nothing, the window restarted at the top and the first page came back a second time
			// (Max, 2026-08-30: *"almost, but it doubles"*). Two facts, and the question must be put to
			// the one that holds the answer.
			if (a != nullptr && !a->GetSubPath().empty())
				page.m_anchorSortValues.push_back(a->GetSubPath().back());
			else if (a != nullptr && !a->GetGroupPath().empty())
				page.m_anchorSortValues.push_back(a->GetGroupPath().back());
		}
		else {
		// A real fetched anchor carries its sort+identity values inline. A FindRowValue restore STUB carries ONLY
		// its row-key (the PK) — resolve the rest with ONE point lookup keyed by that PK so the keyset predicate
		// positions the page AT the row. (This is where the old per-list FindRowValue sort pre-reading moved —
		// into L5, source-agnostic, keyed.) Empty resolve → degrades to a top-of-list fetch, never a crash.
		ibRowMetaValues resolved;
		if (a != nullptr && a->IsKeyOnlyAnchor())
			resolved = ResolveAnchorByKey(anchor);
		const auto anchorValue = [&](const ibMetaID col) -> ibValue {
			if (!resolved.empty()) {
				const auto it = resolved.find(col);
				return it != resolved.end() ? it->second : ibValue();
			}
			ibValue v;
			if (a != nullptr) a->GetValue(col, v);
			return v;
		};
		// USER sort values — resolve each sort field NAME → col-id (sort is L5, by name), read off the node.
		for (size_t i = 0; i < m_composer.SortCount(); ++i) {
			ibString field; bool asc;
			if (!m_composer.GetSortAt(i, field, asc)) continue;
			const ibMetaID col = GetColumnIDByName(field);
			if (col == ibNOT_FOUND) continue;
			page.m_anchorSortValues.push_back(anchorValue(col));
		}
		// ... PLUS the row's PRIMARY KEY as the cursor tail (matches EffectiveSort). Pull each key column's value
		// STRAIGHT from the node by its column id — the node carries its key RAW (a catalog/document = one data-
		// reference; a register = recorder+line+period / period+dimensions). No conversion, no stringifying: the
		// keyset (BuildAnchorPredicate) encodes a reference value to its real _RRRef blob by itself. Skip a key
		// column the user already sorts by (mirrors EffectiveSort's dedup).
		for (const std::shared_ptr<const ibBackendQueryColumn>& pk : q->GetPrimaryKeyColumns()) {
			if (pk == nullptr) continue;
			bool dup = false;
			for (size_t j = 0; j < m_composer.SortCount(); ++j) {
				ibString f; bool a2;
				if (m_composer.GetSortAt(j, f, a2) && GetColumnIDByName(f) == pk->GetColumnId()) { dup = true; break; }
			}
			if (dup) continue;
			page.m_anchorSortValues.push_back(anchorValue(pk->GetColumnId()));
		}
		}
	}

	// Group-level paging: a TOTALS read returns the WHOLE level at once where it folds whole (the fold is eager), and
	// that level windows on the CLIENT by the browsed anchor group below, the SAME rule the RAM half pages a group level
	// by (ibComputePageWindow). Where the DBMS's GROUP BY paged the level's groups by the anchor (one plain field — the
	// provider's fold, RunRollupTotals) the read IS the page, and it is read on as a detail page is. The read says
	// which (ibListFetchDriver::IsWhole). (Was: an anchored group fetch
	// returned 0 to avoid re-emitting the level — but the first page's probe-trim then dropped the tail group with no
	// continuation to re-fetch it, silently losing the last group of any level with more groups than a page.) Detail
	// rows still keyset-page in SQL below.

	// ONE composer for THIS fetch (the persistent settings STORE — source + filter + sort + grouping). The fetch
	// does NOT clear it; it overlays the per-fetch DRILL of the browsed parent transiently: take the grouping
	// config OUT, render just the browsed level's TotalBy + the scope filter(s), run, then put it back.
	ibDataDBComposer& composer = m_composer;
	const ibDataComposer::SettingsScope scope = composer.MarkScope();

	const ibDataComposer::TakenGroups savedGroups = composer.TakeGroups();
	// SELF-HIERARCHY is driven by the page envelope's parent scope (set above) + the provider — NOT by the
	// composer (TOTALS BY Parent HIERARCHY grouped by the parent VALUE: it buried the items at tree level 1
	// with only the dimension, the diagnostic log proved it). So the composer renders a PLAIN level SELECT
	// (TakeGroups dropped the grouping) and the provider scopes it to the parent. Only an EXPLICIT user
	// grouping (Elements) drills through the composer here, layered on top of the base parent-hierarchy.
	//
	// ⚠ …AND A TREE RUNG UNDER A GROUP STANDS INSIDE IT TOO. The rungs above are scoped whatever the browsed rung
	// is: a tree under "by tax number" reads the catalog's roots of THAT number. Scoped only when the browsed rung
	// was a group's, a heading opened onto every row of the catalog (Max, 2026-11-10: "the grouping works wrong").
	if (grouping) {
		// THE MODEL SAYS WHERE THE READER STANDS — this rung, this value. (What that means for the read
		// is the engine's question; the operator is not chosen here.)
		for (size_t k = 0; k < depth && k < dims.size(); ++k)
			composer.ScopeTo(dims[k], ibT("="), parentPath[k]);
		if (groupLevel)
			composer.TotalBy(dims[depth], dimKinds[depth]);   // VID drives Elements / Hierarchy / HierarchyOnly
	}
	// flat: no drill — the persistent filter + sort render as-is.

	// ⭐ A SCROLL OF A FOLDED LEVEL IS NOT A RE-READ. A folded level comes back whole and is windowed below, so the page
	// above or below the one shown is in rows already read — and the rows above the cursor are asked for in the very
	// pass that read the page (the control's backfill, datavgen.paged.cpp), which folded a million register rows a
	// second time to cut a different window out of the same answer (2026-10-05). The snapshot's rule (above): a Reset
	// re-reads, and so does a view generation that moved; Forward / Backward over the same rung and scope do not.
	// (Only a level read whole is kept — below — so a page of groups the DBMS cut is read on by its anchor.)
	const uint32_t generation = GetViewGeneration();
	const bool     reuseLevel = (groupLevel || dotWalkSort) && dir != ibFetchDirection::Reset && m_foldedLevel != nullptr
		&& m_foldedLevel->Serves(generation, dims, dimKinds, parentPath, parentSub, hierParentKey);

	// Run the composer onto the generic list-fetch sink — the driver carries the page
	// envelope in and accumulates rows out, keyed by this model's own columns (asked by name).
	ibListFetchDriver driver(page, [this](const ibString& name) { return GetColumnIDByName(name); });
	try {
		if (!reuseLevel)
			composer.Run(driver);
	}
	catch (const ibCoreException&) {
		composer.PutGroups(savedGroups);
		composer.RestoreScope(scope);
		throw;
	}

	// Undo the transient drill — the persistent settings are exactly as they were before this fetch.
	composer.PutGroups(savedGroups);
	composer.RestoreScope(scope);

	// ⭐ WHOLE OR A PAGE — THE READ'S ANSWER, not a guess by the level's kind (2026-12-03). A group level was taken for
	// whole because a fold is; where the DBMS paged its groups by the anchor, that page was kept as the level, every
	// scroll after it was served from it, and the groups ended where the first page did.
	const bool wholeLevel = reuseLevel || driver.IsWhole();
	if (wholeLevel && !reuseLevel) {
		auto folded = std::make_shared<FoldedLevel>();
		folded->m_generation   = generation;
		folded->m_dims         = dims;
		folded->m_kinds        = dimKinds;
		folded->m_path         = parentPath;
		folded->m_sub          = parentSub;
		folded->m_hierarchyKey = hierParentKey;
		folded->m_rows         = std::move(driver.Rows());
		m_foldedLevel = std::move(folded);
	}
	// …and a level read whole is served from what was kept: a group level whole, its pre-order read through below; a
	// detail level as the window the anchor asks for, cut once the key columns are known (below).
	if (groupLevel && wholeLevel)
		driver.Rows() = m_foldedLevel->m_rows;   // a copy — every node below takes its row's appearance

	// Wrap each driver row in a generic composer node, honouring count + direction exactly as RunPage does. A
	// PAGE — a detail / flat level keyset-sized by the SQL page, or the groups the DBMS paged — trim the +1 probe,
	// flip a Backward page to display order. A level read WHOLE is not page-sized, so leave every row: it windows on
	// the client below, where ibComputePageWindow handles the direction and count itself.
	std::vector<ibListFetchDriver::Row>& rows = driver.Rows();
	// ⚠ A WINDOWED READ WAS NEVER PAGE-SIZED — the fold is eager, so there is no +1 probe to trim and no
	// reversed page to flip; doing either would drop a real row off the level. (That the whole result is
	// read to serve one level is the honest cost of the fold; the groups the DBMS pages do not pay it.)
	if (!wholeLevel) {
		if (static_cast<int>(rows.size()) > count && count > 0)
			rows.pop_back();                       // drop the +1 probe
		if (dir == ibFetchDirection::Backward)
			std::reverse(rows.begin(), rows.end());
	}

	// At a GROUP level the dimension being grouped is dims[depth]. Its VALUE is the heading's own key, which the
	// output hands over (ibListFetchDriver::Row::m_key); what is resolved here is only the DISPLAY column the value
	// is drawn under, so a cell showing that field on the heading reads it. A plain dimension is a column of this
	// model; a dot-walk one ("Reference.DataVersion") is its leaf's column, found by walking the path through the
	// queryable's references — and a path that cannot be walked so (through a composite recorder) has no column
	// to be drawn under, and the heading still carries its key and its caption.
	// Resolve a possibly-dotted dimension field NAME to its leaf column id by walking the queryable's references;
	// ibNOT_FOUND when it is not a resolvable dot-walk path. (A plain field is resolved by GetColumnIDByName.)
	auto resolveDotWalkLeaf = [&](const ibString& field) -> ibMetaID {
		std::shared_ptr<const ibBackendQueryable> walk = q;
		ibString rest = field;
		std::shared_ptr<const ibBackendQueryColumn> leaf;
		while (walk != nullptr && !rest.IsEmpty()) {
			leaf = walk->ResolveColumnByName(rest.BeforeFirst(ibT('.')));
			rest = rest.AfterFirst(ibT('.'));
			if (leaf == nullptr) break;
			if (!rest.IsEmpty()) walk = walk->GetProvider().ResolveReferenceTarget(walk, leaf);   // hop into the reference target
		}
		return (leaf != nullptr && rest.IsEmpty()) ? leaf->GetColumnId() : ibMetaID(ibNOT_FOUND);
	};

	ibMetaID groupDimCol = ibMetaID(ibNOT_FOUND);
	if (groupLevel) {
		groupDimCol = GetColumnIDByName(dims[depth]);
		if (groupDimCol == ibNOT_FOUND)
			groupDimCol = resolveDotWalkLeaf(dims[depth]);
	}

	// The source's PRIMARY-KEY columns — stamp each DB-list DETAIL copy's stable identity (m_rowKey) so it
	// survives re-fetch selection AND a guid-keyed FindRowValue stub matches a fetched row by it. (RAM never
	// reaches here — its short-circuit above returns the LIVE storage rows, identified by their stable pointer.)
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols = q->GetPrimaryKeyColumns();

	// A DETAIL level read whole is cut to the window the anchor asks for by the rule a group level is windowed by
	// (below) — but BEFORE a node is built, its anchor found by the row's key: the level may be a whole catalog, and a
	// node per row of it on every page is the cost the window is there to save.
	if (wholeLevel && !groupLevel) {
		const std::vector<ibListFetchDriver::Row>& level = m_foldedLevel->m_rows;
		std::vector<long> detail;                          // a detail read emits every row at level 0
		detail.reserve(level.size());
		for (size_t k = 0; k < level.size(); ++k)
			if (level[k].m_level == 0)
				detail.push_back(static_cast<long>(k));
		const auto keyedBy = [&](const ibListFetchDriver::Row& r, const std::vector<ibValue>& key) {
			size_t i = 0;
			for (const std::shared_ptr<const ibBackendQueryColumn>& kc : keyCols)
				if (kc != nullptr && (i >= key.size() || !(r.GetValue(kc->GetColumnId()) == key[i++])))
					return false;
			return i == key.size();
		};
		long p = -1;
		if (anchor.IsOk())
			if (const ibComposerNode* anode = GetViewData<ibComposerNode>(anchor); anode != nullptr && !anode->GetRowKey().empty())
				for (size_t k = 0; k < detail.size(); ++k)
					if (keyedBy(level[detail[k]], anode->GetRowKey())) { p = static_cast<long>(k); break; }
		const std::vector<long> win = ibComputePageWindow(static_cast<long>(detail.size()), p, dir,
			count > 0 ? count : defaultCountPerPage);
		rows.clear();
		rows.reserve(win.size());
		for (const long pos : win)
			rows.push_back(level[detail[pos]]);
	}

	// FOLDER-flag container-marking: a folder row renders as a DRILLABLE container even when EMPTY (the folder
	// convention). The DB level-fetch reports hasChildren=false for every row (dataComposer's flat path emits
	// OnRow(0,false,…)), so this is the ONLY folder signal the tree has. The column is the LIST's display column
	// (GetDataIsFolder, handed in at ibCreateHierarchyList) — NOT a queryable accessor; folders are a display
	// concern of the hierarchical list, ordering is the folder-first SORT. Null on a flat / non-folder list.
	std::shared_ptr<const ibBackendQueryColumn> folderCol = GetFolderDisplayColumn();

	// The hierarchy KIND, asked of the source once per fetch: where an element nests inside an element
	// (items, a chart of accounts) EVERY row is enterable; where it nests inside a folder, only a folder is.
	const bool itemHierarchy = (q != nullptr) && q->GetHierarchyType() == ibHierarchyType::eItems;

	// `this` is const here (fetch READS + returns rows). The node holds COPIES of the row values and
	// overrides IsAttached() -> true, so there is NO owner pin and NO const_cast on the model state.
	unsigned int fetched = 0;
	// A GROUP level is collected first, then windowed by the anchor group below when it was read whole (a page the
	// DBMS cut is handed out as it came); a DETAIL / flat level is already page-sized, so it emits straight to `out`.
	// groupNodes holds the ctor ref until the window transfers the kept ones into `out` (and frees the rest).
	std::vector<ibComposerNode*> groupNodes;
	out.Alloc(rows.size());

	// ⭐⭐⭐ A HIERARCHY RUNG IS READ BY ITS STEP, NOT ONLY BY ITS RUNG. The fold nests a folder and its
	// contents at ONE level and separates them by `m_indent`; a reader that filters by level alone gets
	// the folder and everything inside it as SIBLINGS — which is exactly what the list showed while the
	// sheet, which honours the indent, drew the tree correctly (Max, 2026-08-30: *"hierarchical catalog
	// values are not linked to each other"*, with both windows side by side).
	//
	// So this level takes the rows one step in from where the reader stands, and only those under the
	// branch they opened. `hasKids` is read by LOOKING AHEAD — a node has sub-values when the next row
	// steps further in — because that is the one thing a pre-order stream says for free.
	// (⚠ NOT `treeRung` — that one is the SOURCE's own tree, served by the parent-scope reader. This is
	//  any rung whose unfold nests values, including one over another catalog's reference.)
	const bool nestedRung = groupLevel && depth < dimKinds.size()
		&& (dimKinds[depth] == ibQueryDimUnfold::Hierarchy
		 || dimKinds[depth] == ibQueryDimUnfold::HierarchyOnly);
	std::vector<bool> hasKids(rows.size(), false);
	if (nestedRung)
		for (size_t i = 0; i + 1 < rows.size(); ++i)
			hasKids[i] = rows[i + 1].m_indent > rows[i].m_indent;
	std::vector<ibValue> subChain;      // the folder chain of this rung, rebuilt as the pre-order goes by
	size_t rowAt = static_cast<size_t>(-1);

	for (ibListFetchDriver::Row& r : rows) {
		++rowAt;
		// LAZY drill: a TOTALS result arrives pre-order over EVERY level, but the paged control wants only the
		// CURRENT scope's TOP level per fetch — deeper rows load when the user drills into a node. The TOP level
		// is NOT the same number for the two shapes: BuildDimensionTree folds from Root (m_level 0), so the first
		// grouping level's group headers sit at m_level == 1 (queryComposer.cpp FoldDimLevel: AddChild(m_level+1));
		// a flat / DETAIL fetch (no TotalBy → hasTotals=false) emits every row at level 0. Filtering `!= 0`
		// therefore dropped EVERY group header (they are level 1) → grouping produced zero rows and the list
		// "disappeared". Keep level 1 for a group fetch, level 0 for a flat/detail one.
		if (r.m_level != (groupLevel ? 1 : 0))
			continue;

		// …AND ON A TREE RUNG, THE STEP DECIDES TOO: the chain is rebuilt as the pre-order passes, and a
		// row is this level's only when it stands one step in from the reader and under their branch.
		bool ownKids = false;
		if (nestedRung) {
			const size_t step = r.m_indent > 0 ? static_cast<size_t>(r.m_indent) : 0;
			const ibValue& own = r.m_key;
			if (subChain.size() > step)
				subChain.resize(step);
			subChain.push_back(own);
			if (step != parentSub.size())
				continue;                       // another step of the same rung
			bool under = true;
			for (size_t k = 0; k < parentSub.size() && k < subChain.size(); ++k)
				if (!(subChain[k] == parentSub[k])) { under = false; break; }
			if (!under)
				continue;                       // another branch of this rung
			ownKids = rowAt < hasKids.size() && hasKids[rowAt];
		}

		ibComposerNode* node = nullptr;
		if (groupLevel) {
			// A GROUP node: its identity / scope is the parent path + THIS group's own dimension value, and it
			// drills one dimension deeper (or into the detail rows). DRILLABLE container only when the dimension
			// value was stamped into the path (else a drill re-enters at depth 0 → groupLevel fires again →
			// infinite re-grouping).
			const ibValue& dimValue = r.m_key;
			// WHAT A HEADING ARRIVED WITH — once a fetch: the field it groups by, whether the output gave it a key,
			// the column the list draws that key under, and which columns the heading carries.
			if (groupNodes.empty()) {
				ibString carried;
				for (const auto& kv : r.m_values)
					carried += ibString::Format(ibT("%d%s "), kv.first, kv.second.IsEmpty() ? ibT("(empty)") : ibT(""));
				ibJournalInfo(ibT("list.group"), ibT("heading of '%s': key %s, drawn under column %d; carries %s"),
					dims[depth], !r.m_keyed ? ibT("NONE") : dimValue.IsEmpty() ? ibT("empty") : ibT("set"),
					static_cast<int>(groupDimCol), carried);
			}
			// …and the key stands under the column that draws it, so a cell showing that field on the heading
			// reads it (a dot-walk dimension arrives under an output column of its own, not the leaf's).
			if (groupDimCol != ibNOT_FOUND)
				r.m_values[groupDimCol] = dimValue;
			// ANCESTOR-dimension SCOPE on the group header (nested grouping). The per-level drill FILTERS each
			// already-drilled ancestor dimension to its browsed value (parentPath[k]) but does NOT project it, so
			// ONLY this level's dimension rides in r.m_values. A display column that dot-walks an ANCESTOR
			// dimension's reference — e.g. grouped by Warehouse then Product, a column `Warehouse.Region` shown on
			// the Product header — resolves its FIRST hop off the node by that dimension's column id (the front's
			// GetValueByPath), which is absent here → the cell read blank. Stamp each ancestor dimension's value
			// under its column id (the SAME id the current level's dimension already sits under), so the front walks
			// the ancestor reference exactly as on a detail row — the scope the SELECTOR's group fold inherits down
			// (FoldDimLevel: child->m_values = node->m_values). parentPath[k] aligns with dims[k]; a dot-walk
			// ancestor dimension keys by its leaf id. insert keeps r.m_values authoritative (never overwrites).
			for (size_t k = 0; k < depth && k < dims.size() && k < parentPath.size(); ++k) {
				ibMetaID ancId = GetColumnIDByName(dims[k]);
				if (ancId == ibMetaID(ibNOT_FOUND))
					ancId = resolveDotWalkLeaf(dims[k]);
				if (ancId != ibMetaID(ibNOT_FOUND))
					r.m_values.insert({ ancId, parentPath[k] });
			}
			// ⭐ A FOLDER OF THIS RUNG — opening it stays on the rung and steps one further in, so the rung's scope
			// does NOT grow and the step does. Grown instead, the drill would have asked for the NEXT grouping and the
			// folder's contents would never be reached. A LEAF of it (or an ordinary grouping value) — opening it
			// moves to what stands under this rung: the next grouping, or the records.
			ibComposerNode* heading = ibHeadingOf(r, parentPath, nestedRung && ownKids ? subChain : std::vector<ibValue>());
			groupNodes.push_back(heading);
			continue;   // collected — the client window (below) transfers the on-page groups into `out`
		}
		else {
			// A DETAIL row (DB-list copy): keeps its PRIMARY-KEY row-key (re-fetch selection survival + FindRowValue
			// stub matching) and renders drillable through the SAME node (no subclass) when it is a CONTAINER: a
			// FOLDER (IsFolder set — drillable even empty, the folder convention) or, for an item-only hierarchy, a row the
			// provider flagged hasChildren. (Read-only — no write-back source; editing a DB list goes via the form.)
			std::vector<ibValue> rowKey;
			rowKey.reserve(keyCols.size());
			for (const std::shared_ptr<const ibBackendQueryColumn>& kc : keyCols)
				if (kc != nullptr) rowKey.push_back(r.GetValue(kc->GetColumnId()));
			// A grouped DETAIL row is a LEAF: a folder that lands inside a grouping is a plain grouped item and
			// is NOT drillable. Marking it a container by folderCol re-offered a folder expander whose drill
			// re-entered RunComposerPage with an empty group path (depth 0) → groupLevel fired again → the whole
			// grouping tree nested under the folder ("infinite" re-grouping).
			//
			// ⭐ ASKED OF THE RUNG BEING SERVED, not of "is anything grouped". The tree is now a RUNG of the
			// ladder, so `grouping` is true whenever a catalog shows its tree — and read the old way that turned
			// every folder in every catalog into a leaf. What decides is which rung produced this row: a TREE
			// rung's rows are folders and items, a grouping's are leaves.
			//
			// ⭐ …AND NO RUNG AT ALL IS NO TREE: a flat List view takes no rungs, and neither does a list with no tree.
			// A folder of such a read was a container all the same, and opening it read the whole table again — the
			// folder in it, opened in itself without end (a List view of a catalog, 2026-10-29).
			bool isFolderRow = false;
			if (folderCol != nullptr)
				isFolderRow = r.GetValue(folderCol->GetColumnId()).GetBoolean();
			const bool isContainer = hierarchy && (isFolderRow || itemHierarchy || r.m_expandable);
			// ⭐ AND IT CARRIES WHERE IT STANDS. A row fetched inside a group belongs to that group, and
			// drilling it must re-enter at the rung it was found on — not at the top. Without the scope the
			// drill came back with an empty path, depth 0, and the whole grouping tree re-grew under the folder.
			node = new ibComposerNode(std::move(r.m_values), isContainer, std::move(rowKey), parentPath);
			node->TakeCompositionAttr(std::move(r.m_attr));         // …and what its conditional appearance draws it with, as it is
		}
		out.Add(ibDataViewItem(node));   // ctor IncRefs to 2
		node->DecRef();                  // -> `out` owns exactly one reference per row
		++fetched;
	}

	// GROUP-level client window: a level read WHOLE is windowed by the browsed anchor group — the SAME rule the RAM
	// half pages a group level by. Locate the anchor group by its own last group-path value, take `count` groups after
	// / before it per the direction (the anchor stays in a Reset page so the viewport does not drift). A PAGE of groups
	// the DBMS cut by the anchor IS the window already: it goes out as it came, as a detail page does. Then drop OUR
	// ctor ref on every group node: `out` took its own via the item ctor's IncRef, so the on-page groups survive with
	// one reference and the off-page ones free.
	if (groupLevel) {
		if (!wholeLevel) {
			for (ibComposerNode* gn : groupNodes) {
				out.Add(ibDataViewItem(gn));   // ctor IncRefs to 2 (node holds our ctor ref = 1)
				++fetched;
			}
		}
		else {
			long p = -1;
			if (anchor.IsOk())
				if (const ibComposerNode* anode = GetViewData<ibComposerNode>(anchor)) {
					// …asked of whichever fact holds this node's place: its step inside the rung when it has
					// one (a folder), its rung path otherwise. Asked only of the path, a folder was never
					// found here either and the window restarted — the same doubling, one place further on.
					const bool byStep = !anode->GetSubPath().empty();
					const std::vector<ibValue>& apath = byStep ? anode->GetSubPath() : anode->GetGroupPath();
					if (!apath.empty())
						for (size_t k = 0; k < groupNodes.size(); ++k) {
							const std::vector<ibValue>& gp = byStep
								? groupNodes[k]->GetSubPath() : groupNodes[k]->GetGroupPath();
							if (!gp.empty() && gp.back() == apath.back()) { p = static_cast<long>(k); break; }
						}
				}
			const std::vector<long> win = ibComputePageWindow(static_cast<long>(groupNodes.size()), p, dir,
				count > 0 ? count : defaultCountPerPage);
			for (const long pos : win) {
				out.Add(ibDataViewItem(groupNodes[pos]));   // ctor IncRefs to 2 (node holds our ctor ref = 1)
				++fetched;
			}
		}
		for (ibComposerNode* gn : groupNodes)
			gn->DecRef();   // drop the build ref: on-page -> 1 (out owns), off-page -> 0 (freed)
	}

	for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);

	// ⭐⭐ THE GENERATION CHANGES HERE, AND NOT ONE LINE EARLIER. Everything above ran while the
	// PREVIOUS page was still held, which is the whole point: a reference that page had is still
	// alive, so the register answers this fetch's lookup with it (ibReferenceRegistry::Find) instead
	// of building a twin and reading its row again. Assigning releases the old page now, having
	// served exactly the fetch that needed it.
	//
	// ⭐ ONE HANDLE PER ROW, NOT A COPY OF ITS CELLS. The item holds the node, the node holds the
	// row, and the row already holds its references — so a single refcount is the whole of what
	// keeping a generation costs, whatever a row turns out to contain. A dynamic list joins several
	// sources and a row may carry several references; nothing here has to know which columns those
	// are (Max, 2026-09-07: *"hold the data view item, and it will hold the whole row"*).
	m_lastPage = out;

	return fetched;
}

// Point lookup for a FindRowValue restore STUB — fetch the single source row matching `rowKey` (its PK value(s))
// and return its value map, so RunComposerPage can fill the anchor's sort tuple and the keyset positions the page
// AT the row. Same composer/driver path as the page fetch, run SEQUENTIALLY before it (its own MarkScope /
// RestoreScope), so there is no reentrancy on the persistent store. This is where the old per-list FindRowValue
// sort-value pre-reading lives now — ONCE, source-agnostic, keyed by the row-key.
ibRowMetaValues ibValueModel::ResolveAnchorByKey(const std::vector<ibValue>& rowKey) const
{
	ibRowMetaValues out;
	const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable();
	if (q == nullptr || rowKey.empty())
		return out;
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> pk = q->GetPrimaryKeyColumns();
	if (pk.size() != rowKey.size())
		return out;   // shape mismatch — cannot position by this key (degrades to a top-of-list fetch)

	// Transient point query over the SAME store: filter PK == key, drop grouping, fetch one row. MarkScope +
	// TakeGroups out / PutGroups + RestoreScope back, so the persistent filter / sort / grouping are untouched.
	ibDataComposer& composer = GetModelComposer();
	const ibDataComposer::SettingsScope scope = composer.MarkScope();
	const ibDataComposer::TakenGroups savedGroups = composer.TakeGroups();
	for (size_t i = 0; i < pk.size(); ++i)
		if (pk[i] != nullptr)
			composer.ScopeTo(pk[i]->GetName(), ibT("="), rowKey[i]);

	ibReadPageRequest page;
	page.m_count      = 2;        // 1 row + the probe row RunComposerPage's envelope keeps
	page.m_flatScan   = true;
	page.m_isTopLevel = true;
	ibListFetchDriver driver(page, [this](const ibString& name) { return GetColumnIDByName(name); });
	composer.Run(driver);

	composer.PutGroups(savedGroups);
	composer.RestoreScope(scope);

	std::vector<ibListFetchDriver::Row>& rows = driver.Rows();
	if (!rows.empty())
		out = std::move(rows.front().m_values);
	return out;
}

// …AND A NODE'S KEY IS READ ONCE — the row stays on the node, a miss as an empty one. A reset that keeps the current
// row leaves the table on a stub, and three askers want that row: its select value (AfterReset keeps the line only if
// the new set holds it), its ancestors (the breadcrumb the read drills by) and the page it anchors. Each read it by the
// key, three point reads of one row per grouping switch (Max, 2026-12-02, on the timings: "go ahead").
ibRowMetaValues ibValueModel::ResolveAnchorByKey(const ibDataViewItem& anchor) const
{
	ibComposerNode* node = GetViewData<ibComposerNode>(anchor);
	if (node == nullptr)
		return ibRowMetaValues();
	if (node->m_resolvedValues == nullptr)
		node->m_resolvedValues = std::make_unique<ibRowMetaValues>(ResolveAnchorByKey(node->GetRowKey()));
	return *node->m_resolvedValues;
}

// ibValueModelCursor::GetItemKey — the DB row's identity key = its primary-key REFERENCE (guid). Read the item's
// node, take the first PK column's value (the row's own-reference cell) and pull its guid. Empty when there is no
// node / no keyed source / the cell is not a reference (a register's composite-PK row lands here too, but the
// register subclass overrides GetItemKey to build the dimension composite instead of a single guid).
ibUniqueKey ibValueModelCursor::GetItemKey(const ibDataViewItem& item) const
{
	return ibUniqueKey();
}

// ibValueModelCursor::BuildAncestorBreadcrumb — the ancestor chain (immediate parent → … → root) of the row, so a
// Hierarchical / Tree view drills to a selection sitting inside a sub-level after a view-mode switch (the base is a
// stub, so a DB catalog lost such a selection: crumb=0 → the fetch showed the top level, not the level the row
// lives in). out[0] = the immediate parent (= GetEffectiveFetchParent's fetch scope); out.back() = the root.
//
// Two shapes, matching the two list layouts (a user grouping REPLACES the folder tree):
//   • GROUPED: the row's ancestors are the HEADINGS of its branch — the grouping folded over the row alone, each heading
//     placed by the page's rule (ibHeadingOf), so a crumb matches the node the drill fetches.
//   • FOLDER hierarchy (no grouping): walk the queryable's parent-ref column UP, one point lookup per level.
void ibValueModelCursor::BuildAncestorBreadcrumb(const ibDataViewItem& fromRow, ibDataViewItemArray& out) const
{
	const ibComposerNode* node = fromRow.IsOk() ? GetViewData<ibComposerNode>(fromRow) : nullptr;
	if (node == nullptr)
		return;

	const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable();
	const std::vector<std::shared_ptr<const ibBackendQueryColumn>> keyCols =
		q != nullptr ? q->GetPrimaryKeyColumns() : std::vector<std::shared_ptr<const ibBackendQueryColumn>>();

	// THE ROW'S OWN IDENTITY COLUMN, needed by BOTH shapes below — the folder walk keys its point
	// lookups by it, and the grouped shape has to be able to RECOGNISE it (see there).
	const ibMetaID rowKeyCol = (!keyCols.empty() && keyCols.front() != nullptr)
		? keyCols.front()->GetColumnId() : ibNOT_FOUND;

	// GROUPED (grouping is on): the ancestors are the HEADINGS the row stands under — its grouping values and, on a rung
	// that unfolds a tree, that tree's folders down to its value. Deepest last built, emitted FIRST so out[0] is the
	// immediate (innermost) heading the row sits directly in.
	if (m_composer.GroupCount() > 0) {
		std::vector<ibString>         dims;
		std::vector<ibQueryDimUnfold> kinds;
		for (size_t i = 0; i < m_composer.GroupCount(); ++i) {
			ibString field; ibQueryDimUnfold kind = ibQueryDimUnfold::Elements;
			if (!m_composer.GetGroupAt(i, field, kind) || field.IsEmpty())
				continue;
			// ⭐⭐ A FOLD ON THE ROW'S OWN KEY IS THE HIERARCHY, NOT A GROUPING. `GroupCount()` answers
			// from the composition's LEVEL CHAIN when no user grouping is set, and a hierarchical list's
			// level is the self-hierarchy fold — its field is `Ref`, the row's own identity. Read as an
			// ordinary grouping it produces a crumb meaning "drill into this row", which is not an
			// ancestor of anything: a row is not its own parent. The ancestors of a self-hierarchy row
			// are its FOLDERS, and the walk below is what answers that — so this contributes nothing and
			// lets it. (Skipped rather than refused: a list may genuinely group by other dimensions too,
			// and those crumbs stay valid.)
			if (rowKeyCol != ibNOT_FOUND && GetColumnIDByName(field) == rowKeyCol)
				continue;
			dims.push_back(field);
			kinds.push_back(kind);
		}
		// Nothing here was a grouping after all — answer as a folder hierarchy (below).
		if (!dims.empty()) {
			// ⭐⭐ THE CRUMBS ARE THE COMPOSER'S ANSWER — the grouping folded over the row alone, one read for them all.
			// Made by hand, one per rung out of the row's cells, a crumb knew no folder: a row standing in the folders of
			// a rung that unfolds another catalog's tree (an item under a warehouse) was given its warehouse and its item,
			// the tree re-read the warehouse's level, met no item there — it lies in a folder — and forgot the row (Max,
			// 2026-12-04: "when I switch the modes the current row is lost again"). Which folders a value stands in is
			// the fold's to say, not the list's.
			//
			// A ROW is narrowed by its key — a restore stub has nothing else (a row with no key, by its cells under the
			// rungs); a HEADING by the values of its rungs, and only the rungs down to its own are folded.
			// ⚠ …AND A STUB THE READ DOES NOT FIND LIES IN NO GROUP — not in the empty one. It is read under the list's
			// filter, so finding nothing says the filter took the row out of the list (the table stood on it before the
			// filter came): an empty crumb made of it opened a folder the list has not, `<dim> = <nothing>`, and showed it
			// empty (Max, 2026-12-01: "look in the logs why it glitched"). No branch read, no crumb.
			const std::vector<ibValue>& at  = node->GetGroupPath();
			const std::vector<ibValue>& key = node->GetRowKey();
			const size_t rungs = node->IsGroup() && at.size() < dims.size() ? at.size() : dims.size();
			std::vector<ibComposerNode*> crumbs;
			if (rungs > 0) {
				ibDataDBComposer& composer = m_composer;
				const ibDataComposer::SettingsScope scope = composer.MarkScope();
				const ibDataComposer::TakenGroups savedGroups = composer.TakeGroups();
				if (node->IsGroup()) {
					for (size_t k = 0; k < rungs; ++k)
						composer.ScopeTo(dims[k], ibT("="), at[k]);
				}
				else if (!key.empty() && key.size() == keyCols.size()) {
					for (size_t i = 0; i < keyCols.size(); ++i)
						if (keyCols[i] != nullptr)
							composer.ScopeTo(keyCols[i]->GetName(), ibT("="), key[i]);
				}
				else {
					for (size_t k = 0; k < rungs; ++k) {
						ibValue cell;
						node->GetValue(GetColumnIDByName(dims[k]), cell);
						composer.ScopeTo(dims[k], ibT("="), cell);
					}
				}
				for (size_t k = 0; k < rungs; ++k)
					composer.TotalBy(dims[k], kinds[k]);

				ibReadPageRequest page;
				page.m_count      = 0;               // the whole fold — the row's branch alone
				page.m_flatScan   = true;
				page.m_isTopLevel = true;
				ibListFetchDriver driver(page, [this](const ibString& name) { return GetColumnIDByName(name); });
				try {
					composer.Run(driver);
				}
				catch (const ibCoreException&) {
					composer.PutGroups(savedGroups);
					composer.RestoreScope(scope);
					throw;
				}
				composer.PutGroups(savedGroups);
				composer.RestoreScope(scope);

				// The branch in pre-order: rung after rung, a tree rung's folders down to its value, each heading placed
				// by the page's rule and the path it ends taken on to the next. A rung's steps count from the indent it
				// began at: the fold stands a rung where the value above it stands in its tree.
				std::vector<ibListFetchDriver::Row>& rows = driver.Rows();
				std::vector<ibValue> path, chain;
				int rung = 0, base = 0;
				for (size_t i = 0; i < rows.size(); ++i) {
					ibListFetchDriver::Row& r = rows[i];
					if (r.m_level < 1 || static_cast<size_t>(r.m_level) > rungs)
						continue;                        // the records under the branch
					if (r.m_level != rung) {
						rung = r.m_level;
						base = r.m_indent;
						chain.clear();
					}
					bool folder = false;
					if (kinds[rung - 1] == ibQueryDimUnfold::Hierarchy || kinds[rung - 1] == ibQueryDimUnfold::HierarchyOnly) {
						const size_t step = r.m_indent > base ? static_cast<size_t>(r.m_indent - base) : 0;
						if (chain.size() > step)
							chain.resize(step);
						chain.push_back(r.m_key);
						folder = i + 1 < rows.size() && rows[i + 1].m_indent > r.m_indent;   // the page's look-ahead
					}
					ibComposerNode* const crumb = ibHeadingOf(r, path, folder ? chain : std::vector<ibValue>());
					path = crumb->GetGroupPath();
					// ⚠ A HEADING LIES IN THE HEADINGS ABOVE IT — its own place is itself, not its ancestor. Read as a row,
					// it was its own folder: a heading the table came to stand on with a new set (the first row read, its
					// row taken out by a filter) was entered, not stood on.
					if (crumb->IsEqualTo(*node)) {
						crumb->DecRef();
						break;
					}
					crumbs.push_back(crumb);
				}
			}
			// …and A FOLDER OF A TREE RUNG lies in the whole path its rung stands under and in the folders its chain names
			// before itself: counted by its path alone, it lost the crumb of the rung above (Max, 2026-12-04).
			if (node->IsGroup() && !node->GetSubPath().empty() && at.size() < dims.size()) {
				const ibMetaID dimCol = GetColumnIDByName(dims[at.size()]);
				const std::vector<ibValue>& own = node->GetSubPath();
				std::vector<ibValue> subPath;
				for (size_t f = 0; f + 1 < own.size(); ++f) {
					subPath.push_back(own[f]);
					ibRowMetaValues vals;
					if (dimCol != ibNOT_FOUND)
						vals[dimCol] = own[f];                                // the folder's own label cell
					crumbs.push_back(new ibComposerNode(std::move(vals), at, /*container*/true, subPath));
				}
			}
			for (size_t i = crumbs.size(); i > 0; --i) {                    // deepest → shallowest into out
				out.Add(ibDataViewItem(crumbs[i - 1]));
				crumbs[i - 1]->DecRef();
			}
			return;
		}
	}

	if (q == nullptr)
		return;
	std::shared_ptr<const ibBackendQueryColumn> hierCol = q->GetHierarchyColumn();
	if (hierCol == nullptr)
		return;   // not a hierarchical source — no ancestors to walk
	if (rowKeyCol == ibNOT_FOUND)
		return;
	const ibMetaID hCol = hierCol->GetColumnId();

	// The row's immediate parent reference. Prefer the node's own fetched value; if the hierarchy column is not in
	// the projection (or the node is a key-only restore stub), resolve the row by its key to read it.
	ibValue parentRef;
	node->GetValue(hCol, parentRef);
	if (parentRef.IsEmpty() && !node->GetRowKey().empty()) {
		const ibRowMetaValues vals = ResolveAnchorByKey(fromRow);
		const auto it = vals.find(hCol);
		if (it != vals.end()) parentRef = it->second;
	}

	int guard = 0;
	while (!parentRef.IsEmpty() && guard++ < 256) {
		ibRowMetaValues vals = ResolveAnchorByKey(std::vector<ibValue>{ parentRef });
		if (vals.empty())
			break;   // the ref points nowhere (root passed / broken) — stop
		ibComposerNode* crumb = new ibComposerNode(vals, /*container*/true, std::vector<ibValue>{ parentRef });
		out.Add(ibDataViewItem(crumb));   // ctor IncRefs to 2
		crumb->DecRef();                  // -> `out` owns exactly one reference
		const auto it = vals.find(hCol);
		parentRef = (it != vals.end()) ? it->second : ibValue();
	}
}
