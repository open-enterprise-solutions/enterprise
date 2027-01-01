#include "backend/system/value/composition/valueComposerStructure.h"
#include "backend/compiler/typeCtor.h"

#include "backend/backend_composition.h"   // ibStoredValue / ibStoreValue — a parameter's value, packed as the schema keeps it
#include "backend/backend_exception.h"
#include "backend/query/queryConstructorModel.h"                          // ibQueryParameterTypesOfText — a parameter's type by its place
#include "backend/system/value/composition/valueCompositionSettings.h"   // a rule's appearance, a variant's setting — each a value of its own
#include "backend/system/value/valueArray.h"                              // the fields of a rule, several of them
#include "backend/system/value/valueType.h"                               // ibValueTypeDescription — what a parameter, a field is of
#include "core/query/queryConstructorField.h"                             // ibQueryConstructorField — a field the query gives
#include "core/query/queryParser.h"                                       // ibQueryParser — a resource's text: a field, or a formula
#include "core/stringTokenizer.h"                                         // ibSplit — the fields of a rule, named in a row

#include <algorithm>

// ===========================================================================
//  A report's structure, the fields it shows and its resources — see valueComposerStructure.h.
// ===========================================================================

namespace {

using ibLinePath = ibValueModelSettings::ibLinePath;

// THE CONDITION OF ONE RULE of a conditional appearance, named as a table over a setting has to be (valueComposerSettings.h: "an own
// name for each"): `rule.Filter`.
class ibValueConditionalAppearanceFilter : public ibValueModelFilter {
public:
	ibValueConditionalAppearanceFilter(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder) : ibValueModelFilter(owner, std::move(holder)) {}
};

// What a line of the structure has beside its cells — clear of a column's id, as a tree row's Rows is (valueTree.h).
enum : std::int64_t { ePropColumns = 0x54000010, ePropFilter, ePropAppearance, ePropSettings };

bool IsOutput(const ibLinePath& path) { return path.size() == 1; }
bool IsAxis(const ibLinePath& path) { return path.size() == 2; }
bool IsLevel(const ibLinePath& path) { return path.size() == 3; }

// THE LEVELS OF AN AXIS, and what a line's setting and its shown fields are — const or not as the structure is: one walk
// for a read and a write.
template <class Structure>
auto AxisOf(Structure& structure, const ibLinePath& axis) -> decltype(&structure.front().m_rowGroups)
{
	if (!IsAxis(axis) || axis.front() >= structure.size())
		return nullptr;
	auto& output = structure[axis.front()];
	return axis.back() == 0 ? &output.m_rowGroups : &output.m_columnGroups;
}

template <class Structure>
auto LevelOf(Structure& structure, const ibLinePath& path) -> decltype(structure.front().m_rowGroups.data())
{
	if (!IsLevel(path))
		return nullptr;
	const auto levels = AxisOf(structure, ibLinePath(path.begin(), path.end() - 1));
	return levels != nullptr && path.back() < levels->size() ? &(*levels)[path.back()] : nullptr;
}

template <class Structure>
auto OutputOf(Structure& structure, const ibLinePath& path) -> decltype(structure.data())
{
	return IsOutput(path) && path.front() < structure.size() ? &structure[path.front()] : nullptr;
}

template <class Structure>
auto SettingsOf(Structure& structure, const ibLinePath& path) -> decltype(&structure.front().m_settings)
{
	if (const auto output = OutputOf(structure, path))
		return &output->m_settings;
	const auto level = LevelOf(structure, path);
	return level != nullptr ? &level->m_settings : nullptr;
}

template <class Structure>
auto SelectedOf(Structure& structure, const ibLinePath& path) -> decltype(&structure.front().m_selected)
{
	if (const auto output = OutputOf(structure, path))
		return &output->m_selected;
	const auto level = LevelOf(structure, path);
	return level != nullptr ? &level->m_selected : nullptr;
}

// THE FIELDS UNDER `parent` — the setting's own at the top, a group's under it.
template <class Selected>
auto FieldsUnder(Selected* fields, const ibLinePath& parent) -> Selected*
{
	for (const size_t index : parent) {
		if (fields == nullptr || index >= fields->size() || !(*fields)[index].IsGroup())
			return nullptr;
		fields = &(*fields)[index].m_children;
	}
	return fields;
}

} // namespace

//////////////////////////////////////////////////////////////////////
//               the setting of one node                            //
//////////////////////////////////////////////////////////////////////

// A NODE'S SETTING — found by the node's place in the structure in force, and followed as the ones before it come and go: a part of
// it held by a script speaks of the same node.
class ibValueModelStructure::ibNodeHolder : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_structure->GetSettingsComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override {
		const ibSettingsDescription* const settings = m_structure->GetSettingsDesc();
		return settings != nullptr && m_structure->FollowLine(m_place) ? SettingsOf(settings->m_structure, m_place.m_path) : nullptr;
	}
	virtual ibSettingsDescription* UserSettings() override {
		ibSettingsDescription* const settings = GetSettingsDesc() != nullptr ? m_structure->UserSettings() : nullptr;
		return settings != nullptr ? SettingsOf(settings->m_structure, m_place.m_path) : nullptr;
	}
	// …and the fields a node shows stand beside its setting, not in it.
	virtual const std::vector<ibSelectedFieldDescription>* GetSelectedDesc() const override {
		return GetSettingsDesc() != nullptr ? SelectedOf(m_structure->GetSettingsDesc()->m_structure, m_place.m_path) : nullptr;
	}
	virtual std::vector<ibSelectedFieldDescription>* UserSelected() override {
		return GetSettingsDesc() != nullptr ? SelectedOf(m_structure->UserSettings()->m_structure, m_place.m_path) : nullptr;
	}
	virtual void RefetchAll() override { m_structure->RefetchOwner(); }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_structure->GetSourceGuid(); }

	ibNodeHolder(ibValueModelStructure* structure, const ibLinePlace& place) : m_structure(structure), m_place(place) {}

private:

	ibValueModelStructure* m_structure;   // held by the setting, whose owner it is (ibValueHoldingOwner)
	mutable ibLinePlace m_place;
};

// THE SAME SETTING ONE STOREY DOWN: what is under the node is the Structure of it. The parameters are the report's, not a node's, and
// what a node groups by is a grouping's alone.
class ibValueModelStructure::ibValueNodeSettings : public ibValueCompositionSettings {
public:

	virtual bool HasPart(Part part) const override {
		return part != eParameters && (part != eGrouping || !IsOutput(m_place.m_path) || m_place.m_path.front() == s_noLine);   // …a hint's: a grouping's
	}
	virtual ibValue GetPart(Part part) override {
		if (part != eStructure)
			return ibValueCompositionSettings::GetPart(part);
		if (!m_structure->FollowLine(m_place))
			ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
		ibLinePlace under = m_place;
		const ibSettingsDescription* const settings = m_structure->GetSettingsDesc();
		if (const ibOutputDescription* const output = settings != nullptr ? OutputOf(settings->m_structure, m_place.m_path) : nullptr) {
			if (output->m_kind == ibCompositionOutputKind::Table)
				ibBackendRuntimeException::Error(_("A table groups down and across: what stands in it is added to its Rows and its Columns"));
			under.m_path.push_back(eAxisRows);
		}
		return ibValue(new ibValueModelSettingsRows(m_structure, under));
	}

	ibValueNodeSettings(ibValueModelStructure* structure, const ibLinePlace& place)
		: ibValueCompositionSettings(structure, std::make_shared<ibNodeHolder>(structure, place)),
		  m_structure(structure), m_place(place) {}

private:

	ibValueModelStructure* m_structure;   // its owner
	mutable ibLinePlace m_place;
};

//////////////////////////////////////////////////////////////////////
//               the structure                                      //
//////////////////////////////////////////////////////////////////////

ibValueModelStructure::ibValueModelStructure(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eKind, ibT("Kind"), _("Kind"),
			ibTypeDescription(g_enumCompositionNodeKindCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_valueStringCLSID)) }))
{
}

// Under a grouping stands the next one of its axis: a step into it is a step along the row they are kept in.
ibLinePath ibValueModelStructure::NormalizePath(const ibLinePath& path) const
{
	if (path.size() <= 3 || std::any_of(path.begin() + 3, path.end(), [](size_t step) { return step != 0; }))
		return path;   // …a second one under a grouping stands nowhere
	return { path[0], path[1], path[2] + (path.size() - 3) };
}

std::vector<ibLinePath> ibValueModelStructure::GetLevelsUnder(const ibLinePath& path) const
{
	return IsOutput(path) ? std::vector<ibLinePath>{ { path.front(), eAxisRows }, { path.front(), eAxisColumns } }
		: std::vector<ibLinePath>{ NormalizePath(path) };
}

void ibValueModelStructure::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 3, ibT("Add(kind : CompositionNodeKind, field = \"\" : string, groupKind = Elements : GroupKind)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelStructure::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	if (paParams[0]->GetClassType() != g_enumCompositionNodeKindCLSID)
		ibBackendRuntimeException::Error(_("What to add is said by CompositionNodeKind, not by %s"), paParams[0]->GetClassName());
	const ibCompositionNodeKind kind = paParams[0]->ConvertToEnumValue<ibCompositionNodeKind>();
	const ibString field = FieldPathOf(*paParams[1]);
	const bool isTop = level.empty();
	if (kind == ibCompositionNodeKind_Table && (!isTop || !field.IsEmpty()))
		ibBackendRuntimeException::Error(_("A table stands at the top of a structure, and groups by its Rows and its Columns"));
	if (kind == ibCompositionNodeKind_DetailRecords && !field.IsEmpty())
		ibBackendRuntimeException::Error(_("The detail records are grouped by nothing"));
	if (kind == ibCompositionNodeKind_Grouping && !isTop && field.IsEmpty())
		ibBackendRuntimeException::Error(_("A grouping is said by the field it groups by"));
	if (!isTop && GetLineCount(level) > 0)
		ibBackendRuntimeException::Error(_("Under a grouping stands one: a second beside it is another node at the top of the structure"));

	const ibQueryDimUnfold groupKind = paParams[2]->GetType() != ibValueTypes::TYPE_EMPTY
		? paParams[2]->ConvertToEnumValue<ibQueryDimUnfold>() : ibQueryDimUnfold::Elements;

	// ONE NODE, SAID WHOLE: whoever shows the setting reads it once.
	ibLinePath place;
	{
		const ibWriteScope whole(*this);
		place = AppendLine(level);
		if (isTop) {
			UserSettings()->m_structure[place.back()].m_kind = kind == ibCompositionNodeKind_Table
				? ibCompositionOutputKind::Table : ibCompositionOutputKind::Grouping;
			if (kind == ibCompositionNodeKind_DetailRecords || !field.IsEmpty())
				place = AppendLine({ place.back(), eAxisRows });
		}
		if (ibLevelDescription* const added = LevelOf(UserSettings()->m_structure, place)) {
			// WHAT IT GROUPS BY IS ITS GROUPING (ibLevelDescription); a level that groups by nothing is the detail records.
			if (field.IsEmpty())
				added->m_kind = ibCompositionLevelKind::Details;
			else
				added->m_settings.m_group.Append(field, groupKind);
		}
	}
	RefetchOwner();
	result = GetRowAt(GetLineItem(place));
	return true;
}

void ibValueModelStructure::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);   // …its Rows
	helper.AppendProp(ibT("Columns"), true, false, ePropColumns);
	helper.AppendProp(ibT("Settings"), true, false, ePropSettings);
}

bool ibValueModelStructure::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop == ePropSettings) {
		result = new ibValueNodeSettings(this, place);
		return true;
	}
	if (prop != ePropRows && prop != ePropColumns)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	// No setting behind it - a line an editor only asks what it would have: of one not there any more the line itself is refused before.
	const ibSettingsDescription* const settings = GetSettingsDesc();
	const ibOutputDescription* const output = settings != nullptr ? OutputOf(settings->m_structure, place.m_path) : nullptr;
	if (settings != nullptr && (output == nullptr || output->m_kind != ibCompositionOutputKind::Table))
		ibBackendRuntimeException::Error(_("Only a table has Rows and Columns: what stands under a grouping is the Structure of its Settings"));
	ibLinePlace axis = place;
	axis.m_path.push_back(prop == ePropRows ? eAxisRows : eAxisColumns);
	result = new ibValueModelSettingsRows(this, axis);
	return true;
}

size_t ibValueModelStructure::GetLineCount(const ibLinePath& parent) const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	if (settings == nullptr || IsOutput(parent))
		return 0;
	if (parent.empty())
		return settings->m_structure.size();
	const ibLinePath level = NormalizePath(parent);
	const auto levels = level.size() >= 2 ? AxisOf(settings->m_structure, ibLinePath(level.begin(), level.begin() + 2)) : nullptr;
	const size_t next = IsLevel(level) ? level.back() + 1 : 0;
	return levels != nullptr && (IsAxis(level) || IsLevel(level)) && next < levels->size() ? 1 : 0;
}

