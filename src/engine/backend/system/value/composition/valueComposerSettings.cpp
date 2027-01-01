#include "backend/system/value/composition/valueComposerSettings.h"
#include "backend/compiler/typeCtor.h"

#include "backend/backend_composition.h"    // ibStoredValue / ibStoreValue — a condition's value, packed as the setting keeps it
#include "backend/backend_exception.h"      // IsEvalMode — a command is not run under a watch
#include "backend/choiceLinkResolver.h"     // a cell written as every holder writes one: adjusted, and what it governs emptied
#include "backend/composition/dataComposerInternal.h"         // ibComposerColumnTreeOf — how the printed columns hang
#include "backend/composition/drivers/compositionDriver.h"    // ibCompositionDriver — what the table's lines are printed into
#include "backend/query/queryColumn.h"      // kSyntheticKinds — the radix the tables' ids stand clear of
#include "backend/system/value/valueList.h"   // ibValueListOf — several values of a condition, as the list it keeps
#include "core/query/queryPeriodUnits.h"    // ibPeriodUnits — what a date is grouped by
#include "core/query/queryRender.h"         // ibQueryColumnFromPath — a field's path laid out as hops, once
#include "core/query/queryConstructorField.h"   // ibQueryConstructorField — what a walk ends in: the field's type
#include "core/picturePredefined.h"         // g_pic*CLSID — the tables' command icons


// ===========================================================================
//  The composer's settings AT RUNTIME — see valueComposerSettings.h.
//
//  The VOCABULARY a settings surface is spoken in, and the tables a form shows a
//  part of a setting as.
// ===========================================================================

// A table's id is a negative multiple of the radix: a minted column's lowest octal digit is its kind, never 0.
static_assert(-g_settingsFilterId % ibBackendQueryColumn::kSyntheticKinds == 0
	&& -g_settingsSortId % ibBackendQueryColumn::kSyntheticKinds == 0
	&& -g_settingsGroupId % ibBackendQueryColumn::kSyntheticKinds == 0,
	"a settings table's id must stand clear of every synthetic column id");

namespace {

// A LIST A CONDITION COMPARES WITH, FILLED WHERE IT STANDS: `condition.Value.Add(goods)`. A setting keeps its values packed,
// so what a cell hands out is a copy; this view of the copy writes it back at each change of it.
class ibSettingsListView : public ibDataViewModelNotifier {
public:

	virtual bool ItemInserted(const ibDataViewItem& /*parent*/, const ibDataViewItem& /*item*/) override { return Keep(); }
	virtual bool ItemDeleted(const ibDataViewItem& /*parent*/, const ibDataViewItem& /*item*/) override { return Keep(); }
	virtual bool ItemChanged(const ibDataViewItem& /*item*/) override { return Keep(); }
	virtual bool ValueChanged(const ibDataViewItem& /*item*/, ibModelId /*col*/) override { return Keep(); }
	virtual bool Cleared() override { return Keep(); }
	virtual void Resort() override { Keep(); }

	ibSettingsListView(ibValueValueList* list, ibValueModelSettings* table, const ibLinePlace& place, ibModelId col)
		: m_list(list), m_table(table), m_place(place), m_col(col) {}

private:

	bool Keep() {
		if (m_table->FollowLine(m_place))
			m_table->SetLineValue(m_place.m_path, m_col, ibValue(m_list));
		return true;
	}

	ibValueValueList* m_list;   // whose view this is: the list's model holds it
	ibValuePtr<ibValueModelSettings> m_table;
	ibLinePlace m_place;
	ibModelId m_col;
};

// A LINE OF A SETTING, AS A SCRIPT HOLDS IT — its cells by the columns' names, read as they are now, and what the part
// gives a line beside them (Rows). It goes on being its line while others come and go (FollowLine); once the line is
// taken away it is refused, by a word of its own.
class ibValueModelSettingsLine : public ibValueModel::ibValueModelReturnLine {
public:
	ibValueModelSettingsLine(ibValueModelSettings* owner, const ibDataViewItem& line)
		: ibValueModelReturnLine(line), m_owner(owner),
		  m_place(owner->GetLinePlace(line.IsOk() ? owner->GetLinePath(line) : ibValueModelSettings::ibLinePath{ ibValueModelSettings::s_noLine })) {
		HoldOwnerModel(owner);   // the row speaks through the table; see the base
	}
	virtual ibValueModel* GetOwnerModel() const override { return m_owner; }
	virtual bool IsPropWritable(const long lPropNum) const override {
		return DoGetPMethods()->GetPropData(lPropNum) < ibValueModelSettings::ePropRows;
	}
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		const std::int64_t prop = DoGetPMethods()->GetPropData(lPropNum);
		if (prop >= ibValueModelSettings::ePropRows)
			return m_owner->GetLinePropVal(GetPlace(), prop, pvarPropVal);
		if (!m_owner->GetValueByMetaId(m_owner->GetLineItem(GetPlace().m_path), prop, pvarPropVal))
			return false;
		ibValueValueList* list = nullptr;
		if (pvarPropVal.ConvertToValue(list) && list != nullptr)
			list->GetDataViewModel()->AddNotifier(new ibSettingsListView(list, m_owner, m_place, prop));   // …which holds it from here
		return true;
	}
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override {
		m_owner->SetLineValue(GetPlace().m_path, DoGetPMethods()->GetPropData(lPropNum), varPropVal);
		return true;
	}

	// Where the line stands now.
	const ibLinePlace& GetPlace() const {
		if (!m_owner->FollowLine(m_place))
			ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
		return m_place;
	}
private:
	ibValueModelSettings* m_owner;
	mutable ibLinePlace m_place;
};

// THE LINES OF A LEVEL, WALKED — each by its place at the moment the walk came to it: a line taken away inside the loop is
// not handed out.
class ibSettingsLineWalk : public ibValueIteratorState {
public:

	virtual bool MoveNext(ibValue& current) override {
		while (m_next < m_lines.size()) {
			ibLinePlace& place = m_lines[m_next++];
			if (!m_table->FollowLine(place))
				continue;
			current = m_table->GetRowAt(m_table->GetLineItem(place.m_path));
			return true;
		}
		return false;
	}
	virtual void Reset() override { m_next = 0; }
	virtual long Remaining() const override { return static_cast<long>(m_lines.size() - m_next); }
	virtual bool PeekSample(ibValue& current) const override {
		current = m_table->GetEmptyRow();
		return !current.IsEmpty();
	}

	ibSettingsLineWalk(ibValueModelSettings* table, std::vector<ibLinePlace>&& lines) : m_table(table), m_lines(std::move(lines)) {}

private:

	ibValuePtr<ibValueModelSettings> m_table;
	std::vector<ibLinePlace> m_lines;
	size_t m_next = 0;
};

// THE SETTING OF A TABLE — a list's, a value table's, a tabular section's: the owner reads its rows again by it.
class ibModelSettingsHolder : public ibSettingsHolder {
public:

	virtual ibDataComposer& GetSettingsComposer() const override { return m_model->GetModelComposer(); }
	virtual const ibSettingsDescription* GetSettingsDesc() const override { return &GetSettingsComposer().GetCurrentSettingsDesc(); }
	virtual ibSettingsDescription* UserSettings() override { return &GetSettingsComposer().UserSettings(); }
	virtual void RefetchAll() override { m_model->RefetchAll(); }
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_model->GetSourceGuid(); }
	virtual ibValueModel* GetOwnerModel() const override { return m_model; }

	explicit ibModelSettingsHolder(ibValueModel* model) : m_model(model) {}

private:

	ibValueModel* m_model;   // held by the table's count — ibValueHoldingOwner
};

// THE TABLE AS ITS OWNER'S VIEW — what a table box over the owner is: the owner tells its views it was read anew
// (RefetchAll — a settings window's OK, a heading, a quick filter, a table of the setting, a script), and the table over
// its setting re-reads itself on it. The owner's rows are not its business.
class ibSettingsOwnerView : public ibDataViewModelNotifier {
public:

