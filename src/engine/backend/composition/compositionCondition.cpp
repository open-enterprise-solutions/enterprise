////////////////////////////////////////////////////////////////////////////
//	Description : the composer's evaluator — a condition read against a row in hand (compositionCondition.h)
////////////////////////////////////////////////////////////////////////////
//
// ⭐⭐ ONE FILE, BOTH COMPOSERS (Max, 2026-09-30: "the evaluator in a file of the composer of its own, called the
// same way by RAM and by the database"). The engine itself, and what a composer tells it — a row read by field
// (ibComposerRowValueOf), the subtrees «in hierarchy» names (SubtreeOf) and the rules of every storey in force, made
// ready once for a run (ConditionalAppearanceFor). The DB composer's walk and the RAM composer's filter and print ask
// the same functions with the same arguments; the one thing that differs is where the row came from.

#include "dataComposerInternal.h"

#include "backend/backend_composition.h"           // ibStoredValue — a condition's literal and a rule's values, unpacked
#include "core/query/queryRender.h"             // ibQueryColumnFromPath — a dotted path becomes its hops, once
#include "backend/query/queryConstructorModel.h"   // ibQueryConstructorField — the leaf a path walks to (WalkPath)
#include "backend/query/queryHierarchy.h"          // ibQueryHierarchyScope — what «in hierarchy» admits; how «in» lists
// ibCompositionRulesOf — the ONE place an appearance becomes what a cell is drawn with, so the only one that knows
// what its parameters are made of:
#include "backend/system/value/valueColour.h"   // its colours
#include "backend/system/value/valueFont.h"     // its font
#include "backend/compiler/enumUnit.h"          // its alignment, an enumeration member…
#include "core/description/spreadsheetDescription.h"   // …in the sheet's own word, ibSpreadsheetAlignmentHorz
#include "backend/backend_localization.h"       // its Text and Format, in every language
#include "backend/backend_type.h"               // ibBackendTypeApplicationFactory::GetFormatText — …its Format as written
#include "core/formatString.h"               // what its Format writes a value as
#include "core/style/style.h"                // NegativeColour — the platform style's NegativeNumber

// ⚠ NAMED, NOT INHERITED — MSVC hands these over transitively and GCC / Clang do not.
#include <algorithm>   // std::find_if — a column's own among a line's
#include <iterator>    // std::make_move_iterator, std::prev

//////////////////////////////////////////////////////////////////////
// the engine
//////////////////////////////////////////////////////////////////////

bool ibCompositionCompare(const ibValue& cell, const ibString& op, const ibValue& value)
{
	if (op == ibT("="))                            return cell == value;
	if (op == ibT("<>") || op == ibT("!="))        return cell != value;
	if (op == ibT(">"))                            return cell >  value;
	if (op == ibT(">="))                           return cell >= value;
	if (op == ibT("<"))                            return cell <  value;
	if (op == ibT("<="))                           return cell <= value;
	if (op.CmpNoCase(ibT("LIKE")) == 0) {
		// …as the database's LIKE reads it: a number by its digits, not its presentation.
		ibString pattern = value.GetPString();
		pattern.Replace(ibT("%"), ibT("*"));
		pattern.Replace(ibT("_"), ibT("?"));
		return cell.GetPString().Lower().Matches(pattern.Lower());
	}
	return true;   // unknown operator → do not hide anything over a line nobody can read
}

ibString ibComposerContainsPattern(const ibString& value)
{
	return value.Find(ibT('%')) != ibNOT_FOUND ? value : ibT("%") + value + ibT("%");
}

