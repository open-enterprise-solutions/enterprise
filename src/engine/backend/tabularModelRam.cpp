////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : RAM value-model + its value-storage
////////////////////////////////////////////////////////////////////////////
//
// The RAM half of the value-model, split out of tabularModel.cpp: ibValueModelStorage (the in-memory model whose live
// rows fetch straight from ibRamValueStorage) + the storage's own out-of-line methods (ColumnIdByName /
// SplitField / ResolveField). The in-place engine itself — ibDataRamComposer — lives WITH its declaration in
// composition/ramComposer.cpp; a RAM fetch here just windows the order it computes. The DB half lives in
// tabularModelDb.cpp; the shared ibValueModel base + the node lives in tabularModel.cpp.

#include "tabularModel.h"

#include "backend/srcDataObject.h"               // ibSourceDataObject / ibSourceExplorer — ResolveField dot-walk over reference cells
#include "backend/query/querySelectorTree.h"     // ibSelectorTree — a ladder with a rung that unfolds a hierarchy, folded (ComputeTree)

#include <algorithm>       // std::any_of — whether some rung unfolds
#include <unordered_set>

// ibRamValueStorage::ColumnIdByName — resolve a field name → column id via the model's column collection
// (re-pointed each fetch by RunComposerPage). ibNOT_FOUND for an unknown / dot-walk path (the composer skips it).
ibModelId ibRamValueStorage::ColumnIdByName(const ibString& name) const
{
	if (m_columns == nullptr) return ibNOT_FOUND;
	const ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* info = m_columns->GetColumnByName(name);
	return info != nullptr ? info->GetColumnId() : ibModelId(ibNOT_FOUND);
}

// ibRamValueStorage::SplitField — cut a field path on '.' → HEAD storage column id + the dotted TAIL (reference
// hops). ibNOT_FOUND head (the first segment is not a storage column) → false, the caller drops this spec.
// Shared by the RAM composer's ComputeOrder (filter/sort) AND the model's grouping (RunComposerPage dims).
bool ibRamValueStorage::SplitField(const ibString& path, ibModelId& headCol, std::vector<ibString>& tail) const
{
	const ibString head = path.BeforeFirst(ibT('.'));
	headCol = ColumnIdByName(head.IsEmpty() ? path : head);
	if (headCol == ibNOT_FOUND) return false;
	tail.clear();
	ibString remaining = path.AfterFirst(ibT('.'));
	while (!remaining.IsEmpty()) {
		tail.push_back(remaining.BeforeFirst(ibT('.')));
		remaining = remaining.AfterFirst(ibT('.'));
	}
	return true;
}

// ibRamValueStorage::ResolveField — read ONE stored row's value for a split field, walking references down the
// tail (the "simple implementation up to references", Max). The HEAD is the row's own cell; each further TAIL
// segment hops into the previous value AS A SOURCE — a reference cell IS an ibSourceDataObject, so it self-
// describes its columns through GetSourceExplorer (name → id) and fetches the next value by that id
// (GetValueByMetaId, the very hop ResolvePath runs). A primitive mid-path / unknown segment ends the walk with
// an empty value (an unevaluable filter passes; an unevaluable sort key sorts as empty — never a crash).
ibValue ibRamValueStorage::ResolveField(long row, ibModelId headCol, const std::vector<ibString>& tail) const
{
	ibValue current = GetCell(row, headCol);
	for (const ibString& seg : tail) {
		ibSourceDataObject* source = nullptr;
		current.ConvertToValue<ibSourceDataObject>(source);
		if (source == nullptr)
			return ibValue();                        // primitive mid-path — cannot dot into it
		const ibSourceDataObject::ibSourceExplorer* explorer = source->GetSourceExplorer();
		if (explorer == nullptr)
			return ibValue();
		// name → id via the reference-as-source's own columns. Through the explorer's own door, so the
		// case rule is the model layer's one rule (this loop used to compare exactly, and a segment
		// written in another case silently ended the walk instead of resolving).
		const ibSourceDataObject::ibSourceExplorer* child = explorer->FindByName(seg);
		const ibSourceId segId = child != nullptr ? child->GetSourceId() : ibNOT_FOUND;
		ibValue next;
		if (segId == ibNOT_FOUND || !source->GetValueBySourceHop(ibSourceHop{ segId }, next))
			return ibValue();
		current = next;
	}
	return current;
}

