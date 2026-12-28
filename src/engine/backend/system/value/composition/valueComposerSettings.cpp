#include "backend/system/value/composition/valueComposerSettings.h"
#include "backend/compiler/typeCtor.h"

#include "backend/backend_composition.h"    // ibStoredValue / ibStoreValue — a condition's value, packed as the setting keeps it
#include "backend/backend_exception.h"      // IsEvalMode — a command is not run under a watch
#include "backend/choiceLinkResolver.h"     // a cell written as every holder writes one: adjusted, and what it governs emptied
#include "backend/composition/dataComposerInternal.h"         // ibComposerColumnTreeOf — how the printed columns hang
#include "backend/composition/drivers/compositionDriver.h"    // ibCompositionDriver — what the table's lines are printed into
#include "backend/query/queryColumn.h"      // kSyntheticKinds — the radix the tables' ids stand clear of
#include "backend/system/value/valueList.h"   // ibValueListOf — several values of a condition, as the list it keeps
#include "core/query/queryRender.h"         // ibQueryColumnFromPath — a field's path laid out as hops, once
#include "core/query/queryConstructorField.h"   // ibQueryConstructorField — what a walk ends in: the field's type
#include "core/picturePredefined.h"         // g_pic*CLSID — the tables' command icons

#include <algorithm>   // std::equal — an anchor standing on the level being read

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

// A ROW OF A SETTINGS TABLE, as a script holds it — its columns are its fields, read and written through the table.
class ibValueModelSettingsLine : public ibValueModel::ibValueModelReturnLine {
public:
	ibValueModelSettingsLine(ibValueModelSettings* owner, const ibDataViewItem& line)
		: ibValueModelReturnLine(line), m_owner(owner) {
		HoldOwnerModel(owner);   // the row speaks through the table; see the base
	}
	virtual ibValueModel* GetOwnerModel() const override { return m_owner; }
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override {
		return GetValueByMetaId(DoGetPMethods()->GetPropData(lPropNum), pvarPropVal);
	}
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override {
		return SetValueByMetaId(DoGetPMethods()->GetPropData(lPropNum), varPropVal);
	}
private:
	ibValueModelSettings* m_owner;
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

// A LINE MOVED BY ONE among its neighbours — false at either end, where there is nowhere to go.
template <class Line>
bool MoveLine(std::vector<Line>& lines, size_t at, bool up)
{
	if (at >= lines.size() || (up ? at == 0 : at + 1 >= lines.size()))
		return false;
	std::swap(lines[at], lines[up ? at - 1 : at + 1]);
	return true;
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

// A FIELD CELL WRITTEN — what was chosen, or a path typed as text.
ibString PathOf(const ibValue& value)
{
	ibValueCompositionField* field = nullptr;
	return value.ConvertToValue(field) && field != nullptr ? field->GetPath() : value.GetString();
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
//               the third kind                                     //
//////////////////////////////////////////////////////////////////////

ibValueModelSettings::ibValueModelSettings(ibValueModel* owner, ibValueModelSettingsColumnCollection* columns)
	: ibValueHoldingOwner(owner), m_owner(owner), m_composer(this), m_columns(columns), m_ownerView(new ibSettingsOwnerView(this))
{
	m_owner->GetDataViewModel()->AddNotifier(m_ownerView);   // …which owns it from here
}

// …and off the owner's views with it: the owner outlives its tables (it holds them), and its views go on being told.
ibValueModelSettings::~ibValueModelSettings()
{
	m_owner->GetDataViewModel()->RemoveNotifier(m_ownerView);   // which deletes it
}

// The part's own columns — the ones its owner lists under its node (ibValueModelSettingsTables::FillSourceExplorer).
const ibSourceDataObject::ibSourceExplorer* ibValueModelSettings::GetSourceExplorer() const
{
	ibSourceExplorer& table =
		m_sourceExplorer.Reset(GetClassName(), GetClassName(), ibNOT_FOUND, GetClassType(), /*tableSection*/true);
	for (unsigned int i = 0; i < m_columns->GetColumnCount(); ++i) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* column = m_columns->GetColumnInfo(i);
		table.AppendColumn(column, column->GetColumnId());
	}
	return &m_sourceExplorer;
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
	++m_linkedDepth;
	ibChoiceLinkResolver::ClearLinked(holder, id);
	--m_linkedDepth;
	if (m_linkedDepth == 0)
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
	: ibValueModelSettings(owner, new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Left value"),
			ibTypeDescription(g_compositionFieldCLSID)),
		// A condition compares by its kind; a group joins by its word — one cell, the word the row stands for.
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eComparison, ibT("Comparison"), _("Comparison"),
			ibTypeDescription(std::vector<ibClassId>{ g_enumComparisonKindCLSID, g_enumFilterGroupKindCLSID })),
		// The value is one of the owner's fields' — each line narrows it to its own field's (GetTypeLink).
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eValue, ibT("Value"), _("Right value"), owner),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eDisplayMode, ibT("DisplayMode"), _("Display mode"),
			ibTypeDescription(g_enumFilterDisplayModeCLSID)) }))
{
}