bool ibValueModelStructure::ReadLine(const ibLinePath& at, ibRowMetaValues& cells, bool& container) const
{
	const ibLinePath path = NormalizePath(at);
	const ibSettingsDescription* const settings = GetSettingsDesc();
	if (settings == nullptr)
		return false;
	container = false;
	const auto say = [&cells](bool use, ibCompositionNodeKind kind, const ibString& name, const ibString& field) {
		cells.insert_or_assign(eUse, ibValue(use));
		cells.insert_or_assign(eKind, ibValue::CreateEnumObject<ibValueEnumCompositionNodeKind>(kind));
		cells.insert_or_assign(eName, ibValue(name));
		cells.insert_or_assign(eField, ibValue(field));
		return true;
	};
	if (const ibOutputDescription* const output = OutputOf(settings->m_structure, path))
		return say(output->m_use, output->m_kind == ibCompositionOutputKind::Table ? ibCompositionNodeKind_Table : ibCompositionNodeKind_Grouping,
			output->m_name, ibString());
	const ibLevelDescription* const level = LevelOf(settings->m_structure, path);
	if (level == nullptr)
		return false;
	// What a grouping groups by — several fields in a row, where one level is made of them.
	ibString field;
	for (const ibGroupLineDescription& line : level->m_settings.m_group.m_lines)
		field += (field.IsEmpty() ? ibString() : ibString(ibT(", "))) + line.m_path;
	return say(level->m_use, level->IsDetailRecords() ? ibCompositionNodeKind_DetailRecords : ibCompositionNodeKind_Grouping, ibString(), field);
}

bool ibValueModelStructure::WriteLine(const ibLinePath& at, ibModelId col, const ibValue& value)
{
	const ibLinePath path = NormalizePath(at);
	std::vector<ibOutputDescription>& structure = UserSettings()->m_structure;
	ibOutputDescription* const output = OutputOf(structure, path);
	ibLevelDescription* const level = LevelOf(structure, path);
	if (output == nullptr && level == nullptr)
		return false;
	switch (col) {
	case eUse:
		(output != nullptr ? output->m_use : level->m_use) = value.GetBoolean();
		return true;
	case eName:
		if (output == nullptr)
			return false;   // a name is an output's: a grouping is called by its field
		output->m_name = value.GetString();
		return true;
	case eField:
		if (level == nullptr || level->m_settings.m_group.m_lines.size() != 1 || value.IsEmpty())
			return false;   // …several fields are said by the Grouping of its Settings
		level->m_settings.m_group.m_lines.front().m_path = FieldPathOf(value);
		return true;
	}
	return false;   // what a node is was said as it was added
}

bool ibValueModelStructure::DoInsertLine(const ibLinePath& path)
{
	std::vector<ibOutputDescription>& structure = UserSettings()->m_structure;
	if (IsOutput(path))
		return InsertAt(&structure, path.back());
	return IsLevel(path) && InsertAt(AxisOf(structure, ibLinePath(path.begin(), path.end() - 1)), path.back());
}

bool ibValueModelStructure::DoDeleteLine(const ibLinePath& path)
{
	std::vector<ibOutputDescription>& structure = UserSettings()->m_structure;
	if (IsOutput(path))
		return EraseAt(&structure, path.back());
	const auto levels = IsLevel(path) ? AxisOf(structure, ibLinePath(path.begin(), path.end() - 1)) : nullptr;
	if (levels == nullptr || path.back() >= levels->size())
		return false;
	levels->erase(levels->begin() + path.back(), levels->end());
	return true;
}

bool ibValueModelStructure::DoMoveLine(const ibLinePath& path, size_t to)
{
	return IsOutput(path) && MoveAt(&UserSettings()->m_structure, path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               the fields shown                                   //
//////////////////////////////////////////////////////////////////////

ibValueModelSelectedFields::ibValueModelSelectedFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_compositionFieldCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTitle, ibT("Title"), _("Title"),
			ibTypeDescription(g_valueStringCLSID)) }))
{
}

void ibValueModelSelectedFields::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 1, ibT("Add(field : string)"), eMethodAdd, ibNOT_FOUND);
	helper.AppendFunc(ibT("AddAuto"), 0, ibT("AddAuto()"), eMethodPart, ibNOT_FOUND);
	helper.AppendFunc(ibT("AddGroup"), 1, ibT("AddGroup(title = \"\" : string)"), eMethodPart + 1, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

void ibValueModelSelectedFields::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Kind"), true, false, static_cast<std::int64_t>(ePropKind));
}

bool ibValueModelSelectedFields::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop != ePropKind)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	const auto fields = FieldsUnder(m_holder->GetSelectedDesc(), ibLinePath(place.m_path.begin(), place.m_path.end() - 1));
	const ibSelectedFieldDescription* const line = fields != nullptr && place.m_path.back() < fields->size() ? &(*fields)[place.m_path.back()] : nullptr;
	result = ibValue::CreateEnumObject<ibValueEnumSelectedFieldKind>(line != nullptr && line->IsGroup() ? ibSelectedFieldKind_Group
		: line != nullptr && line->IsAuto() ? ibSelectedFieldKind_Auto : ibSelectedFieldKind_Field);
	return true;
}

bool ibValueModelSelectedFields::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd && method != eMethodPart && method != eMethodPart + 1)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	const ibLinePath place = AppendLine(level);
	ibSelectedFieldDescription& added = (*FieldsUnder(m_holder->UserSelected(), level))[place.back()];
	if (method == eMethodAdd)
		added = ibSelectedFieldDescription::Field(FieldPathOf(*paParams[0]));
	else if (method == eMethodPart)
		added = ibSelectedFieldDescription::Auto();
	else
		added = ibSelectedFieldDescription::Group(paParams[0]->GetString(), ibColumnGroupVertical);
	result = GetRowAt(GetLineItem(place));
	return true;
}

size_t ibValueModelSelectedFields::GetLineCount(const ibLinePath& parent) const
{
	const auto fields = FieldsUnder(m_holder->GetSelectedDesc(), parent);
	return fields != nullptr ? fields->size() : 0;
}