// The `want` display positions in [0,total) around the browsed anchor position `p` (or the top / bottom when
// there is no anchor, p==-1), honouring the fetch direction — the ONE windowing rule the flat / grouped /
// detail levels all page by, in BOTH the RAM half (in-place sorted rows) and the DB half (a grouped level's
// folded group list; declared in tabularModel.h). Backward gathers nearest-first then flips to display order.
std::vector<long> ibComputePageWindow(long total, long p, ibFetchDirection dir, int want)
{
	std::vector<long> win;
	if (dir == ibFetchDirection::Backward) {
		for (long k = (p >= 0 ? p - 1 : total - 1); k >= 0 && static_cast<int>(win.size()) < want; --k)
			win.push_back(k);
		std::reverse(win.begin(), win.end());
	}
	else {
		// RESET (GetFirstFetch / refresh) fetches FROM the anchor INCLUSIVE (>=): the anchor IS the top-of-view row
		// and must stay in the portion so the viewport does not drift on every refresh (the anchor is a constant
		// that only a real scroll changes). FORWARD (scroll-down) stays EXCLUSIVE (>): it appends the NEXT page
		// after the last loaded row.
		const long start = (p < 0) ? 0 : (dir == ibFetchDirection::Reset ? p : p + 1);
		for (long k = start; k < total && static_cast<int>(win.size()) < want; ++k)
			win.push_back(k);
	}
	return win;
}

namespace {

// ONE RUNG OF THE LADDER as the storage reads it — the head column and the dotted tail of its field (SplitField), and
// the word its values unfold by. A field the storage does not hold is no rung (ibDataRamComposer::ComputeTree reads the
// ladder by the same rule, so rung k here is rung k there).
struct ibRamRung {
	ibModelId              m_col = ibModelId(ibNOT_FOUND);
	std::vector<ibString> m_tail;
	ibQueryDimUnfold      m_kind = ibQueryDimUnfold::Elements;
};

std::vector<ibRamRung> ibRamRungsOf(const ibRamValueStorage& storage, const ibDataRamComposer& composer)
{
	std::vector<ibRamRung> rungs;
	for (size_t i = 0; i < composer.GroupCount(); ++i) {
		ibString field;
		ibRamRung rung;
		if (composer.GetGroupAt(i, field, rung.m_kind) && !field.IsEmpty() && storage.SplitField(field, rung.m_col, rung.m_tail))
			rungs.push_back(std::move(rung));
	}
	return rungs;
}

// …and their fields as written — what the rows are ordered by first (ComputeOrder).
std::vector<ibString> ibRungPathsOf(const ibDataRamComposer& composer)
{
	std::vector<ibString> paths;
	for (size_t i = 0; i < composer.GroupCount(); ++i) {
		ibString field;
		ibQueryDimUnfold kind = ibQueryDimUnfold::Elements;
		if (composer.GetGroupAt(i, field, kind) && !field.IsEmpty())
			paths.push_back(field);
	}
	return paths;
}

// Whether some rung unfolds a hierarchy — the one ladder the composer of a base folds (ComputeTree), not this file.
bool ibUnfoldsHierarchy(const std::vector<ibRamRung>& rungs)
{
	return std::any_of(rungs.begin(), rungs.end(), [](const ibRamRung& rung) { return rung.m_kind != ibQueryDimUnfold::Elements; });
}

// ---- THE FOLDED LADDER, READ (ibDataRamComposer::ComputeTree): a heading of rung k stands at level k + 1 with its value
//      under id k + 1, a record holds its storage row under ibRamValueStorage::kRowColumn ----

ibValue ibRungKeyOf(const ibSelectorTree::Node& node)
{
	const ibValue* key = node.m_values.find_value(static_cast<ibModelId>(node.m_level));
	return key != nullptr ? *key : ibValue();
}

long ibStorageIndexOf(const ibSelectorTree::Node& node)
{
	const ibValue* row = node.m_values.find_value(ibRamValueStorage::kRowColumn);
	return row != nullptr ? static_cast<long>(row->GetInteger()) : static_cast<long>(ibNOT_FOUND);
}

bool ibIsHeadingAt(const ibSelectorTree::Node* node, int level)
{
	return node != nullptr && node->m_kind == ibSelectorNodeKind::Group && node->m_level == level;
}

// A value with values of its own rung under it — a folder of the hierarchy the rung unfolds.
bool ibIsFolder(const ibSelectorTree::Node& node)
{
	for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children)
		if (ibIsHeadingAt(child.get(), node.m_level))
			return true;
	return false;
}