	virtual bool ItemInserted(const ibDataViewItem& /*parent*/, const ibDataViewItem& /*item*/) override { return true; }
	virtual bool ItemDeleted(const ibDataViewItem& /*parent*/, const ibDataViewItem& /*item*/) override { return true; }
	virtual bool ItemChanged(const ibDataViewItem& /*item*/) override { return true; }
	virtual bool ValueChanged(const ibDataViewItem& /*item*/, ibModelId /*col*/) override { return true; }
	// ⚠ …ITS LINES READ AGAIN, NOT ANOTHER SET OF THEM (NotifyReset, not RefetchAll): the table has no arrangement of its
	// own a setting replaces, so its views keep the group they stand in — reset, every write in the Hierarchical view put
	// the reader back at the top (Max, 2026-12-01: "the anchor gets reset").
	virtual bool Cleared() override {
		m_table->NotifyReset();
		return true;
	}
	virtual void Resort() override {}

	explicit ibSettingsOwnerView(const ibValueModelSettings* table) : m_table(table) {}

private:

	const ibValueModelSettings* m_table;
};

using ibLinePath = ibValueModelSettings::ibLinePath;

// THE FILTER ITSELF IS THE ROW AT THE TOP, always there, and its lines are under it — as the settings window shows it
// (filterTreeModel.cpp), its And / Or / Not with it (Max, 2026-12-01: "there is no root element… it is always there").
// A line's path is the root's step, then its own.
bool IsRoot(const ibLinePath& path)
{
	return path.size() == 1 && path.front() == 0;
}

// THE LINES UNDER `parent` — the filter's own under the root, a group's under it; null where `parent` is no group, and
// at the top, which holds the root alone. Const or not as the filter is: one walk for a read and a write.
template <class Filter>
auto LevelAt(Filter& filter, const ibLinePath& parent) -> decltype(&filter.m_nodes)
{
	if (parent.empty() || parent.front() != 0)
		return nullptr;
	auto* level = &filter.m_nodes;
	for (const size_t index : ibLinePath(parent.begin() + 1, parent.end())) {
		if (index >= level->size() || (*level)[index].m_kind != ibFilterNodeKind_Group)
			return nullptr;
		level = &(*level)[index].m_children;
	}
	return level;
}

// …and the node at `path` itself — none at the root, which is the filter, not a line of it.
template <class Filter>
auto NodeAt(Filter& filter, const ibLinePath& path) -> decltype(filter.m_nodes.data())
{
	if (path.empty())
		return nullptr;
	const auto level = LevelAt(filter, ibLinePath(path.begin(), path.end() - 1));
	return level != nullptr && path.back() < level->size() ? &(*level)[path.back()] : nullptr;
}

// WHAT A PATH HOLDS — laid out as hops and walked from the source, as «filled» asks it (dataComposer.cpp,
// ibBuildFilledCondition). Empty where the source names no such field.
ibTypeDescription TypeOfPath(const ibDataComposer& composer, const ibString& path)
{
	const ibQueryAstExprPtr column = path.IsEmpty() ? nullptr : ibQueryColumnFromPath(path);
	return column && !column->m_path.empty() ? composer.WalkPath(column->m_path).m_type : ibTypeDescription();
}

// A FIELD AS A CELL HOLDS IT — the value the settings window's picker speaks (ibValueCompositionField), empty
// for a line that names none yet, so the cell is of its type from the start. Named as its source calls it where the
// line says nothing.
ibValue FieldValue(const ibDataComposer& composer, const ibString& path, const ibString& presentation = ibString(),
	const ibQueryId& leafId = ibNOT_FOUND, const ibTypeDescription& type = ibTypeDescription())
{
	ibValueCompositionField* field = new ibValueCompositionField(path,
		presentation.IsEmpty() && !path.IsEmpty() ? composer.SourceCaptionOf(path) : presentation);
	field->SetTypeInfo(leafId, type);
	return ibValue(field);
}

// A SIDE OF A CONDITION AS THE VALUE IT IS, as the settings window reads it (settingsFilterEditor.cpp, OperandValue):
// a field is a field value — its type walked from the source where the side does not carry one — and a literal is
// itself.
ibValue OperandValue(const ibDataComposer& composer, const ibFilterOperandDescription& side)
{
	if (!side.IsField())
		return ibStoredValue(side.m_value, composer.GetMetaData());
	return FieldValue(composer, side.m_path, side.m_presentation, side.m_leafId,
		side.m_type.IsOk() ? side.m_type : TypeOfPath(composer, side.m_path));
}

// …and back (SetOperand there): a field arriving REPLACES the side whole — path, words and type — and anything else
// is packed into it as a literal.
void SetOperand(const ibDataComposer& composer, ibFilterOperandDescription& side, const ibValue& value)
{
	side = ibFilterOperandDescription();
	ibValueCompositionField* field = nullptr;
	if (!value.ConvertToValue(field) || field == nullptr) {
		ibStoreValue(side.m_value, ibValueListOf(value));
		return;
	}
	side.m_path         = field->GetPath();
	side.m_presentation = field->GetPresentation();
	side.m_leafId       = field->GetLeafId();
	side.m_type         = field->GetTypeDescription().IsOk() ? field->GetTypeDescription() : TypeOfPath(composer, side.m_path);
}

} // namespace

//////////////////////////////////////////////////////////////////////
//               the columns                                        //
//////////////////////////////////////////////////////////////////////

// THE FIELDS' TYPES, READ AS THEY ARE ASKED — what the source shows the column as (its explorer copies it) and what a
// table box's column takes. Asked of the owner each time: its fields change with its source (a query rewritten), and a
// type taken once would have stayed the old fields'.
ibTypeDescription& ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo::GetTypeDesc() const
{
	if (m_fieldsOf != nullptr) {
		ibTypeDescription fields;
		if (const ibValueModel::ibValueModelColumnCollection* columns = m_fieldsOf->GetColumnCollection())
			for (unsigned int i = 0; i < columns->GetColumnCount(); ++i)
				if (const ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* column = columns->GetColumnInfo(i))
					fields.AppendMetaType(column->GetColumnTypeValue());   // what a value of it may be
		m_type = fields;
	}
	return m_type;
}

//////////////////////////////////////////////////////////////////////
//               whose setting                                      //
//////////////////////////////////////////////////////////////////////

std::shared_ptr<ibSettingsHolder> ibSettingsHolder::Create(ibValueModel* model)
{
	return std::make_shared<ibModelSettingsHolder>(model);
}

const ibFilterDescription* ibSettingsHolder::GetFilterDesc() const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return settings != nullptr ? &settings->m_filter : nullptr;
}

ibFilterDescription* ibSettingsHolder::UserFilter()
{
	ibSettingsDescription* const settings = UserSettings();
	return settings != nullptr ? &settings->m_filter : nullptr;
}

const std::vector<ibSelectedFieldDescription>* ibSettingsHolder::GetSelectedDesc() const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return settings != nullptr ? &settings->m_selected : nullptr;
}

std::vector<ibSelectedFieldDescription>* ibSettingsHolder::UserSelected()
{
	ibSettingsDescription* const settings = UserSettings();
	return settings != nullptr ? &settings->m_selected : nullptr;
}

//////////////////////////////////////////////////////////////////////
//               the third kind                                     //
//////////////////////////////////////////////////////////////////////

ibValueModelSettings::ibValueModelSettings(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder, ibValueModelSettingsColumnCollection* columns)
	: ibValueHoldingOwner(owner), m_holder(std::move(holder)), m_composer(this), m_columns(columns)
{
	m_members.Bind(this, &ibValueModelSettings::FillMembers);
	if (ibValueModel* const model = GetOwnerModel()) {
		m_ownerView = new ibSettingsOwnerView(this);
		model->GetDataViewModel()->AddNotifier(m_ownerView);   // …which owns it from here
	}
}

// …and off the owner's views with it: the owner outlives its tables (it holds them), and its views go on being told.
ibValueModelSettings::~ibValueModelSettings()
{
	if (m_ownerView != nullptr)
		GetOwnerModel()->GetDataViewModel()->RemoveNotifier(m_ownerView);   // which deletes it
}

