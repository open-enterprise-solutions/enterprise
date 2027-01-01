#include "backend/system/value/composition/valueCompositionOutput.h"

#include "backend/backend_exception.h"
#include "backend/composition/drivers/spreadsheetComposeDriver.h"
#include "backend/system/value/valueQuery.h"             // ibUnloadedType - a column's type, as a query's result gives it
#include "backend/system/value/valueArray.h"
#include "backend/system/value/valueDataComposition.h"   // the report: it composes onto a sheet and into tables
#include "backend/system/value/valueSpreadsheet.h"
#include "backend/system/value/valueTable.h"             // ibValueModelTableBase - a table and a tree alike
#include "backend/system/value/valueTree.h"
#include "backend/system/value/valueType.h"              // ibValueTypeDescription::AdjustValue

namespace {

// Lines stand under headings in it: a grouping is the key of a level, a column of its own; the detail records alone have none.
bool IsGrouped(const ibComposedTable& table)
{
	return std::any_of(table.m_columns.begin(), table.m_columns.end(), [](const ibComposedColumn& column) {
		return column.m_role == ibQueryLowering::ibColumnRole::Dimension; });
}

// THE LINES PUT INTO A TABLE SOMEBODY HOLDS — its columns are the report's from now on, and what it held is gone. One whose rows
// stand under rows, a tree, takes every line under the heading it stands under. A flat one takes the lowest lines, whatever stands
// above them in their columns: no heading is among them and no total, so a column added up is the report's own figure.
void Fill(ibValueModelTableBase& target, const ibComposedTable& table)
{
	target.ibValueModelStorage::Clear(/*notify*/ false);
	ibValueModel::ibValueModelColumnCollection& columns = *target.GetColumnCollection();
	while (columns.GetColumnCount() > 0)
		columns.RemoveColumn(columns.GetColumnInfo(0)->GetColumnId());

	std::vector<ibModelId> ids;
	std::vector<ibTypeDescription> types;
	for (const ibComposedColumn& column : table.m_columns) {
		types.push_back(ibUnloadedType(column.m_type));
		ids.push_back(columns.AddColumn(column.m_field, types.back(), column.m_title)->GetColumnId());
	}
	const bool flat = target.Storage().GetHierarchyColumn() == ibNOT_FOUND;
	std::vector<ibComposerNode*> above;   // the headings a line stands under, the line over everything left out as null
	for (const ibComposedNode& line : table.m_lines) {
		above.resize(line.m_path.size() + 1, nullptr);
		if (table.IsTotal(line) || (flat && line.m_showsWhatIsUnder))
			continue;
		ibComposerNode* const row = target.NewRow();
		for (size_t i = 0; i < line.m_values.size(); ++i)
			row->AppendTableValue(ids[i], ibValueTypeDescription::AdjustValue(types[i], line.m_values[i]));
		if (!flat && line.m_path.size() > 0 && above[line.m_path.size() - 1] != nullptr)
			target.InheritRow(*row, *above[line.m_path.size() - 1]);
		target.Append(row, /*notify*/ false);   // nobody reads it line by line: told once, below
		above.back() = row;
	}
	target.RefetchAll();
}

// …and one made for them, as they are.
ibValue Make(const ibComposedTable& table)
{
	const ibValuePtr<ibValueModelTableBase> made(IsGrouped(table)
		? static_cast<ibValueModelTableBase*>(new ibValueModelTree()) : new ibValueModelTable());
	Fill(*made, table);
	return made;
}

} // namespace

//////////////////////////////////////////////////////////////////////

ibValueCompositionOutput::ibValueCompositionOutput()
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE)
{
	m_members.Bind(this, &ibValueCompositionOutput::FillMembers);
}

bool ibValueCompositionOutput::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray > 0 && paParams[0]->GetType() != ibValueTypes::TYPE_EMPTY)
		SetTarget(*paParams[0]);
	return true;
}

void ibValueCompositionOutput::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("IsEmpty"), ibT("IsEmpty()"));
}

bool ibValueCompositionOutput::CallAsProc(const long /*lMethodNum*/, ibValue** paParams, const long /*lSizeArray*/)
{
	SetTarget(*paParams[0]);
	return true;
}

bool ibValueCompositionOutput::CallAsFunc(const long /*lMethodNum*/, ibValue& pvarRetValue, ibValue** /*paParams*/, const long /*lSizeArray*/)
{
	pvarRetValue = IsEmpty();
	return true;
}

bool ibValueCompositionOutput::GetPropVal(const long /*lPropNum*/, ibValue& pvarPropVal)
{
	pvarPropVal = m_target;
	return true;
}

void ibValueCompositionOutput::SetTarget(const ibValue& target)
{
	if (!IsTarget(target))
		ibBackendRuntimeException::Error(_("%s does not write into %s"), GetClassName(), target.GetClassName());
	m_target = target;
}

//////////////////////////////////////////////////////////////////////

void ibValueCompositionSpreadsheetOutput::FillMembers(ibMemberTable& helper) const
{
	helper.AppendConstructor(1, ibT("CompositionSpreadsheetOutput(document : SpreadsheetDocument)"));
	helper.AppendProc(ibT("SetDocument"), 1, ibT("SetDocument(document : SpreadsheetDocument)"));
	ibValueCompositionOutput::FillMembers(helper);
	helper.AppendProp(ibT("Document"), true, false, 0);
}

bool ibValueCompositionSpreadsheetOutput::IsTarget(const ibValue& target) const
{
	ibValueSpreadsheetDocument* sheet = nullptr;
	return target.ConvertToValue(sheet) && sheet != nullptr;
}