// …and whether the value itself holds something: a node of a deeper level — the next rung, or records.
bool ibHoldsNextLevel(const ibSelectorTree::Node& node)
{
	for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children)
		if (child != nullptr && (child->m_kind == ibSelectorNodeKind::Detail || child->m_level > node.m_level))
			return true;
	return false;
}

// The node of `value` on the rung at `level` under `node` — wherever the rung's hierarchy nested it.
const ibSelectorTree::Node* ibFindOnRung(const ibSelectorTree::Node& node, int level, const ibValue& value)
{
	for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children) {
		if (!ibIsHeadingAt(child.get(), level))
			continue;
		if (ibRungKeyOf(*child) == value)
			return child.get();
		if (const ibSelectorTree::Node* nested = ibFindOnRung(*child, level, value))
			return nested;
	}
	return nullptr;
}

// Where a heading opens in the fold: its group path rung by rung, then its folder chain on the rung it stands on.
const ibSelectorTree::Node* ibFoldedNodeOf(const ibSelectorTree& tree, const std::vector<ibValue>& path,
	const std::vector<ibValue>& sub)
{
	const ibSelectorTree::Node* at = &tree.Root();
	for (size_t k = 0; k < path.size() && at != nullptr; ++k)
		at = ibFindOnRung(*at, static_cast<int>(k) + 1, path[k]);
	const int level = static_cast<int>(path.size()) + 1;
	for (size_t k = 0; k < sub.size() && at != nullptr; ++k) {
		const ibSelectorTree::Node* under = nullptr;
		for (const std::unique_ptr<ibSelectorTree::Node>& child : at->m_children)
			if (ibIsHeadingAt(child.get(), level) && ibRungKeyOf(*child) == sub[k]) {
				under = child.get();
				break;
			}
		at = under;
	}
	return at;
}

// One line of a folded level: a heading — where it opens (its group path, and the folder chain on its rung) and its
// value — or a record, by its storage row.
struct ibFoldedLine {
	long                 m_row = ibNOT_FOUND;   // a record's storage row; ibNOT_FOUND — a heading
	std::vector<ibValue> m_path;
	std::vector<ibValue> m_sub;
	ibValue              m_key;
	bool                 m_container = false;
};

// ⭐⭐ THE LINES UNDER ONE NODE OF THE FOLD, as a list read from a base lays them (ibHeadingOf, tabularModelDb.cpp): a
// folder stays on its rung and opens one step further into it (its chain); a value that is no folder goes down to the
// next rung. A folder that holds something itself shows it first, under the value itself — or, on the last rung, as
// its records after its values.
std::vector<ibFoldedLine> ibFoldedLines(const ibSelectorTree::Node& at, const std::vector<ibValue>& path,
	const std::vector<ibValue>& sub, size_t rungCount)
{
	std::vector<ibFoldedLine> lines;
	const auto records = [&]() {
		for (const std::unique_ptr<ibSelectorTree::Node>& child : at.m_children)
			if (child != nullptr && child->m_kind == ibSelectorNodeKind::Detail) {
				ibFoldedLine line;
				line.m_row = ibStorageIndexOf(*child);
				lines.push_back(std::move(line));
			}
	};
	if (path.size() >= rungCount) {
		records();   // drilled through every rung
		return lines;
	}
	const bool last = path.size() + 1 >= rungCount;
	const bool holds = !sub.empty() && ibHoldsNextLevel(at);
	if (holds && !last) {
		ibFoldedLine itself;
		itself.m_key = sub.back();
		itself.m_path = path;
		itself.m_path.push_back(sub.back());
		itself.m_container = true;
		lines.push_back(std::move(itself));
	}
	const int level = static_cast<int>(path.size()) + 1;
	for (const std::unique_ptr<ibSelectorTree::Node>& child : at.m_children) {
		if (!ibIsHeadingAt(child.get(), level))
			continue;
		ibFoldedLine line;
		line.m_key = ibRungKeyOf(*child);
		line.m_path = path;
		if (ibIsFolder(*child)) {
			line.m_sub = sub;
			line.m_sub.push_back(line.m_key);
			line.m_container = true;
		}
		else {
			line.m_path.push_back(line.m_key);
			line.m_container = !child->m_children.empty();
		}
		lines.push_back(std::move(line));
	}
	if (holds && last)
		records();
	return lines;
}