ibSettingsDescription* ibValueModelSettings::UserSettings() const
{
	ibSettingsDescription* const settings = m_holder->UserSettings();
	if (settings == nullptr)
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	return settings;
}

ibFilterDescription& ibValueModelSettings::UserFilter() const
{
	ibFilterDescription* const filter = m_holder->UserFilter();
	if (filter == nullptr)
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	return *filter;
}

void ibValueModelSettings::RefetchOwner()
{
	if (m_writing != 0)
		return;   // one write of several cells: after the last of them
	m_holder->RefetchAll();
	if (m_ownerView == nullptr)
		NotifyReset();   // no owner's view tells this table (ibSettingsOwnerView): it says so itself
}

ibValue ibValueModelSettings::FieldValueOf(const ibString& path) const
{
	return FieldValue(GetSettingsComposer(), path);
}

ibString ibValueModelSettings::FieldPathOf(const ibValue& value)
{
	ibValueCompositionField* field = nullptr;
	return value.ConvertToValue(field) && field != nullptr ? field->GetPath() : value.GetString();
}

//////////////////////////////////////////////////////////////////////
//               its lines, come and gone                           //
//////////////////////////////////////////////////////////////////////

bool ibValueModelSettings::FollowLine(ibLinePlace& place) const
{
	for (; place.m_changes < m_changes.size(); ++place.m_changes) {
		const ibLineChange& change = m_changes[place.m_changes];
		const size_t depth = change.m_level.size();
		if (place.m_path.size() <= depth || !std::equal(change.m_level.begin(), change.m_level.end(), place.m_path.begin()))
			continue;
		size_t& at = place.m_path[depth];
		if (change.m_from == s_noLine)
			at += at >= change.m_to ? 1 : 0;
		else if (change.m_to == s_noLine) {
			if (at == change.m_from)
				return false;   // it, or the line it stood under — and so it stays: the place goes no further
			at -= at > change.m_from ? 1 : 0;
		}
		else if (at == change.m_from)
			at = change.m_to;
		else if (change.m_from < at && at <= change.m_to)
			--at;
		else if (change.m_to <= at && at < change.m_from)
			++at;
	}
	return true;
}

ibValueModelSettings::ibLinePath ibValueModelSettings::GetNewLinePath(const ibLinePath& standing) const
{
	return { standing.empty() ? GetLineCount(ibLinePath()) : standing.back() + 1 };
}

bool ibValueModelSettings::InsertLine(const ibLinePath& at)
{
	const ibLinePath path = NormalizePath(at);
	if (path.empty() || !DoInsertLine(path))
		return false;
	LineInserted(path);
	return true;
}

void ibValueModelSettings::LineInserted(const ibLinePath& path)
{
	m_changes.push_back({ ibLinePath(path.begin(), path.end() - 1), s_noLine, path.back() });
	RefetchOwner();
	if (const ibDataViewItem row = GetLineItem(path); row.IsOk())
		GetDataViewModel()->ItemInserted(row.GetParentItem(), row);
}

bool ibValueModelSettings::DeleteLine(const ibLinePath& at)
{
	const ibLinePath path = NormalizePath(at);
	if (path.empty())
		return false;
	// THE ROW OF THE LEVEL'S LAST PLACE, read while it stands: a row here is its place, and a line taken out leaves that one —
	// the lines after it step up into the places before them.
	const ibLinePath level(path.begin(), path.end() - 1);
	ibLinePath place = level;
	place.push_back(GetLineCount(level) - 1);
	const ibDataViewItem last = GetLineItem(place);
	if (!DoDeleteLine(path))
		return false;
	m_changes.push_back({ level, path.back(), s_noLine });
	RefetchOwner();
	if (last.IsOk())
		GetDataViewModel()->ItemDeleted(last.GetParentItem(), last);
	return true;
}

bool ibValueModelSettings::MoveLine(const ibLinePath& at, size_t to, const ibDataViewItem& shown)
{
	const ibLinePath path = NormalizePath(at);
	if (path.empty() || !DoMoveLine(path, to))
		return false;
	const ibLinePath level(path.begin(), path.end() - 1);
	m_changes.push_back({ level, path.back(), to });
	RefetchOwner();
	ibLinePath moved = level;
	moved.push_back(to);
	if (const ibDataViewItem row = GetLineItem(moved); row.IsOk() && shown.IsOk())
		GetDataViewModel()->ItemMoved(row.GetParentItem(), shown, row);
	return true;
}

ibValueModelSettings::ibLinePath ibValueModelSettings::AppendLine(const ibLinePath& level)
{
	ibLinePath path = level;
	path.push_back(GetLineCount(level));
	if (!InsertLine(path))
		ibBackendRuntimeException::Error(_("No line can be added here: this one has no lines under it"));
	return NormalizePath(path);
}

ibValueModelSettings::ibLinePath ibValueModelSettings::AppendLine(const ibLinePath& level, std::initializer_list<ibModelId> columns, ibValue** paParams)
{
	ibLinePath path;
	{
		const ibWriteScope whole(*this);
		path = AppendLine(level);
		try {
			for (const ibModelId& column : columns) {
				const ibValue& given = **paParams++;
				if (given.GetType() != ibValueTypes::TYPE_EMPTY)   // …0, False and "" are values to say
					SetLineValue(path, column, given);
			}
		}
		catch (...) {
			DeleteLine(path);
			throw;
		}
	}
	RefetchOwner();
	return path;
}

// The verbs every part has, on the setting in force. The line stood on is asked of it before the reader's is opened: a verb
// that finds nothing to act on leaves the setting as it was.
void ibValueModelSettings::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* /*srcForm*/)
{
	if (ibBackendException::IsEvalMode())
		return;

	ibLinePath path = GetLinePath(ctx.m_selection);
	ibRowMetaValues cells;
	bool container = false;
	if (!path.empty() && !ReadLine(path, cells, container))
		path.clear();
	if (lNumAction == eAddValue)
		InsertLine(GetNewLinePath(path));
	else if (lNumAction == eDeleteValue)
		DeleteLine(path);
	else if (lNumAction == eMoveUpValue && !path.empty() && path.back() > 0)
		MoveLine(path, path.back() - 1, ctx.m_selection);
	else if (lNumAction == eMoveDownValue && !path.empty()
		&& path.back() + 1 < GetLineCount(ibLinePath(path.begin(), path.end() - 1)))
		MoveLine(path, path.back() + 1, ctx.m_selection);
}

//////////////////////////////////////////////////////////////////////
//               a script's hand                                    //
//////////////////////////////////////////////////////////////////////

void ibValueModelSettings::FillMembers(ibMemberTable& helper) const
{
	DescribeRows(helper, GetTopLevel());
}

void ibValueModelSettings::DescribeRows(ibMemberTable& helper, const ibLinePath& /*level*/) const
{
	helper.AppendFunc(ibT("Count"), 0, ibT("Count() : number"), eMethodCount, ibNOT_FOUND);
	helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, column = \"\" : string)"), eMethodFind, ibNOT_FOUND);
	helper.AppendProc(ibT("Delete"), 1, ibT("Delete(line)"), eMethodDelete, ibNOT_FOUND);
	helper.AppendProc(ibT("Clear"), 0, ibT("Clear()"), eMethodClear, ibNOT_FOUND);
	helper.AppendProc(ibT("Move"), 2, ibT("Move(line, offset : number)"), eMethodMove, ibNOT_FOUND);
}

void ibValueModelSettings::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueHoldingOwner::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Rows"), true, false, static_cast<std::int64_t>(ePropRows));
}

bool ibValueModelSettings::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop == ePropRows) {
		result = new ibValueModelSettingsRows(this, place);
		return true;
	}
	return false;
}