void ibValueModelFilter::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	// The settings window's bar, word for word and key for key (settingsFilterEditor.cpp).
	commands.emplace_back(eAddValue, ibT("Add"), _("New item"), g_picAddCLSID, ibT("Insert"), true);
	commands.emplace_back(eAddGroup, ibT("AddGroup"), _("New group"), g_picAddFolderCLSID, ibT("Ctrl+F9"));
	commands.emplace_back(eCopyValue, ibT("Copy"), _("Copy"), g_picCopyCLSID, ibT("F9"));
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete"));
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
	commands.emplace_back();
	commands.emplace_back(eGroupValue, ibT("Group"), _("Group conditions"), ibPictureDescription());
	commands.emplace_back(eUngroupValue, ibT("Ungroup"), _("Ungroup"), ibPictureDescription());
}

// The settings window's verbs (settingsFilterEditor.cpp), on the setting in force.
void ibValueModelFilter::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* /*srcForm*/)
{
	if (ibBackendException::IsEvalMode())
		return;

	// The line stood on, asked of the setting in force before the reader's is opened — a verb that finds nothing to
	// act on leaves the setting as it was.
	ibLinePath path = GetLinePath(ctx.m_selection);
	const ibFilterNodeDescription* standing = NodeAt(GetSettingsComposer().GetCurrentFilterDesc(), path);
	if (standing == nullptr) {
		if (lNumAction != eAddValue && lNumAction != eAddGroup)
			return;   // the root is not copied, deleted, moved or grouped: it is the filter
		path.clear();   // nothing, or the root, stood on: a new line goes under the root
	}
	else if (lNumAction == eUngroupValue && standing->m_kind != ibFilterNodeKind_Group)
		return;   // only a group is taken apart

	ibFilterDescription& filter = GetSettingsComposer().UserSettings().m_filter;
	ibFilterNodeDescription* node = NodeAt(filter, path);
	// The lines it stands among; a new line goes into the group stood on, beside the condition stood on, or under the root.
	const ibLinePath level = path.empty() ? ibLinePath{ 0 } : ibLinePath(path.begin(), path.end() - 1);
	const ibLinePath into = node != nullptr && node->m_kind == ibFilterNodeKind_Group ? path : level;
	std::vector<ibFilterNodeDescription>* owner = LevelAt(filter, level);
	std::vector<ibFilterNodeDescription>* target = LevelAt(filter, into);
	const size_t at = path.empty() ? 0 : path.back();

	// THE ROW OF THE LEVEL'S LAST PLACE, read while it stands: a command that takes a line out of the level (Delete, a
	// group of nothing taken apart) leaves that place — the lines after the one taken out step up into the places before
	// them.
	const size_t count = owner != nullptr ? owner->size() : 0;
	ibDataViewItem last;
	if (count != 0) {
		ibLinePath place = level;
		place.push_back(count - 1);
		last = GetLineItem(place);
	}

	// Where the line the command made, or the one it moved, stands after it.
	ibLinePath made, moved;
	switch (lNumAction) {
	case eAddValue:
		// Switched off until it names a field: the setting is the live one, and a condition comparing nothing would
		// read the owner by it at once (WriteLine switches it on with the field).
		ibFilterDescription::Append(*target, ibString(), ibComparisonKind_Equal, ibDataNode(), false);
		made = into;
		made.push_back(target->size() - 1);
		break;
	case eAddGroup:
		ibFilterDescription::AppendGroup(*target, ibFilterGroupKind_And);
		made = into;
		made.push_back(target->size() - 1);
		break;
	case eCopyValue: {
		// A copy is the same answers, beside the line — taken before the insert, which may move the vector it lives in.
		const ibFilterNodeDescription copy = *node;
		owner->insert(owner->begin() + at + 1, copy);
		made = level;
		made.push_back(at + 1);
		break;
	}
	case eDeleteValue:
		owner->erase(owner->begin() + at);
		break;
	case eMoveUpValue:
	case eMoveDownValue:
		if (!MoveLine(*owner, at, lNumAction == eMoveUpValue))
			return;
		moved = level;
		moved.push_back(lNumAction == eMoveUpValue ? at - 1 : at + 1);
		break;
	case eGroupValue: {
		// In place of the line, holding it — its order among the rest is kept.
		ibFilterNodeDescription wrapper;
		wrapper.m_kind = ibFilterNodeKind_Group;
		wrapper.m_groupKind = ibFilterGroupKind_And;
		wrapper.m_children.push_back(*node);
		(*owner)[at] = std::move(wrapper);
		break;
	}
	case eUngroupValue: {
		// The children take the group's place, in their own order — copied out first: the splice moves the vector the
		// group lives in.
		const std::vector<ibFilterNodeDescription> children = node->m_children;
		owner->erase(owner->begin() + at);
		owner->insert(owner->begin() + at, children.begin(), children.end());
		break;
	}
	default:
		return;
	}
	const bool shrank = owner != nullptr && owner->size() < count;
	RefetchOwner();
	// …and the table stands on the line made, goes with the line moved, or loses the place a line taken out left — a row
	// here is its place (GetLineItem).
	if (const ibDataViewItem row = GetLineItem(made); row.IsOk())
		GetDataViewModel()->ItemInserted(row.GetParentItem(), row);
	if (const ibDataViewItem row = GetLineItem(moved); row.IsOk())
		GetDataViewModel()->ItemMoved(row.GetParentItem(), ctx.m_selection, row);
	if (shrank && last.IsOk())
		GetDataViewModel()->ItemDeleted(last.GetParentItem(), last);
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
		link.m_source.AppendSource(eField);
		return link;
	}();
	return id == eValue ? s_byField : ibValueModelSettings::GetTypeLink(id);
}