// The nodes above a record in the fold, the top first.
bool ibChainTo(const ibSelectorTree::Node& node, long row, std::vector<const ibSelectorTree::Node*>& chain)
{
	for (const std::unique_ptr<ibSelectorTree::Node>& child : node.m_children) {
		if (child == nullptr)
			continue;
		if (child->m_kind == ibSelectorNodeKind::Detail) {
			if (ibStorageIndexOf(*child) == row)
				return true;
			continue;
		}
		chain.push_back(child.get());
		if (ibChainTo(*child, row, chain))
			return true;
		chain.pop_back();
	}
	return false;
}

// ⭐ …AND THE HEADINGS A RECORD STANDS UNDER, the top first — laid as ibFoldedLines lays them, so a crumb is the very
// heading the drill fetches.
std::vector<ibFoldedLine> ibFoldedCrumbs(const ibSelectorTree& tree, long row, size_t rungCount)
{
	std::vector<ibFoldedLine> crumbs;
	std::vector<const ibSelectorTree::Node*> chain;
	if (!ibChainTo(tree.Root(), row, chain))
		return crumbs;
	std::vector<ibValue> path, sub;
	for (size_t i = 0; i < chain.size(); ++i) {
		const ibSelectorTree::Node& node = *chain[i];
		ibFoldedLine line;
		line.m_key = ibRungKeyOf(node);
		line.m_container = true;
		if (!ibIsFolder(node)) {
			path.push_back(line.m_key);
			sub.clear();
			line.m_path = path;
			crumbs.push_back(std::move(line));
			continue;
		}
		sub.push_back(line.m_key);
		line.m_path = path;
		line.m_sub = sub;
		crumbs.push_back(line);
		const bool deeperOnRung = i + 1 < chain.size() && chain[i + 1]->m_level == node.m_level;
		if (!deeperOnRung && path.size() + 1 < rungCount) {   // what it holds itself, under the value itself
			path.push_back(line.m_key);
			sub.clear();
			line.m_path = path;
			line.m_sub.clear();
			crumbs.push_back(std::move(line));
		}
	}
	return crumbs;
}

// A heading's cells — the values of the rungs it stands under, and its own on the rung it stands on.
ibRowMetaValues ibHeadingValuesOf(const ibFoldedLine& line, const std::vector<ibRamRung>& rungs)
{
	ibRowMetaValues values;
	const size_t rung = line.m_sub.empty() && !line.m_path.empty() ? line.m_path.size() - 1 : line.m_path.size();
	for (size_t k = 0; k < rung && k < line.m_path.size() && k < rungs.size(); ++k)
		values[rungs[k].m_col] = line.m_path[k];
	if (rung < rungs.size())
		values[rungs[rung].m_col] = line.m_key;
	return values;
}

} // namespace

