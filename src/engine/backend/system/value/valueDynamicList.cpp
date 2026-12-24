#include "backend/system/value/valueDynamicList.h"
#include "backend/appData.h"                         // appData / GetActiveMetaData
#include "backend/query/queryable.h"                 // ibBackendQueryable
#include "backend/query/queryableFactory.h"          // ibQueryableSourceDescriptor (source holder + its command surface)
// (listFetchDriver.h / session.h(ses_query) / modelView.h(s_constIgnoreParent) includes removed — they were
//  only for the deleted RunPage/ibDynamicListProvider; the fetch lives in the base RunComposerPage now.)
#include "backend/query/queryColumn.h"               // ibBackendQueryColumn::GetColumnId
#include "core/query/queryParser.h"               // the arbitrary query is READ by the engine's own parser
#include "backend/query/queryConstructorModel.h"  // ibQueryTextOfSource — the main table, expanded under the query
#include "backend/backend_exception.h"               // the engine's verdict on a query that will not resolve
#include "backend/srcDataObject.h"                      // ibSourceExplorer
#include "backend/metaCollection/metaGroups.h"         // ibMetaTypeCaption — the caption names the source's kind
#include "backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject — GetItemKey row guid
#include "core/serialize/dataBuilder.h"            // ibDataNode (object-level save/load)
#include "backend/backend_composition.h"             // ibBackendCompositionDescriptionMemory — read against its application
#include "backend/metadataApplication.h"              // ibMetaDataApplicationBase (GetSourceMetaData)
#include "core/picturePredefined.h"                // g_picRowFolderCLSID — what a grouping's heading wears

#include <algorithm>                                  // std::find — a name's id already taken in the query's columns

// ⭐ THE LIST'S COLUMNS — one collection, two ways in: the columns of the queryable the list reads, or the outputs of
// the arbitrary query it reads instead. A query's column is an ibBackendQueryColumn exactly as a queryable's is (the
// lowering hands one back for every output, synthesising it where the column is computed), so it is one class with
// two ways in — not a second idea of what a column is.
//
// Each column is the LIST's own and, like a value table's or a value list's, a column of the list as a SOURCE
// (ibBackendSourceColumn): the explorer vends it as it is. The query's column stays INSIDE, the one it is a facade
// over — the source does not meet the query.
class ibValueDynamicListColumnCollection : public ibValueModelCursor::ibValueModelColumnCollection {
public:
	class ibValueDynamicListColumnInfo : public ibValueModelColumnInfo {
	public:
		ibValueDynamicListColumnInfo(ibString name, const std::shared_ptr<const ibBackendQueryColumn>& col, ibModelId id,
			const ibTypeDescription& type = ibTypeDescription(), bool walkAvailable = true)
			: m_name(std::move(name)), m_col(col), m_id(id), m_type(type), m_walkAvailable(walkAvailable) {}

		virtual ibModelId GetColumnId() const override { return m_id; }
		virtual ibString GetColumnName() const override { return GetName(); }
		virtual ibString GetColumnCaption() const override { return GetSynonym(); }
		virtual const ibTypeDescription GetColumnType() const override { return GetTypeDesc(); }
		virtual const ibTypeDescription GetColumnTypeValue() const override { return GetTypeValueDesc(); }
		virtual bool IsColumnAvailable() const override { return IsAvailable(); }

		// THE QUERY'S NAME FOR IT, not the underlying column's. `Owner.Code AS Supplier` is called
		// `Supplier` here and nowhere else — that is the whole point of writing the query.
		virtual ibString GetName() const override { return m_name; }
		// …and how it reads: the FIELD's synonym while it is the field — under its own name it keeps the field's id
		// (the numbering below), as a metaobject's column reads (commonObject.h); a renamed or computed output is
		// called what the query calls it.
		virtual ibString GetSynonym() const override {
			return m_col != nullptr && m_col->GetColumnId() == m_id ? m_col->GetSynonym() : m_name;
		}
		// What it holds as the query says it (ibQueryOutputColumn::GetTypeDesc): the type the query states, else its column's.
		virtual ibTypeDescription& GetTypeDesc() const override {
			return m_type.IsOk() || m_col == nullptr ? m_type : m_col->GetTypeDesc();
		}
		// The wrapped column already tells the declaration from what a value may be — pass it on.
		virtual ibTypeDescription& GetTypeValueDesc() const override {
			return m_type.IsOk() || m_col == nullptr ? m_type : m_col->GetTypeValueDesc();
		}
		// The column's own answer, asked live — AND what the query knew of the road to it: a walk read
		// through its real LEAF hands over that leaf, which answers for itself alone
		// (ibQueryOutputColumn::m_available).
		virtual bool IsAvailable() const override { return m_walkAvailable && (m_col == nullptr || m_col->IsAvailable()); }
		virtual ibPictureDescription GetColumnPicture() const override {
			return m_col != nullptr ? m_col->GetColumnPicture() : ibBackendSourceColumn::GetColumnPicture();
		}

	private:
		ibString                                    m_name;
		std::shared_ptr<const ibBackendQueryColumn> m_col;
		ibModelId                                    m_id;
		mutable ibTypeDescription                   m_type;            // stated by the query; empty — its column's
		bool                                        m_walkAvailable;
	};

	// A QUERYABLE's: ALL its columns — the runtime model collection must resolve any column a tablebox references
	// (including a system one the user re-shows). The DEFAULT-vs-hidden split is on the SOURCE EXPLORER
	// (GetSourceExplorer), which the tablebox column auto-creation reads to set each column's visibility.
	// …held for as long as the collection is: every column of it points into the reading.
	explicit ibValueDynamicListColumnCollection(const std::shared_ptr<const ibBackendQueryable>& queryable)
		: m_source(queryable) {
		for (const std::shared_ptr<const ibBackendQueryColumn>& c : m_source->GetQueryColumns())
			if (c != nullptr)
				m_cols.push_back(new ibValueDynamicListColumnInfo(c->GetName(), c, c->GetColumnId()));
	}

	// ⭐⭐ AN OUTPUT IS KNOWN BY ITS NAME, AND ITS ID FOLLOWS THE NAME. A form's column is bound to the list by
	// id (ibSourceHop) and that id goes to the file, while the id the query gives a renamed or computed output
	// is the lowering's — a kind and an ordinal (ibBackendQueryColumn::SyntheticId), which nothing is meant to
	// persist. So it moved whenever the query did: `Stock.QuantityBalance AS Stock` bound a column to the
	// balance's figure, the join became a grouped nested query, the output kept its name, got another number,
	// and the column went blank (2026-10-28). A declared attribute under its own name keeps the attribute's id
	// — the row's key, its folder flag and the commands read it by that id; every other output is numbered
	// from its name.
	//
	// …A FIELD OF THE MAIN TABLE KEEPS ITS OWN AS WELL, attribute or not (GetFieldId). A document journal's fields are nobody's
	// attributes, and numbered from their names they were none of its own: a double click on a row opened nothing, the
	// captions were gone (2026-12-26).
	ibValueDynamicListColumnCollection(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema,
		const std::shared_ptr<const ibBackendQueryable>& mainTable) {
		std::vector<ibModelId> taken;
		for (const ibQueryLowering::ibQueryOutputColumn& oc : schema) {
			ibModelId id = GetFieldId(oc, mainTable);
			if (id == ibNOT_FOUND)
				id = GetNameId(oc.m_name, taken);
			taken.push_back(id);
			m_cols.push_back(new ibValueDynamicListColumnInfo(oc.m_name, oc.m_col, id, oc.m_type, oc.m_available));
		}
	}
	virtual ~ibValueDynamicListColumnCollection() { for (auto* c : m_cols) delete c; }