// ⭐ THE SAME COMPARISON, ASKED WITH THE KIND IT IS. A stored condition holds an ibComparisonKind,
// not a spelling, and the string pair that used to translate between them is gone (there was an
// inverse map that read "IN" back as Equal — see list-settings.md § 5a). So the row-side comparison
// answers the kind directly. «In hierarchy» is the one it cannot answer from two values: the subtree is read
// from the catalog, and whoever reads the rows hands it over (ibCompositionSubtreeOf) — here it hides nothing.
bool ibCompositionCompare(const ibValue& cell, ibComparisonKind kind, const ibValue& value)
{
	switch (kind) {
	case ibComparisonKind_Equal:        return cell == value;
	case ibComparisonKind_NotEqual:     return cell != value;
	case ibComparisonKind_Greater:      return cell >  value;
	case ibComparisonKind_GreaterEqual: return cell >= value;
	case ibComparisonKind_Less:         return cell <  value;
	case ibComparisonKind_LessEqual:    return cell <= value;
	case ibComparisonKind_Contains:     return ibCompositionCompare(cell, ibT("LIKE"),
	                                        ibValue(ibComposerContainsPattern(value.GetString())));
	// WHETHER THERE IS A VALUE — the cell alone; NULL, an empty reference, "", 0, an empty date and False are none.
	case ibComparisonKind_Filled:       return !cell.IsEmpty();
	case ibComparisonKind_NotFilled:    return cell.IsEmpty();
	case ibComparisonKind_In: {
		// A LIST, OR ONE VALUE STANDING FOR ITSELF — opened as the query opens it: an empty value is a value to filter
		// by, and a list of none holds for no cell.
		const std::vector<ibValue> values = ibQueryInValues(value);
		return std::any_of(values.begin(), values.end(), [&cell](const ibValue& each) { return cell == each; });
	}
	case ibComparisonKind_NotIn:        return !ibCompositionCompare(cell, ibComparisonKind_In, value);
	default:                            return true;   // …in a hierarchy — read against the subtree (ReadCondition)
	}
}

// ⭐⭐ THE ONE ENGINE — see the header. Three values inside, so a condition nobody can read here is carried as
// what it is up to the top, and only there becomes the caller's answer.
namespace {
enum class ibConditionReading { False, True, Unknown };

using ibConditionLiterals = std::unordered_map<const ibFilterNodeDescription*, ibValue>;

// WHAT IS KNOWN, carried down the tree as one: the row's values, the subtrees «in hierarchy» names, and what each
// comparison compares with, made ready.
struct ibConditionRow {
	const ibCompositionValueOf&   m_valueOf;
	const ibCompositionSubtreeOf& m_subtreeOf;
	const ibConditionLiterals&    m_literals;
};

// What the comparisons of the tree compare with, restored: of those that are asked, and of those a value is asked of.
void ReadLiterals(const std::vector<ibFilterNodeDescription>& nodes, const ibMetaData* metaData, ibConditionLiterals& literals)
{
	for (const ibFilterNodeDescription& node : nodes) {
		if (!node.m_use)
			continue;
		if (node.m_kind == ibFilterNodeKind_Group)
			ReadLiterals(node.m_children, metaData, literals);
		else if (ibComparisonTakesValue(node.m_comparison) && !node.m_right.IsField())
			literals.emplace(&node, ibStoredValue(node.m_right.m_value, metaData));
	}
}

ibConditionReading ReadCondition(const ibFilterNodeDescription& node, const ibConditionRow& row);

// A GROUP OF CONDITIONS — AND: any false is false; OR: any true is true; NOT: the AND, turned over. A switched-off
// line is not written, in either kind of group; an empty group narrows nothing.
ibConditionReading ReadGroup(ibFilterGroupKind kind, const std::vector<ibFilterNodeDescription>& nodes,
	const ibConditionRow& row)
{
	const bool isOr = kind == ibFilterGroupKind_Or;
	bool asked = false, unknown = false;
	for (const ibFilterNodeDescription& node : nodes) {
		if (!node.m_use)
			continue;
		asked = true;
		const ibConditionReading reading = ReadCondition(node, row);
		if (reading == ibConditionReading::Unknown)
			unknown = true;
		else if (isOr && reading == ibConditionReading::True)
			return ibConditionReading::True;
		else if (!isOr && reading == ibConditionReading::False)
			return kind == ibFilterGroupKind_Not ? ibConditionReading::True : ibConditionReading::False;
	}
	if (!asked)
		return ibConditionReading::True;
	if (unknown)
		return ibConditionReading::Unknown;
	if (isOr)
		return ibConditionReading::False;
	return kind == ibFilterGroupKind_Not ? ibConditionReading::False : ibConditionReading::True;
}

ibConditionReading ReadCondition(const ibFilterNodeDescription& node, const ibConditionRow& row)
{
	if (node.m_kind == ibFilterNodeKind_Group)
		return ReadGroup(node.m_groupKind, node.m_children, row);
	// A CONDITION NAMES A FIELD of the row, compared with a VALUE — or with another field of the same row, read
	// the same way (a table in memory has no server to have answered that one for it).
	const auto valueOf = [&row](const ibString& path) { return row.m_valueOf ? row.m_valueOf(path) : nullptr; };
	const ibValue* cell  = node.m_left.IsField() ? valueOf(node.m_left.m_path) : nullptr;
	// «FILLED» ASKS THE CELL ALONE — no right side is read, and a NULL is its answer (not filled), not an unknown:
	// that is the whole point of asking it (Max, 2026-09-30: a row with no supplier at all is told apart only this way).
	if (!ibComparisonTakesValue(node.m_comparison)) {
		if (cell == nullptr)
			return ibConditionReading::Unknown;   // a field the row does not carry at all
		return ibCompositionCompare(*cell, node.m_comparison, ibValue())
			? ibConditionReading::True : ibConditionReading::False;
	}
	const ibValue* value = node.m_right.IsField() ? valueOf(node.m_right.m_path) : &row.m_literals.at(&node);
	if (cell == nullptr || value == nullptr)
		return ibConditionReading::Unknown;
	// ⭐ …AND A NULL IS A VALUE THE ROW DOES NOT CARRY — a record's field on a heading (the fold hands a column its
	// level does not hold as NULL: ibSelector::GetValue), a walk through an empty reference, an average of nothing.
	// A stored attribute is never NULL. Compared, it answered with whatever NULL happens to compare as, and a
	// heading was marked on a field it has none of — `Comment <> 'x'` held on every grouping. Unknown, as in SQL.
	if (cell->IsNull() || value->IsNull())
		return ibConditionReading::Unknown;
	// «IN HIERARCHY» — what the named value's subtree admits, as the caller read it (it knows the field's catalog).
	const ibComparisonKind comparison = ibComparisonDenied(node.m_comparison);
	if (comparison == ibComparisonKind_InHierarchy || comparison == ibComparisonKind_InListHierarchy) {
		const ibQueryHierarchyScope* subtree = row.m_subtreeOf ? row.m_subtreeOf(node.m_left.m_path, *value) : nullptr;
		if (subtree == nullptr)
			return ibConditionReading::Unknown;
		return subtree->Admits(*cell) == (comparison == node.m_comparison) ? ibConditionReading::True : ibConditionReading::False;
	}
	return ibCompositionCompare(*cell, node.m_comparison, *value)
		? ibConditionReading::True : ibConditionReading::False;
}
}   // namespace