// In the column named, or in any: a cell equal to the value, a field by its path. The lines of the level first, then what lies under
// each: a condition put into a group is found as one that stands alone.
ibValueModelSettings::ibLinePath ibValueModelSettings::FindLine(const ibLinePath& level, const ibValue& value, const ibString& column) const
{
	const size_t count = GetLineCount(level);
	ibLinePath path = level;
	path.push_back(0);
	for (; path.back() < count; ++path.back()) {
		ibRowMetaValues cells;
		bool container = false;
		if (!ReadLine(path, cells, container))
			continue;
		for (unsigned int i = 0; i < m_columns->GetColumnCount(); ++i) {
			const ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo* const one = m_columns->GetColumnInfo(i);
			const ibValue* const cell = column.IsEmpty() || one->GetColumnName().IsSameAs(column, false)
				? cells.find_value(one->GetColumnId()) : nullptr;
			ibValueCompositionField* field = nullptr;
			if (cell != nullptr && (*cell == value
				|| (cell->ConvertToValue(field) && field != nullptr && field->GetPath().IsSameAs(FieldPathOf(value), false))))
				return path;
		}
	}
	for (path.back() = 0; path.back() < count; ++path.back())
		for (const ibLinePath& under : GetLevelsUnder(path))
			if (const ibLinePath found = FindLine(under, value, column); !found.empty())
				return found;
	return ibLinePath();
}

bool ibValueModelSettings::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	// THE LINE A VERB IS ABOUT — one of this level's, or its place among them; a line standing elsewhere is not it.
	const auto lineOf = [&](const ibValue& given) {
		ibValueModelSettingsLine* line = nullptr;
		const bool isLine = given.ConvertToValue(line) && line != nullptr && line->GetOwnerModel() == this;
		const bool isIndex = !isLine && given.GetType() == ibValueTypes::TYPE_NUMBER;
		ibLinePath path = level;
		path.push_back(0);
		for (; path.back() < GetLineCount(level); ++path.back())
			if (isLine ? NormalizePath(path) == line->GetPlace().m_path : isIndex && static_cast<int>(path.back()) == given.GetInteger())
				return path;
		ibBackendRuntimeException::Error(_("The line does not stand among these lines"));
		return path;
	};
	switch (method) {
	case eMethodCount:
		result = static_cast<unsigned int>(GetLineCount(level));
		return true;
	case eMethodFind: {
		const ibString column = paParams[1]->GetString();
		if (!column.IsEmpty() && m_columns->GetColumnByName(column) == nullptr)
			ibBackendRuntimeException::Error(_("Table column '%s' not found"), column);
		if (const ibLinePath path = FindLine(level, *paParams[0], column); !path.empty())
			result = GetRowAt(GetLineItem(path));
		return true;   // none — Undefined
	}
	case eMethodDelete:
		if (const ibLinePath path = lineOf(*paParams[0]); !DeleteLine(path))
			ibBackendRuntimeException::Error(_("The line cannot be deleted: the report needs it"));
		return true;
	case eMethodClear:
		// From the last: a line the part does not let go stays, and the rest go.
		{
			const ibWriteScope whole(*this);
			for (size_t at = GetLineCount(level); at > 0; --at) {
				ibLinePath path = level;
				path.push_back(at - 1);
				DeleteLine(path);
			}
		}
		RefetchOwner();
		return true;
	case eMethodMove: {
		const ibLinePath path = lineOf(*paParams[0]);
		const long to = std::clamp<long>(static_cast<long>(path.back()) + paParams[1]->GetInteger(), 0, static_cast<long>(GetLineCount(level)) - 1);
		if (static_cast<size_t>(to) != path.back())
			MoveLine(path, static_cast<size_t>(to));
		return true;
	}
	}
	return false;
}

void ibValueModelSettings::SetLineValue(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (SetValueByMetaId(GetLineItem(path), col, value))
		return;
	const ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo* column = nullptr;
	for (unsigned int i = 0; i < m_columns->GetColumnCount() && column == nullptr; ++i)
		if (m_columns->GetColumnInfo(i)->GetColumnId() == col)
			column = m_columns->GetColumnInfo(i);
	ibBackendRuntimeException::Error(_("'%s' of this line does not take the value '%s' of the type %s"),
		column != nullptr ? column->GetColumnName() : ibString(), value.GetString(), value.GetClassName());
}

// ⭐ A VERB IS NOT DONE WHILE THE CODE IS ONLY LOOKED AT — and a word completed after what it answers with still has to know what that
// is: a line, one of no place (GetEmptyRow). It was nothing, and the editor fell silent after `node = settings.Structure.Add(…)`.
static void SayCompletion(ibValueModelSettings& table, long method, ibValue& result)
{
	if (ibBackendException::IsEvalComplete() && (method == ibValueModelSettings::eMethodAdd || method == ibValueModelSettings::eMethodFind
		|| method >= ibValueModelSettings::eMethodPart))
		result = table.GetEmptyRow();
}

bool ibValueModelSettings::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long /*lSizeArray*/)
{
	const long method = static_cast<long>(m_members.GetMethodData(lMethodNum));
	if (!ibBackendException::IsEvalMode())
		return CallRows(GetTopLevel(), method, paParams, pvarRetValue);
	SayCompletion(*this, method, pvarRetValue);
	return true;
}

bool ibValueModelSettings::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	ibValue nothing;
	return ibValueModelSettings::CallAsFunc(lMethodNum, nothing, paParams, lSizeArray);
}

bool ibValueModelSettings::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	return ibValuePtr<ibValueModelSettingsRows>(new ibValueModelSettingsRows(this, GetLinePlace(GetTopLevel())))->GetAt(varKeyValue, pvarValue);
}

std::shared_ptr<ibValueIteratorState> ibValueModelSettings::CreateIterator()
{
	return ibValuePtr<ibValueModelSettingsRows>(new ibValueModelSettingsRows(this, GetLinePlace(GetTopLevel())))->CreateIterator();
}

//////////////////////////////////////////////////////////////////////
//               the lines under a line                             //
//////////////////////////////////////////////////////////////////////

ibValueModelSettingsRows::ibValueModelSettingsRows(ibValueModelSettings* table, const ibLinePlace& level)
	: ibValueDynamicMembers(), m_table(table), m_level(level)
{
	m_members.Bind(this, &ibValueModelSettingsRows::FillMembers);
}

const ibValueModelSettings::ibLinePath& ibValueModelSettingsRows::GetLevel() const
{
	if (!m_table->FollowLine(m_level))
		ibBackendRuntimeException::Error(_("The line has been deleted from the setting"));
	return m_level.m_path;
}

size_t ibValueModelSettingsRows::GetCount() const
{
	ibValue count;
	m_table->CallRows(GetLevel(), ibValueModelSettings::eMethodCount, nullptr, count);
	return count.GetUInteger();
}

void ibValueModelSettingsRows::FillMembers(ibMemberTable& helper) const
{
	m_table->DescribeRows(helper, m_level.m_path);
}

bool ibValueModelSettingsRows::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long /*lSizeArray*/)
{
	const long method = static_cast<long>(m_members.GetMethodData(lMethodNum));
	if (!ibBackendException::IsEvalMode())
		return m_table->CallRows(GetLevel(), method, paParams, pvarRetValue);
	SayCompletion(*m_table, method, pvarRetValue);
	return true;
}

bool ibValueModelSettingsRows::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	ibValue nothing;
	return CallAsFunc(lMethodNum, nothing, paParams, lSizeArray);
}

bool ibValueModelSettingsRows::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	const int index = varKeyValue.GetInteger();
	if (index < 0 || static_cast<size_t>(index) >= GetCount())
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	ibLinePath path = GetLevel();
	path.push_back(static_cast<size_t>(index));
	pvarValue = m_table->GetRowAt(m_table->GetLineItem(path));
	return true;
}

std::shared_ptr<ibValueIteratorState> ibValueModelSettingsRows::CreateIterator()
{
	std::vector<ibLinePlace> lines;
	ibLinePath path = GetLevel();
	path.push_back(0);
	for (const size_t count = GetCount(); path.back() < count; ++path.back())
		lines.push_back(m_table->GetLinePlace(path));
	return std::make_shared<ibSettingsLineWalk>(m_table, std::move(lines));
}

