#ifndef __VALUE_COMPOSER_SETTINGS_H__
#define __VALUE_COMPOSER_SETTINGS_H__

// ---------------------------------------------------------------------------
// THE COMPOSER'S SETTINGS AT RUNTIME — the live surface over a composition
// description, and the one place that surface is allowed to live.
//
// ⭐⭐ WHY THE FILE EXISTS BEFORE THE THING DOES (Max, 2026-08-23: "make a new
// class in composition, a blank — call it the composer's settings; that is where
// all the runtime lives").
//
// There WAS such a surface — ibValueListSettings and the Filter / Sort / Group
// value objects under it, in composition/listFilter.h. It went under the knife,
// deliberately and whole, because it had become a SECOND model of what a
// composition is: it kept its own storage, mirrored the description's parts
// without their arrays, and was wired to a composer that had a third copy of the
// same settings. Nothing read all three consistently, so a filter set one way was
// invisible the other.
//
// What is left is the single answer: the DESCRIPTION is the model
// (core/description/compositionDescription.h). Filters, sorts, groupings, resources,
// levels and variants are data with arrays that can be walked, copied, compared
// and written out. A window edits a COPY of it and puts the copy back on OK; the
// composer reads it to build the query.
//
// ⚠ SO THIS IS A HOME, NOT A HALF-BUILT TENANT. The runtime wrapper gets built
// over the settled structure, in an operation of its own — a container that
// borrows a description, unfolds its arrays into script-visible collections,
// lets a script add and remove lines, and tells its source to refresh. Until
// then nothing here pretends to be it: an object that half exists is exactly
// what was just removed.
//
// ⚠ AND IT IS ONE SURFACE FOR BOTH. A list and a report differ in what their
// description CONTAINS, never in what it is — so whatever grows here serves both,
// the way the description already does.

#include "backend/compiler/enumUnit.h"        // ibValueEnumeration — a registered word IS a picker
#include "core/description/compositionDescription.h"   // the words themselves, and the data they describe
#include "backend/system/value/composition/valueComposerField.h"   // the other half of the surface
#include "backend/tabularModel.h"             // ibValueModel — the tables below are its third kind
#include "backend/srcColumn.h"                // ibBackendSourceColumn — a column of them describes itself to a form
#include "backend/srcDataObject.h"            // ibSourceExplorer — an owner lists the tables among its fields

// ============================ the pickers ==================================
//
// ⭐ A REGISTERED ENUMERATION IS THE EDITOR'S DROP-DOWN. A bare C++ enum is something no form can
// offer — which is exactly how a grouping's kind spent a long time being unchangeable. Registered,
// the same value becomes offerable, writable and script-visible at once.
//
// ⚠ THEY LIVE HERE, NOT WITH THE DESCRIPTION. A description holds no runtime at all; a stored value
// is the only live type it is allowed to know. These are runtime — the first tenants of this file,
// and the part of the old wrapper that had to survive it, because a settings window without its
// drop-downs is a settings window nobody can use.

// THEIR CLASS IDS, named once — a column of a settings table is typed by them, and a saved value is read back by them
// (the registration says why they never move).
constexpr ibClassId g_enumComparisonKindCLSID    = enum_to_clsid("EN_CMPK");
constexpr ibClassId g_enumSortDirectionCLSID     = enum_to_clsid("EN_SDIR");
constexpr ibClassId g_enumGroupKindCLSID         = enum_to_clsid("EN_GRPK");
constexpr ibClassId g_enumFilterGroupKindCLSID   = enum_to_clsid("EN_FGRP");
constexpr ibClassId g_enumFilterDisplayModeCLSID = enum_to_clsid("EN_FDSP");

class BACKEND_API ibValueEnumFilterGroupKind : public ibValueEnumeration<ibFilterGroupKind> {
public:
	ibValueEnumFilterGroupKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		// Captions are the OPERATOR alone — the choice opens on a group's operator cell, and it
		// must offer what it sets.
		AddEnumeration(ibFilterGroupKind_And, ibT("And"), ibTRANSLATE("And"));
		AddEnumeration(ibFilterGroupKind_Or,  ibT("Or"),  ibTRANSLATE("Or"));
		AddEnumeration(ibFilterGroupKind_Not, ibT("Not"), ibTRANSLATE("Not"));
	}
};