	virtual ibValueDynamicListColumnInfo* GetColumnInfo(unsigned int idx) const override {
		return idx < m_cols.size() ? m_cols[idx] : nullptr;
	}
	virtual unsigned int GetColumnCount() const override { return static_cast<unsigned int>(m_cols.size()); }

private:
	// THE ID OF THE FIELD an output is, under its own name: the main table's — read straight, or carried by a nested query,
	// which numbers it anew and says what it stands for — or one the application declared. ibNOT_FOUND: renamed, or computed.
	static ibModelId GetFieldId(const ibQueryLowering::ibQueryOutputColumn& output, const std::shared_ptr<const ibBackendQueryable>& mainTable) {
		if (output.m_col == nullptr)
			return ibNOT_FOUND;
		const auto isMainTables = [&mainTable](const std::shared_ptr<const ibBackendQueryColumn>& column) {
			return mainTable != nullptr && mainTable->ContainColumn(column); };
		const std::shared_ptr<const ibBackendQueryColumn> carried = output.m_col->GetDeclaredColumn();
		const std::shared_ptr<const ibBackendQueryColumn>& field = isMainTables(carried) ? carried : output.m_col;
		if (!field->GetName().IsSameAs(output.m_name, false))
			return ibNOT_FOUND;
		return isMainTables(field) || !ibBackendQueryColumn::IsSyntheticId(field->GetColumnId()) ? field->GetColumnId() : ibModelId(ibNOT_FOUND);
	}

	// …AND ONE FROM ITS NAME, none of those `taken`. (Body 0 would be -1, which every reader takes for "none" — so the bodies start
	// at 1. Two names of one hash — about one list in a hundred thousand — take the next body, not one cell.)
	static ibModelId GetNameId(const ibString& name, const std::vector<ibModelId>& taken) {
		ibModelId body = static_cast<ibModelId>(ib_clsid_hash(name.Lower()) % (s_nameBodies - 1)) + 1;
		ibModelId id = ibBackendQueryColumn::SyntheticId(ibBackendQueryColumn::SyntheticKind::Output, body);
		while (std::find(taken.begin(), taken.end(), id) != taken.end()) {
			body = body % static_cast<ibModelId>(s_nameBodies - 1) + 1;
			id = ibBackendQueryColumn::SyntheticId(ibBackendQueryColumn::SyntheticKind::Output, body);
		}
		return id;
	}

	// The bodies a name is numbered within.
	static constexpr ibClassId s_nameBodies = ibClassId(1) << 25;

	std::vector<ibValueDynamicListColumnInfo*> m_cols;
	std::shared_ptr<const ibBackendQueryable>  m_source;   // the reading the columns point into; none for a query's schema
};

// THE LIST'S FILTER, SORT AND GROUPING — the parts' bodies (valueComposerSettings.h) under the list's names, which is all
// they add: a script and the designer read whose setting a table shows.
class ibValueDynamicListFilter : public ibValueModelFilter {
public:
	explicit ibValueDynamicListFilter(ibValueModel* owner) : ibValueModelFilter(owner) {}
};

class ibValueDynamicListSort : public ibValueModelSort {
public:
	explicit ibValueDynamicListSort(ibValueModel* owner) : ibValueModelSort(owner) {}
};

class ibValueDynamicListGrouping : public ibValueModelGrouping {
public:
	explicit ibValueDynamicListGrouping(ibValueModel* owner) : ibValueModelGrouping(owner) {}
};

namespace {
// (ibDynamicListProvider DELETED — the dynamic list fetches through the base ibValueModel::RunComposerPage now,
//  like every other model: ONE fetch in the parent. Its keyset provider + ibDynamicListNode are gone;
//  RunComposerPage yields ibComposerNode, read through the base GetViewData<ibValueTreeNode>.)

// Script return-line over a row node: its columns are read as fields. Through GetRowValues, because the row a script holds
// may be the stub `CurrentRow = reference` stood on, with the key and no cells; a read here is one script's, not the
// drawing's, so the point lookup that takes is allowed (GetValueByMetaId, asked for every cell drawn, must not).
class ibDynamicListReturnLine : public ibValueModelCursor::ibValueModelReturnLine {
public:
	ibDynamicListReturnLine(ibValueDynamicList* owner, const ibDataViewItem& line)
		: ibValueModelReturnLine(line), m_owner(owner) {}
	virtual ibValueModel* GetOwnerModel() const override { return m_owner; }
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		const ibRowMetaValues values = m_owner->GetRowValues(m_lineItem);
		const auto cell = values.find(DoGetPMethods()->GetPropData(lPropNum));
		if (cell == values.end())
			return false;
		pvarPropVal = cell->second;
		return true;
	}
private:
	ibValueDynamicList* m_owner;
};
} // namespace

// ===========================================================================
//  ibValueDynamicList
// ===========================================================================

ibValueDynamicList::ibValueDynamicList(const std::shared_ptr<const ibBackendQueryable>& queryable, ibDynamicListView view)
	: ibValueModelCursor(),
	  m_columns(nullptr),
	  m_settingsTables(this),
	  m_view(view)
{
	// ⚠ THE SOURCE'S OWN APPLICATION FIRST, the ACTIVE one only if there is no source to ask. A
	// queryable lives in the application it was created in — the edited one in the studio, the
	// copy's own on a copy — and resolving against the active application there would answer with
	// somebody else's tables.
	//
	// ⚠⚠ A LIST BELONGING TO AN APPLICATION MUST NEVER FALL BACK TO THE ACTIVE ONE — it would see THE
	// WRONG TABLES. Two applications are open in the studio at once, and the active one is not
	// necessarily this object's; a name resolved there answers with somebody else's metadata.
	//
	// The line below is INSURANCE, not the road: it catches the list CREATED IN CODE
	// (`New DynamicList()` in a script, one a form builds), which has nowhere to take an application
	// from and where exactly one is running anyway.
	if (queryable != nullptr) {
		if (const ibValueMetaObjectGenericData* mo = queryable->GetSourceMetaObject())
			m_sourceMetaData = mo->GetMetaData();
	}
	if (m_sourceMetaData == nullptr)
		m_sourceMetaData = activeMetaData;

	// ⭐⭐ A LIST'S COLUMNS ARE ITS SOURCE'S, and that is said ONCE, here (Max, 2026-08-28). It chose
	// them by choosing the source, so "nothing selected" can only mean "everything the source has" —
	// the opposite of what it means for a REPORT, where the columns are what a person deliberately
	// put in the selected fields. See ibDataComposer::ReadsEveryField: it is not a preference, it is
	// which of the two questions this composition asks, and only the host knows.
	m_composer.SetReadsEveryField(true);

	if (queryable != nullptr)
		SetSourceQueryable(queryable);   // null → set later via SetSource

	// Refresh was declared and never bound, so a script could not call it — and
	// nothing else on the list either. GetMetadata is how a list form learns
	// which object it is listing (a custom query has none, and answers empty).
	m_members.Bind(this, &ibValueDynamicList::FillMembers);
}

// 🛑 THE READ IS WAITED OUT BEFORE THE LIST GOES — here, in the class whose parts it walks, as the
// composition does. The run reads this list's composer (ibValueModelCursor::m_composer) and asks this
// list's own overrides; the base destructor waited too, but by then both were gone: a form closed on a
// list still grouping a million rows, the read heard the cancel, and its catch put the grouping back
// into a destroyed composer (2026-10-03/05, "front() called on empty vector" in PutGroups).
ibValueDynamicList::~ibValueDynamicList() { CancelFetch(); }

// --- source (the list starts empty) ----------------------------------------

void ibValueDynamicList::SetSource(const ibString& ns, const ibString& name)
{
	const ibQueryId before = m_propertySource->GetTableId();
	m_propertySource->SetSource(ns, name);   // resolves the queryable INTO the property variant
	if (m_propertySource->GetTableId() != before)   // only on a REAL change — re-picking the SAME source keeps columns/settings
		RebuildSource();
}

void ibValueDynamicList::SetSourceQueryable(const std::shared_ptr<const ibBackendQueryable>& queryable)
{
	// The same source is the same table, never the same pointer (queryableFactory.h).
	if ((queryable != nullptr ? queryable->GetQueryTableId() : 0) == m_propertySource->GetTableId())
		return;   // same source — leave columns/composer/settings untouched
	m_propertySource->SetQueryable(queryable);   // the queryable lives in the property, not here
	RebuildSource();
}