size_t ibValueModelFilter::GetLineCount(const ibLinePath& parent) const
{
	if (parent.empty())
		return 1;   // the root
	const auto level = LevelAt(GetSettingsComposer().GetCurrentFilterDesc(), parent);
	return level != nullptr ? level->size() : 0;
}

bool ibValueModelFilter::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const ibDataComposer& composer = GetSettingsComposer();
	// THE ROOT SAYS WHAT IT IS — the filter — and joins its lines by its word, where a group's stands.
	if (IsRoot(path)) {
		container = true;
		cells.insert_or_assign(eField, ibValue(_("Filter")));
		cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(composer.GetCurrentFilterDesc().m_rootKind));
		return true;
	}
	const ibFilterNodeDescription* node = NodeAt(composer.GetCurrentFilterDesc(), path);
	if (node == nullptr)
		return false;

	container = node->m_kind == ibFilterNodeKind_Group;
	cells.insert_or_assign(eUse, ibValue(node->m_use));
	cells.insert_or_assign(eDisplayMode, ibValue::CreateEnumObject<ibValueEnumFilterDisplayMode>(node->m_display));
	if (container) {
		cells.insert_or_assign(eField, ibValue());
		cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumFilterGroupKind>(node->m_groupKind));
		cells.insert_or_assign(eValue, ibValue());
		return true;
	}
	cells.insert_or_assign(eField, node->m_left.IsField() ? OperandValue(composer, node->m_left) : FieldValue(composer, ibString()));
	cells.insert_or_assign(eComparison, ibValue::CreateEnumObject<ibValueEnumComparisonKind>(node->m_comparison));
	cells.insert_or_assign(eValue, OperandValue(composer, node->m_right));
	return true;
}