ibCompositionCondition::ibCompositionCondition(const ibFilterDescription& filter, const ibMetaData* metaData) : m_filter(&filter)
{
	ReadLiterals(filter.m_nodes, metaData, m_literals);
}

bool ibCompositionCondition::Holds(const ibCompositionValueOf& valueOf, const ibCompositionSubtreeOf& subtreeOf, bool whenUnknown) const
{
	if (m_filter == nullptr)
		return true;
	const ibConditionReading reading = ReadGroup(m_filter->m_rootKind, m_filter->m_nodes,
		ibConditionRow{ valueOf, subtreeOf, m_literals });
	return reading == ibConditionReading::Unknown ? whenUnknown : reading == ibConditionReading::True;
}

bool ibCompositionSayRules(const std::vector<ibCompositionRule>& rules, const ibCompositionValueOf& valueOf,
	const ibCompositionSubtreeOf& subtreeOf, ibCompositionAttr& line, const ibCompositionSayField& sayField)
{
	bool any = false;
	for (const ibCompositionRule& rule : rules) {
		// A condition this row cannot answer does not mark it: a highlight nobody can explain is noise.
		if (!rule.m_condition.Holds(valueOf, subtreeOf, /*whenUnknown*/ false))
			continue;
		any = true;
		if (rule.m_rule->m_fields.empty())
			line.Say(rule.m_attr);
		for (const ibString& field : rule.m_rule->m_fields)
			sayField(field, rule.m_attr);
	}
	return any;
}

// (Out of line, as TextOf below: the contract names ibFormatString and does not include it.)
ibFormatString ibCompositionOutputInfo::FormatOf(size_t column) const
{
	ibFormatString format;
	ibString scratch;
	const ibString& said = ibBackendTypeApplicationFactory::GetFormatText(ibTranslateString(
		ibStoredValue(AppearanceOf(column).ValueInForce(ibAppearanceParameter::Format), m_metaData).GetString()), scratch);
	if (said.IsEmpty() || !ibFormatString::Parse(said, format)) {
		format = ibFormatString();
		if (column < m_schema.size())
			ibFormatString::FromTypeDesc(m_schema[column].GetTypeDesc(), format);
	}
	if (!format.m_number.m_zero)
		format.m_number.m_zero = ibString();
	if (!format.m_date.m_empty)
		format.m_date.m_empty = ibString();
	return format;
}