bool ibValueModelSelectedFields::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const auto fields = path.empty() ? nullptr : FieldsUnder(m_holder->GetSelectedDesc(), ibLinePath(path.begin(), path.end() - 1));
	if (fields == nullptr || path.back() >= fields->size())
		return false;
	const ibSelectedFieldDescription& line = (*fields)[path.back()];
	container = line.IsGroup();
	cells.insert_or_assign(eUse, ibValue(line.m_use));
	cells.insert_or_assign(eField, container || line.IsAuto() ? ibValue() : FieldValueOf(line.m_path));
	cells.insert_or_assign(eTitle, ibValue(line.m_title));
	return true;
}

bool ibValueModelSelectedFields::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	const auto fields = path.empty() ? nullptr : FieldsUnder(m_holder->UserSelected(), ibLinePath(path.begin(), path.end() - 1));
	if (fields == nullptr || path.back() >= fields->size())
		return false;
	ibSelectedFieldDescription& line = (*fields)[path.back()];
	switch (col) {
	case eUse:
		line.m_use = value.GetBoolean();
		return true;
	case eField:
		if (line.IsAuto() || line.IsGroup())
			return false;
		line.m_path = FieldPathOf(value);
		return true;
	case eTitle:
		// A title is a group's; a field is called as the schema calls it.
		if (!line.IsGroup())
			return false;
		line.m_title = value.GetString();
		return true;
	}
	return false;
}

bool ibValueModelSelectedFields::DoInsertLine(const ibLinePath& path)
{
	return InsertAt(FieldsUnder(m_holder->UserSelected(), ibLinePath(path.begin(), path.end() - 1)), path.back());
}

bool ibValueModelSelectedFields::DoDeleteLine(const ibLinePath& path)
{
	return EraseAt(FieldsUnder(m_holder->UserSelected(), ibLinePath(path.begin(), path.end() - 1)), path.back());
}

bool ibValueModelSelectedFields::DoMoveLine(const ibLinePath& path, size_t to)
{
	return MoveAt(FieldsUnder(m_holder->UserSelected(), ibLinePath(path.begin(), path.end() - 1)), path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               the resources                                      //
//////////////////////////////////////////////////////////////////////

namespace {

// THE FUNCTION OF A RESOURCE, as the query writes it and as a script names it; none — the text of the resource is a formula.
bool FunctionOf(const ibValue& value, ibString& function)
{
	if (!value.IsEmpty() && value.GetClassType() != g_enumAggregateKindCLSID)
		return false;
	function = value.IsEmpty() ? ibString() : ibQueryKeywordText(value.ConvertToEnumValue<ibQueryKeyword>());
	return true;
}

// A FIELD ALONE, as the query reads the text — and no formula over folds, which says its functions itself.
bool IsField(const ibString& text)
{
	try {
		return ibQueryParser().ParseExpression(text)->m_kind == ibQueryAstExprKind::Column;
	}
	catch (const ibCoreException&) {
		return false;   // …one the query does not read as an expression: a figure of TOTALS, or a mistake, told of below
	}
}

ibValue FunctionValue(const ibString& function)
{
	const ibQueryKeyword fold = ibFindQueryKeyword(function.Upper());
	return ibIsAggregateKeyword(fold) ? ibValue::CreateEnumObject<ibValueEnumAggregateKind>(fold) : ibValue();
}

} // namespace

ibValueModelResources::ibValueModelResources(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
	: ibValueModelSchemaTable(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_compositionFieldCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eFunction, ibT("Function"), _("Function"),
			ibTypeDescription(g_enumAggregateKindCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eOver, ibT("Over"), _("Over"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTitle, ibT("Title"), _("Title"),
			ibTypeDescription(g_valueStringCLSID)) }), composition)
{
}

void ibValueModelResources::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 4, ibT("Add(field : string, function = Sum : AggregateKind, name = \"\" : string, over = \"\" : string)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelResources::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	ibResourceDescription said;
	said.m_path  = FieldPathOf(*paParams[0]);
	if (!FunctionOf(*paParams[1], said.m_func))
		ibBackendRuntimeException::Error(_("How a resource folds is said by AggregateKind, not by %s"), paParams[1]->GetClassName());
	said.m_alias = paParams[2]->GetString();
	said.m_scope = paParams[3]->GetString();
	// A field alone is summed; a formula says its folds itself (`SUM(Profit) / SUM(Amount)`) — and one the query would not take is
	// refused here, in the query's words, where it is written.
	if (said.m_func.IsEmpty()) {
		if (IsField(said.m_path))
			said.m_func = ibQueryKeywordText(ibQueryKeyword::Sum);
		else
			ibQueryParser().ParseTotalsFigure(said.m_path);
	}
	// ONE FIGURE A NAME: said again it is that resource, as report_resource has it — two answering to one name cannot both be read.
	std::vector<ibResourceDescription>& resources = m_composition.GetCompositionDesc().m_resources;
	const auto standing = std::find_if(resources.begin(), resources.end(),
		[&said](const ibResourceDescription& resource) { return resource.AnswersTo().IsSameAs(said.AnswersTo(), false); });
	const ibLinePath place = standing != resources.end()
		? ibLinePath{ static_cast<size_t>(standing - resources.begin()) } : AppendLine(level);
	resources[place.back()] = said;
	RefetchOwner();
	result = GetRowAt(GetLineItem(place));
	return true;
}

void ibValueModelResources::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Appearance"), true, false, ePropAppearance);
}

bool ibValueModelResources::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	const std::vector<ibResourceDescription>& resources = m_composition.GetCompositionDesc().m_resources;
	if (prop != ePropAppearance)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	result = GetFieldAppearance(place.m_path.back() < resources.size() ? resources[place.m_path.back()].AnswersTo() : ibString());
	return true;
}

size_t ibValueModelResources::GetLineCount(const ibLinePath& parent) const
{
	return parent.empty() ? m_composition.GetCompositionDesc().m_resources.size() : 0;
}

bool ibValueModelResources::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const std::vector<ibResourceDescription>& resources = m_composition.GetCompositionDesc().m_resources;
	if (path.size() != 1 || path.back() >= resources.size())
		return false;
	container = false;
	cells.insert_or_assign(eField, FieldValueOf(resources[path.back()].m_path));
	cells.insert_or_assign(eFunction, FunctionValue(resources[path.back()].m_func));
	cells.insert_or_assign(eName, ibValue(resources[path.back()].AnswersTo()));
	cells.insert_or_assign(eOver, ibValue(resources[path.back()].m_scope));
	// What heads it, as the report prints it: the title is the FIELD'S (ibResourceDescription), and this is its line's door to it.
	const std::vector<ibSelectDescription>& selects = m_composition.GetCompositionDesc().m_selects;
	const ibString& heading = ibTitlePathOf(selects, resources[path.back()]);
	cells.insert_or_assign(eTitle, ibValue(ibTitleForPath(selects, heading, GetSettingsComposer().SourceCaptionOf(heading))));
	return true;
}