// ---------------------------------------------------------------------------
// ibValueModel::RunStoragePage — the RAM paging primitive (the RAM sibling of RunComposerPage). ComputeOrder (filter +
// sort in place) gives the display order over `storage`; then:
//   • FLAT (no grouping / a flat-view sentinel): window the LIVE nodes by the browsed anchor and return them —
//     the node IS the storage row (direct edit + notify; selection survives by the stable pointer).
//   • GROUPED: the browsed parent node carries a group PATH (dim values root→parent). Scope the ordered rows to
//     it; at a group LEVEL emit ONE synthetic group node per distinct dims[depth] value (container, drillable);
//     at the DETAIL level (drilled through every dim) return the LIVE scoped rows. A dim field may itself dot-
//     walk a reference (ibRamValueStorage::ResolveField). No queryable, no SQL — RAM is in memory.
// `storage`/`composer` are a bound pair: the native RAM model passes its own m_storage/m_composer; a DB model's
// whole-list snapshot (DynamicRead off) passes m_snapshot/m_snapshotComposer — same paging, same nodes.
unsigned int ibValueModel::RunStoragePage(ibRamValueStorage& storage, ibDataRamComposer& composer,
	const ibDataViewItem& parent, const ibDataViewItem& anchor,
	int count, ibFetchDirection dir, ibDataViewItemArray& out) const
{
	storage.SetColumns(GetColumnCollection());          // let the composer resolve field names → column ids

	// Grouping dims (field paths → head storage column + dotted tail). The VIEW MODE decides flat-vs-grouped: a
	// flat LIST view passes the ignore-parent SENTINEL → grouping is OFF (the user set the Flat view → a flat table,
	// even with a grouping configured); a TREE / Hierarchical view passes an empty/real parent → grouping is ON.
	// So the flat toggle always wins over a stored grouping. No dims → the flat live-node path below. slice:
	// Elements grouping; a dot-tail dim groups by the walked value.
	const bool flatView = (parent == s_constIgnoreParent);
	const std::vector<ibRamRung> dims = flatView ? std::vector<ibRamRung>() : ibRamRungsOf(storage, composer);

	const std::vector<long> ord = composer.ComputeOrder(flatView ? std::vector<ibString>() : ibRungPathsOf(composer));   // filtered + sorted storage indices, display order
	const int want = (count > 0 ? count : defaultCountPerPage);

	// WHERE THE ANCHOR STANDS among the rows of the window — the node itself, or else the row it IS. A list read whole
	// from a base (the snapshot) makes new nodes at every re-read, and the row the client stood on comes back as
	// another node with its key: asked by the pointer alone, the page went to the top after every refresh. A row in
	// memory is its object (IsEqualTo), so for it the two questions are one.
	const auto placeOf = [&](const std::vector<long>& rows) -> long {
		if (!anchor.IsOk())
			return -1;
		const ibComposerNode* a = GetViewData<ibComposerNode>(anchor);
		const long aidx = storage.IndexOf(a);
		for (size_t k = 0; k < rows.size(); ++k)
			if (rows[k] == aidx) return static_cast<long>(k);
		if (a != nullptr)
			for (size_t k = 0; k < rows.size(); ++k)
				if (const ibComposerNode* node = storage.GetNode(rows[k]); node != nullptr && node->IsEqualTo(*a))
					return static_cast<long>(k);
		return -1;
	};

	// A storage that knows its rows' parent has its live nodes' container flag set by the slice: the tree level
	// below raises it, and the flat and detail levels — where nothing is opened — lower it again.
	const bool tree = storage.GetHierarchyColumn() != ibNOT_FOUND;

	// ---- TREE: the storage knows its rows' parent and nothing groups them (a grouping wins, as it does over a
	//      base's tree) — the level under the browsed row is the rows of the order whose parent cell holds its key,
	//      the top level those whose cell is empty. A row is a container when a row of the order stands under it ----
	if (dims.empty() && !flatView && tree) {
		const ibModelId keyCol = storage.GetPrimaryKeyColumn(), parentCol = storage.GetHierarchyColumn();
		const auto cellOf = [](const ibComposerNode* node, ibModelId col) {
			return node != nullptr && !node->IsEmptyValue(col) ? node->GetTableValue(col) : ibValue();
		};
		ibValue levelKey;   // the browsed row's key; empty — the top
		if (parent.IsOk()) {
			levelKey = cellOf(GetViewData<ibComposerNode>(parent), keyCol);
			if (levelKey.IsEmpty())
				return 0;   // no row was ever put under it
		}
		std::unordered_set<ibValue, ibValueHash, ibValueEqual> parents;   // every key a row of the order stands under
		std::vector<long> level;
		for (const long idx : ord) {
			const ibValue up = cellOf(storage.GetNode(idx), parentCol);
			if (!up.IsEmpty())
				parents.insert(up);
			if (up.IsEmpty() ? levelKey.IsEmpty() : up == levelKey)
				level.push_back(idx);
		}
		const long p = placeOf(level);
		const std::vector<long> win = ibComputePageWindow(static_cast<long>(level.size()), p, dir, want);
		out.Alloc(win.size());
		unsigned int fetched = 0;
		for (const long pos : win) {
			ibComposerNode* node = storage.GetNode(level[pos]);
			if (node == nullptr) continue;
			const ibValue key = cellOf(node, keyCol);
			node->m_container = !key.IsEmpty() && parents.count(key) != 0;
			out.Add(ibDataViewItem(node));   // the LIVE storage node (ctor IncRefs)
			++fetched;
		}
		for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);
		return fetched;
	}

	// ---- FLAT: no grouping — window the live storage nodes by the anchor and return them ----
	if (dims.empty()) {
		const long p = placeOf(ord);
		const std::vector<long> win = ibComputePageWindow(static_cast<long>(ord.size()), p, dir, want);
		out.Alloc(win.size());
		unsigned int fetched = 0;
		for (const long pos : win) {
			ibComposerNode* node = storage.GetNode(ord[pos]);
			if (node == nullptr) continue;
			if (tree) node->m_container = false;
			out.Add(ibDataViewItem(node));   // the LIVE storage node (ctor IncRefs)
			++fetched;
		}
		for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);
		return fetched;
	}

	// ---- A RUNG UNFOLDS A HIERARCHY: the order is folded as a list read from a base is (ComputeTree) — a heading
	//      stands where its group path and its folder chain open it, a record comes back as its LIVE storage row ----
	if (ibUnfoldsHierarchy(dims)) {
		std::vector<ibValue> path, sub;
		if (parent.IsOk())
			if (const ibComposerNode* pnode = GetViewData<ibComposerNode>(parent)) {
				path = pnode->GetGroupPath();
				sub = pnode->GetSubPath();
			}
		const ibSelectorTree folded = composer.ComputeTree(ord);
		const ibSelectorTree::Node* at = ibFoldedNodeOf(folded, path, sub);
		if (at == nullptr)
			return 0;
		const std::vector<ibFoldedLine> lines = ibFoldedLines(*at, path, sub, dims.size());

		// The anchor: a heading by where it opens, a record by its row — or, made anew by a re-read, by the row it is.
		long p = -1;
		if (anchor.IsOk())
			if (const ibComposerNode* a = GetViewData<ibComposerNode>(anchor)) {
				const long aidx = storage.IndexOf(a);
				for (size_t k = 0; k < lines.size() && p < 0; ++k) {
					const ibFoldedLine& line = lines[k];
					if (line.m_row != ibNOT_FOUND ? line.m_row == aidx
						: line.m_path == a->GetGroupPath() && line.m_sub == a->GetSubPath())
						p = static_cast<long>(k);
				}
				for (size_t k = 0; k < lines.size() && p < 0; ++k)
					if (lines[k].m_row != ibNOT_FOUND)
						if (const ibComposerNode* node = storage.GetNode(lines[k].m_row); node != nullptr && node->IsEqualTo(*a))
							p = static_cast<long>(k);
			}
		const std::vector<long> win = ibComputePageWindow(static_cast<long>(lines.size()), p, dir, want);
		out.Alloc(win.size());
		unsigned int fetched = 0;
		for (const long pos : win) {
			const ibFoldedLine& line = lines[pos];
			if (line.m_row != ibNOT_FOUND) {
				ibComposerNode* node = storage.GetNode(line.m_row);
				if (node == nullptr) continue;
				if (tree) node->m_container = false;
				out.Add(ibDataViewItem(node));                  // the LIVE storage node (ctor IncRefs)
			}
			else {
				ibComposerNode* node = new ibComposerNode(ibHeadingValuesOf(line, dims), line.m_path, line.m_container, line.m_sub);
				out.Add(ibDataViewItem(node));                  // ctor IncRefs to 2
				node->DecRef();                                 // → out owns exactly one reference
			}
			++fetched;
		}
		for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);
		return fetched;
	}

	// ---- GROUPED: the browsed parent's group path (dim values root->parent) scopes this level ----
	std::vector<ibValue> parentPath;
	if (parent.IsOk() && !flatView)
		if (const ibComposerNode* pnode = GetViewData<ibComposerNode>(parent))
			parentPath = pnode->GetGroupPath();
	const size_t depth = parentPath.size();

	// The ordered rows whose dim[k] == parentPath[k] for every already-drilled level k (the drill scope).
	std::vector<long> scoped;
	scoped.reserve(ord.size());
	for (const long idx : ord) {
		bool inScope = true;
		for (size_t k = 0; k < depth && k < dims.size(); ++k) {
			const ibValue v = storage.ResolveField(idx, dims[k].m_col, dims[k].m_tail);
			if (!(v == parentPath[k])) { inScope = false; break; }
		}
		if (inScope) scoped.push_back(idx);
	}

	// ---- DETAIL level (drilled through every dim): return the LIVE scoped rows, windowed by the anchor node ----
	if (depth >= dims.size()) {
		const long p = placeOf(scoped);
		const std::vector<long> win = ibComputePageWindow(static_cast<long>(scoped.size()), p, dir, want);
		out.Alloc(win.size());
		unsigned int fetched = 0;
		for (const long pos : win) {
			ibComposerNode* node = storage.GetNode(scoped[pos]);
			if (node == nullptr) continue;
			if (tree) node->m_container = false;
			out.Add(ibDataViewItem(node));
			++fetched;
		}
		for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);
		return fetched;
	}

	// ---- GROUP level: one synthetic group node per DISTINCT value of dims[depth] among the scoped rows, in the
	//      (already sorted) scoped order. Each carries the parent path + its own dim value + a container flag ----
	const ibModelId dimCol = dims[depth].m_col;
	const std::vector<ibString>& dimTail = dims[depth].m_tail;
	std::vector<ibValue> groupValues;
	for (const long idx : scoped) {
		const ibValue v = storage.ResolveField(idx, dimCol, dimTail);
		bool seen = false;
		for (const ibValue& g : groupValues) if (g == v) { seen = true; break; }
		if (!seen) groupValues.push_back(v);
	}

	// Position the page at the browsed anchor group (identified by its own last group-path value).
	long p = -1;
	if (anchor.IsOk())
		if (const ibComposerNode* anode = GetViewData<ibComposerNode>(anchor)) {
			const std::vector<ibValue>& apath = anode->GetGroupPath();
			if (!apath.empty())
				for (size_t k = 0; k < groupValues.size(); ++k)
					if (groupValues[k] == apath.back()) { p = static_cast<long>(k); break; }
		}
	const std::vector<long> win = ibComputePageWindow(static_cast<long>(groupValues.size()), p, dir, want);

	out.Alloc(win.size());
	unsigned int fetched = 0;
	for (const long pos : win) {
		const ibValue& gv = groupValues[pos];
		ibRowMetaValues vals;
		// Inherit the ANCESTOR grouping fields (Max): a subgroup carries the dim values from the levels above, so
		// a column grouped higher (Attribute1) still renders in this subgroup's rows (Attribute2's level) — the
		// parent path holds each ancestor value keyed positionally, dims[k] is its column. (Mirrors the DB
		// FoldDimLevel inherit.)
		for (size_t k = 0; k < depth && k < dims.size() && k < parentPath.size(); ++k)
			vals[dims[k].m_col] = parentPath[k];
		vals[dimCol] = gv;                                  // stamp the group's own dim value (the group label cell)
		std::vector<ibValue> groupPath = parentPath;
		groupPath.push_back(gv);
		ibComposerNode* node = new ibComposerNode(std::move(vals), groupPath, /*container*/true);
		out.Add(ibDataViewItem(node));                      // ctor IncRefs to 2
		node->DecRef();                                     // → out owns exactly one reference
		++fetched;
	}
	for (size_t i = 0; i < out.GetCount(); ++i) SetItemParent(out[i], parent);
	return fetched;
}