// (Out of line, beside the Format it applies: the contract names ibFormatString and does not include it.)
bool ibCompositionAttr::TextOf(const ibValue& value, ibString& text) const
{
	if (!IsVisible()) {
		text.clear();
		return true;
	}
	if (m_text) {
		text = *m_text;
		return true;
	}
	if (m_format) {
		text = m_format->Apply(value);
		return true;
	}
	return false;
}

bool ibCompositionAttr::MarksNegative(const ibValue& value) const
{
	return m_markNegative.value_or(false) && value.GetType() == ibValueTypes::TYPE_NUMBER
		&& value.GetNumber() < ibNumber();
}

ibColour ibCompositionAttr::NegativeColour()
{
	return std::get<ibColour>(ibStyle::Platform().Get(ibStyleItem::NegativeNumber, ibStyleLook::Light));
}

namespace {
// A RULE'S APPEARANCE AS WHAT A CELL IS DRAWN WITH — every value unpacked, its Text read in the language in force,
// its Format parsed: here, once per rule per run, and never per line.
ibCompositionAttr AttrOfAppearance(const ibAppearanceDescription& appearance, const ibMetaData* metaData)
{
	ibCompositionAttr attr;
	for (const ibAppearanceValueDescription& said : appearance.m_values) {
		if (!said.m_use)
			continue;
		ibValue stored = ibStoredValue(said.m_value, metaData);
		switch (said.m_parameter) {
		case ibAppearanceParameter::BackgroundColour: {
			ibValueColour* colour = nullptr;
			if (stored.ConvertToValue(colour) && colour != nullptr && colour->m_colour.IsOk())
				attr.m_backgroundColour = colour->m_colour;
			break;
		}
		case ibAppearanceParameter::TextColour: {
			ibValueColour* colour = nullptr;
			if (stored.ConvertToValue(colour) && colour != nullptr && colour->m_colour.IsOk())
				attr.m_textColour = colour->m_colour;
			break;
		}
		case ibAppearanceParameter::Font: {
			ibValueFont* font = nullptr;
			if (stored.ConvertToValue(font) && font != nullptr && font->m_font.IsOk())
				attr.m_font = ibCompositionFont::Of(font->m_font, ibDefaultSpreadsheetFont());   // what it changes, and only that
			break;
		}
		case ibAppearanceParameter::HorizontalAlignment: {
			if (stored.IsEmpty())
				break;
			// The sheet's word for it, as a HORIZONTAL ibAlignment — both drivers speak it: a grid's renderer, and a
			// sheet whose centre also centres vertically, which a cell takes from its column. What is stored is read back
			// as the enumeration holding its member (ibStoredValue) — asked as one.
			const ibSpreadsheetAlignmentHorz horizontal = stored.ConvertToEnumType<ibSpreadsheetAlignmentHorz>();
			attr.m_horizontalAlignment = horizontal == ibAlignmentHorz_Right ? ibAlignment_Right
				: horizontal == ibAlignmentHorz_Center ? ibAlignment_CenterHorizontal : ibAlignment_Left;
			break;
		}
		// A YES OR A NO — ticked with nothing beside it (a value not chosen yet), Yes: the tick is what was said.
		case ibAppearanceParameter::MarkNegative:
			attr.m_markNegative = stored.GetType() != ibValueTypes::TYPE_BOOLEAN || stored.GetBoolean();
			break;
		case ibAppearanceParameter::Visible:
			attr.m_visible = stored.GetType() != ibValueTypes::TYPE_BOOLEAN || stored.GetBoolean();
			break;
		case ibAppearanceParameter::ReadOnly:
			attr.m_readOnly = stored.GetType() != ibValueTypes::TYPE_BOOLEAN || stored.GetBoolean();
			break;
		default:
			break;   // Format and Text are what the cell says — below, once, for both
		}
	}
	// …AND WHAT THE CELL SAYS — its Text where one is ticked, else the Format its value is written in (applied by
	// whoever writes the cell — ibCompositionAttr::TextOf), each read in the language in force.
	const ibValue text = ibStoredValue(appearance.ValueInForce(ibAppearanceParameter::Text), metaData);
	if (!text.IsEmpty())
		attr.m_text = ibTranslateString(text.GetString()).GetString();
	else {
		ibString scratch;
		const ibString& written = ibBackendTypeApplicationFactory::GetFormatText(ibTranslateString(
			ibStoredValue(appearance.ValueInForce(ibAppearanceParameter::Format), metaData).GetString()), scratch);
		std::shared_ptr<ibFormatString> format = std::make_shared<ibFormatString>();
		if (!written.IsEmpty() && ibFormatString::Parse(written, *format))
			attr.m_format = std::move(format);
	}
	return attr;
}
} // namespace