// The part's own columns — the ones its owner lists under its node (ibValueModelSettingsTables::FillSourceExplorer).
const ibSourceDataObject::ibSourceExplorer* ibValueModelSettings::GetSourceExplorer() const
{
	ibSourceExplorer& table =
		m_sourceExplorer->Reset(GetClassName(), GetClassName(), ibNOT_FOUND, GetClassType(), /*tableSection*/true);
	for (unsigned int i = 0; i < m_columns->GetColumnCount(); ++i) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* column = m_columns->GetColumnInfo(i);
		table.AppendColumn(column, column->GetColumnId());
	}
	return m_sourceExplorer;
}

ibValueModelSettings::ibLinePath ibValueModelSettings::GetLinePath(const ibDataViewItem& item) const
{
	ibLinePath path;
	if (const ibComposerNode* node = GetViewData<ibComposerNode>(item)) {
		path.reserve(node->GetRowKey().size());
		for (const ibValue& step : node->GetRowKey())
			path.push_back(static_cast<size_t>(step.GetUInteger()));
	}
	return path;
}

ibDataViewItem ibValueModelSettings::GetLineItem(const ibLinePath& path) const
{
	ibRowMetaValues cells;
	bool container = false;
	if (path.empty() || !ReadLine(path, cells, container))
		return ibDataViewItem();
	// THE KEY IS THE PLACE — a row re-read after a change is the same row while it stands where it stood.
	std::vector<ibValue> key;
	key.reserve(path.size());
	for (const size_t step : path)
		key.emplace_back(static_cast<unsigned int>(step));
	ibComposerNode* node = new ibComposerNode(std::move(cells), container, std::move(key));
	const ibDataViewItem row(node);   // ctor IncRefs to 2
	node->DecRef();                   // -> `row` owns exactly one reference
	// Its parents are lines too, each a container — cheap to read: the row hangs under the row of the line it lies in.
	SetItemParent(row, GetLineItem(ibLinePath(path.begin(), path.end() - 1)));
	return row;
}

unsigned int ibValueModelSettings::RunComposerPage(const ibDataViewItem& parent, const ibDataViewItem& anchor,
	int count, ibFetchDirection dir, ibDataViewItemArray& out) const
{
	// THE LEVEL — the part itself at the top (a flat scan reads it too: a part has no rows but its lines), or the group
	// a row stands for. A parent that is not one of this table's lines has nothing under it.
	const bool top = !parent.IsOk() || parent == s_constIgnoreParent;
	const ibLinePath level = top ? ibLinePath() : GetLinePath(parent);
	if (!top && level.empty())
		return 0;

	// Where the view stands on this level — the anchor's place, when it is a line of this level.
	long standing = -1;
	const ibLinePath at = GetLinePath(anchor);
	if (at.size() == level.size() + 1 && std::equal(level.begin(), level.end(), at.begin()))
		standing = static_cast<long>(at.back());

	const size_t first = out.size();
	unsigned int fetched = 0;
	for (const long index : ibComputePageWindow(static_cast<long>(GetLineCount(level)), standing, dir, count)) {
		ibLinePath path = level;
		path.push_back(static_cast<size_t>(index));
		const ibDataViewItem row = GetLineItem(path);
		if (!row.IsOk())
			continue;
		out.Add(row);
		++fetched;
	}
	// …under the row they were read under — the view's own, the flat read's marker included.
	for (size_t i = first; i < out.size(); ++i)
		SetItemParent(out[i], parent);
	return fetched;
}

//////////////////////////////////////////////////////////////////////
//               its composer                                       //
//////////////////////////////////////////////////////////////////////

bool ibDataSettingsComposer::Run(ibCompositionDriver& driver)
{
	if (m_table == nullptr)
		return false;
	const ibValueModelSettingsColumnCollection* const columns = m_table->GetColumnCollection();

	// The fields to print — the chosen ones (an output list's columns), asked as the RAM composer asks; none chosen,
	// every column of the table.
	const std::vector<ibSelectedFieldDescription> selected = m_outputs.empty()
		? std::vector<ibSelectedFieldDescription>() : SelectedFor(m_outputs.front());
	std::vector<ibString> fields = ibSelectedPathsOf(selected);
	if (fields.empty())
		for (unsigned int index = 0; index < columns->GetColumnCount(); ++index)
			fields.push_back(columns->GetColumnInfo(index)->GetColumnName());

	// The schema, in the words every driver reads — a column each, of its declared type, titled by its caption.
	ibCompositionOutputInfo info;
	info.m_kind = ibCompositionOutputKind::Grouping;
	info.m_metaData = m_table->GetSourceMetaData();
	std::vector<ibModelId> ids;
	for (const ibString& field : fields) {
		const ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* column = columns->GetColumnByName(field);
		ids.push_back(column != nullptr ? column->GetColumnId() : ibModelId(ibNOT_FOUND));
		ibQueryLowering::ibQueryOutputColumn output;
		output.m_name    = field;
		output.m_alias   = field;
		output.m_byAlias = true;
		output.m_role    = ibQueryLowering::ibColumnRole::Detail;
		if (column != nullptr)
			output.m_type = column->GetColumnTypeValue();
		info.m_schema.push_back(output);
		info.m_titles.push_back(column != nullptr ? column->GetColumnCaption() : field);
		info.m_paths.push_back(field);
		info.m_shown.push_back(true);
		info.m_appearances.push_back(AppearanceForPath(field));
	}
	info.m_columnTree = ibComposerColumnTreeOf(info, selected);

	driver.OnOutputBegin(info);

	// The lines as the table shows them — a group's right under it.
	const auto print = [&](const auto& self, const ibLinePath& level) -> void {
		for (size_t index = 0; index < m_table->GetLineCount(level); ++index) {
			ibLinePath path = level;
			path.push_back(index);
			ibRowMetaValues cells;
			bool container = false;
			if (!m_table->ReadLine(path, cells, container))
				continue;
			std::vector<ibValue> values;
			values.reserve(ids.size());
			for (const ibModelId id : ids) {
				const ibValue* const cell = cells.find_value(id);
				values.push_back(cell != nullptr ? *cell : ibValue());
			}
			ibCompositionLine line;
			line.m_kind = ibSelectorNodeKind::Detail;
			driver.OnRow(line, values);
			if (container)
				self(self, path);
		}
	};
	print(print, ibLinePath());

	driver.OnOutputEnd(false);
	return true;
}

ibValueModel::ibValueModelReturnLine* ibValueModelSettings::GetRowAt(const ibDataViewItem& line)
{
	return line.IsOk() ? new ibValueModelSettingsLine(this, line) : nullptr;
}

// What a line answers, for the editor's hint — a line of no place: where it would stand there is none.
ibValue ibValueModelSettings::GetEmptyRow()
{
	return ibValue(new ibValueModelSettingsLine(this, ibDataViewItem()));
}

bool ibValueModelSettings::GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	const ibComposerNode* node = GetViewData<ibComposerNode>(item);
	return node != nullptr && node->GetValue(id, pvarMetaVal);
}

bool ibValueModelSettings::SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal)
{
	const ibLinePath path = GetLinePath(item);
	if (path.empty())
		return false;

	// THE VALUE, BROUGHT TO WHAT ITS LINK SETTLES ON — the one line every holder writes through: a condition's value
	// takes the type of the field across it (ibValueCompositionField::AdjustOutValue).
	ibChoiceHolder holder(this, item);
	ibValue settled;
	if (!ibChoiceLinkResolver::Adjust(holder, GetTypeLink(id), varMetaVal, settled))
		settled = varMetaVal;

	// ⚠ ON A CHANGE, NOT ON A WRITE, as a tabular section's cell (tabularSection.cpp): re-choosing what the cell already
	// shows makes nothing stale, and the owner has nothing to re-read.
	ibComposerNode* node = GetViewData<ibComposerNode>(item);
	ibValue previous;
	if (node != nullptr && node->GetValue(id, previous) && previous == settled)
		return true;
	if (!WriteLine(path, id, settled))
		return false;

	// The row shows what was written — what was chosen within it is judged against the new value…
	ibRowMetaValues cells;
	bool container = false;
	if (node != nullptr && ReadLine(path, cells, container))
		for (const auto& cell : cells)
			node->AppendTableValue(cell.first, cell.second);

	// …and emptied, through this same write: the chain follows by itself. The owner re-reads once, when the write that
	// started it is done.
	{
		const ibWriteScope whole(*this);
		ibChoiceLinkResolver::ClearLinked(holder, id);
	}
	RefetchOwner();
	return true;
}