class BACKEND_API ibValueEnumFilterDisplayMode : public ibValueEnumeration<ibFilterDisplayMode> {
public:
	ibValueEnumFilterDisplayMode() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibFilterDisplayMode_Normal,       ibT("Normal"),       ibTRANSLATE("Normal"));
		AddEnumeration(ibFilterDisplayMode_QuickAccess,  ibT("QuickAccess"),  ibTRANSLATE("Quick access"));
		AddEnumeration(ibFilterDisplayMode_Inaccessible, ibT("Inaccessible"), ibTRANSLATE("Inaccessible"));
	}
};

// HOW A GROUPING UNFOLDS — the language's own three words, over the one enum every tier names
// (query/queryUnfold.h). There is no second vocabulary to keep in step, which is the point.
class BACKEND_API ibValueEnumGroupKind : public ibValueEnumeration<ibQueryDimUnfold> {
public:
	ibValueEnumGroupKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibQueryDimUnfold::Elements,      ibT("Elements"),      ibTRANSLATE("Elements"));
		AddEnumeration(ibQueryDimUnfold::Hierarchy,     ibT("Hierarchy"),     ibTRANSLATE("Elements and hierarchy"));
		AddEnumeration(ibQueryDimUnfold::HierarchyOnly, ibT("HierarchyOnly"), ibTRANSLATE("Hierarchy only"));
	}
};

class BACKEND_API ibValueEnumComparisonKind : public ibValueEnumeration<ibComparisonKind> {
public:
	ibValueEnumComparisonKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibComparisonKind_Equal,        ibT("Equal"),        ibTRANSLATE("Equal"));
		AddEnumeration(ibComparisonKind_NotEqual,     ibT("NotEqual"),     ibTRANSLATE("Not equal"));
		AddEnumeration(ibComparisonKind_Greater,      ibT("Greater"),      ibTRANSLATE("Greater"));
		AddEnumeration(ibComparisonKind_Less,         ibT("Less"),         ibTRANSLATE("Less"));
		AddEnumeration(ibComparisonKind_GreaterEqual, ibT("GreaterEqual"), ibTRANSLATE("Greater or equal"));
		AddEnumeration(ibComparisonKind_LessEqual,    ibT("LessEqual"),    ibTRANSLATE("Less or equal"));
		AddEnumeration(ibComparisonKind_Contains,     ibT("Contains"),     ibTRANSLATE("Contains"));
		// Naming a comparison here is what makes it offerable — the language could say both of
		// these long before a filter could.
		AddEnumeration(ibComparisonKind_In,                 ibT("In"),                 ibTRANSLATE("In list"));
		AddEnumeration(ibComparisonKind_NotIn,              ibT("NotIn"),              ibTRANSLATE("Not in list"));
		AddEnumeration(ibComparisonKind_InHierarchy,        ibT("InHierarchy"),        ibTRANSLATE("In group"));
		AddEnumeration(ibComparisonKind_NotInHierarchy,     ibT("NotInHierarchy"),     ibTRANSLATE("Not in group"));
		AddEnumeration(ibComparisonKind_InListHierarchy,    ibT("InListHierarchy"),    ibTRANSLATE("In group from list"));
		AddEnumeration(ibComparisonKind_NotInListHierarchy, ibT("NotInListHierarchy"), ibTRANSLATE("Not in group from list"));
		AddEnumeration(ibComparisonKind_Filled,       ibT("Filled"),       ibTRANSLATE("Filled"));
		AddEnumeration(ibComparisonKind_NotFilled,    ibT("NotFilled"),    ibTRANSLATE("Not filled"));
	}
};

class BACKEND_API ibValueEnumSortDirection : public ibValueEnumeration<ibSortDirection> {
public:
	ibValueEnumSortDirection() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibSortDirection_Ascending,  ibT("Ascending"),  ibTRANSLATE("Ascending"));
		AddEnumeration(ibSortDirection_Descending, ibT("Descending"), ibTRANSLATE("Descending"));
	}
};