bool ibValueModelFilter::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	// The root takes its word alone.
	if (IsRoot(path)) {
		if (col != eComparison || value.GetClassType() != g_enumFilterGroupKindCLSID)
			return false;
		GetSettingsComposer().UserSettings().m_filter.m_rootKind = value.ConvertToEnumValue<ibFilterGroupKind>();
		return true;
	}

	// The line is asked of the setting in force first, so a write that finds nothing opens nothing.
	const ibFilterNodeDescription* standing = NodeAt(GetSettingsComposer().GetCurrentFilterDesc(), path);
	if (standing == nullptr)
		return false;
	const bool group = standing->m_kind == ibFilterNodeKind_Group;
	if (group && col != eUse && col != eComparison)
		return false;
	// A word of the other kind is not this row's: a group joins by a group's word, a condition compares by a kind.
	if (col == eComparison && value.GetClassType() != (group ? g_enumFilterGroupKindCLSID : g_enumComparisonKindCLSID))
		return false;

	ibDataComposer& composer = GetSettingsComposer();
	ibFilterNodeDescription* node = NodeAt(composer.UserSettings().m_filter, path);
	if (node == nullptr)
		return false;

	switch (col) {
	case eUse:
		node->m_use = value.GetBoolean();
		return true;
	case eField:
		SetOperand(composer, node->m_left, value.GetType() == ibValueTypes::TYPE_STRING ? FieldValue(composer, value.GetString()) : value);
		// A condition is used from the moment it names a field — as the settings window switches a line on once its
		// side is chosen.
		if (node->m_left.IsField())
			node->m_use = true;
		return true;
	case eComparison:
		if (group)
			node->m_groupKind = value.ConvertToEnumValue<ibFilterGroupKind>();
		else
			node->m_comparison = value.ConvertToEnumValue<ibComparisonKind>();
		return true;
	case eValue:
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
	: ibValueModelSettings(owner, new ibValueModelSettingsColumnCollection({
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
	commands.emplace_back(eAddValue, ibT("Add"), _("Add"), g_picAddCLSID, ibT("Insert"), true);
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete"));
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
}

void ibValueModelSort::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* /*srcForm*/)
{
	if (ibBackendException::IsEvalMode())
		return;

	const ibLinePath path = GetLinePath(ctx.m_selection);
	const bool standing = path.size() == 1 && path.back() < GetSettingsComposer().GetCurrentSortDesc().m_lines.size();
	if (!standing && lNumAction != eAddValue)
		return;

	std::vector<ibSortLineDescription>& lines = GetSettingsComposer().UserSettings().m_sort.m_lines;
	// The row of the last place, read while it stands: a line deleted leaves that place (see the filter's).
	const size_t count = lines.size();
	const ibDataViewItem last = count != 0 ? GetLineItem({ count - 1 }) : ibDataViewItem();
	// Where the line the command made, or the one it moved, stands after it.
	ibLinePath made, moved;
	switch (lNumAction) {
	case eAddValue:
		// After the line stood on, or last; it sorts by nothing until it names a field.
		made = { standing ? path.back() + 1 : lines.size() };
		lines.insert(lines.begin() + made.back(), ibSortLineDescription());
		break;
	case eDeleteValue:
		lines.erase(lines.begin() + path.back());
		break;
	case eMoveUpValue:
	case eMoveDownValue:
		if (!MoveLine(lines, path.back(), lNumAction == eMoveUpValue))
			return;
		moved = { lNumAction == eMoveUpValue ? path.back() - 1 : path.back() + 1 };
		break;
	default:
		return;
	}
	const bool shrank = lines.size() < count;
	RefetchOwner();
	// …and the table stands on the line made, goes with the line moved, or loses the place a line deleted left — a row
	// here is its place (GetLineItem).
	if (const ibDataViewItem row = GetLineItem(made); row.IsOk())
		GetDataViewModel()->ItemInserted(row.GetParentItem(), row);
	if (const ibDataViewItem row = GetLineItem(moved); row.IsOk())
		GetDataViewModel()->ItemMoved(row.GetParentItem(), ctx.m_selection, row);
	if (shrank && last.IsOk())
		GetDataViewModel()->ItemDeleted(last.GetParentItem(), last);
}

size_t ibValueModelSort::GetLineCount(const ibLinePath& parent) const
{
	return parent.empty() ? GetSettingsComposer().GetCurrentSortDesc().m_lines.size() : 0;
}

bool ibValueModelSort::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const std::vector<ibSortLineDescription>& lines = GetSettingsComposer().GetCurrentSortDesc().m_lines;
	if (path.size() != 1 || path.back() >= lines.size())
		return false;
	const ibSortLineDescription& line = lines[path.back()];
	container = false;
	cells.insert_or_assign(eUse, ibValue(line.m_use));
	cells.insert_or_assign(eField, FieldValue(GetSettingsComposer(), line.m_path));
	cells.insert_or_assign(eDirection, ibValue::CreateEnumObject<ibValueEnumSortDirection>(
		line.m_ascending ? ibSortDirection_Ascending : ibSortDirection_Descending));
	return true;
}

bool ibValueModelSort::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetSettingsComposer().GetCurrentSortDesc().m_lines.size())
		return false;
	ibSortLineDescription& line = GetSettingsComposer().UserSettings().m_sort.m_lines[path.back()];
	switch (col) {
	case eUse:
		line.m_use = value.GetBoolean();
		return true;
	case eField:
		line.m_path = PathOf(value);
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
	: ibValueModelSettings(owner, new ibValueModelSettingsColumnCollection({
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eUse, ibT("Use"), _("Use"),
			ibTypeDescription(g_valueBooleanCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eField, ibT("Field"), _("Field"),
			ibTypeDescription(g_compositionFieldCLSID)),
		new ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo(eKind, ibT("Kind"), _("Kind"),
			ibTypeDescription(g_enumGroupKindCLSID)) }))
{
}

void ibValueModelGrouping::GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& commands) const
{
	// The settings window's grouping bar (listSettings.cpp).
	commands.emplace_back(eAddValue, ibT("Add"), _("Add"), g_picAddCLSID, ibT("Insert"), true);
	commands.emplace_back(eDeleteValue, ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete"));
	commands.emplace_back();
	commands.emplace_back(eMoveUpValue, ibT("MoveUp"), _("Move up"), g_picMoveUpCLSID, ibT("Ctrl+Shift+Up"));
	commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID, ibT("Ctrl+Shift+Down"));
}