// ibValueModelStorage::RunComposerPage — a native RAM model pages its OWN storage + composer through the shared primitive.
unsigned int ibValueModelStorage::RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
	int count, ibFetchDirection dir, ibDataViewItemArray& out) const
{
	return RunStoragePage(m_storage, m_composer, parent, anchor, count, dir, out);
}

// ⭐⭐ ONE PASS, AND ONLY WHEN THE ANSWER IS STALE. The generation is the model's own change counter
// — every row and cell mutation bumps it because the view has to re-fetch on each — so this needs no
// invalidation call site anywhere, which is the point: a call site can be forgotten and a number
// cannot. See ibValueModelStorage::ibColumnIndex (tabularModel.h) for why it lives on this class.
//
// ⚠ THE ROWS ARE READ IN STORAGE ORDER, not in display order, and that is deliberate: a `Find` is
// asked of the DATA. The first row a scan would have stopped on is the first row here.
void ibValueModelStorage::ibColumnIndex::EnsureBuilt(const ibValueModelStorage* model, ibModelId columnId)
{
	if (model == nullptr)
		return;

	const uint32_t generation = model->GetViewGeneration();
	if (m_built && m_builtAt == generation)
		return;

	m_rows.clear();
	for (long row = 0; row < model->GetRowCount(); row++) {
		const ibDataViewItem& item = model->GetItem(row);
		ibComposerNode* node = model->GetViewData<ibComposerNode>(item);
		if (node != nullptr)
			m_rows[node->GetTableValue(columnId)].push_back(item);
	}

	m_builtAt = generation;
	m_built = true;
}