// ============================ the tables ===================================
//
// ⭐⭐ A PART OF THE SETTING, AS A TABLE (Max, 2026-11-30) — the filter, the sort and the grouping of a model that holds
// a composer, each one a table of the third kind (ibValueModelSettings): it reads the setting in force and writes the
// reader's. Its owner offers it among its fields, so a form puts it where a person wants it and a table box shows
// it as any other table — a filter edited right on the form changes the list under it.
//
// ⚠ THE DESCRIPTION STAYS THE MODEL. These hold nothing of their own: every row is read from the setting, every
// write goes into it — the second model this file's header warns about is exactly what they are not.

// THE COLUMNS OF A SETTINGS TABLE — the part's own, fixed at its making: nobody declares them and nobody adds to them.
// Each is a column of the table as a SOURCE too (ibBackendSourceColumn), so the owner's explorer offers them as they
// are, as a value list's columns are offered.
class BACKEND_API ibValueModelSettingsColumnCollection : public ibValueModel::ibValueModelColumnCollection {
public:

	class ibValueModelSettingsColumnInfo : public ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo {
	public:

		virtual ibModelId GetColumnId() const override { return m_columnId; }
		virtual ibString GetColumnName() const override { return m_name; }
		virtual ibString GetColumnCaption() const override { return m_caption; }
		virtual const ibTypeDescription GetColumnType() const override { return GetTypeDesc(); }

		virtual ibString GetName() const override { return m_name; }
		virtual ibString GetSynonym() const override { return m_caption; }
		virtual ibTypeDescription& GetTypeDesc() const override;

		ibValueModelSettingsColumnInfo() = default;
		ibValueModelSettingsColumnInfo(ibModelId id, const ibString& name, const ibString& caption, const ibTypeDescription& type)
			: m_columnId(id), m_name(name), m_caption(caption), m_type(type) {}
		// …a column typed as the fields of `fieldsOf` are — a filter's value is one of them (Max, 2026-12-01: not Any).
		ibValueModelSettingsColumnInfo(ibModelId id, const ibString& name, const ibString& caption, const ibValueModel* fieldsOf)
			: m_columnId(id), m_name(name), m_caption(caption), m_fieldsOf(fieldsOf) {}

	private:

		ibModelId m_columnId = 0;
		ibString m_name, m_caption;
		mutable ibTypeDescription m_type;
		const ibValueModel* m_fieldsOf = nullptr;   // the model whose fields' types this column takes; null — m_type, its own
	};

	virtual ibValueModelSettingsColumnInfo* GetColumnInfo(unsigned int idx) const override {
		return idx < m_columns.size() ? static_cast<ibValueModelSettingsColumnInfo*>(m_columns[idx]) : nullptr;
	}
	virtual unsigned int GetColumnCount() const override { return static_cast<unsigned int>(m_columns.size()); }

	ibValueModelSettingsColumnCollection(std::initializer_list<ibValueModelSettingsColumnInfo*> columns)
		: ibValueModelColumnCollection() {
		for (ibValueModelSettingsColumnInfo* column : columns)
			m_columns.emplace_back(column);
	}

private:

	std::vector<ibValuePtr<ibValueModelSettingsColumnInfo>> m_columns;
};

class ibValueModelSettings;

// THE COMPOSER OF A SETTINGS TABLE — the RAM composer's sibling (ibDataRamComposer): its rows are the table's lines, read
// where the part keeps them, in the owner's setting. Nothing is copied, so nothing is kept in step. Whatever prints a
// table through its composer (an output list) prints this one so — the lines in the order the table shows them, a
// group's under it.
class BACKEND_API ibDataSettingsComposer : public ibDataComposer {
public:

	virtual bool HasSource() const override { return m_table != nullptr; }