bool ibValueModelResources::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	std::vector<ibResourceDescription>& resources = m_composition.GetCompositionDesc().m_resources;
	if (path.size() != 1 || path.back() >= resources.size())
		return false;
	switch (col) {
	case eField:
		resources[path.back()].m_path = FieldPathOf(value);
		return true;
	case eFunction:
		return FunctionOf(value, resources[path.back()].m_func);
	case eName:
		resources[path.back()].m_alias = value.GetString();
		return true;
	case eOver:
		resources[path.back()].m_scope = value.GetString();
		return true;
	case eTitle:
		if (ibFieldDescription* const said = ibFieldEntryForPath(m_composition.GetCompositionDesc().m_selects, resources[path.back()].AnswersTo())) {
			said->SayTitle(value.GetString());
			return true;
		}
		return false;   // a formula with no name has nothing to be titled by
	}
	return false;
}

bool ibValueModelResources::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&m_composition.GetCompositionDesc().m_resources, path.back());
}

bool ibValueModelResources::DoDeleteLine(const ibLinePath& path)
{
	return path.size() == 1 && EraseAt(&m_composition.GetCompositionDesc().m_resources, path.back());
}

bool ibValueModelResources::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&m_composition.GetCompositionDesc().m_resources, path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               the parameters                                     //
//////////////////////////////////////////////////////////////////////

ibValueModelParameters::ibValueModelParameters(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
	: ibValueModelSchemaTable(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTitle, ibT("Title"), _("Title"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eValue, ibT("Value"), _("Value"),
			ibTypeDescription()),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eExpression, ibT("Expression"), _("Expression"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eForUser, ibT("ForUser"), _("For the user"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eType, ibT("Type"), _("Type"),
			ibTypeDescription(g_valueTypeDescriptionCLSID)) }), composition)
{
}

void ibValueModelParameters::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(name : string, value)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelParameters::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	// One name, one parameter: the one the query names already takes the value.
	const ibString name = paParams[0]->GetString();
	std::vector<ibParameterDescription>& parameters = m_composition.GetCompositionDesc().m_parameters;
	const auto standing = std::find_if(parameters.begin(), parameters.end(),
		[&name](const ibParameterDescription& parameter) { return parameter.m_name.IsSameAs(name, false); });
	const ibLinePath place = standing != parameters.end()
		? ibLinePath{ static_cast<size_t>(standing - parameters.begin()) } : AppendLine(level);
	if (standing == parameters.end())
		parameters[place.back()].m_name = name;
	ibStoreValue(parameters[place.back()].m_value, *paParams[1]);
	result = GetRowAt(GetLineItem(place));
	return true;
}

size_t ibValueModelParameters::GetLineCount(const ibLinePath& parent) const
{
	return parent.empty() ? m_composition.GetCompositionDesc().m_parameters.size() : 0;
}

bool ibValueModelParameters::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const std::vector<ibParameterDescription>& parameters = m_composition.GetCompositionDesc().m_parameters;
	if (path.size() != 1 || path.back() >= parameters.size())
		return false;
	const ibParameterDescription& parameter = parameters[path.back()];
	container = false;
	cells.insert_or_assign(eName, ibValue(parameter.m_name));
	cells.insert_or_assign(eTitle, ibValue(parameter.m_title));
	cells.insert_or_assign(eValue, ibStoredValue(parameter.m_value, GetSourceMetaData()));
	cells.insert_or_assign(eExpression, ibValue(parameter.m_expression));
	cells.insert_or_assign(eForUser, ibValue(parameter.m_userSettable));
	// What was declared, else what its place in the query says.
	cells.insert_or_assign(eType, ibValue(new ibValueTypeDescription(ibParameterTypeOf(parameter,
		ibQueryParameterTypesOfText(m_composition.GetCompositionDesc().m_query, GetSourceMetaData())))));
	return true;
}

bool ibValueModelParameters::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	std::vector<ibParameterDescription>& parameters = m_composition.GetCompositionDesc().m_parameters;
	if (path.size() != 1 || path.back() >= parameters.size())
		return false;
	ibParameterDescription& parameter = parameters[path.back()];
	switch (col) {
	case eName:
		if (parameter.m_fromQuery)
			return false;   // it is called as the query calls it
		parameter.m_name = value.GetString();
		return true;
	case eTitle:
		parameter.m_title = value.GetString();
		return true;
	case eValue:
		ibStoreValue(parameter.m_value, value);
		return true;
	case eExpression:
		parameter.m_expression = value.GetString();
		return true;
	case eForUser:
		parameter.m_userSettable = value.GetBoolean();
		return true;
	case eType: {
		ibValueTypeDescription* type = nullptr;
		if (!value.IsEmpty() && (!value.ConvertToValue(type) || type == nullptr))
			return false;
		parameter.m_type = type != nullptr ? type->m_typeDesc : ibTypeDescription();
		return true;
	}
	}
	return false;
}

bool ibValueModelParameters::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&m_composition.GetCompositionDesc().m_parameters, path.back());
}

// …one the query names stays while it names it (ibSyncParameters).
bool ibValueModelParameters::DoDeleteLine(const ibLinePath& path)
{
	std::vector<ibParameterDescription>& parameters = m_composition.GetCompositionDesc().m_parameters;
	return path.size() == 1 && path.back() < parameters.size() && !parameters[path.back()].m_fromQuery
		&& EraseAt(&parameters, path.back());
}

bool ibValueModelParameters::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&m_composition.GetCompositionDesc().m_parameters, path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               the values given to them                           //
//////////////////////////////////////////////////////////////////////

ibValueModelParameterValues::ibValueModelParameterValues(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eValue, ibT("Value"), _("Value"),
			ibTypeDescription()) }))
{
}

void ibValueModelParameterValues::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(name : string, value)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelParameterValues::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);
	result = GetRowAt(GetLineItem(SetParameter(paParams[0]->GetString(), *paParams[1])));
	return true;
}