std::vector<ibCompositionRule> ibCompositionRulesOf(const ibConditionalAppearanceDescription& rules, const ibMetaData* metaData)
{
	std::vector<ibCompositionRule> ready;
	for (const ibConditionalAppearanceRuleDescription& rule : rules.m_rules) {
		if (!rule.m_use || rule.m_appearance.IsEmpty())
			continue;
		ibCompositionRule made;
		made.m_rule = &rule;
		made.m_condition = ibCompositionCondition(rule.m_condition, metaData);
		made.m_attr = AttrOfAppearance(rule.m_appearance, metaData);
		if (!made.m_attr.IsDefault())   // a rule that says nothing a cell shows is not read on any line
			ready.push_back(std::move(made));
	}
	return ready;
}

//////////////////////////////////////////////////////////////////////
// what a composer tells it — the same for both composers
//////////////////////////////////////////////////////////////////////

// A ROW OF THE WALK, READ BY FIELD — the names a person picked from: a column's name, else its alias. A name
// this result does not carry answers nothing, and the caller decides what "nothing" means for it.
//
// ⭐ …AND A FIELD THE HEADING HAS NOT IS SUCH A NAME. The fold hands a heading NULL for a column its level does not hold, and
// "filled" reads a NULL as an answer: a level filtered by a field of its records being filled lost every heading, and a
// rule on one being not filled painted them all, the grand total too (2026-12-30). A NULL among what it has is a value.
ibCompositionValueOf ibComposerRowValueOf(const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema,
	const std::vector<ibValue>& row, const std::vector<ibString>* held)
{
	// ⚠ A PATH IS NOT SPELLED AS ITS COLUMN — `Recorder.Supplier` is read as `RecorderSupplier`; asked by the literal
	// name, every field through a dot was "not in the row" and a rule on one never held (2026-09-30).
	return [&schema, &row, held](const ibString& path) -> const ibValue* {
		for (size_t i = 0; i < schema.size() && i < row.size(); ++i)
			if (ibComposerColumnAnswersTo(schema[i], path))
				return held == nullptr || !row[i].IsNull() || std::any_of(held->begin(), held->end(),
					[&path](const ibString& field) { return field.IsSameAs(path, false); }) ? &row[i] : nullptr;
		return nullptr;
	};
}

std::vector<ibString> ibDataComposer::HeadingFieldsAt(const Output& output, int depth) const
{
	const ibGroupDescription readerGroup = GetAvailableGroupDesc();   // the render's answer - see there
	if (!readerGroup.IsOk())
		return ibHeadingFieldsOf(output, LevelAt(output, depth), m_resources);

	ibOutputDescription ladder;   // …a level a field, as the render writes them
	for (const ibGroupLineDescription& line : readerGroup.m_lines)
		if (!line.m_path.IsEmpty())
			ladder.m_rowGroups.emplace_back().m_settings.m_group.m_lines.push_back(line);
	const bool isGrandTotal = depth <= 0 || static_cast<size_t>(depth) > ladder.m_rowGroups.size();
	return ibHeadingFieldsOf(ladder, isGrandTotal ? nullptr : &ladder.m_rowGroups[static_cast<size_t>(depth) - 1], m_resources);
}

ibCompositionSubtreeOf ibDataComposer::SubtreeOf() const
{
	return [this](const ibString& path, const ibValue& named) { return SubtreeAt(path, named); };
}

const ibQueryHierarchyScope* ibDataComposer::SubtreeAt(const ibString& path, const ibValue& named) const
{
	// Keyed by what is NAMED, a list flattened as the operator flattens it — asked before in this run, answered.
	std::vector<ibValue> values = ibQueryHierarchyNamedValues(named);
	const auto ofPath = m_subtrees.find(path);
	if (ofPath != m_subtrees.end()) {
		const auto known = ofPath->second.find(values);
		if (known != ofPath->second.end())
			return known->second.get();
	}

	// THE PATH AS HOPS, walked to its leaf (WalkPath) — the leaf's TYPE is where the tree lives.
	const ibQueryAstExprPtr column = ibQueryColumnFromPath(path);
	const ibQueryConstructorField leaf = column && !column->m_path.empty() ? WalkPath(column->m_path) : ibQueryConstructorField();
	std::shared_ptr<const ibQueryHierarchyScope> subtree = !leaf.m_type.IsOk() ? nullptr
		: std::make_shared<ibQueryHierarchyScope>(m_metaData, leaf.m_type, values, ibQueryDimUnfold::Hierarchy);
	return m_subtrees[path].emplace(std::move(values), std::move(subtree)).first->second.get();
}