bool ibValueCompositionSpreadsheetOutput::Compose(ibValueDataComposition& report)
{
	if (GetTarget().GetType() == ibValueTypes::TYPE_EMPTY)   // …a sheet with nothing on it is a target, and IsEmpty says it is empty
		ibBackendRuntimeException::Error(_("The report has no document to be printed into: give one by SetDocument"));
	const std::shared_ptr<ibSpreadsheetObject> document = GetTarget().ConvertToType<ibValueSpreadsheetDocument>()->GetSpreadsheetDocument();
	ibSpreadsheetComposeDriver sheet(document.get());
	const bool ran = report.Compose(sheet);
	m_isEmpty = sheet.IsEmpty();
	return ran;
}

//////////////////////////////////////////////////////////////////////

void ibValueCompositionTableOutput::FillMembers(ibMemberTable& helper) const
{
	helper.AppendConstructor(1, ibT("CompositionTableOutput(table : ValueTable | ValueTree | Array)"));
	helper.AppendProc(ibT("SetTable"), 1, ibT("SetTable(table : ValueTable | ValueTree)"));
	helper.AppendProc(ibT("SetOutput"), 1, ibT("SetOutput(output : Array)"));
	helper.AppendProp(ibT("Table"), true, false, enTable);
	helper.AppendProp(ibT("Output"), true, false, enOutput);
	helper.AppendFunc(ibT("Total"), 2, ibT("Total(name : string, output = 0 : number)"));
	ibValueCompositionOutput::FillMembers(helper);
}

bool ibValueCompositionTableOutput::IsTarget(const ibValue& target) const
{
	ibValueModelTableBase* table = nullptr;
	ibValueArray* array = nullptr;
	return target.ConvertToValue(table) || target.ConvertToValue(array);
}

// The figure over everything, by its column - of the output by its number, from 0.
bool ibValueCompositionTableOutput::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	if (lMethodNum != enTotal)
		return ibValueCompositionOutput::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
	const ibString name = paParams[0]->GetString();
	const size_t output = lSizeArray > 1 ? paParams[1]->GetUInteger() : 0;
	if (output >= m_tables.size())
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	const ibComposedTable& table = m_tables[output];
	const auto column = std::find_if(table.m_columns.begin(), table.m_columns.end(),
		[&name](const ibComposedColumn& each) { return each.m_field.IsSameAs(name, false); });
	if (column == table.m_columns.end())
		ibBackendRuntimeException::Error(_("Key '%s' not found!"), name);
	const auto total = std::find_if(table.m_lines.begin(), table.m_lines.end(),
		[](const ibComposedNode& line) { return line.m_isHeading && line.m_level == 0; });
	if (total != table.m_lines.end())
		pvarRetValue = total->m_values[column - table.m_columns.begin()];
	return true;
}

// A TABLE TAKES ONE OUTPUT, AN ARRAY EVERY ONE — and each is given, and read, by its own name.
bool ibValueCompositionTableOutput::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	ibValueArray* array = nullptr;
	if (paParams[0]->ConvertToValue(array) != (lMethodNum == enSetOutput))
		ibBackendRuntimeException::Error(_("SetTable is given a ValueTable or a ValueTree, and SetOutput an Array for every output of the report: this is %s"),
			paParams[0]->GetClassName());
	return ibValueCompositionOutput::CallAsProc(lMethodNum, paParams, lSizeArray);
}

bool ibValueCompositionTableOutput::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const ibValue& held = GetTarget().GetType() != ibValueTypes::TYPE_EMPTY ? GetTarget() : m_made;
	ibValueArray* array = nullptr;
	if (held.ConvertToValue(array) == (m_members.GetPropData(lPropNum) == enOutput))
		pvarPropVal = held;
	return true;
}

bool ibValueCompositionTableOutput::Compose(ibValueDataComposition& report)
{
	std::vector<std::shared_ptr<ibComposedDriverBase>> outputs;
	const bool ran = report.Compose(outputs);
	m_tables.clear();
	for (const std::shared_ptr<ibComposedDriverBase>& output : outputs)
		if (output->HasBegun())
			m_tables.push_back(output->GetTable());
	m_isEmpty = std::all_of(m_tables.begin(), m_tables.end(), [](const ibComposedTable& table) {
		return std::all_of(table.m_lines.begin(), table.m_lines.end(), [&table](const ibComposedNode& line) { return table.IsTotal(line); }); });

	// GIVEN NONE, IT MAKES ONE — the output as it is, several of them an array.
	static const ibComposedTable s_nothing;   // no output was read at all
	const ibComposedTable& first = m_tables.empty() ? s_nothing : m_tables.front();
	ibValue target = GetTarget();
	const bool given = target.GetType() != ibValueTypes::TYPE_EMPTY;
	if (!given) {
		m_made = m_tables.size() > 1 ? ibValue(new ibValueArray()) : Make(first);
		target = m_made;
	}

	if (ibValueArray* array = nullptr; target.ConvertToValue(array)) {
		array->Clear();
		for (const ibComposedTable& each : m_tables)
			array->Add(Make(each));
	}
	else if (given) {
		if (m_tables.size() > 1)
			ibBackendRuntimeException::Error(_("The report has %d outputs, and a table takes one: SetOutput gives an Array for all of them"),
				static_cast<int>(m_tables.size()));
		Fill(*target.ConvertToType<ibValueModelTableBase>(), first);
	}
	return ran;
}

VALUE_TYPE_REGISTER(ibValueCompositionSpreadsheetOutput, "CompositionSpreadsheetOutput", value_to_clsid("VL_CSOU"));
VALUE_TYPE_REGISTER(ibValueCompositionTableOutput, "CompositionTableOutput", value_to_clsid("VL_CTOU"));