void ibValueDynamicList::RebuildSource()
{
	// STORE the source application into the metadata VARIABLE, taken from the VALUE — the picked queryable's metaobject
	// knows its application (the edited application in the studio, the copy's application on a copy). The list HOLDS it so
	// GetSourceMetaData is terminal (it never re-resolves the queryable through m_owner->GetMetaData, which walks the
	// form → recurses). A metaobject-less source (arbitrary query / register virtual table / not yet picked) leaves
	// the variable as-is; GetSourceMetaData then falls back to the ACTIVE application.
	const std::shared_ptr<const ibBackendQueryable> queryable = GetSourceQueryable();
	if (queryable != nullptr) {
		if (const ibValueMetaObjectGenericData* mo = queryable->GetSourceMetaObject())
			m_sourceMetaData = mo->GetMetaData();
	}

	// ⭐⭐ THE MAIN TABLE LANDS IN THE DESCRIPTION HERE — every road that changes the source passes this
	// point: the grid's edit (OnChildChanged), the drop-down and the "Select source" dialog (SetSource),
	// a queryable handed in (SetSourceQueryable). It was written in OnPropertyChanged alone, so a source
	// picked in the dialog left `m_mainTable` unset: the settings window offered no fields, and the
	// description went to the file without its anchor (Max, 2026-10-13).
	GetCompositionDesc().m_mainTable = m_propertySource->GetTableId();

	// Thread the stored source application into the composer so an arbitrary-query source (FromText) resolves its by-name
	// FROM against THIS application, not the global factory. (A metaobject source binds by queryable below — no lookup.)
	m_composer.SetMetaData(GetSourceMetaData());

	// THE ARBITRARY QUERY, OVER THE MAIN TABLE. The query decides what is READ and therefore which
	// columns exist; the main table — resolved above and left untouched — decides whose rows they are,
	// which is what the commands, the icon and the choice value hang off. Neither replaces the other.
	//
	// The columns come from the ENGINE describing the text (resolve, do not run), so the moment the
	// query changes the list is offering the new fields: to its columns, and through GetSourceExplorer
	// to every picker in the settings dialog. That was the gap — the composer took the text and
	// nothing downstream knew what came out of it.
	m_querySchema.clear();
	m_sourceExplorer->Clear();   // the source or its query changed — described anew on the next read
	if (IsArbitraryQuery()) {
		// ⭐ …AND THE MAIN TABLE EXPANDS. The rows are its rows and the rest of the query joins to them, so what
		// the list reads is the author's query with every field of the main table it does not select, read off
		// that table (ibQueryTextOfSource): a reference, a number, a date stay there to show, filter and sort by,
		// as with no query at all. Written over a document, a query used to leave the list its own outputs only,
		// and nothing of the document to pick (Max, 2026-12-07, #791). The description keeps the author's text.
		const ibString text = ibQueryTextOfSource(GetSourceDescriptor(), GetArbitraryQueryText());

		// The names resolve against the SOURCE's application, the same one the composer was just handed.
		const ibSourceMetaDataScope scope(GetSourceMetaData());
		try {
			ibQueryLowering::DescribeOutput(ibQueryParser().ParsePackage(text), {}, m_querySchema);
		}
		catch (const ibCoreException&) {
			// A QUERY THAT CANNOT BE DESCRIBED HAS NO COLUMNS — that is the whole of what this road
			// has to decide. The engine's WORDS are told to whoever can act on them: the settings
			// window asks the text the same question and shows the answer under the editor.
			m_querySchema.clear();
		}
		// Which of the outputs say whose row it is — the main table's key, all of it or none: a page is read on from it.
		std::vector<ibString> rowKey;
		if (queryable != nullptr)
			for (const std::shared_ptr<const ibBackendQueryColumn>& key : queryable->GetPrimaryKeyColumns()) {
				if (key == nullptr || std::none_of(m_querySchema.begin(), m_querySchema.end(),
						[&key](const ibQueryLowering::ibQueryOutputColumn& output) { return output.m_name.IsSameAs(key->GetName(), false); })) {
					rowKey.clear();
					break;
				}
				rowKey.push_back(key->GetName());
			}
		m_composer.FromText(text, rowKey);
		m_columns = new ibValueDynamicListColumnCollection(m_querySchema, queryable);   // ibValuePtr owns
		// …and the settings the author gave the list are stated again, as below: a list over a query opened without its
		// filter, sort and groups until something refreshed it (2026-12-23). Another query is another set of rows too.
		RefreshComposerSettings();
		PruneUnresolvedSettings();   // the query decides which fields exist; the settings follow it
		return;
	}

	// Rebuild columns + composer from the current source (the property's queryable, resolved above).
	m_columns = (queryable != nullptr) ? new ibValueDynamicListColumnCollection(queryable) : nullptr;   // ibValuePtr owns
	if (queryable != nullptr) {
		// A dynamic list is a DB model — rebind the source on its own ibDataDBComposer (m_composer, keeping settings).
		m_composer.FromSource(queryable);
		// (No default sort re-applied here — the metaobject sets it at CREATION as an ordinary serialised sort, so a
		//  user can remove it and it stays removed. Was: GetPresentationSortColumn re-applied every fetch. — Max.)
		// FromSource rebinds the source — drive the settings onto the composer again so a source change
		// does NOT silently drop the Filter/Order/Group the user configured. The settings DATA lives in
		// the description (untouched here); only the composer source changed.
		RefreshComposerSettings();
	}
	PruneUnresolvedSettings();   // ...and a source change decides it too
}

void ibValueDynamicList::SetCustomQuery(const ibString& queryText)
{
	m_composer.FromText(queryText);   // the dynamic list's own DB composer (FromText is DB-only)
}

// (⛔ `SetArbitraryQuery(bool)` STOOD HERE — "ticking it seeds, unticking it clears". It had no
//  callers. The switch is the description's `m_arbitraryQuery` now; on over no text seeds (OnPropertyChanged), off
//  keeps the text: 2026-12-07.)

// DROP THE SETTINGS WHOSE FIELD THE LIST NO LONGER HAS.
//
// Taking the arbitrary query away takes its columns with it, and a filter, a sort or a grouping over
// one of those is left pointing at nothing. Same for a table dropped out of the query, an attribute
// renamed in the application, a metaobject deleted.
//
// ⚠ NOTHING CHASES THE CHANGE. The list re-asks "does this still resolve?" after every rebuild, and
// what does not, goes. A cleanup hung off the untick would cover the untick and nothing else.
//
// The answer comes from the SOURCE EXPLORER, which is the same list the pickers are built from — so
// what a person can still choose and what the list still keeps are one answer, not two.
void ibValueDynamicList::PruneUnresolvedSettings()
{
	const ibSourceExplorer* explorer = GetSourceExplorer();
	if (explorer == nullptr || explorer->GetHelperCount() == 0)
		return;   // nothing to check against is not a verdict — leave the settings alone

	m_composer.PruneUnresolvedSettings([explorer](const ibString& path) {
		// THE FIRST SEGMENT is what has to exist here: the rest is a reference walk, and a walk
		// resolves through the metadata of whatever the first segment turned out to be.
		const ibString head = path.BeforeFirst(ibT('.'));
		if (head.IsEmpty())
			return true;
		// …a field: the tables over the setting stand among the fields too, and nothing is filtered by them.
		const ibSourceExplorer* node = explorer->FindByName(head);
		return node != nullptr && !node->IsTableSection();
	});
}

// ⭐ WHAT THE LIST DECLARES, PUT BACK. Rebinding the source rebuilds the composer from scratch, so
// the settings the list itself holds have to be stated again — otherwise changing a source silently
// dropped the filter and sort that came with the list.
void ibValueDynamicList::RefreshComposerSettings()
{
	// ⭐ THE VARIANTS — restated after a rebind, because rebinding builds the composer from scratch.
	// What a reader saved is a setting of its own and survives this untouched; writing the author's
	// into that slot instead would wipe their filter every time the source was re-bound
	// (Max, 2026-08-24).
	//
	// ⭐ …WITH WHAT THE LIST WAS OPENED WITH UNDER THEM: its conditions beside the author's, its order where the author said none. Said to
	// the composer as it was made, they were the READER's setting, which answers for every part - and a list form's filter, order and
	// conditional appearance, all of them its author's, never came into force (2026-12-26).
	std::vector<ibVariantDescription> variants = GetCompositionDesc().m_variants;
	if (variants.empty())
		variants.emplace_back();
	ibSettingsDescription& settings = variants.front().m_settings;
	if (!settings.m_sort.IsOk())
		settings.m_sort = m_openingSettings.m_sort;
	settings.m_filter.Append(m_openingSettings.m_filter.m_nodes);
	GetModelComposer().LoadVariants(variants);
	RefetchAll();   // another set of rows — the settings stated again
}