void ibValueModelGrouping::CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* /*srcForm*/)
{
	if (ibBackendException::IsEvalMode())
		return;

	const ibLinePath path = GetLinePath(ctx.m_selection);
	const bool standing = path.size() == 1 && path.back() < GetSettingsComposer().GetCurrentGroupDesc().m_lines.size();
	if (!standing && lNumAction != eAddValue)
		return;

	std::vector<ibGroupLineDescription>& lines = GetSettingsComposer().UserSettings().m_group.m_lines;
	// The row of the last place, read while it stands: a line deleted leaves that place (see the filter's).
	const size_t count = lines.size();
	const ibDataViewItem last = count != 0 ? GetLineItem({ count - 1 }) : ibDataViewItem();
	// Where the line the command made, or the one it moved, stands after it.
	ibLinePath made, moved;
	switch (lNumAction) {
	case eAddValue:
		// After the level stood on, or innermost; it groups by nothing until it names a field.
		made = { standing ? path.back() + 1 : lines.size() };
		lines.insert(lines.begin() + made.back(), ibGroupLineDescription());
		break;
	case eDeleteValue:
		lines.erase(lines.begin() + path.back());
		break;
	case eMoveUpValue:
	case eMoveDownValue:
		if (!MoveLine(lines, path.back(), lNumAction == eMoveUpValue))
			return;
		moved = { lNumAction == eMoveUpValue ? path.back() - 1 : path.back() + 1 };
		break;
	default:
		return;
	}
	const bool shrank = lines.size() < count;
	RefetchOwner();
	// …and the table stands on the line made, goes with the line moved, or loses the place a line deleted left — a row
	// here is its place (GetLineItem).
	if (const ibDataViewItem row = GetLineItem(made); row.IsOk())
		GetDataViewModel()->ItemInserted(row.GetParentItem(), row);
	if (const ibDataViewItem row = GetLineItem(moved); row.IsOk())
		GetDataViewModel()->ItemMoved(row.GetParentItem(), ctx.m_selection, row);
	if (shrank && last.IsOk())
		GetDataViewModel()->ItemDeleted(last.GetParentItem(), last);
}