const std::vector<ibDataViewItem>* ibValueModelStorage::ibColumnIndex::Rows(const ibValue& value) const
{
	const auto found = m_rows.find(value);
	return found != m_rows.end() ? &found->second : nullptr;
}

// ibValueModelStorage::BuildAncestorBreadcrumb — the ancestor GROUP chain of a RAM row, so a selection inside a
// group survives a view-mode switch (the top-level fetch returns group headers, not the row, so the plain restore
// misses). Mirrors the DB cursor's grouped branch: one crumb per grouping dimension, keyed by the row's own value
// for that dim (via the storage's SplitField / ResolveField dot-walk). Ungrouped, a storage that knows its rows'
// parent answers the rows above it — live nodes, each the row whose key the one below names as its parent; a plain
// RAM list is flat and has no ancestors. out[0] = the innermost group (or row) the row sits directly in.
void ibValueModelStorage::BuildAncestorBreadcrumb(const ibDataViewItem& fromRow, ibDataViewItemArray& out) const
{
	if (m_composer.GroupCount() == 0) {
		if (m_storage.GetHierarchyColumn() == ibNOT_FOUND)
			return;
		const ibModelId keyCol = m_storage.GetPrimaryKeyColumn(), parentCol = m_storage.GetHierarchyColumn();
		const ibComposerNode* row = GetViewData<ibComposerNode>(fromRow);
		// A parent is never made by hand (a row's Parent is read-only), so the walk cannot ring; it stops at the row
		// count all the same.
		for (long step = 0; row != nullptr && !row->IsEmptyValue(parentCol) && step < m_storage.RowCount(); ++step) {
			const ibDataViewItem above = GetRowByValue(keyCol, row->GetTableValue(parentCol));
			if (!above.IsOk())
				break;
			out.Add(above);
			row = GetViewData<ibComposerNode>(above);
		}
		return;
	}
	m_storage.SetColumns(GetColumnCollection());   // resolve field names → column ids (parity with RunComposerPage)
	const long idx = StorageIndexOf(fromRow);
	if (idx < 0)
		return;
	const std::vector<ibRamRung> rungs = ibRamRungsOf(m_storage, m_composer);
	std::vector<ibComposerNode*> crumbs;
	if (ibUnfoldsHierarchy(rungs)) {
		// …and where a rung unfolds a hierarchy, the headings the fold puts above the row, laid as the page lays them.
		for (const ibFoldedLine& line : ibFoldedCrumbs(m_composer.ComputeTree(m_composer.ComputeOrder(ibRungPathsOf(m_composer))), idx, rungs.size()))
			crumbs.push_back(new ibComposerNode(ibHeadingValuesOf(line, rungs), line.m_path, line.m_container, line.m_sub));
	}
	else {
		std::vector<ibValue> groupPath;
		for (const ibRamRung& rung : rungs) {
			const ibValue v = m_storage.ResolveField(idx, rung.m_col, rung.m_tail);
			groupPath.push_back(v);
			ibRowMetaValues vals;
			vals[rung.m_col] = v;                                  // the group's own label cell
			crumbs.push_back(new ibComposerNode(std::move(vals), groupPath, /*container*/true));   // groupPath copied
		}
	}
	for (size_t i = crumbs.size(); i > 0; --i) {              // deepest → shallowest into out
		out.Add(ibDataViewItem(crumbs[i - 1]));
		crumbs[i - 1]->DecRef();
	}
}
