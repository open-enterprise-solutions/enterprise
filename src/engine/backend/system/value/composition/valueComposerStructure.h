#ifndef __VALUE_COMPOSER_STRUCTURE_H__
#define __VALUE_COMPOSER_STRUCTURE_H__

// ---------------------------------------------------------------------------
// WHAT A REPORT HAS AND A LIST HAS NOT, AS TABLES — over the same body as the filter, the sort and the grouping
// (valueComposerSettings.h). Of a SETTING: its structure, the fields shown, what stands out, the values given to the parameters.
// Of the SCHEMA: the fields, the resources, the parameters declared, the variants.
//
// A NODE HAS SETTINGS, THE SETTINGS HAVE A STRUCTURE, AND THE STRUCTURE HAS NODES (Max, 2026-12-31):
//
//     manager = settings.Structure.Add(CompositionNodeKind.Grouping, "Manager");
//     manager.Settings.Sort.Add("Amount", SortDirection.Descending);
//     item = manager.Settings.Structure.Add(CompositionNodeKind.Grouping, "Item", GroupKind.Hierarchy);
//     item.Settings.Structure.Add(CompositionNodeKind.DetailRecords);
//     table = settings.Structure.Add(CompositionNodeKind.Table);
//     table.Rows.Add(CompositionNodeKind.Grouping, "Item");  table.Columns.Add(CompositionNodeKind.Grouping, "Manager");
//     settings.SelectedFields.Add("Amount");    // what is shown beside the keys: a resource nobody chose is not printed
//     schema.Resources.Add("Amount");           // Sum, unless it is said
//
// ⚠ UNDER A GROUPING STANDS ONE: the engine folds the groupings of an output one under another, and the description keeps
// them in a row (ibOutputDescription::m_rowGroups). Shown here as what they are — each the structure of the one above it — they
// are one row still, so a second one beside the first is another output, at the top.
// ---------------------------------------------------------------------------

#include "backend/system/value/composition/valueComposerSettings.h"
#include "core/query/queryKeywords.h"   // ibQueryKeyword — a fold as the query writes it

constexpr ibClassId g_enumCompositionNodeKindCLSID = enum_to_clsid("EN_CNDK");
constexpr ibClassId g_enumBalanceRoleCLSID         = enum_to_clsid("EN_BLRL");
constexpr ibClassId g_enumSelectedFieldKindCLSID   = enum_to_clsid("EN_SFKD");
constexpr ibClassId g_enumAggregateKindCLSID       = enum_to_clsid("EN_AGKD");

// WHAT A LINE OF THE STRUCTURE IS — an output is a grouping or a table, a level a grouping or the detail records
// (ibCompositionOutputKind, ibCompositionLevelKind), in one word for the one column they share.
enum ibCompositionNodeKind {
	ibCompositionNodeKind_Grouping = 0,
	ibCompositionNodeKind_Table,
	ibCompositionNodeKind_DetailRecords,
};

class BACKEND_API ibValueEnumCompositionNodeKind : public ibValueEnumeration<ibCompositionNodeKind> {
public:
	ibValueEnumCompositionNodeKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibCompositionNodeKind_Grouping,      ibT("Grouping"),      ibTRANSLATE("Grouping"));
		AddEnumeration(ibCompositionNodeKind_Table,         ibT("Table"),         ibTRANSLATE("Table"));
		AddEnumeration(ibCompositionNodeKind_DetailRecords, ibT("DetailRecords"), ibTRANSLATE("Detail records"));
	}
};

// WHAT A LINE OF THE FIELDS SHOWN IS — a field, a heading over several, or the place where those chosen above land.
class BACKEND_API ibValueEnumSelectedFieldKind : public ibValueEnumeration<ibSelectedFieldKind> {
public:
	ibValueEnumSelectedFieldKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibSelectedFieldKind_Field, ibT("Field"), ibTRANSLATE("Field"));
		AddEnumeration(ibSelectedFieldKind_Group, ibT("Group"), ibTRANSLATE("Group"));
		AddEnumeration(ibSelectedFieldKind_Auto,  ibT("Auto"),  ibTRANSLATE("Auto"));
	}
};