size_t ibValueModelGrouping::GetLineCount(const ibLinePath& parent) const
{
	return parent.empty() ? GetSettingsComposer().GetCurrentGroupDesc().m_lines.size() : 0;
}

bool ibValueModelGrouping::ReadLine(const ibLinePath& path, ibRowMetaValues& cells, bool& container) const
{
	const std::vector<ibGroupLineDescription>& lines = GetSettingsComposer().GetCurrentGroupDesc().m_lines;
	if (path.size() != 1 || path.back() >= lines.size())
		return false;
	const ibGroupLineDescription& line = lines[path.back()];
	container = false;
	cells.insert_or_assign(eUse, ibValue(line.m_use));
	cells.insert_or_assign(eField, FieldValue(GetSettingsComposer(), line.m_path));
	cells.insert_or_assign(eKind, ibValue::CreateEnumObject<ibValueEnumGroupKind>(line.m_kind));
	return true;
}

bool ibValueModelGrouping::WriteLine(const ibLinePath& path, ibModelId col, const ibValue& value)
{
	if (path.size() != 1 || path.back() >= GetSettingsComposer().GetCurrentGroupDesc().m_lines.size())
		return false;
	ibGroupLineDescription& line = GetSettingsComposer().UserSettings().m_group.m_lines[path.back()];
	switch (col) {
	case eUse:
		line.m_use = value.GetBoolean();
		return true;
	case eField:
		line.m_path = PathOf(value);
		return true;
	case eKind:
		line.m_kind = value.ConvertToEnumValue<ibQueryDimUnfold>();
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

SYSTEM_TYPE_REGISTER(ibValueModelSettingsColumnCollection, "SettingsColumns", system_to_clsid("VL_STCL"));
SYSTEM_TYPE_REGISTER(ibValueModelSettingsColumnCollection::ibValueModelSettingsColumnInfo, "SettingsColumn", system_to_clsid("VL_STCI"));
SYSTEM_TYPE_REGISTER(ibValueModelSettingsLine, "SettingsLine", system_to_clsid("VL_STLN"));