void ibValueDynamicList::AddFilter(const ibString& path, const ibValue& value)
{
	m_openingSettings.m_filter.Append(path, ibComparisonKind_Equal, ibStoreValue(value));
	RefreshComposerSettings();
}

void ibValueDynamicList::AddSort(const ibString& path, bool ascending)
{
	m_openingSettings.m_sort.Append(path, ascending);
	RefreshComposerSettings();
}

// ⭐⭐ A SORT IS ONLY A SORT IF THE SOURCE HAS THAT COLUMN.
//
// The metaobject hands a column in; the composer writes its NAME into query text. A column the queryable
// does not carry therefore leaves the source and returns as a word in `ORDER BY` that resolves to nothing
// — and the whole list query dies, which a list shows as an empty window, indistinguishable from a source
// with no rows.
//
// It is not hypothetical: an ENUMERATION passed its `Order` attribute here, from a time when that was a
// physical column. Its table is the uuid key plus seed rows now, so the source vends `Ref` and nothing
// else, and every enum choice list rendered `SELECT Ref FROM Temp.t0 ORDER BY Order` — refused by the
// parser, since `Order` is also a keyword. One stale argument, and no enum could be picked at all.
//
// Asked of the queryable rather than fixed at the four call sites: the factory is the one place that holds
// BOTH facts (the source and the column), so a metaobject cannot get this wrong again by passing a column
// that used to exist.
static bool ibSourceHasColumn(const std::shared_ptr<const ibBackendQueryable>& queryable, const std::shared_ptr<const ibBackendQueryColumn>& column)
{
	if (queryable == nullptr || column == nullptr || !column->IsAllowed())
		return false;   // switched off — vended by the source, answered by no find (see the composer's SELECT)
	for (const std::shared_ptr<const ibBackendQueryColumn>& col : queryable->GetQueryColumns())
		if (col == column)
			return true;
	return false;
}

// ⭐⭐ A LIST IS BORN WITH ITS REQUEST — the one place every factory below makes a list, and the only
// moment a composer reads what narrows it. Each `field = value` pair of the request becomes a filter line,
// put on HERE rather than inside the list, because a dynamic list has no business knowing what a request
// is: it knows filters, the factory knows why there is one. Exactly the arrangement a folder-select list
// already has — its `IsFolder = true` is a creation-time filter line set by its factory (Max, 2026-09-23:
// "before creating the list you simply assign it this filter"). Empty request, no lines.
static ibValueDynamicList* ibNewList(const ibCreateRequest& request, const std::shared_ptr<const ibBackendQueryable>& queryable, ibDynamicListView view)
{
	ibValueDynamicList* list = new ibValueDynamicList(queryable, view);
	for (const std::pair<const ibString, ibValue>& parameter : request.m_condition.m_parameters)
		list->AddFilter(parameter.first, parameter.second);
	return list;
}

// Create a list with a DEFAULT sort set at creation — the metaobject passes its presentation column. The sort lands
// on the composer (the store) so the serializer saves it and the user can remove it; NOT re-applied at runtime.
ibValueDynamicList* ibCreateList(const ibCreateRequest& request, const std::shared_ptr<const ibBackendQueryable>& queryable,
	const std::shared_ptr<const ibBackendQueryColumn>& defaultSort, ibDynamicListView view)
{
	ibValueDynamicList* list = ibNewList(request, queryable, view);
	if (ibSourceHasColumn(queryable, defaultSort))
		list->AddSort(defaultSort->GetName());
	return list;
}

// Hierarchy list — folder-first sort (folders on top) then presentation. Both are ordinary creation-time sorts on
// the composer; the metaobject passes the columns. The TREE comes from the queryable's hierarchy (parent) column.
ibValueDynamicList* ibCreateHierarchyList(const ibCreateRequest& request, const std::shared_ptr<const ibBackendQueryable>& queryable,
	const std::shared_ptr<const ibBackendQueryColumn>& folderCol, const std::shared_ptr<const ibBackendQueryColumn>& presentationCol,
	ibDynamicListView view)
{
	ibValueDynamicList* list = ibNewList(request, queryable, view);
	// ⚠ A FOLDER COLUMN THE SOURCE DOES NOT HAVE IS NO FOLDER COLUMN. An arrangement without folders (a chart of
	// accounts nests items in items) switches IsFolder off, and the find by name does not answer a switched-off
	// field. One question for the display column and the sort.
	if (ibSourceHasColumn(queryable, folderCol)) {
		list->SetFolderColumn(folderCol);                          // folder rows render as drillable containers (even empty)
		list->AddSort(folderCol->GetName(), /*ascending*/false);   // folders first (IsFolder true sorts before false)
	}
	if (ibSourceHasColumn(queryable, presentationCol))
		list->AddSort(presentationCol->GetName());
	return list;
}

// Folder-select list — presentation sort + a fixed `IsFolder = true` filter (only folders). The metaobject passes
// the columns (folder-select is a filter setting; no structural GetFolderColumn). `view` seeds the default view,
// same as the sibling factories — the folder-select call site passes ibDynamicListView_Choice.
ibValueDynamicList* ibCreateFolderList(const ibCreateRequest& request, const std::shared_ptr<const ibBackendQueryable>& queryable,
	const std::shared_ptr<const ibBackendQueryColumn>& folderCol, const std::shared_ptr<const ibBackendQueryColumn>& presentationCol,
	ibDynamicListView view)
{
	ibValueDynamicList* list = ibNewList(request, queryable, view);
	if (ibSourceHasColumn(queryable, presentationCol))
		list->AddSort(presentationCol->GetName());
	if (ibSourceHasColumn(queryable, folderCol))
		list->AddFilter(folderCol->GetName(), ibValue(true));   // only folders
	return list;
}

ibValueModel::Features ibValueDynamicList::GetFeatures() const
{
	Features f;
	f.flags |= Features::Filters | Features::Sorting | Features::Grouping;   // tree-ness = grouping (GroupCount)
	if (m_composer.HasCustomText())
		f.flags |= Features::CustomQuery;   // "custom query" installed via SetCustomQuery → FromText
	return f;
}

// --- marshalling (value out/in of the tree node) ----------------------------

void ibValueDynamicList::GetValueByRow(ibVariant& variant, const ibDataViewItem& item, ibModelId col) const
{
	ibValueTreeNode* node = GetViewData<ibValueTreeNode>(item);
	if (node != nullptr)
		node->GetValue(col, variant);
}

bool ibValueDynamicList::SetValueByRow(const ibVariant& variant, const ibDataViewItem& item, ibModelId col)
{
	ibValueTreeNode* node = GetViewData<ibValueTreeNode>(item);
	return node != nullptr && node->SetValue(col, variant);
}

bool ibValueDynamicList::GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	ibValueTreeNode* node = GetViewData<ibValueTreeNode>(item);
	return node != nullptr && node->GetValue(id, pvarMetaVal);
}

ibValueModel::ibValueModelColumnCollection* ibValueDynamicList::GetColumnCollection() const
{
	return m_columns;
}

ibValueModel::ibValueModelReturnLine* ibValueDynamicList::GetRowAt(const ibDataViewItem& line)
{
	if (!line.IsOk())
		return nullptr;
	return new ibDynamicListReturnLine(this, line);
}

// ⭐ EVERY LIST IS ITS OWN (Max, 2026-12-09: "better two list forms than crutches all over the engine") — the identity a
// form opened over it is keyed by (CreateFormUniqueKey, rule 3). It was its table's, so a choice opened over an open
// list came up AS the list (a stand run, 2026-12-09); and a list cannot be told it is a choice in time — the "already
// open" gate asks before the form, and its table's choice mode, exist. A list form opened twice is two windows. What
// is the same in all of them — the metaobject it lists — is its kind (ibTabularDataObject::GetTypeGuid).
const ibUniqueKey& ibValueDynamicList::GetSourceGuid() const
{
	return m_guid;
}