// HOW A RESOURCE FOLDS ITS FIELD — the functions the query language folds by.
class BACKEND_API ibValueEnumAggregateKind : public ibValueEnumeration<ibQueryKeyword> {
public:
	ibValueEnumAggregateKind() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibQueryKeyword::Sum,   ibT("Sum"),     ibTRANSLATE("Sum"));
		AddEnumeration(ibQueryKeyword::Count, ibT("Count"),   ibTRANSLATE("Count"));
		AddEnumeration(ibQueryKeyword::Avg,   ibT("Average"), ibTRANSLATE("Average"));
		AddEnumeration(ibQueryKeyword::Min,   ibT("Min"),     ibTRANSLATE("Minimum"));
		AddEnumeration(ibQueryKeyword::Max,   ibT("Max"),     ibTRANSLATE("Maximum"));
	}
};

// WHAT A FIELD IS IN A BALANCE — the query language's own words (`ROLE OPENING`).
class BACKEND_API ibValueEnumBalanceRole : public ibValueEnumeration<ibBalanceRole> {
public:
	ibValueEnumBalanceRole() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibBalanceRole::None,      ibT("None"),      ibTRANSLATE("None"));
		AddEnumeration(ibBalanceRole::Moment,    ibT("Period"),    ibTRANSLATE("Period"));
		AddEnumeration(ibBalanceRole::Dimension, ibT("Dimension"), ibTRANSLATE("Dimension"));
		AddEnumeration(ibBalanceRole::Opening,   ibT("Opening"),   ibTRANSLATE("Opening balance"));
		AddEnumeration(ibBalanceRole::Closing,   ibT("Closing"),   ibTRANSLATE("Closing balance"));
	}
};

// THE STRUCTURE — the nodes of a setting: the outputs of a report at the top, and under a grouping the next one.
//
// A line's place: an output is its index; a grouping — its output, its axis (eAxisRows, eAxisColumns), its index there, whichever
// way it was come to (NormalizePath).
class BACKEND_API ibValueModelStructure : public ibValueModelSettings {
public:

	enum Column : unsigned int { eUse = 1, eKind, eName, eField };

	// Add(kind, field, groupKind) — a node; at the top a grouping of a field stands in an output made for it.
	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;
	// …and what a node has beside its cells: Settings; a table — Rows and Columns.
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;   // …with all that stands under it
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;
	virtual std::vector<ibLinePath> GetLevelsUnder(const ibLinePath& path) const override;
	virtual ibLinePath NormalizePath(const ibLinePath& path) const override;

	ibValueModelStructure(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder);

private:

	class ibNodeHolder;          // the setting of one of its nodes, as the parts of it are read and written
	class ibValueNodeSettings;   // …and as a script holds it: the same CompositionSettings, one storey down

	enum Axis : size_t { eAxisRows = 0, eAxisColumns };
};

// THE FIELDS SHOWN — beside the keys of the levels and the resources: a tree, a group's fields under it. An Auto line is
// where the storey above lands (ibSelectedFieldDescription); a setting that has none of either shows what is above it.
class BACKEND_API ibValueModelSelectedFields : public ibValueModelSettings {
public:

	enum Column : unsigned int { eUse = 1, eField, eTitle };

	// Add(field), AddAuto(), AddGroup(title).
	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // …a line says its Kind
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelSelectedFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder);
};

// WHAT STANDS OUT, AND WHEN — the rules of a conditional appearance: a condition, the fields that wear it (none — the whole
// row), and how they look: `rule = settings.ConditionalAppearance.Add("Profit"); rule.Filter.Add("Profit", ComparisonKind.Less, 0);
// rule.Appearance.MarkNegative = True;`.
class BACKEND_API ibValueModelConditionalAppearance : public ibValueModelSettings {
public:

	enum Column : unsigned int { eUse = 1, eFields };

	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;   // Add(fields)
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // Filter, Appearance
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelConditionalAppearance(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder);

private:

	class ibRuleSettings;     // the condition of one of its rules, as the filter over it is read and written
	class ibRuleAppearance;   // …and its appearance
};

// THE VALUES A SETTING GIVES THE PARAMETERS — a variant's, the reader's. The schema declares a parameter (ibValueModelParameters);
// a setting that gives it no value leaves it the declared one, and one the report works out itself takes none.
class BACKEND_API ibValueModelParameterValues : public ibValueModelSettings {
public:

	enum Column : unsigned int { eName = 1, eValue };

	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;   // Add(name, value)
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;