void ibValueModelSettings::GetValueByRow(ibVariant& variant, const ibDataViewItem& row, ibModelId col) const
{
	if (const ibComposerNode* node = GetViewData<ibComposerNode>(row))
		node->GetValue(col, variant);
}

bool ibValueModelSettings::SetValueByRow(const ibVariant& variant, const ibDataViewItem& row, ibModelId col)
{
	// A VALUE TYPED INTO THE CELL IS FOUND AS THE CELL FINDS ONE — by its text, among what the cell holds (a value list's
	// cell does the same): a comparison typed as its word is that comparison, not the word.
	ibValue value(variant);
	const ibComposerNode* node = GetViewData<ibComposerNode>(row);
	if (node != nullptr && value.GetType() == ibValueTypes::TYPE_STRING && node->HasColumnValue(col)) {
		const ibValue& cell = node->GetTableValue(col);
		std::vector<ibValue> found;
		if (cell.GetType() != ibValueTypes::TYPE_STRING && !value.GetString().IsEmpty()
			&& cell.FindValue(value.GetString(), ibChoiceCondition(), found) && !found.empty())
			value = found.front();
	}
	return SetValueByMetaId(row, col, value);
}

//////////////////////////////////////////////////////////////////////
//               the filter                                         //
//////////////////////////////////////////////////////////////////////

ibValueModelFilter::ibValueModelFilter(ibValueModel* owner)
	: ibValueModelFilter(owner, ibSettingsHolder::Create(owner))
{
}

ibValueModelFilter::ibValueModelFilter(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eLeftValue, ibT("LeftValue"), _("Left value"),
			ibTypeDescription(g_compositionFieldCLSID)),
		// A condition compares by its kind; a group joins by its word — one cell, the word the row stands for.
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eComparison, ibT("Comparison"), _("Comparison"),
			ibTypeDescription(std::vector<ibClassId>{ g_enumComparisonKindCLSID, g_enumFilterGroupKindCLSID })),
		// The value is one of the owner's fields' — each line narrows it to its own field's (GetTypeLink).
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eRightValue, ibT("RightValue"), _("Right value"), holder->GetOwnerModel()),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eDisplayMode, ibT("DisplayMode"), _("Display mode"),
			ibTypeDescription(g_enumFilterDisplayModeCLSID)) }))
{
}

void ibValueModelFilter::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	// The settings window's bar, word for word and key for key (settingsFilterEditor.cpp).
	commands.emplace_back(eAddValue, ibT("Add"), _("New item"), g_picAddCLSID, ibT("Insert"), true).SetRowAction(ibRowAction::Add);
	commands.emplace_back(eAddGroup, ibT("AddGroup"), _("New group"), g_picAddFolderCLSID, ibT("Ctrl+F9")).SetRowAction(ibRowAction::AddFolder);
	commands.emplace_back(eCopyValue, ibT("Copy"), _("Copy"), g_picCopyCLSID, ibT("F9")).SetRowAction(ibRowAction::Copy);
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete")).SetRowAction(ibRowAction::Delete);
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
	commands.emplace_back();
	commands.emplace_back(eGroupValue, ibT("Group"), _("Group conditions"), ibPictureDescription());
	commands.emplace_back(eUngroupValue, ibT("Ungroup"), _("Ungroup"), ibPictureDescription());
}

// A new line goes into the group stood on, beside the condition stood on, or under the root.
ibLinePath ibValueModelFilter::GetNewLinePath(const ibLinePath& standing) const
{
	const ibFilterNodeDescription* const node = NodeAt(*GetFilterDesc(), standing);
	ibLinePath path = node == nullptr ? GetTopLevel()
		: node->m_kind == ibFilterNodeKind_Group ? standing : ibLinePath(standing.begin(), standing.end() - 1);
	path.push_back(GetLineCount(path));
	return path;
}

// The settings window's verbs (settingsFilterEditor.cpp), on the setting in force: a filter's own, then every part's.
void ibValueModelFilter::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm)
{
	if (lNumAction != eAddGroup && lNumAction != eCopyValue && lNumAction != eGroupValue && lNumAction != eUngroupValue) {
		ibValueModelSettings::CallAsCommand(lNumAction, ctx, srcForm);
		return;
	}
	if (ibBackendException::IsEvalMode())
		return;

	const ibLinePath path = GetLinePath(ctx.m_selection);
	if (lNumAction == eAddGroup) {
		InsertGroup(GetNewLinePath(path), ibFilterGroupKind_And);
		return;
	}
	const ibFilterNodeDescription* const standing = NodeAt(*GetFilterDesc(), path);
	if (standing == nullptr || (lNumAction == eUngroupValue && standing->m_kind != ibFilterNodeKind_Group))
		return;   // the root is not copied or grouped — it is the filter; and only a group is taken apart

	// Taken before anything is changed: a line put in or out may move the vector it lives in.
	const ibFilterNodeDescription line = *standing;
	const ibLinePath level(path.begin(), path.end() - 1);
	const auto put = [&](size_t at, const ibFilterNodeDescription& node) {
		std::vector<ibFilterNodeDescription>& lines = *LevelAt(UserFilter(), level);
		lines.insert(lines.begin() + at, node);
		ibLinePath made = level;
		made.push_back(at);
		LineInserted(made);
	};
	if (lNumAction == eCopyValue) {
		put(path.back() + 1, line);   // the same answers, beside the line
		return;
	}
	// IN PLACE OF THE LINE: a group holding it — or its own lines, in their order — so its order among the rest is kept.
	{
		const ibWriteScope whole(*this);
		DeleteLine(path);
		if (lNumAction == eGroupValue) {
			ibFilterNodeDescription wrapper;
			wrapper.m_kind = ibFilterNodeKind_Group;
			wrapper.m_groupKind = ibFilterGroupKind_And;
			wrapper.m_children.push_back(line);
			put(path.back(), wrapper);
		}
		else
			for (size_t i = 0; i < line.m_children.size(); ++i)
				put(path.back() + i, line.m_children[i]);
	}
	RefetchOwner();
}

void ibValueModelFilter::InsertGroup(const ibLinePath& path, ibFilterGroupKind kind)
{
	ibFilterNodeDescription group;
	group.m_kind = ibFilterNodeKind_Group;
	group.m_groupKind = kind;
	std::vector<ibFilterNodeDescription>* const lines = LevelAt(UserFilter(), ibLinePath(path.begin(), path.end() - 1));
	if (lines == nullptr)
		ibBackendRuntimeException::Error(_("No line can be added here: this one has no lines under it"));
	lines->insert(lines->begin() + path.back(), group);
	LineInserted(path);
}

// Switched off until it names a field: the setting is the live one, and a condition comparing nothing would read the owner by
// it at once (WriteLine switches it on with the field).
bool ibValueModelFilter::DoInsertLine(const ibLinePath& path)
{
	std::vector<ibFilterNodeDescription>* const lines = LevelAt(UserFilter(), ibLinePath(path.begin(), path.end() - 1));
	if (!InsertAt(lines, path.back()))
		return false;
	(*lines)[path.back()].m_use = false;
	return true;
}

bool ibValueModelFilter::DoDeleteLine(const ibLinePath& path)
{
	return EraseAt(LevelAt(UserFilter(), ibLinePath(path.begin(), path.end() - 1)), path.back());
}

bool ibValueModelFilter::DoMoveLine(const ibLinePath& path, size_t to)
{
	return MoveAt(LevelAt(UserFilter(), ibLinePath(path.begin(), path.end() - 1)), path.back(), to);
}

void ibValueModelFilter::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	if (level == GetTopLevel())
		helper.AppendProp(ibT("Comparison"));   // the word the filter's own lines are joined by, as a group's cell says its
	helper.AppendFunc(ibT("Add"), 3, ibT("Add(leftValue : string | CompositionField, comparison = Equal : ComparisonKind, rightValue)"), eMethodAdd, ibNOT_FOUND);
	helper.AppendFunc(ibT("AddGroup"), 1, ibT("AddGroup(kind = And : FilterGroupKind)"), eMethodPart, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

void ibValueModelFilter::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelSettings::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Kind"), true, false, static_cast<std::int64_t>(ePropKind));
}