ibLinePath ibValueModelParameterValues::SetParameter(const ibString& name, const ibValue& value)
{
	const auto named = [&name](const ibParameterDescription& parameter) { return parameter.m_name.IsSameAs(name, false); };
	const ibParameterDescription* declared = nullptr;
	if (const ibCompositionDescription* const schema = m_holder->GetSchemaDesc()) {
		const auto found = std::find_if(schema->m_parameters.begin(), schema->m_parameters.end(), named);
		if (found == schema->m_parameters.end()) {
			ibString known;
			for (const ibParameterDescription& parameter : schema->m_parameters)
				known += (known.IsEmpty() ? ibString() : ibString(ibT(", "))) + parameter.m_name;
			ibBackendRuntimeException::Error(_("The report has no parameter '%s'; it has: %s"), name, known);
		}
		if (!found->m_expression.IsEmpty())
			ibBackendRuntimeException::Error(_("The report works its parameter '%s' out itself: %s"), found->m_name, found->m_expression);
		declared = &*found;
	}

	// One name, one value: given again, it is that one.
	std::vector<ibParameterDescription>& given = UserSettings()->m_parameters;
	const auto standing = std::find_if(given.begin(), given.end(), named);
	const bool added = standing == given.end();
	const ibLinePath place = added ? AppendLine(ibLinePath()) : ibLinePath{ static_cast<size_t>(standing - given.begin()) };
	ibParameterDescription& line = given[place.back()];
	if (added) {
		if (declared != nullptr)
			line = *declared;
		line.m_name = declared != nullptr ? declared->m_name : name;
	}
	ibStoreValue(line.m_value, value);
	RefetchOwner();
	return place;
}

size_t ibValueModelParameterValues::GetLineCount(const ibLinePath& parent) const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return parent.empty() && settings != nullptr ? settings->m_parameters.size() : 0;
}

bool ibValueModelParameterValues::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	const ibParameterDescription& given = GetSettingsDesc()->m_parameters[path.back()];
	container = false;
	cells.insert_or_assign(eName, ibValue(given.m_name));
	cells.insert_or_assign(eValue, ibStoredValue(given.m_value, GetSourceMetaData()));
	return true;
}

bool ibValueModelParameterValues::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()) || col != eValue)
		return false;   // whose value it is was said as it was given
	ibStoreValue(UserSettings()->m_parameters[path.back()].m_value, value);
	return true;
}

bool ibValueModelParameterValues::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&UserSettings()->m_parameters, path.back());
}

bool ibValueModelParameterValues::DoDeleteLine(const ibLinePath& path)
{
	return path.size() == 1 && EraseAt(&UserSettings()->m_parameters, path.back());
}

bool ibValueModelParameterValues::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&UserSettings()->m_parameters, path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               what stands out                                    //
//////////////////////////////////////////////////////////////////////

// THE CONDITION OF ONE RULE — found by the rule's place, and followed as the ones before it come and go.
class ibValueModelConditionalAppearance::ibRuleSettings : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_rules->GetSettingsComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return m_rules->GetSettingsDesc(); }
	virtual ibSettingsDescription* UserSettings() override { return m_rules->UserSettings(); }
	virtual const ibFilterDescription* GetFilterDesc() const override {
		const ibConditionalAppearanceRuleDescription* const rule = GetRule();
		return rule != nullptr ? &rule->m_condition : nullptr;
	}
	virtual ibFilterDescription* UserFilter() override {
		ibConditionalAppearanceRuleDescription* const rule = UserRule();
		return rule != nullptr ? &rule->m_condition : nullptr;
	}
	virtual void RefetchAll() override { m_rules->RefetchOwner(); }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_rules->GetSourceGuid(); }

	const ibConditionalAppearanceRuleDescription* GetRule() const {
		const ibSettingsDescription* const settings = m_rules->GetSettingsDesc();
		return settings != nullptr && m_rules->FollowLine(m_place) && m_place.m_path.back() < settings->m_conditionalAppearance.m_rules.size()
			? &settings->m_conditionalAppearance.m_rules[m_place.m_path.back()] : nullptr;
	}
	ibConditionalAppearanceRuleDescription* UserRule() {
		return GetRule() != nullptr ? &m_rules->UserSettings()->m_conditionalAppearance.m_rules[m_place.m_path.back()] : nullptr;
	}

	ibRuleSettings(ibValueModelConditionalAppearance* rules, const ibLinePlace& place) : m_rules(rules), m_place(place) {}

private:

	ibValueModelConditionalAppearance* m_rules;   // held by the part, whose owner it is (ibValueHoldingOwner)
	mutable ibLinePlace m_place;
};

// …AND WHAT IT DRAWS A CELL WITH.
class ibValueModelConditionalAppearance::ibRuleAppearance : public ibParameterSetHolder<ibAppearanceParameter> {
public:

	virtual const ibValues* GetValues() const override {
		const ibConditionalAppearanceRuleDescription* const rule = m_rule.GetRule();
		return rule != nullptr ? &rule->m_appearance : nullptr;
	}
	virtual ibValues* UserValues() override {
		ibConditionalAppearanceRuleDescription* const rule = m_rule.UserRule();
		return rule != nullptr ? &rule->m_appearance : nullptr;
	}
	virtual void RefetchAll() override { m_rule.RefetchAll(); }

	ibRuleAppearance(ibValueModelConditionalAppearance* rules, const ibLinePlace& place) : m_rule(rules, place) {}

private:

	ibRuleSettings m_rule;
};

ibValueModelConditionalAppearance::ibValueModelConditionalAppearance(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eFields, ibT("Fields"), _("Fields"),
			ibTypeDescription(g_valueStringCLSID)) }))
{
}

void ibValueModelConditionalAppearance::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 1, ibT("Add(fields = \"\" : string | Array)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelConditionalAppearance::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	result = GetRowAt(GetLineItem(AppendLine(level, { eFields }, paParams)));
	return true;
}

void ibValueModelConditionalAppearance::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Filter"), true, false, ePropFilter);
	helper.AppendProp(ibT("Appearance"), true, false, ePropAppearance);
}

bool ibValueModelConditionalAppearance::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop == ePropFilter) {
		result = new ibValueConditionalAppearanceFilter(this, std::make_unique<ibRuleSettings>(this, place));
		return true;
	}
	if (prop != ePropAppearance)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	result = new ibValueCompositionAppearance(this, std::make_unique<ibRuleAppearance>(this, place));
	return true;
}

size_t ibValueModelConditionalAppearance::GetLineCount(const ibLinePath& parent) const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return parent.empty() && settings != nullptr ? settings->m_conditionalAppearance.m_rules.size() : 0;
}