	// A VALUE GIVEN — its line: the one the parameter has already, else a new one. A name the schema has not is refused, and so
	// is a parameter the report works out itself: nobody would read the value, with nothing said.
	ibLinePath SetParameter(const ibString& name, const ibValue& value);

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelParameterValues(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder);
};

// ============================ the schema's ==================================

// A TABLE OF THE SCHEMA'S OWN LISTS (ibCompositionDescription), not of a setting's: one list for every variant.
class BACKEND_API ibValueModelSchemaTable : public ibValueModelSettings {
protected:

	// `composition` — whose schema it is; it holds this table, so it outlives it.
	ibValueModelSchemaTable(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibValueModelSettingsColumnCollection* columns,
		ibCompositionHolder& composition) : ibValueModelSettings(owner, std::move(holder), columns), m_composition(composition) {}

	// How the values of a field are shown, to be read and written: a field of the query's, or a resource by the name it goes by.
	ibValue GetFieldAppearance(const ibString& name);

	ibCompositionHolder& m_composition;

private:

	class ibFieldAppearance;
};

// THE RESOURCES — what a report computes of its rows, at every level it prints: a field and the function that folds it, or a
// formula over folds (`SUM(Profit) / SUM(Amount)`), the name it is read by, and the grouping it is counted over.
class BACKEND_API ibValueModelResources : public ibValueModelSchemaTable {
public:

	enum Column : unsigned int { eField = 1, eFunction, eName, eOver, eTitle };

	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // Appearance
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelResources(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition);
};

// THE PARAMETERS AS THE SCHEMA DECLARES THEM — what the query asks for: a name, what the reader is shown it by, a type, the value
// it has while no setting gives one, or the expression that works it out. The ones the query names stand here by themselves;
// one it does not name yet is added by hand.
class BACKEND_API ibValueModelParameters : public ibValueModelSchemaTable {
public:

	enum Column : unsigned int { eName = 1, eTitle, eValue, eExpression, eForUser, eType };

	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelParameters(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition);
};

// THE FIELDS THE QUERY GIVES, and what the schema says of each: a title, what it is in a balance, how it is shown. The query
// decides which there are, so none is added or taken away here.
class BACKEND_API ibValueModelFields : public ibValueModelSchemaTable {
public:

	enum Column : unsigned int { eName = 1, eTitle, eType, eRole, ePeriodNumber };

	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // Appearance
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& /*path*/) override { return false; }
	virtual bool DoDeleteLine(const ibLinePath& /*path*/) override { return false; }
	virtual bool DoMoveLine(const ibLinePath& /*path*/, size_t /*to*/) override { return false; }

	// `composer` — it has read the query, and names its fields.
	ibValueModelFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition, const ibDataDBComposer& composer);

private:

	const struct ibQueryConstructorField* GetField(const ibLinePath& path) const;

	const ibDataDBComposer& m_composer;
};

// THE VARIANTS — the named settings a person chooses among; the first is the one a report opens with. There is always one.
class BACKEND_API ibValueModelVariants : public ibValueModelSchemaTable {
public:

	enum Column : unsigned int { eName = 1, eTitle };

	virtual void DescribeRows(ibMemberTable& helper, const ibLinePath& level) const override;   // Add(name, title)
	virtual bool CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result) override;
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // Settings
	virtual bool GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result) override;

	// THE SETTING OF THE FIRST — what composes while nobody has chosen another.
	ibValue GetDefaultSettings();
	// ONE OF THEM, by its place, as a script holds it: a line with its Name, its Title and its Settings.
	ibValue GetVariant(size_t index);
	// …and the name of one a script gives: any other value — a text as well — is refused.
	static ibString GetVariantName(const ibValue& variant);

protected:

	virtual size_t GetLineCount(const ibLinePath& parent) const override;
	virtual bool ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const override;
	virtual bool WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value) override;
	virtual bool DoInsertLine(const ibLinePath& path) override;
	virtual bool DoDeleteLine(const ibLinePath& path) override;
	virtual bool DoMoveLine(const ibLinePath& path, size_t to) override;

	ibValueModelVariants(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition);

private:

	class ibVariantSettings;   // the setting of one of them, as the parts of it are read and written
};

#endif // !__VALUE_COMPOSER_STRUCTURE_H__