bool ibValueModelFilter::GetLinePropVal(const ibLinePlace& place, std::int64_t prop, ibValue& result)
{
	if (prop != ePropKind)
		return ibValueModelSettings::GetLinePropVal(place, prop, result);
	const ibFilterDescription* const filter = GetFilterDesc();
	const ibFilterNodeDescription* const node = filter != nullptr ? NodeAt(*filter, place.m_path) : nullptr;
	result = ibValue::CreateEnumObject<ibValueEnumFilterNodeKind>(node != nullptr ? node->m_kind : ibFilterNodeKind_Group);
	return true;
}

bool ibValueModelFilter::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd && method != eMethodPart)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	ibLinePath path = level;
	path.push_back(GetLineCount(level));
	if (method == eMethodPart)
		InsertGroup(path, paParams[0]->GetType() != ibValueTypes::TYPE_EMPTY
			? paParams[0]->ConvertToEnumValue<ibFilterGroupKind>() : ibFilterGroupKind_And);
	else
		path = AppendLine(level, { eLeftValue, eComparison, eRightValue }, paParams);
	result = GetRowAt(GetLineItem(path));
	return true;
}

bool ibValueModelFilter::GetPropVal(const long /*lPropNum*/, ibValue& pvarPropVal)
{
	pvarPropVal = ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(GetFilterDesc()->m_rootKind);
	return true;
}

bool ibValueModelFilter::SetPropVal(const long /*lPropNum*/, const ibValue& varPropVal)
{
	SetLineValue(GetTopLevel(), eComparison, varPropVal);
	return true;
}

bool ibValueModelFilter::EditableLine(const ibDataViewItem& item, ibModelId col) const
{
	if (!IsContainer(item))
		return true;
	// The root has its word and no Use box: cleared, it would switch the whole filter off behind every line still set.
	return col == eComparison || (col == eUse && !IsRoot(GetLinePath(item)));
}

const ibChoiceTypeLinkDescription& ibValueModelFilter::GetTypeLink(const ibSourceId& id) const
{
	static const ibChoiceTypeLinkDescription s_byField = [] {
		ibChoiceTypeLinkDescription link;
		link.m_source.AppendSource(eLeftValue);
		return link;
	}();
	return id == eRightValue ? s_byField : ibValueModelSettings::GetTypeLink(id);
}

size_t ibValueModelFilter::GetLineCount(const ibLinePath& parent) const
{
	if (parent.empty())
		return 1;   // the root
	const ibFilterDescription* const filter = GetFilterDesc();
	const auto level = filter != nullptr ? LevelAt(*filter, parent) : nullptr;
	return level != nullptr ? level->size() : 0;
}

bool ibValueModelFilter::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const ibDataComposer& composer = GetSettingsComposer();
	const ibFilterDescription* const filter = GetFilterDesc();
	if (filter == nullptr)
		return false;
	// THE ROOT SAYS WHAT IT IS — the filter — and joins its lines by its word, where a group's stands.
	if (IsRoot(path)) {
		container = true;
		cells.insert_or_assign(eLeftValue, ibValue(_("Filter")));
		cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(filter->m_rootKind));
		return true;
	}
	const ibFilterNodeDescription* node = NodeAt(*filter, path);
	if (node == nullptr)
		return false;

	container = node->m_kind == ibFilterNodeKind_Group;
	cells.insert_or_assign(eUse, ibValue(node->m_use));
	cells.insert_or_assign(eDisplayMode, ibValue::CreateEnumObject<ibValueEnumFilterDisplayMode>(node->m_display));
	if (container) {
		cells.insert_or_assign(eLeftValue, ibValue());
		cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(node->m_groupKind));
		cells.insert_or_assign(eRightValue, ibValue());
		return true;
	}
	cells.insert_or_assign(eLeftValue, node->m_left.IsField() ? OperandValue(composer, node->m_left) : FieldValue(composer, ibString()));
	cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumComparisonKind>(node->m_comparison));
	cells.insert_or_assign(eRightValue, OperandValue(composer, node->m_right));
	return true;
}

bool ibValueModelFilter::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	// The root takes its word alone.
	if (IsRoot(path)) {
		if (col != eComparison || value.GetClassType() != g_enumFilterGroupKindCLSID)
			return false;
		UserFilter().m_rootKind = value.ConvertToEnumValue<ibFilterGroupKind>();
		return true;
	}

	// The line is asked of the setting in force first, so a write that finds nothing opens nothing.
	const ibFilterDescription* const filter = GetFilterDesc();
	const ibFilterNodeDescription* standing = filter != nullptr ? NodeAt(*filter, path) : nullptr;
	if (standing == nullptr)
		return false;
	const bool group = standing->m_kind == ibFilterNodeKind_Group;
	if (group && col != eUse && col != eComparison)
		return false;
	// A word of the other kind is not this row's: a group joins by a group's word, a condition compares by a kind.
	if (col == eComparison && value.GetClassType() != (group ? g_enumFilterGroupKindCLSID : g_enumComparisonKindCLSID))
		return false;

	ibDataComposer& composer = GetSettingsComposer();
	ibFilterNodeDescription* node = NodeAt(UserFilter(), path);
	if (node == nullptr)
		return false;

	switch (col) {
	case eUse:
		node->m_use = value.GetBoolean();
		return true;
	case eLeftValue:
		SetOperand(composer, node->m_left, value.GetType() == ibValueTypes::TYPE_STRING ? FieldValue(composer, value.GetString()) : value);
		// A condition is used from the moment it names a field — as the settings window switches a line on once its
		// side is chosen.
		if (node->m_left.IsField())
			node->m_use = true;
		return true;
	case eComparison:
		if (group)
			node->m_groupKind = value.ConvertToEnumValue<ibFilterGroupKind>();
		else {
			node->m_comparison = value.ConvertToEnumValue<ibComparisonKind>();
			// WHAT IT COMPARES WITH FOLLOWS THE WORD: a comparison with a list has a list across it — what stood there its first
			// value — and one with a value has the list's first.
			if (!node->m_right.IsField() && ibComparisonTakesValue(node->m_comparison)) {
				const ibValue held = OperandValue(composer, node->m_right);
				ibValueValueList* list = nullptr;
				const bool isList = held.ConvertToValue(list) && list != nullptr;
				if (ibComparisonTakesList(node->m_comparison) && !isList) {
					ibValuePtr<ibValueValueList> made(new ibValueValueList());
					if (held.GetType() != ibValueTypes::TYPE_EMPTY)
						made->Add(held, ibString(), false, ibValue());
					SetOperand(composer, node->m_right, made);
				}
				else if (!ibComparisonTakesList(node->m_comparison) && isList) {
					std::vector<ibValue> values;
					list->GetListValues(values);
					SetOperand(composer, node->m_right, values.empty() ? ibValue() : values.front());
				}
			}
		}
		return true;
	case eRightValue:
		SetOperand(composer, node->m_right, value);
		return true;
	case eDisplayMode:
		node->m_display = value.ConvertToEnumValue<ibFilterDisplayMode>();
		return true;
	}
	return false;
}

//////////////////////////////////////////////////////////////////////
//               the sort                                           //
//////////////////////////////////////////////////////////////////////

ibValueModelSort::ibValueModelSort(ibValueModel* owner)
	: ibValueModelSort(owner, ibSettingsHolder::Create(owner))
{
}

ibValueModelSort::ibValueModelSort(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_compositionFieldCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eDirection, ibT("Direction"), _("Direction"),
			ibTypeDescription(g_enumSortDirectionCLSID)) }))
{
}

void ibValueModelSort::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	// The settings window's bar (settingsSortEditor.cpp).
	commands.emplace_back(eAddValue, ibT("Add"), _("Add"), g_picAddCLSID, ibT("Insert"), true).SetRowAction(ibRowAction::Add);
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete")).SetRowAction(ibRowAction::Delete);
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
}