bool ibValueModelConditionalAppearance::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	const ibConditionalAppearanceRuleDescription& rule = GetSettingsDesc()->m_conditionalAppearance.m_rules[path.back()];
	container = false;
	cells.insert_or_assign(eUse, ibValue(rule.m_use));
	cells.insert_or_assign(eFields, ibValue(ibJoin(rule.m_fields, ibT(','), 0)));
	return true;
}

bool ibValueModelConditionalAppearance::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	ibConditionalAppearanceRuleDescription& rule = UserSettings()->m_conditionalAppearance.m_rules[path.back()];
	if (col == eUse) {
		rule.m_use = value.GetBoolean();
		return true;
	}
	if (col != eFields)
		return false;
	std::vector<ibString> fields;
	ibValueArray* several = nullptr;
	if (value.ConvertToValue(several) && several != nullptr)
		for (const ibValue& field : several->Values())
			fields.push_back(FieldPathOf(field));
	else
		for (const ibString& field : ibSplit(FieldPathOf(value), ibT(','), ibT('\0')))
			fields.push_back(field.Strip(ibString::both));
	fields.erase(std::remove_if(fields.begin(), fields.end(), [](const ibString& field) { return field.IsEmpty(); }), fields.end());
	rule.m_fields = fields;
	return true;
}

bool ibValueModelConditionalAppearance::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&UserSettings()->m_conditionalAppearance.m_rules, path.back());
}

bool ibValueModelConditionalAppearance::DoDeleteLine(const ibLinePath& path)
{
	return path.size() == 1 && EraseAt(&UserSettings()->m_conditionalAppearance.m_rules, path.back());
}

bool ibValueModelConditionalAppearance::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&UserSettings()->m_conditionalAppearance.m_rules, path.back(), to);
}

//////////////////////////////////////////////////////////////////////
//               the fields the query gives                         //
//////////////////////////////////////////////////////////////////////

ibValueModelFields::ibValueModelFields(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition, const ibDataDBComposer& composer)
	: ibValueModelSchemaTable(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTitle, ibT("Title"), _("Title"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eType, ibT("Type"), _("Type"),
			ibTypeDescription(g_valueTypeDescriptionCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eRole, ibT("Role"), _("Role"),
			ibTypeDescription(g_enumBalanceRoleCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(ePeriodNumber, ibT("PeriodNumber"), _("Period number"),
			ibTypeDescription(g_valueNumberCLSID)) }), composition),
	m_composer(composer)
{
}

const ibQueryConstructorField* ibValueModelFields::GetField(const ibLinePath& path) const
{
	const auto fields = m_composer.GetSourceFields();
	return fields != nullptr && path.size() == 1 && path.back() < fields->size() ? &(*fields)[path.back()] : nullptr;
}

size_t ibValueModelFields::GetLineCount(const ibLinePath& parent) const
{
	const auto fields = m_composer.GetSourceFields();
	return parent.empty() && fields != nullptr ? fields->size() : 0;
}

bool ibValueModelFields::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const ibQueryConstructorField* const field = GetField(path);
	if (field == nullptr)
		return false;
	container = false;
	const std::vector<ibSelectDescription>& selects = m_composition.GetCompositionDesc().m_selects;
	const ibSelectDescription* const select = ibSelectOfPath(selects, field->m_name);
	const ibFieldDescription* const said = select != nullptr ? select->Find(ibNameFromPath(field->m_name)) : nullptr;
	cells.insert_or_assign(eName, ibValue(field->m_name));
	cells.insert_or_assign(eTitle, ibValue(ibTitleForPath(selects, field->m_name, field->m_caption)));
	cells.insert_or_assign(eType, ibValue(new ibValueTypeDescription(field->m_type)));
	cells.insert_or_assign(eRole, ibValue::CreateEnumObject<ibValueEnumBalanceRole>(ibRoleForPath(selects, field->m_name, field->m_balanceRole)));
	cells.insert_or_assign(ePeriodNumber, ibValue(said != nullptr && said->m_useRole ? said->m_periodRank : 0));
	return true;
}

bool ibValueModelFields::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	const ibQueryConstructorField* const field = GetField(path);
	ibFieldDescription* const said = field != nullptr && (col == eTitle || col == eRole || col == ePeriodNumber)
		? ibFieldEntryForPath(m_composition.GetCompositionDesc().m_selects, field->m_name) : nullptr;
	if (said == nullptr)
		return false;   // its name and its type are the query's
	switch (col) {
	case eTitle:
		said->SayTitle(value.GetString());
		return true;
	case eRole:
		if (value.GetClassType() != g_enumBalanceRoleCLSID)
			return false;
		said->SayRole(value.ConvertToEnumValue<ibBalanceRole>(), field->m_balanceRole, said->m_periodRank);
		return true;
	default:
		// A number orders the periods, so only a period has one.
		if (said->RoleInForce(field->m_balanceRole) != ibBalanceRole::Moment || value.GetInteger() < 0 || value.GetInteger() >= ibSourcePeriodRank(0))
			return false;
		said->SayRole(ibBalanceRole::Moment, field->m_balanceRole, value.GetInteger());
		return true;
	}
}

void ibValueModelFields::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Appearance"), true, false, ePropAppearance);
}

bool ibValueModelFields::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop != ePropAppearance)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	const ibQueryConstructorField* const field = GetField(place.m_path);
	result = GetFieldAppearance(field != nullptr ? field->m_name : ibString());
	return true;
}

// HOW A FIELD IS SHOWN, by its name: the query rewritten, the field may stand elsewhere. One nobody has said anything of says nothing.
class ibValueModelSchemaTable::ibFieldAppearance : public ibParameterSetHolder<ibAppearanceParameter> {
public:

	virtual const ibValues* GetValues() const override {
		static const ibAppearanceDescription s_nothing;
		const ibSelectDescription* const select = ibSelectOfPath(m_table->m_composition.GetCompositionDesc().m_selects, m_name);
		const ibFieldDescription* const field = select != nullptr ? select->Find(ibNameFromPath(m_name)) : nullptr;
		return field != nullptr ? &field->m_appearance : &s_nothing;
	}
	virtual ibValues* UserValues() override {
		ibFieldDescription* const field = ibFieldEntryForPath(m_table->m_composition.GetCompositionDesc().m_selects, m_name);
		return field != nullptr ? &field->m_appearance : nullptr;
	}
	virtual void RefetchAll() override { m_table->RefetchOwner(); }