// The dynamic list creates its own row key (the cursor base makes none): the row's primary-key REFERENCE (guid),
// read off the item's node — the same shape a regular list uses, since a dynamic list row references an object.
// The row's identity key comes from the METAOBJECT — the node carries no metaobject id ("the node has no id"), and a
// register has SEVERAL key columns, so only the metaobject can shape the family-correct key. The list snaps the
// source descriptor and forwards the row's value map; the metaobject decodes it (record → reference guid, register
// → composite record key). Same currency (rowValues) as GetItemSelectValue. Neutral surface (custom query) → empty.
// ⭐⭐ THE ROW'S VALUES — its own cells, or, for a restore stub, the ones its key resolves to.
//
// A RESTORE STUB IS A ROW WE KNOW THE KEY OF, not a row without one. FindRowValue answers with a key-only
// node (m_rowKey set, no cells) and that node becomes the current row after a save — the bootstrap's Select
// is programmatic and fires no SELECTION_CHANGED, so nothing replaces it until the user clicks. Decoding
// identity from the CELLS alone therefore returned nothing and every by-key command (Copy / Edit / Delete /
// MarkAsDelete) silently did nothing on a freshly created element. Resolve the row by its key first — the
// SAME point lookup the keyset anchor and the breadcrumb walk already run on a stub — and decode from what
// comes back. One question ("what row is this?"), one existing answer.
//
// 🛑 AND THE PICKER ASKS IT TOO. A choice list opened on a field that already holds a value stands on THAT
// value — which is a stub. Choose on it, and the select value was read off cells the stub does not have: the
// list handed back the row itself, the field refused it and went empty (Max, 2026-09-23: "choose a value,
// press choose again, and the second time it clears"; the journal: `list.select … found no reference cell`).
// The answer lived in GetItemKey only; now both ask it here.
ibRowMetaValues ibValueDynamicList::GetRowValues(const ibDataViewItem& item) const
{
	const ibValueModel::ibComposerNode* node = GetViewData<ibValueModel::ibComposerNode>(item);
	if (node == nullptr)
		return ibRowMetaValues();
	if (!node->IsKeyOnlyAnchor())
		return node->GetTableValues();
	return ResolveAnchorByKey(item);
}

ibUniqueKey ibValueDynamicList::GetItemKey(const ibDataViewItem& item) const
{
	ibValueModel::ibComposerNode* node = GetViewData<ibValueModel::ibComposerNode>(item);
	if (node == nullptr)
		return ibUniqueKey();
	const ibQueryableSourceDescriptor* holder = GetSourceDescriptor();
	if (holder == nullptr)
		return ibUniqueKey();
	return holder->GetItemKey(GetRowValues(item));
}

// ⚠ NO LOOKUP FOR A KEY-ONLY ROW. GetItemKey resolves a restore stub by its key because a command needs the row;
// the picture is asked on every paint, and a point read per paint is the price of a picture - so a stub shows
// none until the fetch that replaces it.
//
// ⭐ A HEADING OF A GROUPING WEARS THE FOLDER'S PICTURE — the one a catalog's folder row wears: a heading holds the
// rows under it the way a folder does. It is no record of the source, so the source cannot answer for it, and with
// no picture at all a grouped list read as a column of bare lines (Max, 2026-09-29: "there should be a picture here
// too" — "take the folder's picture").
ibPictureId ibValueDynamicList::GetRowPicture(const ibDataViewItem& item) const
{
	ibValueModel::ibComposerNode* node = GetViewData<ibValueModel::ibComposerNode>(item);
	if (node == nullptr || node->IsKeyOnlyAnchor())
		return 0;
	if (node->IsGroup())
		return g_picRowFolderCLSID;
	const ibQueryableSourceDescriptor* holder = GetSourceDescriptor();
	return holder != nullptr ? holder->GetRowPicture(node->GetTableValues()) : 0;
}

// Selection-restore after a child-form save (createdValue / changedValue → the current row is re-found): the list
// is metadata-blind, so the ROW-KEY is built by the source descriptor (GetRowKeyByValue) — a record keys by its
// reference, a REGISTER decomposes its COMPOSITE key across the PK columns (the SAME the fetch stamps into
// m_rowKey). The stub carries only that key; the freshly-fetched batch matches it by m_rowKey (IsEqualTo). This is
// the per-list "find by key" the deleted models did — a register row would otherwise never restore, because the
// base's flat {value} stub carries one element and a register's key is multi-column. Custom-query source → base.
//
// ⭐ A ROW OF THIS LIST STANDS FOR ITSELF — its key is the one its read stamped, asked of nobody. What stands for a
// register's row is its record key, and that names the record SET (a recorder's register: the recorder alone), not
// the line: given it, the search had a key of one value where the row has three (recorder · line · period), found
// nothing, and a list regrouped lost its current row (Max, 2026-12-02: "the current row disappears when the grouping
// changes"). A heading of a grouping has no key — it is no row of a set read anew.
ibDataViewItem ibValueDynamicList::FindRowValue(const ibValue& varValue, const ibString& colName) const
{
	(void)colName;
	if (varValue.IsEmpty())
		return ibDataViewItem();
	std::vector<ibValue> rowKey;
	ibValueModel::ibValueModelReturnLine* line = nullptr;
	if (varValue.ConvertToValue(line) && line->GetOwnerModel() == this) {
		const ibValueModel::ibComposerNode* node = GetViewData<ibValueModel::ibComposerNode>(line->GetLineItem());
		if (node != nullptr && !node->IsGroup())
			rowKey = node->GetRowKey();
	}
	else {
		const ibQueryableSourceDescriptor* holder = GetSourceDescriptor();
		rowKey = holder != nullptr
			? holder->GetRowKeyByValue(varValue)
			: std::vector<ibValue>{ varValue };
	}
	if (rowKey.empty())
		return ibDataViewItem();
	auto* stub = new ibValueModel::ibComposerNode(std::move(rowKey));
	ibDataViewItem item(stub);   // IncRef → 2
	stub->DecRef();              // refcount = 1, owned by item
	return item;
}

// Bridge: open the activated row's value. The list holds the row key but not the "how" — it snaps the source
// descriptor (holder) off the property (LIVE, never cached) and delegates to its command surface. A source with a
// neutral surface (e.g. a custom-query source, or an enum) simply no-ops.
void ibValueDynamicList::ActivateItem(const ibDataViewItem& row, ibBackendValueForm* srcForm)
{
	if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
		holder->ShowValueByKey(GetItemKey(row), srcForm);
}

// Forward the source's command SET to the TableBox (which merges it into the bar). Metadata-blind: whatever the
// descriptor lists — the metaobject's set, forwarded — is what shows. Neutral surface → nothing.
void ibValueDynamicList::GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const
{
	if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
		holder->GetCommandCollection(formType, commands);
}

// Run a bar/menu click: convert BOTH front-owned rows to their keys and hand them to the source descriptor,
// which forwards to the metaobject (opens a form / refreshes srcForm). key = the selected row (delete / edit
// target, and the parent source for create when present); anchor = where the user stands in the tree, the
// create fallback when nothing is selected so a new element lands in the browsed folder.
void ibValueDynamicList::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm)
{
	const ibQueryableSourceDescriptor* const holder = GetSourceDescriptor();
	if (holder == nullptr)
		return;
	std::vector<ibUniqueKey> selected;   // of the rows that have one: a heading of a grouping has none
	for (const ibDataViewItem& item : ctx.m_selectedItemArray)
		if (const ibUniqueKey key = GetItemKey(item); key.IsOk())
			selected.push_back(key);
	holder->CallAsCommand(lNumAction, GetItemKey(ctx.m_anchor), GetItemKey(ctx.m_selection), selected, srcForm);
}