ibDataComposer::ConditionalAppearance ibDataComposer::ConditionalAppearanceFor(const Output& output) const
{
	// Every storey's rules made ready ONCE — a storey that declares none adds nothing, not even an allocation.
	ConditionalAppearance ready;
	ready.m_rules = ibCompositionRulesOf(GetCurrentConditionalAppearanceDesc(), m_metaData);
	std::vector<ibCompositionRule> outputs = ibCompositionRulesOf(output.m_settings.m_conditionalAppearance, m_metaData);
	ready.m_rules.insert(ready.m_rules.end(), std::make_move_iterator(outputs.begin()), std::make_move_iterator(outputs.end()));
	for (const std::vector<GroupNode>* axis : { &output.m_rowGroups, &output.m_columnGroups })
		for (const GroupNode& level : *axis) {
			std::vector<ibCompositionRule> own = ibCompositionRulesOf(level.m_settings.m_conditionalAppearance, m_metaData);
			if (!own.empty())
				ready.m_nodes.emplace(&level, std::move(own));
		}
	if (!ready.IsEmpty()) {
		ready.m_subtreeOf = SubtreeOf();
		ready.m_metaData  = m_metaData;
	}
	return ready;
}

bool ibDataComposer::ConditionalAppearance::AttrFor(const GroupNode* node, const std::vector<ibString>* held,
	const std::vector<ibQueryLowering::ibQueryOutputColumn>& schema, const std::vector<ibValue>& row,
	ibCompositionLineAttr& attr) const
{
	// THE WALK'S BUFFER, REFILLED WHERE IT STANDS — cleared, never freed, so a line allocates nothing once the first
	// has made its room.
	attr.m_line = ibCompositionAttr();
	attr.m_cells.clear();

	// A COLUMN'S OWN, said over what it already has — the column found among the schema's by the name a person picked
	// it by; kept only for the columns a rule of their own held on.
	const ibCompositionValueOf  valueOf  = ibComposerRowValueOf(schema, row, held);
	const ibCompositionSayField sayField = [&schema, &attr](const ibString& field, const ibCompositionAttr& said) {
		for (size_t i = 0; i < schema.size(); ++i) {
			if (!ibComposerColumnAnswersTo(schema[i], field))
				continue;
			auto own = std::find_if(attr.m_cells.begin(), attr.m_cells.end(),
				[i](const std::pair<size_t, ibCompositionAttr>& cell) { return cell.first == i; });
			if (own == attr.m_cells.end()) {
				attr.m_cells.emplace_back(i, ibCompositionAttr());
				own = std::prev(attr.m_cells.end());
			}
			own->second.Say(said);
		}
	};
	bool any = ibCompositionSayRules(m_rules, valueOf, m_subtreeOf, attr.m_line, sayField);
	const auto nodeRules = node != nullptr ? m_nodes.find(node) : m_nodes.end();
	if (nodeRules != m_nodes.end())
		any = ibCompositionSayRules(nodeRules->second, valueOf, m_subtreeOf, attr.m_line, sayField) || any;
	if (!any)
		return false;

	// …and each column's own over the line's, now the whole line is said — a deeper storey's line never paints over a
	// column's own.
	for (std::pair<size_t, ibCompositionAttr>& cell : attr.m_cells) {
		ibCompositionAttr own = std::move(cell.second);
		cell.second = attr.m_line;
		cell.second.Say(own);
	}

	// …AND A NEGATIVE IT MARKS IS A COLOUR like any the rules say — on the cell whose value is one, asked here, where the
	// line's values are (MarkNegative): a driver draws it as it draws every colour.
	for (size_t i = 0; i < schema.size() && i < row.size(); ++i) {
		if (!attr.AttrOf(i).MarksNegative(row[i]))
			continue;
		auto own = std::find_if(attr.m_cells.begin(), attr.m_cells.end(),
			[i](const std::pair<size_t, ibCompositionAttr>& cell) { return cell.first == i; });
		if (own == attr.m_cells.end()) {
			attr.m_cells.emplace_back(i, attr.m_line);
			own = std::prev(attr.m_cells.end());
		}
		own->second.m_textColour = ibCompositionAttr::NegativeColour();
	}
	return true;
}