	ibFieldAppearance(ibValueModelSchemaTable* table, const ibString& name) : m_table(table), m_name(name) {}

private:

	ibValueModelSchemaTable* m_table;   // it owns what holds this (ibValueHoldingOwner)
	const ibString m_name;
};

ibValue ibValueModelSchemaTable::GetFieldAppearance(const ibString& name)
{
	return ibValue(new ibValueCompositionAppearance(this, std::make_unique<ibFieldAppearance>(this, name)));
}

//////////////////////////////////////////////////////////////////////
//               the variants                                       //
//////////////////////////////////////////////////////////////////////

// THE SETTING OF ONE VARIANT — found by its place, and followed as the ones before it come and go.
class ibValueModelVariants::ibVariantSettings : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_variants->GetSettingsComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return GetVariantSettings(); }
	virtual ibSettingsDescription* UserSettings() override { return GetVariantSettings(); }
	virtual void RefetchAll() override { m_variants->RefetchOwner(); }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_variants->GetSourceGuid(); }
	virtual const ibCompositionDescription* GetSchemaDesc() const override { return &m_variants->m_composition.GetCompositionDesc(); }

	ibVariantSettings(ibValueModelVariants* variants, const ibLinePlace& place) : m_variants(variants), m_place(place) {}

private:

	ibSettingsDescription* GetVariantSettings() const {   // the schema's own, and the schema is the variants' to change
		std::vector<ibVariantDescription>& variants = m_variants->m_composition.GetCompositionDesc().m_variants;
		return m_variants->FollowLine(m_place) && m_place.m_path.back() < variants.size() ? &variants[m_place.m_path.back()].m_settings : nullptr;
	}

	ibValueModelVariants* m_variants;   // held by the setting, whose owner it is (ibValueHoldingOwner)
	mutable ibLinePlace m_place;
};

ibValueModelVariants::ibValueModelVariants(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibCompositionHolder& composition)
	: ibValueModelSchemaTable(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eName, ibT("Name"), _("Name"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTitle, ibT("Title"), _("Title"),
			ibTypeDescription(g_valueStringCLSID)) }), composition)
{
}

void ibValueModelVariants::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(name : string, title = \"\" : string)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelVariants::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	// It is chosen by its name, so it has one, and one of its own.
	const ibString name = paParams[0]->GetString();
	std::vector<ibVariantDescription>& variants = m_composition.GetCompositionDesc().m_variants;
	if (name.IsEmpty() || std::any_of(variants.begin(), variants.end(),
		[&name](const ibVariantDescription& variant) { return variant.m_name.IsSameAs(name, false); }))
		ibBackendRuntimeException::Error(name.IsEmpty() ? _("A variant is chosen by its name, and this one has none")
			: _("There is a variant '%s' already"), name);
	const ibLinePath place = AppendLine(level);
	variants[place.back()].m_name    = name;
	variants[place.back()].m_synonym = paParams[1]->GetString();
	RefetchOwner();
	result = GetRowAt(GetLineItem(place));
	return true;
}

void ibValueModelVariants::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Settings"), true, false, ePropSettings);
}

bool ibValueModelVariants::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop != ePropSettings)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	result = new ibValueCompositionSettings(this, std::make_shared<ibVariantSettings>(this, place));
	return true;
}

ibValue ibValueModelVariants::GetDefaultSettings()
{
	ibValue settings;
	GetLinePropVal(GetLinePlace({ 0 }), ePropSettings, settings);
	return settings;
}

ibValue ibValueModelVariants::GetVariant(size_t index)
{
	return GetRowAt(GetLineItem({ index }));
}

ibString ibValueModelVariants::GetVariantName(const ibValue& variant)
{
	ibValueModel::ibValueModelReturnLine* line = nullptr;
	ibValueModelVariants* variants = nullptr;
	if (!variant.ConvertToValue(line) || line == nullptr || !ibValue(line->GetOwnerModel()).ConvertToValue(variants) || variants == nullptr)
		ibBackendRuntimeException::Error(_("A variant is given as one of the schema's Variants, not as %s: report.Schema.Variants.Find(\"Name\")"),
			variant.GetClassName());
	ibValue name;
	line->GetPropVal(line->FindProp(ibT("Name")), name);
	return name.GetString();
}

size_t ibValueModelVariants::GetLineCount(const ibLinePath& parent) const
{
	return parent.empty() ? m_composition.GetCompositionDesc().m_variants.size() : 0;
}

bool ibValueModelVariants::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const std::vector<ibVariantDescription>& variants = m_composition.GetCompositionDesc().m_variants;
	if (path.size() != 1 || path.back() >= variants.size())
		return false;
	container = false;
	cells.insert_or_assign(eName, ibValue(variants[path.back()].m_name));
	cells.insert_or_assign(eTitle, ibValue(ibVariantCaption(variants[path.back()])));
	return true;
}

bool ibValueModelVariants::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	std::vector<ibVariantDescription>& variants = m_composition.GetCompositionDesc().m_variants;
	if (path.size() != 1 || path.back() >= variants.size() || (col == eName && value.GetString().IsEmpty()))
		return false;
	(col == eName ? variants[path.back()].m_name : variants[path.back()].m_synonym) = value.GetString();
	return true;
}

bool ibValueModelVariants::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&m_composition.GetCompositionDesc().m_variants, path.back());
}

// …the last one stays: a report always has a setting to compose by.
bool ibValueModelVariants::DoDeleteLine(const ibLinePath& path)
{
	std::vector<ibVariantDescription>& variants = m_composition.GetCompositionDesc().m_variants;
	return path.size() == 1 && variants.size() > 1 && EraseAt(&variants, path.back());
}

bool ibValueModelVariants::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&m_composition.GetCompositionDesc().m_variants, path.back(), to);
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

ENUM_TYPE_REGISTER(ibValueEnumCompositionNodeKind, "CompositionNodeKind", g_enumCompositionNodeKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumBalanceRole,         "BalanceRole",         g_enumBalanceRoleCLSID);
ENUM_TYPE_REGISTER(ibValueEnumSelectedFieldKind,   "SelectedFieldKind",   g_enumSelectedFieldKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumAggregateKind,       "AggregateKind",       g_enumAggregateKindCLSID);

SYSTEM_TYPE_REGISTER(ibValueConditionalAppearanceFilter,    "ConditionalAppearanceFilter",    system_to_clsid("VL_CAFL"));