	// Flat: one output, the chosen fields as Detail columns (none chosen — every column of the table), a line a row.
	virtual bool Run(ibCompositionDriver& driver) override;
	// ⚠ The no-argument Run comes with it — an override hides the whole name (as the RAM composer's note says).
	using ibDataComposer::Run;

	// …and a copy of itself — see ibDataComposer::Clone. The table rides along: a copy reads the same lines.
	virtual ibDataSettingsComposer* Clone() const override { return new ibDataSettingsComposer(*this); }

	explicit ibDataSettingsComposer(const ibValueModelSettings* table) : m_table(table) {}

private:

	const ibValueModelSettings* m_table;   // the table whose lines it reads (NON-owning; the table holds it)
};

// THE THIRD KIND OF MODEL — a cursor reads its rows from a base, a storage keeps them in memory; this one reads them
// from the SETTING IN FORCE of another model — its owner's — and writes them back there, into the reader's section
// (ibDataComposer::UserSettings), the door a heading click and a script's Sort() state into. Then the owner re-reads
// (RefetchAll) and says so to its views — a table over its setting is one of them, and re-reads itself on it, whichever
// door the setting was changed through.
//
// ⭐ A TABLE LIKE ANY OTHER, so a table box shows it without knowing what it is (Max, 2026-11-30: "the table box sees
// them the same way, whatever hides inside"): columns, rows, a tree where the part is one (a filter's groups), and the
// part's own commands. A form takes it where its owner offers it — the owner's explorer lists it as a table.
//
// Its rows are not data, so it is neither filtered nor sorted itself; its composer reads them where they are kept
// (ibDataSettingsComposer), so a print of the table prints its lines.
//
// ⚠ HOLDING IT HOLDS ITS OWNER (ibValueHoldingOwner), as a tabular section holds its object — a table box on a form
// may outlive the attribute's list (the attribute handed another one), and the list stays until the table goes. The
// owner's own hold on it does not count the owner (ibValueHoldPtr).
class BACKEND_API ibValueModelSettings : public ibValueHoldingOwner<ibValueModel> {
public:

	// A LINE'S PLACE IN THE PART — its index on each level, root → line: one index in a sort or a grouping, as many in
	// a filter as the groups it stands in. A row carries it as its key.
	using ibLinePath = std::vector<size_t>;

	// --- ibValueModel -------------------------------------------------------------------------
	virtual ibDataComposer& GetModelComposer() const override { return m_composer; }
	// The lines under `parent` (a group of a filter; the part itself at the top), windowed as every level is.
	virtual unsigned int RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
		int count, ibFetchDirection dir, ibDataViewItemArray& out) const override;
	// …each line keyed by its place there, though no base keys it: read again after a write, it is the row its view
	// holds, and a group opened in a tree stays open (it closed at every tick of its Use, 2026-12-01).
	virtual bool HasKeyedRows() const override { return true; }
	virtual ibValueModelSettingsColumnCollection* GetColumnCollection() const override { return m_columns; }
	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) override;
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const override;
	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal) override;
	virtual void GetValueByRow(ibVariant& variant, const ibDataViewItem& row, ibModelId col) const override;
	virtual bool SetValueByRow(const ibVariant& variant, const ibDataViewItem& row, ibModelId col) override;
	// A line's place is its meaning — a sort's first line sorts first — so no heading reorders them.
	virtual bool IsSortable(ibModelId /*col*/) const override { return false; }

	// --- ibTabularDataObject ------------------------------------------------------------------
	// The application the owner's setting is read against — what a value in it is chosen in.
	virtual const ibMetaData* GetSourceMetaData() const override { return GetSettingsComposer().GetMetaData(); }
	virtual ibClassId GetSourceClassType() const override { return GetClassType(); }
	// The source: the part's own columns.
	virtual const ibSourceExplorer* GetSourceExplorer() const override;
	// Its guid is its owner's — a part of a setting is no record of its own.
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_owner->GetSourceGuid(); }

	// `columns` — the part's own, made by the part; held from here.
	ibValueModelSettings(ibValueModel* owner, ibValueModelSettingsColumnCollection* columns);
	virtual ~ibValueModelSettings();

	// THE MODEL WHOSE SETTING THIS TABLE SHOWS — the owner: a field cell here names one of its fields.
	ibValueModel* GetOwnerModel() const { return m_owner; }
	// …and its composer.
	ibDataComposer& GetSettingsComposer() const { return m_owner->GetModelComposer(); }