// Picker Choose — hand the row's value map (its default columns) to the source descriptor, which reads the
// family-correct SELECT value (a catalog its reference, a register its record key). The list stays blind.
ibValue ibValueDynamicList::GetItemSelectValue(const ibDataViewItem& item) const
{
	ibValueModel::ibComposerNode* node = GetViewData<ibValueModel::ibComposerNode>(item);
	if (node == nullptr)
		return ibValue();
	const ibQueryableSourceDescriptor* holder = GetSourceDescriptor();
	return holder != nullptr ? holder->GetSelectValue(GetRowValues(item)) : ibValue();
}

const ibSourceExplorer* ibValueDynamicList::GetSourceExplorer() const
{
	// The explorer's columns are columns of the SOURCE — the source's fields, or over an arbitrary query the list's
	// own columns — and go in through the COLUMN-overload: it carries the descriptor on the node (m_col -> the dot,
	// WalkSource, so the binding resolves and the header shows the real SYNONYM, not the control name) — the 3-arg
	// plain-value overload sets neither m_col nor the synonym (synonym defaulted to the name). null / !IsAllowed are
	// skipped inside.
	// Root flagged a TABLE SECTION — a dynamic list IS a table, so IsTableSource() reports true and the
	// attribute drags as a tablebox (metadata-free, same as the value-table / object lists).
	if (!m_sourceExplorer->Reset(GetSourceMetaData()->GetFactoryCountChanges(),
		GetObjectTypeName(), GetObjectTypeName(), ibNOT_FOUND, g_valueDynamicListCLSID, /*tableSection*/true))
		return m_sourceExplorer;   // built at this version of the metadata, of this source and query — read as it is
	// The list is a MIRROR: it resets the explorer and hands it to the source descriptor (the single bridge), which
	// forwards the fill to the metaobject — the same one that lists/runs commands and resolves select.
	if (!IsArbitraryQuery()) {
		if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
			holder->FillSourceExplorer(*m_sourceExplorer);
	}
	// ⭐ OVER AN ARBITRARY QUERY, WHAT THE QUERY READS — its output columns, since that is what the list
	// shows, and a field a person can SEE in the list but cannot filter, sort or group by is the defect Max
	// reported ("I add fields to the query and I do not see them in the filters").
	//
	// ⭐ …THE MAIN TABLE'S FIELDS AMONG THEM, AS THE MAIN TABLE SHOWS THEM. What is read is the query with the
	// main table expanded (RebuildSource, ibQueryTextOfSource), so its fields are outputs like the query's own,
	// under their own ids, and hidden where the main table hides them (a reference, a data version) — asked of
	// the main table by that id (Max, 2026-12-07). A query that folds or stacks its rows is read as written and
	// offers what it selects. (2026-10-28 they stood here BESIDE the outputs while the read held none of them:
	// the settings' prune kept them, and a catalog's folders-first sort put `ORDER BY IsFolder` on a query
	// without it — so the branch is the list's columns and nothing else.)
	//
	// Each output is the list's OWN column (ibValueDynamicListColumnCollection) — a column of the list as a source, as a value
	// table's is: a field the query did not rename reads in the pickers exactly as the field does, any other
	// (`Owner.Code AS Supplier`, a figure) by the query's name. (A name the query gives twice is offered once.)
	else if (m_columns != nullptr) {
		ibSourceExplorer mainTable;
		if (const ibQueryableSourceDescriptor* holder = GetSourceDescriptor())
			holder->FillSourceExplorer(mainTable);
		for (unsigned int i = 0; i < m_columns->GetColumnCount(); ++i) {
			const ibValueDynamicListColumnCollection::ibValueDynamicListColumnInfo* column = m_columns->GetColumnInfo(i);
			if (column->GetName().IsEmpty() || m_sourceExplorer->FindByName(column->GetName()) != nullptr)
				continue;
			const ibModelId id = column->GetColumnId();
			const ibSourceExplorer* field = mainTable.FindById(id);
			m_sourceExplorer->AppendColumn(column, id, /*enabled*/true, /*visible*/ field == nullptr || field->IsVisible(),
				field != nullptr ? field->GetSourceGroup() : ibEmptyString);
		}
	}
	// ⭐ ITS FILTER, SORT AND GROUPING, AS TABLES OF THEIR OWN (Max, 2026-11-30) — a form takes one out from under the
	// list as a table box, and a person edits the list's setting right there (GetValueBySourceHop hands it over).
	m_settingsTables.FillSourceExplorer(*m_sourceExplorer);
	// The list's DEFAULT view rides onto the explorer: a Choice list stamps the choice flag the form auto-build copies
	// onto the mainTableBox (where it serialises per-form). A Normal list leaves it off. This is the ONE propagation.
	m_sourceExplorer->SetChoiceMode(m_view == ibDynamicListView_Choice);
	return m_sourceExplorer;
}

bool ibValueDynamicList::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	return m_settingsTables.GetValueBySourceHop(hop, out) || ibTabularDataObject::GetValueBySourceHop(hop, out);
}

ibString ibValueDynamicList::GetSourceCaption() const
{
	// Caption = the metaobject's "Type: Synonym" (Catalog: Products) when the source is metadata-backed; a custom-
	// query source has no metaobject, so fall back to the queryable's own name. GetSourceMetaObject comes THROUGH
	// the queryable (the same path the front reads the icon), so caption + icon stay consistent.
	if (const std::shared_ptr<const ibBackendQueryable> q = GetSourceQueryable())
		return GetSourceMetaObject() ?
			ibMetaTypeCaption(GetSourceMetaObject()->GetClassType()) + ibT(": ") + GetSourceMetaObject()->GetSynonym() : q->GetQueryName();

	return GetClassName();
}

const ibMetaData* ibValueDynamicList::GetMetaData() const
{
	// SELECTION — which application to PICK / resolve a source FROM: the owner FORM's application, via the standard attach
	// chain (holder -> attribute -> form). This is what GetSourceMetaData used to do. The Source picker and the
	// property factory resolve a source BY NAME through it. Non-cyclic: the form falls back to its SOURCE (this
	// list) for metadata, and the list's GetSourceMetaData reads from the VALUE (terminal), so the walk ends.
	if (const ibPropertyObject *o = GetAttachOwner())
		return o->GetMetaData();

	// ⚠ …AND A LIST NOBODY HOLDS ANSWERS WITH ITS SOURCE'S APPLICATION, the active one only where it has no source — the
	// rule its constructor states. Asked of the active one, a list made over a source resolved that source through
	// another application's factory, or none: its Source property found nothing and every page came back empty (a list
	// made in code, the folder test of 2026-12-04).
	return GetSourceMetaData();
}

const ibMetaData* ibValueDynamicList::GetSourceMetaData() const
{
	// READ — the STORED source application, captured from the picked queryable's metaobject when the source was set
	// (RebuildSource: ctor / load / source-change / copy). Returned straight from the field — NO owner-walk, NO
	// queryable re-resolve (GetSourceQueryable -> GetQueryable re-resolves through m_owner->GetMetaData,
	// which walks the form → would recurse here). TERMINAL, so a form's metadata may fall back to this list without
	// looping. Nothing stored yet (no source picked) -> the ACTIVE application. Selection is GetMetaData.
	return m_sourceMetaData != nullptr ? m_sourceMetaData : ibApplicationInstance::GetActiveMetaData();
}

// FETCH lives ONLY in the parent now (Max: "fetch lives only in the parent"). The dynamic list NO LONGER overrides
// Get*Fetch / RunPage — it inherits ibValueModel::Get*Fetch → RunComposerPage, exactly like the catalog /
// register / RAM models. RunComposerPage reads through GetSourceQueryable() (the configured source) + the ONE
// base composer + the persistent ListSettings; its grouping branch does the same group-drill RunPage did
// (Filter dim==value per drilled level + TotalBy the next), and its hierarchy branch the self-hierarchy tree.
// The old per-list keyset provider + ibDynamicListNode + the native page.m_hierarchyCol tree are gone — a tree is
// a hierarchy GROUPING over the composer now, not a parent-column page scope.
// (The old ⚠ here — "RunComposerPage requires GetSourceQueryable() != null, so a custom-text source must vend a
//  queryable to page through" — is answered by the MAIN TABLE being mandatory. The list always has its queryable;
//  the arbitrary query changes what is READ, never whose rows they are. The composer wraps the author's text as a
//  nested source when there are settings over it (ibDataDBComposer::RenderText), so the paged read is the ordinary
//  one. What a row needs to be openable is the main table's key columns — which the read carries wherever the
//  rows are the main table's one by one, whatever the query selects: the main table expands (RebuildSource).)