void ibValueModelSort::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(field : string, direction = Ascending : SortDirection)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelSort::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	result = GetRowAt(GetLineItem(AppendLine(level, { eField, eDirection }, paParams)));
	return true;
}

size_t ibValueModelSort::GetLineCount(const ibLinePath& parent) const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return parent.empty() && settings != nullptr ? settings->m_sort.m_lines.size() : 0;
}

// It sorts by nothing until it names a field.
bool ibValueModelSort::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&UserSettings()->m_sort.m_lines, path.back());
}

bool ibValueModelSort::DoDeleteLine(const ibLinePath& path)
{
	return path.size() == 1 && EraseAt(&UserSettings()->m_sort.m_lines, path.back());
}

bool ibValueModelSort::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&UserSettings()->m_sort.m_lines, path.back(), to);
}

bool ibValueModelSort::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	const ibSortLineDescription& line = GetSettingsDesc()->m_sort.m_lines[path.back()];
	container = false;
	cells.insert_or_assign(eUse, ibValue(line.m_use));
	cells.insert_or_assign(eField, FieldValue(GetSettingsComposer(), line.m_path));
	cells.insert_or_assign(eDirection, ibValue::CreateEnumObject<ibValueEnumSortDirection>(
		line.m_ascending ? ibSortDirection_Ascending : ibSortDirection_Descending));
	return true;
}

bool ibValueModelSort::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	ibSortLineDescription& line = UserSettings()->m_sort.m_lines[path.back()];
	switch (col) {
	case eUse:
		line.m_use = value.GetBoolean();
		return true;
	case eField:
		line.m_path = FieldPathOf(value);
		return true;
	case eDirection:
		line.m_ascending = value.ConvertToEnumValue<ibSortDirection>() == ibSortDirection_Ascending;
		return true;
	}
	return false;
}

//////////////////////////////////////////////////////////////////////
//               the grouping                                       //
//////////////////////////////////////////////////////////////////////

ibValueModelGrouping::ibValueModelGrouping(ibValueModel* owner)
	: ibValueModelGrouping(owner, ibSettingsHolder::Create(owner))
{
}

ibValueModelGrouping::ibValueModelGrouping(ibValue* owner, std::shared_ptr<ibSettingsHolder> holder)
	: ibValueModelSettings(owner, std::move(holder), new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_compositionFieldCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eKind, ibT("Kind"), _("Kind"),
			ibTypeDescription(g_enumGroupKindCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(ePeriod, ibT("Period"), _("Period"),
			ibTypeDescription(g_enumGroupPeriodCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eFrom, ibT("From"), _("From"),
			ibTypeDescription(g_valueStringCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eTo, ibT("To"), _("To"),
			ibTypeDescription(g_valueStringCLSID)) }))
{
}

void ibValueModelGrouping::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	// The settings window's grouping bar (listSettings.cpp).
	commands.emplace_back(eAddValue, ibT("Add"), _("Add"), g_picAddCLSID, ibT("Insert"), true).SetRowAction(ibRowAction::Add);
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete")).SetRowAction(ibRowAction::Delete);
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
}

void ibValueModelGrouping::DescribeRows(ibMemberTable& helper, const ibLinePath& level) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(field : string, kind = Elements : GroupKind)"), eMethodAdd, ibNOT_FOUND);
	ibValueModelSettings::DescribeRows(helper, level);
}

bool ibValueModelGrouping::CallRows(const ibLinePath& level, long method, ibValue** paParams, ibValue& result)
{
	if (method != eMethodAdd)
		return ibValueModelSettings::CallRows(level, method, paParams, result);

	result = GetRowAt(GetLineItem(AppendLine(level, { eField, eKind }, paParams)));
	return true;
}

size_t ibValueModelGrouping::GetLineCount(const ibLinePath& parent) const
{
	const ibSettingsDescription* const settings = GetSettingsDesc();
	return parent.empty() && settings != nullptr ? settings->m_group.m_lines.size() : 0;
}

// It groups by nothing until it names a field.
bool ibValueModelGrouping::DoInsertLine(const ibLinePath& path)
{
	return path.size() == 1 && InsertAt(&UserSettings()->m_group.m_lines, path.back());
}

bool ibValueModelGrouping::DoDeleteLine(const ibLinePath& path)
{
	return path.size() == 1 && EraseAt(&UserSettings()->m_group.m_lines, path.back());
}

bool ibValueModelGrouping::DoMoveLine(const ibLinePath& path, size_t to)
{
	return path.size() == 1 && MoveAt(&UserSettings()->m_group.m_lines, path.back(), to);
}

bool ibValueModelGrouping::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	const ibGroupLineDescription& line = GetSettingsDesc()->m_group.m_lines[path.back()];
	container = false;
	cells.insert_or_assign(eUse, ibValue(line.m_use));
	cells.insert_or_assign(eField, FieldValue(GetSettingsComposer(), line.m_path));
	cells.insert_or_assign(eKind, ibValue::CreateEnumObject<ibValueEnumGroupKind>(line.m_kind));
	ibTotalsPeriod unit;
	cells.insert_or_assign(ePeriod, ibReadPeriodUnit(line.m_periods.m_unit, unit) ? ibValue::CreateEnumObject<ibValueEnumGroupPeriod>(unit) : ibValue());
	cells.insert_or_assign(eFrom, ibValue(line.m_periods.m_from));
	cells.insert_or_assign(eTo, ibValue(line.m_periods.m_to));
	return true;
}

bool ibValueModelGrouping::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetLineCount(ibLinePath()))
		return false;
	ibGroupLineDescription& line = UserSettings()->m_group.m_lines[path.back()];
	switch (col) {
	case eUse:
		line.m_use = value.GetBoolean();
		return true;
	case eField:
		line.m_path = FieldPathOf(value);
		return true;
	case eKind:
		line.m_kind = value.ConvertToEnumValue<ibQueryDimUnfold>();
		return true;
	case ePeriod:
		// Nothing — the date is grouped as it is.
		if (!value.IsEmpty() && value.GetClassType() != g_enumGroupPeriodCLSID)
			return false;
		line.m_periods.m_unit = value.IsEmpty() ? ibString() : ibPeriodUnitWord(value.ConvertToEnumValue<ibTotalsPeriod>());
		return true;
	case eFrom:
		line.m_periods.m_from = value.GetString();
		return true;
	case eTo:
		line.m_periods.m_to = value.GetString();
		return true;
	}
	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

// ⚠ THE SAME CLASS IDS THE WORDS CARRIED IN listFilter.cpp. An id is what a saved value is read
// back by, so moving a declaration must not move its id — a new one would re-read every stored
// comparison, direction and unfold as a type nobody has.
ENUM_TYPE_REGISTER(ibValueEnumComparisonKind,    "ComparisonKind",    g_enumComparisonKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumSortDirection,     "SortDirection",     g_enumSortDirectionCLSID);
ENUM_TYPE_REGISTER(ibValueEnumGroupKind,         "GroupKind",         g_enumGroupKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumFilterGroupKind,   "FilterGroupKind",   g_enumFilterGroupKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumFilterDisplayMode, "FilterDisplayMode", g_enumFilterDisplayModeCLSID);
ENUM_TYPE_REGISTER(ibValueEnumFilterNodeKind,    "FilterNodeKind",    g_enumFilterNodeKindCLSID);
ENUM_TYPE_REGISTER(ibValueEnumGroupPeriod,       "GroupPeriod",       g_enumGroupPeriodCLSID);

SYSTEM_TYPE_REGISTER(ibValueModelSettingsColumnCollection, "SettingsColumns", system_to_clsid("VL_STCL"));
SYSTEM_TYPE_REGISTER(ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo, "SettingsColumn", system_to_clsid("VL_STCI"));
SYSTEM_TYPE_REGISTER(ibValueModelSettingsLine, "SettingsLine", system_to_clsid("VL_STLN"));
SYSTEM_TYPE_REGISTER(ibValueModelSettingsRows, "SettingsRows", system_to_clsid("VL_STRW"));