protected:

	// THE PART'S OWN ANSWERS — how many lines stand under `parent`, what the line at `path` shows (its cells, and
	// whether lines stand under it), and a cell written into the READER's setting (GetSettingsComposer().UserSettings()).
	virtual size_t GetLineCount(const ibLinePath& parent) const = 0;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const = 0;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) = 0;

	// The line a row stands for — empty for none (the top).
	ibLinePath GetLinePath(const ibDataViewItem& item) const;
	// …and the row a line is, as a read hands it out, under the rows of the lines it lies in; none where no line stands.
	// What a command tells the views a line it made or moved now is (ItemInserted, ItemMoved): a row here is its place.
	ibDataViewItem GetLineItem(const ibLinePath& path) const;

	// THE SETTING CHANGED — the owner re-reads it and tells its views, this table among them (m_ownerView).
	void RefetchOwner() { m_owner->RefetchAll(); }

private:

	friend class ibDataSettingsComposer;                    // reads the lines where the part keeps them

	ibValueModel* m_owner;                                  // held by the base's count — see the class note
	mutable ibDataSettingsComposer m_composer;              // reads its lines, in the owner's setting
	ibValuePtr<ibValueModelSettingsColumnCollection> m_columns;
	unsigned int m_linkedDepth = 0;                        // writes made by a write's own ClearLinked, in progress
	ibDataViewModelNotifier* m_ownerView;                   // this table as a view of its owner — the owner's model holds it
};

// WHERE THE TABLES STAND AMONG THEIR OWNER'S FIELDS — the ids its explorer gives them. A field of a source is a
// declared attribute (a positive id) or a column a query minted (ibBackendQueryColumn::SyntheticId — negative, its
// lowest octal digit the kind, never 0); a negative multiple of 8 is neither, by construction (valueComposerSettings.cpp
// checks it against the radix).
constexpr ibSourceId g_settingsFilterId = -8;
constexpr ibSourceId g_settingsSortId   = -16;
constexpr ibSourceId g_settingsGroupId  = -24;

// ⚠ THE PARTS BELOW ARE BODIES, NOT TYPES: a table a form or a script holds is its OWNER's — the list's, a value table's,
// a tabular section's — and says so in its name (Max, 2026-12-01: "an own name for each"). Each owner's three live
// beside it, in its family (valueDynamicList.cpp, valueTable.cpp, tabularSection.cpp); a report's will stand beside the
// report, over the same bodies.

// THE FILTER — its conditions and its groups; a group is a row with its lines under it, and joins them by the word in
// its Comparison cell (And / Or / Not), the cell a condition compares by.
class BACKEND_API ibValueModelFilter : public ibValueModelSettings {
public:

	enum Column : unsigned int { eUse = 1, eField, eComparison, eValue, eDisplayMode };
	// The value table's numbers where the verb is the same; a filter's own after them.
	enum { eAddValue = 1, eCopyValue = 2, eDeleteValue = 4, eMoveUpValue = 5, eMoveDownValue = 6,
		eAddGroup = 9, eGroupValue, eUngroupValue };

	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, class ibBackendValueForm* srcForm) override;
	// A group's row takes its Use and its word; its field and value are a condition's.
	virtual bool EditableLine(const ibDataViewItem& item, ibModelId col) const override;
	// ⭐ THE VALUE IS CHOSEN WITHIN THE FIELD ACROSS IT — a link by type, so a value is written as the field's type
	// takes it and a field changed empties the value to that type's empty one (ibChoiceLinkResolver).
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;

	explicit ibValueModelFilter(ibValueModel* owner);
};

// THE SORT — its lines, in the order they sort by.
class BACKEND_API ibValueModelSort : public ibValueModelSettings {
public:

	// eUse numbered last — a column's number is what a form's table holds of it — and shown first, as the filter's.
	enum Column : unsigned int { eField = 1, eDirection, eUse };
	enum { eAddValue = 1, eDeleteValue = 4, eMoveUpValue = 5, eMoveDownValue = 6 };

	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, class ibBackendValueForm* srcForm) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;

	explicit ibValueModelSort(ibValueModel* owner);
};

// THE GROUPING — its levels, outermost first, each with how it unfolds.
class BACKEND_API ibValueModelGrouping : public ibValueModelSettings {
public:

	// eUse numbered last and shown first — see the sort's.
	enum Column : unsigned int { eField = 1, eKind, eUse };
	enum { eAddValue = 1, eDeleteValue = 4, eMoveUpValue = 5, eMoveDownValue = 6 };

	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, class ibBackendValueForm* srcForm) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;

	explicit ibValueModelGrouping(ibValueModel* owner);
};

// ============================ an owner's three =============================
//
// THE FILTER, SORT AND GROUPING AN OWNER OFFERS AS TABLES — one road for every owner that has a setting (the dynamic
// list, a value table, a tabular section): listed among its fields in its explorer, handed out by their ids. The owner
// names its own three (TFilter, TSort, TGrouping — beside it, in its family) and says two lines: one in its
// GetSourceExplorer, one in its GetValueBySourceHop.
//
// ⚠ MADE THE FIRST TIME ONE IS ASKED FOR (Max, 2026-12-01): a table's composer alone is dozens of containers, and a value
// table a query unloads into is made by the thousand and shown by none — only a form or a script that reaches for a part
// pays for it. Holding one holds the owner (ibValueHoldingOwner); the owner's hold here does not count itself.
template <class TFilter, class TSort, class TGrouping>
class ibValueModelSettingsTables {
public:

	// Filter, Sort and Grouping appended to the owner's explorer, each a table of its own columns — a node filled as a
	// tabular section's is (ibValueMetaObjectTableData::FillSourceExplorer).
	void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const {
		EnsureTables();
		const auto append = [&explorer](const ibString& name, const ibString& synonym, ibSourceId id, const ibValueModelSettings* part) {
			ibSourceDataObject::ibSourceExplorer& table = explorer.AppendTable(name, synonym, id, ibTypeDescription(part->GetClassType()));
			const ibValueModelSettingsColumnCollection* columns = part->GetColumnCollection();
			for (unsigned int i = 0; i < columns->GetColumnCount(); ++i) {
				const ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo* column = columns->GetColumnInfo(i);
				table.AppendColumn(column, column->GetColumnId());
			}
		};
		append(ibT("Filter"), _("Filter"), g_settingsFilterId, m_filter);
		append(ibT("Sort"), _("Sort"), g_settingsSortId, m_sort);
		append(ibT("Grouping"), _("Grouping"), g_settingsGroupId, m_grouping);
	}

	// The table a hop names; false — the hop is none of them, and the owner answers it.
	bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const {
		switch (hop.m_id) {
		case g_settingsFilterId: EnsureTables(); out = m_filter;   return true;
		case g_settingsSortId:   EnsureTables(); out = m_sort;     return true;
		case g_settingsGroupId:  EnsureTables(); out = m_grouping; return true;
		}
		return false;
	}

	explicit ibValueModelSettingsTables(ibValueModel* owner) : m_owner(owner) {}

private:

	// The three at once: a form that shows one part is reading the owner's setting.
	void EnsureTables() const {
		if (m_filter != nullptr)
			return;
		m_filter = ibValueHoldPtr<TFilter>(new TFilter(m_owner));
		m_sort = ibValueHoldPtr<TSort>(new TSort(m_owner));
		m_grouping = ibValueHoldPtr<TGrouping>(new TGrouping(m_owner));
	}

	ibValueModel* m_owner;
	mutable ibValueHoldPtr<TFilter>   m_filter;
	mutable ibValueHoldPtr<TSort>     m_sort;
	mutable ibValueHoldPtr<TGrouping> m_grouping;
};

#endif // __VALUE_COMPOSER_SETTINGS_H__