// --- settings surface -------------------------------------------------------

// ⚠ NO Filter / Order / Group / Settings HERE FOR NOW. They vended the runtime wrapper that went
// under the knife on 2026-08-23 (composition/listFilter.h) — a half-built second model of what the
// list already is. What the list IS lives in its description (GetCompositionDesc); the script
// surface over it is rebuilt over the settled structure, in
// system/value/composition/valueComposerSettings.h. Offering a property that hands out nothing would
// be worse than not offering it: a script would set a filter and be told nothing went wrong.
// (SetFilter / ResetFilter below are not that surface: they narrow the list for the open form, as SetParameter gives
//  its query a value, and touch no setting — #890.)
enum Func {
	enRefresh,
	enGetMetadata,
	enSetParameter,
	enSetFilter,
	enResetFilter,
};

void ibValueDynamicList::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProc(ibT("Refresh"), ibT("Refresh()"));
	helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"));
	helper.AppendProc(ibT("SetParameter"), 2, ibT("SetParameter(name : string, value)"));
	helper.AppendProc(ibT("SetFilter"), 3, ibT("SetFilter(field : string, value, comparison : ComparisonKind = Equal)"));
	helper.AppendProc(ibT("ResetFilter"), 1, ibT("ResetFilter(field : string)"));
}

bool ibValueDynamicList::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case Func::enRefresh:
		RefreshComposerSettings();
		RefetchAll();
		return true;
	case Func::enSetParameter:
		SetParameter(paParams[0]->GetString(), *paParams[1]);
		return true;
	case Func::enSetFilter: {
		// The comparison is optional, and Equal when not passed; anything but a ComparisonKind is refused by its name.
		ibComparisonKind comparison = ibComparisonKind_Equal;
		if (lSizeArray > 2 && paParams[2]->GetType() != TYPE_EMPTY) {
			const auto* kind = CastValue<ibValueEnumerationVariantBase<ibComparisonKind>>(paParams[2]);
			if (kind == nullptr)
				ibBackendRuntimeException::Error(_("SetFilter: the comparison must be a ComparisonKind, not '%s'"),
					paParams[2]->GetClassName());
			comparison = kind->GetEnumValue();
		}
		SetFilter(paParams[0]->GetString(), *paParams[1], comparison);
		return true;
	}
	case Func::enResetFilter:
		ResetFilter(lSizeArray > 0 ? paParams[0]->GetString() : ibString());
		return true;
	}
	return false;
}

// ⭐ A PARAMETER OF THE LIST'S QUERY, GIVEN BY THE FORM (#724) — the same verb DataComposer has, over the same store:
// the composer's parameters, which no rebuild of the source clears and no save writes, so the value is the open
// form's and the description stays the author's. The names are the ones the query mentions (the lexer's reading,
// ParamNames); any other is refused with them, as a list with no query of its own refuses every name. The same
// value again reads nothing; another reads the list once, as Refresh does.
void ibValueDynamicList::SetParameter(const ibString& name, const ibValue& value)
{
	const std::vector<ibString> names = IsArbitraryQuery() ? ibQueryLexer::ParamNames(GetArbitraryQueryText()) : std::vector<ibString>{};
	const auto said = std::find_if(names.begin(), names.end(),
		[&name](const ibString& known) { return known.IsSameAs(name, false); });
	if (said == names.end()) {
		if (names.empty())
			ibBackendRuntimeException::Error(_("The list has no parameter '%s': it reads no query of its own, or its query names none"), name);
		ibString known;
		for (const ibString& n : names)
			known += (known.IsEmpty() ? ibString() : ibString(ibT(", "))) + n;
		ibBackendRuntimeException::Error(_("The list's query has no parameter '%s'; it has: %s"), name, known);
	}

	ibValue current;
	if (m_composer.GetParameter(*said, current) && current == value)
		return;
	m_composer.Parameter(*said, value);
	RefetchAll();   // another set of rows
}

// ⭐ WHAT THE FORM NARROWS ITS LIST TO (#890) — a condition on one of the list's fields, the open form's as a parameter
// is (SetParameter): held by the composer beside the parameters (SetFormFilter), out of the description and out of
// the reader's setting, and ANDed under whatever filter is in force. A condition is known by its field and comparison:
// the same pair again replaces the value, another comparison on the field is another condition (a period is two). The
// field is asked of the list's fields, as a setting line is (PruneUnresolvedSettings): the first segment is the list's,
// the rest a walk; one it does not have is refused with the ones it has. The same filter again reads nothing.
void ibValueDynamicList::SetFilter(const ibString& field, const ibValue& value, ibComparisonKind comparison)
{
	const ibSourceExplorer* explorer = GetSourceExplorer();
	const ibSourceExplorer* head = explorer != nullptr ? explorer->FindByName(field.BeforeFirst(ibT('.'))) : nullptr;
	if (field.IsEmpty() || head == nullptr || head->IsTableSection()) {
		ibString known;
		for (unsigned int i = 0; explorer != nullptr && i < explorer->GetHelperCount(); ++i) {
			const ibSourceExplorer* node = explorer->GetHelper(i);
			if (!node->IsTableSection())
				known += (known.IsEmpty() ? ibString() : ibString(ibT(", "))) + node->GetSourceName();
		}
		ibBackendRuntimeException::Error(_("The list has no field '%s' to filter by; it has: %s"), field, known);
	}

	ibFilterDescription filter = m_composer.GetFormFilter();
	const auto same = std::find_if(filter.m_nodes.begin(), filter.m_nodes.end(), [&](const ibFilterNodeDescription& node) {
		return node.m_left.m_path.IsSameAs(field, false) && node.m_comparison == comparison; });
	if (same != filter.m_nodes.end())
		same->m_right.m_value = ibStoreValue(value);
	else
		filter.Append(field, comparison, ibStoreValue(value));
	if (filter == m_composer.GetFormFilter())
		return;
	m_composer.SetFormFilter(filter);
	RefetchAll();   // another set of rows
}

// …and taken away: every condition the form set on the field, or all of them when no field is named. A field with
// none is no error — a switch turned back to "all" takes away whatever it set before, if anything.
void ibValueDynamicList::ResetFilter(const ibString& field)
{
	ibFilterDescription filter = m_composer.GetFormFilter();
	if (field.IsEmpty())
		filter.Clear();
	else
		filter.m_nodes.erase(std::remove_if(filter.m_nodes.begin(), filter.m_nodes.end(),
			[&field](const ibFilterNodeDescription& node) { return node.m_left.m_path.IsSameAs(field, false); }),
			filter.m_nodes.end());
	if (filter == m_composer.GetFormFilter())
		return;
	m_composer.SetFormFilter(filter);
	RefetchAll();   // another set of rows
}

bool ibValueDynamicList::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case Func::enGetMetadata:
		// A custom query lists no object: the empty value.
		pvarRetValue = GetSourceMetaObject();
		return true;
	}
	return false;
}

// --- ibPropertyObject — the dynamic list IS a property object (properties surface onto the attribute) ---

// The form edits the list's OWN properties; when one changes (source / settings) the
// list re-applies it. The "hook" is a virtual on the property-object, not a function ptr.
void ibValueDynamicList::OnPropertyChanged(ibProperty* property, const ibVariant& /*oldValue*/, const ibVariant& /*newValue*/)
{
	// (The source and the settings are rebuilt in OnChildChanged — the change of a child is what
	//  starts the update, and it travels on up to the holder from there.)
	//
	// 🛑 THE ANCHOR WAS WRITTEN AT SERIALISE TIME, and that could not even compile: `WriteProperty`
	// is const, so `GetCompositionDesc()` hands back a const reference there (C3892). Which was the
	// design saying so out loud — a save must WRITE what is held, not decide it. It is written on the
	// change, in RebuildSource, which every change of source passes through.

	// ⭐ A MAIN TABLE SAID WITH THE SETTINGS IS PUT ON THE WIDGET THAT SHOWS IT, as a read puts it
	// (ReadProperty): the description is its home, the Source property its view. A whole composition
	// handed in with its main table left the Source empty, and RebuildSource wrote the empty one back.
	const ibCompositionDescription& description = GetCompositionDesc();
	if (m_propertySettings == property && description.HasMainTable()
		&& description.m_mainTable.GetValue() != m_propertySource->GetTableId())
		m_propertySource->SetTableId(description.m_mainTable);

	// ⭐ "ARBITRARY QUERY" ON OVER NO TEXT STARTS FROM THE MAIN TABLE'S OWN — every field of it, by name
	// (ibQueryTextOfSource), so the Query tab opens on something to edit and the list reads what it read before.
	// A text kept from an earlier time is left as it is; RebuildSource (OnChildChanged) reads it from here on.
	if (IsArbitraryQuery() && !GetCompositionDesc().HasQuery())
		GetCompositionDesc().SetQuery(ibQueryTextOfSource(GetSourceDescriptor()));

	// The source/settings changed; re-commit the settings buffer onto the composer (L5).
	RefreshComposerSettings();
	// Toggling DynamicRead switches the fetch path (live keyset cursor ↔ whole-list RAM snapshot). Re-drive the fetch
	// so it takes effect: RefetchAll bumps the view generation → the snapshot rebuilds on the next fetch, or the cursor
	// resumes. (Nothing to rebuild in the source/composer — only the fetch route changes.)
	if (m_propertyDynamicRead == property)
		RefetchAll();
}

// A child changed — the source picked, or the settings (the query among them) coming back from their
// window. The columns are the source's plus what the query adds, so they are made again here; the news
// goes on up to the holder, which shows them (the form's attribute tree).
void ibValueDynamicList::OnChildChanged()
{
	RebuildSource();
	ibPropertyObject::OnChildChanged();
}

// Central save/load entry (ibPropertyObject::ReadProperty/WriteProperty override): the
// Source property + the settings (Filter/Order/Group) held OUTSIDE the property set.
bool ibValueDynamicList::ReadProperty(const ibDataNode& node)
{
	// ⭐⭐ A LIST LIVES ON THE COMMON COMPOSER, DEGENERATE (Max, 2026-08-23): its main table, its
	// query and the same filter / sort / grouping, with the structure, resources and variants a
	// report also has left empty. So it reads through the SAME description a report does — the parts
	// it does not use come back empty rather than being a second format.
	// …against its own application, like a report's (valueDataComposition.cpp): a saved filter
	// compares against references, and only the metadata can build those.
	//
	// ⭐ A LIST THAT HAS ITS SOURCE ALREADY KEEPS IT — the main list of an object form, made from the
	// object the form was opened for (ibValueForm::ReadAttributes): the file brings its children, the
	// query, the filter and the order, not whose rows they are.
	const ibQueryId given = m_propertySource->GetTableId();
	ibBackendCompositionDescriptionMemory::ReadNode(node, GetCompositionDesc(), GetSourceMetaData());

	// ⭐ …AND THE ANCHOR IS PUT BACK ON THE WIDGET THAT SHOWS IT. The main table lives in the
	// description (see WriteProperty); the Source property is its view, and it is filled here — as an
	// ID, without resolving. Nothing is registered yet at load time, and resolving now is exactly
	// what used to throw the value away (ibPropertyDynamicSource::ReadNodeValue).
	if (given != 0)
		GetCompositionDesc().m_mainTable = given;
	else
		m_propertySource->SetTableId(GetCompositionDesc().m_mainTable);

	// Default view — a hidden intrinsic field (absent on an old blob → Normal, forward-compatible).
	m_view = (ibDynamicListView)node.GetValue<std::int32_t>(ibT("View"));
	m_sourceExplorer->Clear();   // read anew — its source and its view with it

	// The list's own switch, under its own name (absent — the constructor's value stands).
	m_propertyDynamicRead->SetNodeValue(node.GetProperty(m_propertyDynamicRead->GetName()));

	// ⭐ …AND WHAT WAS READ IS BUILT, as an edit of the source or the settings builds it (OnChildChanged).
	// A list read from a file kept its query in the description and nothing else: the composer had no
	// source, the query's columns were described nowhere, and its fields reached no picker until
	// somebody opened the settings window. The id above is not resolved by this — only asked.
	RebuildSource();
	return true;
}

bool ibValueDynamicList::WriteProperty(ibDataNode& node) const
{
	// ⚠ THE MAIN TABLE IS REQUIRED, arbitrary query or not. The Source property's write FAILS when no
	// queryable is picked (ibPropertyDynamicSource::WriteNodeValue) — forbid serialising an INCOMPLETE
	// list, which without a main table would load as a grid nobody can act on: no commands, no icon,
	// no value to hand back from a choice. Propagate that verdict; the form attribute drops the whole
	// node on false.
	//
	// (It used to be an EITHER/OR, and that was the mistake: a query was allowed to stand IN PLACE OF
	// the source, which took the list's identity away along with its data.)
	// ASKED OF THE PROPERTY, not inferred from what it wrote. This used to test the verdict of
	// WriteNodeValue — which answers `true` whether or not a source was picked (it just writes
	// nothing when there is none), so the check never fired and the node went out sourceless.
	if (m_propertySource->IsEmptyProperty())
		return false;

	// ⭐⭐ THE MAIN TABLE IS ALREADY IN THE DESCRIPTION — put there when the source was PICKED (see
	// RebuildSource), because that is when it is decided. A save writes what is held; it does
	// not decide anything, which is also why this method can be const.
	//
	// 🛑 IT REACHED THE FILE THROUGH NEITHER SIDE before: this override writes the description and
	// not the property set, and `m_mainTable` was set by no line in the tree — so the anchor a
	// person picked was serialised nowhere at all and the list came back sourceless. Same cure as
	// the arbitrary query: one home, and the widget reads it.

	// …AND THE REST GOES OUT AS THE COMMON DESCRIPTION — main table, query, and the same filter /
	// sort / grouping a report writes. A list fills three of its fields and leaves the others empty,
	// which is what "degenerate composer" means on disk as well as in the head.
	if (!ibCompositionDescriptionMemory::WriteNode(node, GetCompositionDesc()))
		return false;

	// (The settings went out a SECOND time here until the description arrived — the composer's filter,
	//  order and grouping are part of it, and writing them again beside it is how one record grows two
	//  answers to the same question.)

	// Default view — written implicitly as a hidden intrinsic field (see ibDynamicListView).
	node.SetValue<std::int32_t>(ibT("View"), (std::int32_t)m_view);

	// The list's own switch, under its own name (see ReadProperty).
	node.SetProperty(m_propertyDynamicRead->GetName(), m_propertyDynamicRead->GetNodeValue());
	return true;
}

// Register the type — runtime / studio know "DynamicList".
VALUE_TYPE_REGISTER(ibValueDynamicList, "DynamicList", g_valueDynamicListCLSID);
// The row / return-line type. When a choice has NO source-command handler (holder == null →
// GetItemSelectValue empty), the base ibValueModelReturnLine::GetSelectValue falls back to the row's
// OWN value (GetValue → this), so its C++ type MUST be in the ctor registry or GetTypeIdByRef asserts.
// Mirrors the value-table's VL_TROW registration — missed in the dynamic-list migration.
SYSTEM_TYPE_REGISTER(ibDynamicListReturnLine, "DynamicListRow", system_to_clsid("VL_DLROW"));
// The parts of its setting, as tables a form shows.
SYSTEM_TYPE_REGISTER(ibValueDynamicListFilter,   "DynamicListFilter",   system_to_clsid("VL_STFL"));
SYSTEM_TYPE_REGISTER(ibValueDynamicListSort,     "DynamicListSort",     system_to_clsid("VL_STSR"));
SYSTEM_TYPE_REGISTER(ibValueDynamicListGrouping, "DynamicListGrouping", system_to_clsid("VL_STGR"));
