#include "tableBox.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode (control -> node)

#include "form.h"

#include "backend/system/value/valueTable.h"
#include "backend/system/value/valueArray.h"   // the references a search's text finds, as one list
#include "backend/system/value/valueList.h"    // ibValueListOf — …as the list a condition keeps
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaData.h"                 // FindAnyObjectByFilter (dot-path metaId -> name)
#include "backend/featureOption/featureOptionGate.h"   // ibFeatureOptionGate::IsAvailable — a tabular section this base does not use
#include "backend/settings/settingsComposer.h"          // the reader's shelf — the setting marked "restore on open" goes on here
#include "backend/system/systemManager.h"               // ibValueSystemFunction::Message — a mark whose setting is gone is said
#include "backend/composition/dataComposer.h"           // the composer a header click sorts through
#include "core/query/queryRender.h"                     // ibQueryColumnFromPath — a field's path as the hops a source walks
#include "core/query/queryConstructorField.h"           // ibQueryConstructorField — what the walk ends in
#include "core/formatString.h"                       // ibFormatString — a column's format, found once per fetch
#include "core/inputMask.h"                          // ibInputMask — …and its mask, the same way
#include "formAttribute.h"                              // the attribute this box is bound to — its source IS the address
#include "backend/srcDataObject.h"                      // …and the source answers with the guid of what it reads
#include "backend/appData.h"
#include "backend/backend_exception.h"                  // ibBackendException — a folder the table no longer holds, said
#include "backend/backend_picture.h"                    // ibBackendPicture::SendPicture — a row's picture, by its id
#include "frmserver/visualView/visualHost.h"            // IsStudioHost — what the form is held by

#include <algorithm>
#include <optional>
#include <unordered_map>   // the rows handed out, filed by the number their identity hashes to — a re-read's carry-over
#include <unordered_set>   // …and those of them read again

#include "core/scopeGuard.h"   // ibON_BLOCK_EXIT_SET - a fetch's reads are its own, however it ends

// HOW MANY ROWS ONE FETCH MAY ASK FOR, and how many the table keeps handed out at once. Past the
// second, the rows furthest from where the client reads are forgotten (TrimRows).
static const int s_maxFetchCount = 500;
static const size_t s_maxFetchedRows = 2000;

//***********************************************************************************
//*                                 Special tablebox func                           *
//***********************************************************************************

// Single point: resolve a dot-path column's value for ONE row (asked per shown cell by the column's
// UpdateCell, and by Find for the value it looks for). The model stays a plain id->value source: the FIRST
// hop is a real row column it resolves; the deeper hops walk the reference by attribute name. A plain column
// (row-relative tail <= 1) returns false — the cell falls through to the model.
// A dot-path column reaches past the tablebox prefix + one row column (>= 2 row-relative hops).
bool ibValueModelTableBox::IsPathColumn(const ibValueModelTableBoxColumn* column) const
{
	return column != nullptr && column->GetSourcePath().size() > GetSourcePath().size() + 1;
}

// A column whose path does NOT lie under this tablebox's own bound prefix is rooted at a DIFFERENT
// form source — the object ABOVE the table (its header). A normal column shares the tablebox's whole
// prefix, then diverges into its own column id / dot-walk; a foreign column diverges WITHIN the
// prefix (or is shorter than it). (Mode 2 — column from the header object.) …So is one whose hop past
// the prefix is no column of the rows: a FIELD of the table (a column's total) — any field may stand in
// a table, one value in every row, read through the form as the header's is.
bool ibValueModelTableBox::IsForeignColumn(const ibValueModelTableBoxColumn* column) const
{
	if (column == nullptr)
		return false;
	const std::vector<ibSourceHop>& colPath = column->GetSourcePath();
	const std::vector<ibSourceHop>& myPath = GetSourcePath();
	if (colPath.empty())
		return false;
	for (size_t i = 0; i < myPath.size(); ++i) {
		if (i >= colPath.size() || colPath[i].m_id != myPath[i].m_id)
			return true;   // diverges from (or is shorter than) the tablebox prefix -> foreign root (structural, by id)
	}
	if (myPath.empty() || colPath.size() != myPath.size() + 1 || m_tableModel == nullptr)
		return false;
	const ibValueModel::ibValueModelColumnCollection* const columns = m_tableModel->GetColumnCollection();
	return columns != nullptr && !columns->HasColumnId(colPath.back().m_id);
}

bool ibValueModelTableBox::ResolveCellValue(const ibDataViewItem& item,
	const ibValueModelTableBoxColumn* column, ibValue& out) const
{
	// FOREIGN-root column (Mode 2): pulls from a form source ABOVE this tablebox (the header object),
	// not from a row of the bound table. Resolve it ONCE through the form — the value is the same for
	// every row of the tabular section (the header is constant across the lines). Read-only. The
	// primitive is the same the studio read uses (GetControlValue's dotted-path branch).
	if (IsForeignColumn(column))
		return m_formOwner != nullptr && m_formOwner->GetValueByAttributePath(column->GetSourceDesc(), out);

	// One hop past the prefix = a plain row column (the dumb model has it) — not ours.
	if (m_tableModel == nullptr || !IsPathColumn(column))
		return false;

	const std::vector<ibSourceHop>& colPath = column->GetSourcePath();
	const size_t prefix = GetSourcePath().size();   // row-relative tail starts here

	// The table STARTS the walk at the row (the first row-relative hop yields a source cell) and TRANSFERS the
	// deeper hops to that source object — ONE entry, like a control resolving an attribute path off the form.
	return m_tableModel->GetItemValueByPath(item, colPath, prefix, out);
}

bool ibValueModelTableBox::GetControlValue(ibValue& pvarControlVal) const
{
	if (m_tableModel == nullptr) {
		if (appData->StudioMode()) {
			if (!m_propertySource->IsEmptyProperty()) {
				if (!m_propertySource->IsEmptyProperty() && m_formOwner != nullptr &&
					m_formOwner->GetValueByAttributePath(m_propertySource->GetValueAsSourceDesc(), pvarControlVal)) {
					return true;   // attribute-table / dotted path -> read-only walk
				}
			}
		}
		return false;
	}
	pvarControlVal = m_tableModel;
	return true;
}

bool ibValueModelTableBox::SetControlValue(const ibValue& varControlVal)
{
	m_tableModel = varControlVal.ConvertToType<ibValueModel>();

	return true;
}

// Depth-first through the control tree, columns in the order they will be shown in.
// A column is no longer always a direct child — it may sit inside a column GROUP, and
// groups nest — so the table walks the tree instead of looping over its children,
// which would silently see none of the grouped ones.
void ibValueModelTableBox::CollectColumns(const ibValueFrame* parent,
	std::vector<ibValueModelTableBoxColumn*>& out)
{
	if (parent == nullptr)
		return;

	for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {

		ibValueFrame* child = parent->GetChild(idx);
		if (child == nullptr)
			continue;

		// dynamic_cast, NOT ConvertToType: the latter goes through CastValue, which
		// answers null for a value whose m_typeClass is TYPE_EMPTY — and a control is
		// such a value. Asking it here silently returned "no columns" for every table
		// in the product, which is what the original code avoided by casting plainly.
		ibValueModelTableBoxColumn* column = dynamic_cast<ibValueModelTableBoxColumn*>(child);
		if (column != nullptr) {
			out.push_back(column);
			continue;
		}

		// A group holds columns (and groups) — walk into it.
		if (dynamic_cast<ibValueModelTableBoxColumnGroup*>(child) != nullptr)
			CollectColumns(child, out);
	}
}


// A COLUMN THE SOURCE PUT IN A GROUP GOES INTO THAT GROUP. The name comes from the source
// (ibSourceExplorer::GetSourceGroup) — the columns of one family say the same thing there,
// and the register's dimension slots are the case this exists for: twelve of them in one
// row is a journal nobody can read, the same twelve in two stacks fit the screen.
ibValueFrame* ibValueModelTableBox::GetColumnGroupHolder(const ibString& group, bool* created)
{
	if (created != nullptr)
		*created = false;

	if (group.IsEmpty())
		return this;

	// The group's control name is the table's plus the family name, which is what makes it
	// findable — so a second column of the family lands in the SAME group, whether or not
	// it came right after the first.
	const ibString groupName = GetControlName() + group;

	for (unsigned int idx = 0; idx < GetChildCount(); idx++) {
		ibValueFrame* child = GetChild(idx);
		if (dynamic_cast<ibValueModelTableBoxColumnGroup*>(child) != nullptr
			&& child->GetControlName() == groupName)
			return child;
	}

	ibASSERT(m_formOwner);
	ibValueModelTableBoxColumnGroup* newGroup =
		m_formOwner->CreateControl<ibValueModelTableBoxColumnGroup>(g_controlTableBoxColumnGroupCLSID, this);
	if (newGroup == nullptr)
		return this;

	newGroup->SetControlName(groupName);
	newGroup->SetCaption(group);

	if (created != nullptr)
		*created = true;

	return newGroup;
}

void ibValueModelTableBox::AddColumn()
{
	ibASSERT(m_formOwner);

	// A BARE view column — NO source, and NO storage column injected into the bound value-table.
	// A tablebox column on the form is a VIEW that BINDS (through its Source, which may be a dotted path to
	// another / composite field) to a field the user picks; it must not silently add a fourth column to the
	// value-table's schema (that schema is edited via the attribute's own "Add column"). Auto-adding one both
	// duplicated the schema and froze the value-table column id to the CONTROL id (a different id space) — a
	// serialization hazard. Source-less, the new column stays hidden until the user binds it (visibility gate
	// in ibValueModelTableBoxColumn::IsColumnShown), exactly like any other unbound source control.
	m_formOwner->NewObject(g_controlTableBoxColumnCLSID, this);
}

void ibValueModelTableBox::AddColumnGroup()
{
	ibASSERT(m_formOwner);

	m_formOwner->NewObject(g_controlTableBoxColumnGroupCLSID, this);
}

void ibValueModelTableBox::CreateColumnCollection()
{
	if (m_formOwner == nullptr)
		return;

	// Through the form, which tells the host that draws them — in the studio and on an open form alike.
	while (GetChildCount() != 0)
		m_formOwner->RemoveControl(GetChild(0));

	const ibSourceDescription& bound = GetSourceDesc();
	if (bound.IsOk()) {
		// WALK the path from the head attribute DOWN to the node it reaches: a tabular section is a CHILD of the
		// object's explorer (its own helpers are the columns); a list attribute IS the head. The columns come
		// FAMILY-BLIND from that explorer — a metaobject source yields its attributes, a queryable dynamic list its
		// query columns.
		const std::vector<ibSourceHop>& path = bound.GetPath();
		ibBackendSourceHolder* holder = FindSourceHolder(bound.GetFirst());
		const ibSourceDataObject* source = holder != nullptr ? holder->GetSourceValue() : nullptr;
		std::vector<ibValue> held;   // what the walk stepped through, alive while its level is read
		const ibSourceExplorer* explorer = source != nullptr ? source->WalkColumns(path, 1, held) : nullptr;
		if (explorer == nullptr)
			return;

		// SNAPSHOT the columns BEFORE creating any control: a column's SetSource re-materialises the holder's
		// source, and a source whose explorer is made anew on each ask (a value table) CLEARS the helper vector
		// this would read through — only the FIRST column would read real data. A table among the fields is no
		// column.
		struct ColumnSnap { ibSourceId id; ibString name; ibString group; bool visible; };
		std::vector<ColumnSnap> snaps;
		for (unsigned int idx = 0; idx < explorer->GetHelperCount(); idx++) {
			const ibSourceExplorer* field = explorer->GetHelper(idx);
			if (field == nullptr || field->IsTableSection() || field->IsField())
				continue;
			snaps.push_back({ field->GetSourceId(), field->GetSourceName(), field->GetSourceGroup(), field->IsVisible() });
		}

		for (const ColumnSnap& snap : snaps) {
			// COLUMNS THAT NAME THE SAME FAMILY COME OUT IN ONE GROUP (GetColumnGroupHolder).
			ibValueModelTableBoxColumn* column = m_formOwner->CreateControl<ibValueModelTableBoxColumn>(
				g_controlTableBoxColumnCLSID, GetColumnGroupHolder(snap.group));
			if (column == nullptr)
				continue;
			column->SetControlName(GetControlName() + snap.name);
			// A table of one column shows it, whatever the source says of it.
			column->SetVisibleColumn(snap.visible || snaps.size() == 1);
			// The table's own hops (with any pinned types), then the field. Its caption is not written: a column
			// is captioned by what it is bound to while it has no Title of its own.
			ibSourceDescription columnDesc;
			for (const ibSourceHop& hop : path)
				columnDesc.AppendSource(hop.m_id, hop.m_type);
			columnDesc.AppendSource(snap.id);
			column->SetSource(columnDesc);
		}
		return;
	}

	// BOUND BY NONE — a value handed from code, or a table given only a Type: the model's own columns, each reading
	// its column of the model, captioned as the model captions it.
	ibValueModel::ibValueModelColumnCollection* columns = m_tableModel != nullptr ? m_tableModel->GetColumnCollection() : nullptr;
	if (columns == nullptr)
		return;

	for (unsigned int idx = 0; idx < columns->GetColumnCount(); idx++) {
		ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* columnInfo = columns->GetColumnInfo(idx);
		if (columnInfo == nullptr)
			continue;
		ibValueModelTableBoxColumn* column =
			m_formOwner->CreateControl<ibValueModelTableBoxColumn>(g_controlTableBoxColumnCLSID, this);
		if (column == nullptr)
			continue;
		const ibTypeDescription& columnType = columnInfo->GetColumnType();
		if (columnType.IsOk())
			column->SetDefaultMetaType(columnType);
		else
			column->SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		column->SetCaption(columnInfo->GetColumnCaption());
		column->SetWidthColumn(columnInfo->GetColumnWidth());
		column->SetModelColumn(columnInfo->GetColumnId());
		// …of the view its type gives, as a column a builder binds (SetSource).
		column->SetDefaultView();
	}
}

void ibValueModelTableBox::CreateTable(bool recreateModel) {

	if (recreateModel && m_tableModel != nullptr) m_tableModel = nullptr;

	if (m_tableModel == nullptr) {

		m_tableModel = ibTypeControlFactory::CreateValue();

		if (m_tableModel != nullptr) {
			// Through the WALK, not the children: a column inside a group is still a
			// column of this table and must reach the model like any other.
			std::vector<ibValueModelTableBoxColumn*> columns;
			CollectColumns(this, columns);
			for (ibValueModelTableBoxColumn* columnTable : columns) {
				ibValueModel::ibValueModelColumnCollection* columnData = m_tableModel->GetColumnCollection();
				if (columnData == nullptr) continue;
				ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* column_info = columnData->AddColumn(
					columnTable->GetControlName(),
					columnTable->GetTypeDesc(),
					columnTable->GetCaption(),
					columnTable->GetWidthColumn()
				);

				if (column_info != nullptr) column_info->SetColumnId(columnTable->GetControlId());
			}
		}
	}
}

// ⭐ THE ADDRESS OF THIS LIST'S SAVED SETTINGS — asked of the ATTRIBUTE this box is bound to, through
// its own source: its kind (GetTypeGuid), the metaobject it reads, so "my settings for the Products
// list" is one address however many windows show it, and redrawing the control does not lose them.
ibGuid ibValueModelTableBox::SettingsObjectKey() const
{
	if (m_formOwner == nullptr || m_propertySource->IsEmptyProperty())
		return ibNullGuid;

	// The HEAD of the binding is the form's attribute — the deeper hops are how it walked from there.
	const ibFormAttributeValue* attribute = m_formOwner->FindAttributeById(GetSourceDesc().GetFirst());
	if (attribute == nullptr)
		return ibNullGuid;

	const ibSourceDataObject* source = attribute->GetSourceValue();
	if (source == nullptr)
		return ibNullGuid;   // an attribute holding no source shows nothing to configure

	return source->GetTypeGuid();
}

void ibValueModelTableBox::CreateModel(bool recreateModel)
{
	if (!m_propertySource->IsEmptyProperty()) {

		// What the binding yields comes in through the door any value comes into the table by (SetControlValue), as a
		// grid's does: a model only if it is one. Read straight into the model's holder, it was called as a model
		// whatever it was - a form's object was, through another class's table of methods (#787). Asked first
		// (ConvertToValue): the door's cast refuses anything else outside the studio, and the form fell with it.
		ibValue bound;
		ibValueModel* model = nullptr;
		if (m_formOwner != nullptr && m_formOwner->GetValueByAttributePath(m_propertySource->GetValueAsSourceDesc(), bound)
			&& bound.ConvertToValue(model))
			SetControlValue(bound);

		CreateTable(false);
	}
	else if (m_tableModel != nullptr && m_propertySource->GetValueAsTypeDesc() != m_tableModel->GetSourceClassType()) {
		CreateTable(true);
	}
	else {
		CreateTable(recreateModel);
	}
}

void ibValueModelTableBox::RefreshModel(bool recreateModel)
{
	ibValueModelTableBox::CreateModel(recreateModel);
}

void ibValueModelTableBox::ApplyCurrentLine(ibValueModel::ibValueModelReturnLine* line)
{
	// NOTHING ELSE TO MOVE. The client's cursor follows from the frame (CurrentRow) and from the next
	// fetch, which positions on this row when no anchor is given — the row a filter or a refresh
	// re-reads is the row the client comes back to. A stub (FindRowValue: the key alone) is replaced
	// by the real row the moment a fetch hands that row out.
	m_tableCurrentLine = line;
	// …and the form, not the table alone: a field bound through its current row reads the new row on this update.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(GetOwnerForm());

	// OnActivateRow is intentionally NOT fired here — the line
	// passed in for programmatic restore is often a stub from
	// FindRowValue (GUID-only, body empty) and the user-side handler
	// would crash reading unpopulated columns.  The client's cursor
	// goes through OnCurrentRowChanged, which fires the event with a
	// real fetched row.  For "new row created" observation use OnAddRow.
}

////////////////////////////////////////////////////////////////////////////////////

ibSourceDataObject* ibValueModelTableBox::GetSourceObject() const
{
	return m_formOwner ? m_formOwner->GetSourceObject() : nullptr;
}

// ⭐⭐ A CELL OF ITS CURRENT ROW STANDS IN TWO PLACES AT ONCE, and a link may name a field in either: the other cells of
// THE ROW, and the attributes of the OBJECT above the section. So the holder is given both — the row, and the source
// the form is bound to — and the reading tries them in that order (choiceLinkResolver.cpp). A link by type is simply
// the choice of a field, of the tabular section or of the header (Max, 2026-09-23). Asked by its column editing the
// row, and by a field bound through the row (Box.CurrentRow.X), which edits the same cell.
ibChoiceHolder ibValueModelTableBox::GetChoiceHolder() const
{
	// ⭐ THE ROW, EVEN BEFORE ONE STANDS — no row current (the studio's form, a table nothing was clicked in yet), the
	// table itself with an empty row: a column still stands among its row's cells, read by id, and a cell the empty row
	// cannot answer falls through to the header. Without it a column's neighbours in the studio were the header's alone,
	// named bare, and the row's cells were never offered (2026-12-16).
	ibValueModel::ibValueModelReturnLine* currentLine = GetCurrentLine();
	ibChoiceHolder holder = currentLine != nullptr
		? ibChoiceHolder(currentLine->GetOwnerModel(), currentLine->GetLineItem())
		: ibChoiceHolder(GetTableModel(), ibDataViewItem());
	if (m_formOwner != nullptr)
		holder.m_source = m_formOwner->GetSourceObject();   // …and the header, for a link that names it
	return holder;
}

bool ibValueModelTableBox::IsMainSourceBound() const
{
	// This table IS the form's main source when its WHOLE binding path is the main attribute (a single hop).
	// A NESTED source (a tabular section — path [mainAttr, section]) only has the main attribute as its HEAD,
	// not as its own source; it is a distinct list.
	const ibSourceDescription& desc = m_propertySource->GetValueAsSourceDesc();
	if (desc.GetHopCount() != 1)
		return false;
	ibBackendSourceHolder* holder = FindSourceHolder(desc.GetFirst());
	return holder != nullptr && holder->IsMain();
}

bool ibValueModelTableBox::HasCommandBar() const
{
	// No bar when this table is the form's main source — the form toolbar already serves those commands (its
	// command provider resolves to this view) and a table bar would duplicate. A nested source keeps its own
	// bar (Add/Copy/Edit/Delete).
	if (IsMainSourceBound())
		return false;
	return ibValueFrame::HasCommandBar();
}

bool ibValueModelTableBox::GetSourceList(std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id) const
{
	return m_formOwner != nullptr ? m_formOwner->GetSourceList(GetFilterSourceDataType(), out, id) : false;
}

// The binding answers for a field, but a tabular section is no column — its node in the source carries none —
// so for it the SECTION the table shows answers. Only for a NESTED source (the table stands on a field of the
// form's object, [head, section]): the form's own list is always available, since a list form of an object
// the base does not use may still be opened from a reference to it, and must not come up empty. (Unbound is
// the other question — IsUnbound.)
bool ibValueModelTableBox::IsAvailable() const
{
	if (!m_propertySource->IsAvailable() || !ibValueWindowCompositeSearch::IsAvailable())
		return false;
	if (m_tableModel == nullptr || m_propertySource->GetValueAsSourceDesc().GetHopCount() < 2)
		return true;
	return ibFeatureOptionGate::IsAvailable(m_tableModel->GetSourceMetaObject());
}

// A box with no model yet — unbound, or its form still being built — is asked as its form's holder all the same, and
// has nothing to answer with.
ibClassId ibValueModelTableBox::GetSourceClassType() const
{
	if (m_tableModel == nullptr) return 0;
	return m_tableModel->GetSourceClassType();
}

const ibValueMetaObjectCompositeData* ibValueModelTableBox::GetSourceMetaObject() const
{
	if (m_tableModel == nullptr) return nullptr;
	return m_tableModel->GetSourceMetaObject();
}

// Its form's — the box is the form's, as the form's fields are.
const ibUniqueKey& ibValueModelTableBox::GetSourceGuid() const
{
	static const ibUniqueKey s_none;
	return m_formOwner != nullptr ? m_formOwner->GetFormKey() : s_none;
}

// Box.CurrentRow — a field, not a table, and under it what a row holds: the columns as its model describes them.
const ibSourceDataObject::ibSourceExplorer* ibValueModelTableBox::GetSourceExplorer() const
{
	m_sourceExplorer->Reset(GetControlName(), GetString(), ibNOT_FOUND, ibTypeDescription(GetClassType()));
	ibSourceExplorer& row = m_sourceExplorer->AppendField(ibT("CurrentRow"), _("Current row"), g_tableBoxCurrentRowId,
		ibTypeDescription(GetClassType()));
	const ibValueModel::ibValueModelColumnCollection* const columns =
		m_tableModel != nullptr ? m_tableModel->GetColumnCollection() : nullptr;
	// Each one by the column it is, as a value table lists its own (a family's column says itself that it is a source's
	// column): the dot returns it as the leaf, so a field bound to it is typed and captioned by it.
	for (unsigned int idx = 0; columns != nullptr && idx < columns->GetColumnCount(); idx++) {
		const ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo* const column = columns->GetColumnInfo(idx);
		if (column != nullptr)
			row.AppendColumn(column, column->GetColumnId());
	}
	return m_sourceExplorer;
}

// The record the box stands on is its current row, and what names it outside is what Select hands back: the line's
// select value, which its model defines per table kind (a list's reference, a register's record key, a value table's
// row itself). A typed command of the form the box is the main view of runs on it, as an object form's runs on its
// object's reference. A reference is a cell of the row, and the row is held while the box stands on it
// (m_tableCurrentLine): the object outlives the value it is read into here. What is not a reference — a register's
// record key, made anew on each read, or a value table's row — names nothing outside, and no row names none.
// The object is asked of what holds it, not of the copy read here: a copy holding none answers itself (GetRef), and the
// optimizer refuses a road on which a local's address could leave (GCC -O3, -Werror=return-local-addr).
ibValue* ibValueModelTableBox::GetSourceReference() const
{
	if (m_tableCurrentLine == nullptr)
		return nullptr;
	const ibValue selectValue = m_tableCurrentLine->GetSelectValue();
	if (!::IsReference(selectValue.GetClassType()) || !selectValue.IsReference() || selectValue.m_pRef == nullptr)
		return nullptr;
	return static_cast<ibValue*>(selectValue.m_pRef->GetRef());
}

// CurrentRow is the box itself, as its form holds it — a field of the TableBox type, so the dot goes on through this
// source; a field under it is the row the box stands on, and with none (the studio) the model's column. A field the row
// has not is the object's above it: a cell of the row stands in both (GetChoiceHolder), so a link under Box.CurrentRow
// that names the header reads it as the column's does.
bool ibValueModelTableBox::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	if (hop.m_id == g_tableBoxCurrentRowId) {
		out = m_formOwner != nullptr ? ibValue(m_formOwner->FindControlById(GetControlId())) : ibValue();
		return true;
	}
	ibValueModel::ibValueModelReturnLine* const line = GetCurrentLine();
	if (line == nullptr)
		return m_tableModel != nullptr && m_tableModel->GetValueBySourceHop(hop, out);
	if (line->GetValueBySourceHop(hop, out))
		return true;
	const ibSourceDataObject* const header = GetSourceObject();
	return header != nullptr && header->GetValueBySourceHop(hop, out);
}

// What a field under CurrentRow says is its model's to say — the row adds nothing to it, as a column's holder asks the
// model too (ibChoiceHolder: the table first).
const ibChoiceParameterLinksDescription& ibValueModelTableBox::GetChoiceParameterLinks(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetChoiceParameterLinks(id) : ibSourceDataObject::GetChoiceParameterLinks(id);
}

const ibChoiceParametersDescription& ibValueModelTableBox::GetChoiceParameters(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetChoiceParameters(id) : ibSourceDataObject::GetChoiceParameters(id);
}

const ibTranslateString& ibValueModelTableBox::GetFormat(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetFormat(id) : ibSourceDataObject::GetFormat(id);
}

ibString ibValueModelTableBox::GetMask(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetMask(id) : ibSourceDataObject::GetMask(id);
}

ibSelectMode ibValueModelTableBox::GetSelectMode(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetSelectMode(id) : ibSourceDataObject::GetSelectMode(id);
}

ibAppMetaId ibValueModelTableBox::GetChoiceForm(const ibSourceId& id) const
{
	return m_tableModel != nullptr ? m_tableModel->GetChoiceForm(id) : ibSourceDataObject::GetChoiceForm(id);
}

//***********************************************************************************
//*                              ibValueModelTableBox                                     *
//***********************************************************************************

ibValueModelTableBox::ibValueModelTableBox() : ibValueWindowCompositeSearch(), ibTypeControlFactory(),
m_tableModel(nullptr), m_tableCurrentLine(nullptr),
m_modelView(nullptr), m_nextRowHandle(1), m_currentColumn(), m_clientRow(0), m_clientColumn(), m_editRow(0), m_editColumn(), m_fetchFromTop(false)
{
	m_members.Bind(this, &ibValueModelTableBox::FillControlMembers);

	// Command bar is created by the ibValueWindowComposite base ctor.

	m_propertySource->SetValue(ibTypeDescription(g_valueTableCLSID));
}

ibValueModelTableBox::~ibValueModelTableBox()
{
	DetachModelView();
}

// Resolve a row identity (reference / column value) to the model's per-row return line wrapper,
// returning nullptr on miss so the caller can fall through to the next candidate value.
static ibValueModel::ibValueModelReturnLine*
ResolveLineByValue(ibValueModel* model, const ibValue& value)
{
	const ibDataViewItem& item = model->FindRowValue(value);
	return item.IsOk() ? model->GetRowAt(item) : nullptr;
}

void ibValueModelTableBox::OnCreated(ibVisualHost* host, bool firstCreated)
{
	// Bind the source FIRST (a just-dropped tablebox auto-binds a fresh value-table attribute — control-side
	// helper — so it renders bound, not hidden; its type comes from the source-type generator, _table ->
	// value table). Then CreateModel reads that bound value-table into m_tableModel. The value-table starts
	// with NO columns — they come from the bound source or the user's explicit "Add column", never auto-added.
	if (firstCreated)
		AutoBindNewSource(this);

	ibValueModelTableBox::CreateModel();

	// ⚠ NOT FOR THE STUDIO'S PICTURE OF THE FORM: there the box is a picture of itself, and the person
	// drawing the form is not the reader whose settings these are.
	if (host->IsStudioHost())
		return;

	// ⭐⭐ THE SETTING MARKED "restore on open" GOES ON — right after the model is in place, which is the
	// one moment that happens once per opened form (Max, 2026-08-26). Addressed by the BINDING's leaf,
	// under the list's own category — the settings belong to what is shown, so the box may be redrawn
	// without losing them.
	if (m_tableModel != nullptr) {
		const ibGuid objectKey = SettingsObjectKey();
		// ⚠ SAID OUT LOUD when the mark points at a setting that is not there (Max, 2026-08-26: *"and if
		// it cannot find that setting afterwards, it complains"*): what the person then sees is the
		// author's settings, which looks exactly like the mark being ignored. Silent when nothing is marked.
		if (objectKey.isValid()
			&& ibRestoreDefaultComposerSettings(ibSettingsCategory::List, objectKey,
				m_tableModel->GetModelComposer(), GetMetaData()) == ibDefaultSettingsOutcome::Missing)
			ibValueSystemFunction::Message(
				_("The settings marked to be restored on open could not be found"),
				ibStatusMessage::ibStatusMessage_Warning);
	}

	// …AND A CHOICE FORM'S LIST STANDS ON THE VALUE IT WAS OPENED FOR — once, as the form opens: a later frame
	// must not pull the person back there (the window's OnUpdated did it the first time it ran). The row comes
	// into view with the first fetch, which reads around the current line.
	if (m_tableModel != nullptr && m_formOwner != nullptr && m_tableCurrentLine == nullptr) {
		if (ibControlFrame* const ownerControl = m_formOwner->GetOwnerControl()) {
			ibValue retValue; ownerControl->GetControlValue(retValue);
			if (ibValueModel::ibValueModelReturnLine* const line = ResolveLineByValue(m_tableModel, retValue))
				ApplyCurrentLine(line);
		}
	}
}

void ibValueModelTableBox::OnCleanup(ibVisualHost* host)
{
	// The form closed: the table is no longer its model's view (the window let go of the model here).
	DetachModelView();
}

//***********************************************************************************
//*                                 The model's view                                *
//***********************************************************************************

// ⭐ THE TABLE IS ITS MODEL'S VIEW — what the window was (it was handed the model's data view and listened).
// The model tells its views what happened to its rows, and two of those are the table's business: a row
// ADDED becomes the current line and is heard by the script; a row DELETED is heard by it and is no longer a
// row the client may name. A refresh (Cleared) leaves the handed-out rows as they are: each is a node its
// handle holds, and the client reads again with its next frame — told so by the rows' version, which every
// one of these puts up.
class ibValueModelTableBox::ibTableModelView : public ibDataViewModelNotifier {
public:

	explicit ibTableModelView(ibValueModelTableBox* table) : m_table(table), m_viewMode(table->GetViewMode()),
		m_group(table->m_tableModel->GetModelComposer().GetAvailableGroupDesc()) {}

	virtual bool ItemInserted(const ibDataViewItem& /*parent*/, const ibDataViewItem& item) override {
		m_table->OnRowAdded(item);
		m_table->OnRowsChanged();
		return true;
	}
	virtual bool ItemAppended(const ibDataViewItem& /*parent*/, const ibDataViewItem& item) override {
		m_table->OnRowAdded(item);
		m_table->OnRowsChanged();
		return true;
	}
	virtual bool ItemDeleted(const ibDataViewItem& /*parent*/, const ibDataViewItem& item) override {
		m_table->OnRowDeleted(item);
		m_table->OnRowsChanged();
		return true;
	}
	// A row whose place is the row re-seated (a table of a setting): the current line goes with it.
	virtual bool ItemMoved(const ibDataViewItem& /*parent*/, const ibDataViewItem& from, const ibDataViewItem& to) override {
		if (m_table->m_tableCurrentLine != nullptr && m_table->m_tableCurrentLine->GetLineItem() == from)
			m_table->ApplyCurrentLine(m_table->m_tableModel->GetRowAt(to));
		m_table->OnRowsChanged();
		return true;
	}
	virtual bool ItemChanged(const ibDataViewItem& /*item*/) override {
		m_table->OnRowsChanged();
		return true;
	}
	virtual bool ValueChanged(const ibDataViewItem& item, ibModelId col) override {
		m_table->OnRowChanged(item, col);
		return true;
	}
	virtual bool Cleared() override {
		m_table->OnRowsChanged();
		return true;
	}
	// ⭐ THE MODEL READ ANEW (RefetchAll) — what a settings window's OK, a variant, a search, a view switched, a heading, a
	// table of the setting on the form or a script makes it do, told to every view the same way: another set of rows,
	// read from the top. What the model says while the table reads is that read's (OnRowsChanged).
	//
	// ⭐ …AND ANOTHER ARRANGEMENT LEAVES THE GROUP DRILLED INTO — another grouping, the rows read flat (a List, a search)
	// or in folders again: what a row is changed with it. The group is the old arrangement's, and read again under the
	// new one it held that arrangement's crumb over rows that are not its (a grouping taken off, 2026-11-24); the client
	// is told (Parent in the State). A sort or a filter leaves every row the row it was, and the folders the client stands
	// in are its control's: told the top, it dropped them, and the row named again was opened by the folders the model
	// was asked — a value's folders on a tree rung not among them (Max, 2026-12-04: "when the sort changes nothing
	// changes, the folders stay the same"). A tree and a Hierarchical view read the same rows, the one a level of the
	// other: the client's data view takes its row from one into the other itself (its SetViewMode), and the row found
	// again by its key was no row it read — a row of a value's tree rung lost its folders, and its handle was handed out
	// anew (Max, 2026-12-04: "when I switch the modes the current row is lost again"). Then neither the top nor the row
	// (below) is said: the client reads its level anew around its own row — the group drilled into goes with the
	// Hierarchical view alone.
	//
	// ⭐ …AND WITH IT THE ROW THE TABLE STANDS ON IS SAID AGAIN (CurrentRow): the client holds it where the old
	// arrangement put it, and stands on it in the new one by the road of a row named — the folders it lies in asked,
	// entered or opened. Said only when its handle changed, it was said or not by whether the row was found again by
	// identity, and each case the client restored by a road of its own (Max, 2026-12-01: "where do these roads grow
	// from?", "converge them"). Not while searching: the rows found are read from the top (Search) — it is said once the
	// search is gone.
	//
	// ⚠ …FOUND BY THE SEARCH A SCRIPT'S `CurrentRow = value` TAKES (ResolveLineByValue), THE ROW ITSELF HANDED TO IT: a
	// list's row is its key AND the group it stands in, so the row as the old arrangement read it was none of the new
	// one's — the read did not stand on it, the client was named neither row, and a list grouped anew showed no current
	// row (Max, 2026-12-01: "no current row is highlighted"). The list finds its own row by the key its read stamped
	// (FindRowValue). Handed what stands for the row instead, a register's row was searched by its record key — the
	// record SET's, one value where the row has three — the table stood on the first heading read, and that heading,
	// kept when the grouping went, was named over rows that do not hold it (Max, 2026-12-02: "the current row
	// disappears when the grouping changes"). A table in memory is not read anew (HasKeyedRows): its row stays the row
	// it is.
	//
	// ⚠ …AND ONE THE NEW SET DOES NOT HOLD IS NO ROW TO STAND ON — a heading of a grouping gone is none, and the row by
	// its key answers nothing standing for it once the filter took it out (it is read under the filter): the table
	// stands on nothing, and the first row read becomes the current one (Fetch). Kept, it was a row of no folder: named with every new set, found by no read, and a
	// grouping added after it opened an empty folder for it (Max, 2026-12-01: "look in the logs why it glitched").
	virtual bool AfterReset() override {
		if (!m_table->m_fetching) {
			m_table->m_fetchFromTop = true;
			ibValueModel* const model = m_table->m_tableModel;
			const ibDataViewViewMode viewMode = m_table->GetViewMode();
			ibGroupDescription group = model != nullptr ? model->GetModelComposer().GetAvailableGroupDesc() : ibGroupDescription();
			// (A search turned on or off: the table's m_searched turns after this read — Search.)
			const bool rearranged = group != m_group || (viewMode == ibDataViewList) != (m_viewMode == ibDataViewList)
				|| m_table->m_searched != m_table->IsSearched();
			m_viewMode = viewMode;
			if (rearranged || viewMode != ibDataViewHierarchical)
				m_table->m_drillItem = ibDataViewItem();
			if (!rearranged)
				return Cleared();
			m_group = std::move(group);
			if (!m_table->IsSearched())
				m_table->m_clientRow = 0;
			if (model != nullptr && m_table->m_tableCurrentLine != nullptr && model->HasKeyedRows()) {
				const ibValuePtr<ibValueModel::ibValueModelReturnLine> line(ResolveLineByValue(model, *m_table->m_tableCurrentLine));
				if (line != nullptr && !model->GetItemSelectValue(line->GetLineItem()).IsEmpty())
					m_table->m_tableCurrentLine = line;
				else
					m_table->m_tableCurrentLine.Reset();
			}
		}
		return Cleared();
	}
	virtual void Resort() override { m_table->OnRowsChanged(); }

private:

	ibValueModelTableBox* m_table;
	// The arrangement the rows were read under — the view (a search reads flat) and the grouping read.
	ibDataViewViewMode    m_viewMode;
	ibGroupDescription    m_group;
};

void ibValueModelTableBox::OnRowsChanged()
{
	if (m_fetching)
		return;
	m_rowsVersion++;
	// Its Version says so: the next frame draws the table anew, and its client reads the rows again.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(this);
}

// ⭐ ONE VALUE, ONE ROW: a cell typed into an invoice of a hundred lines had all of them read again, written and drawn - a
// hundred kilobytes for a number (2026-12-28).
void ibValueModelTableBox::OnRowChanged(const ibDataViewItem& item, ibModelId col)
{
	if (m_fetching)
		return;
	// WHERE THE VALUE ARRANGES THE ROWS it may put its own elsewhere or take it out: they are read again. The search is this
	// table's own scope, the rest the composer's.
	if (IsSearched() || m_tableModel->GetModelComposer().IsArranged(m_tableModel->GetColumnNameById(col))) {
		OnRowsChanged();
		return;
	}
	// A row the client was not given is none it shows: it reads it as it comes to it.
	if (const std::int32_t handle = FindRowHandle(item)) {
		if (m_changedRows.m_version != m_rowsVersion)
			m_changedRows = { {}, m_rowsVersion };
		m_changedRows.m_rows[handle].reset();
	}
	// …and the next frame draws the table: the row, a column's total under it.
	ibFormVisualDocument* const document = GetVisualDocument();
	if (ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr)
		host->UpdateControl(this);
}

void ibValueModelTableBox::AttachModelView()
{
	// The table is its attribute's NOW: code gives the attribute another one while the form is open, and nothing tells the
	// box. An attribute's own value alone: what is walked off an object is the object's, as the form was opened on it.
	if (!m_propertySource->IsEmptyProperty() && !m_propertySource->GetValueAsSourceDesc().IsDotWalk())
		CreateModel();

	if (m_viewModel == m_tableModel)
		return;

	// A REAL MODEL SWAP — a different dataset: the rows the client was given and the line it stood on
	// belong to the old one. The FIRST attach keeps the current line: it may already be set (a created
	// value, the script's CurrentRow) and it is what the first fetch positions on.
	const bool swapped = (m_viewModel != nullptr);
	DetachModelView();
	if (swapped) {
		m_tableCurrentLine.Reset();
		ForgetAllRows();
		m_drillItem = ibDataViewItem();
		m_rowsVersion++;
	}

	ibDataViewModel* dataView = m_tableModel != nullptr ? m_tableModel->GetDataViewModel() : nullptr;
	if (dataView == nullptr)
		return;

	m_modelView = new ibTableModelView(this);
	dataView->AddNotifier(m_modelView);   // …which owns it from here
	m_viewModel = m_tableModel;
}

void ibValueModelTableBox::DetachModelView()
{
	if (m_modelView != nullptr && m_viewModel != nullptr) {
		if (ibDataViewModel* dataView = m_viewModel->GetDataViewModel())
			dataView->RemoveNotifier(m_modelView);   // …which deletes it
	}
	m_modelView = nullptr;
	m_viewModel.Reset();
}

void ibValueModelTableBox::OnRowAdded(const ibDataViewItem& item)
{
	if (m_formOwner != nullptr)
		m_formOwner->RefreshForm();

	if (!item.IsOk() || m_tableModel == nullptr)
		return;

	// The new row becomes the current line — the client lands on it with its next fetch (with no anchor
	// a reset reads around the current row). Without it a choice "…" on the fresh row, notably the FIRST
	// row of an empty table, finds no current line and does nothing, and the next Insert lands where the
	// previous one did.
	ApplyCurrentLine(m_tableModel->GetRowAt(item));

	// …and the script hears OnAddRow with the row just added. An insert (Copy / Insert at a position)
	// comes this way too and is heard the same, as both of the window's handlers did.
	if (m_eventOnAddRow != nullptr)
		CallAsEvent(m_eventOnAddRow,
			GetValue(),
			ibValue(m_tableModel->GetRowAt(item)));
}

// ⭐ A VALUE HANDED TO THE TABLE (#759) — items picked in a form the table opened, one by one. The table has nothing of its
// own to do with it (which column takes it, whether it adds a row or finds one, is the form's), so there is no standard
// processing to turn off: the handler is all of it.
void ibValueModelTableBox::ChoiceProcessing(ibValue& selected)
{
	CallAsEvent(m_eventChoiceProcessing, GetValue(), selected);
}

void ibValueModelTableBox::OnRowDeleted(const ibDataViewItem& item)
{
	if (!item.IsOk())
		return;

	// The model says so once the row is out of it, so a Cancel keeps nothing here — it withholds
	// OnDeleteRow, as the window's veto only kept the row on its own screen.
	ibValue cancel = false;
	CallAsEvent(m_eventBeforeDeleteRow,
		GetValue(), // control
		cancel //cancel
	);

	if (m_formOwner != nullptr)
		m_formOwner->RefreshForm();

	// Symmetric to OnAddRow — fire OnDeleteRow with the row that was removed, still resolvable here.
	if (!cancel.GetBoolean() && m_eventOnDeleteRow != nullptr && m_tableModel != nullptr) {
		CallAsEvent(m_eventOnDeleteRow,
			GetValue(),
			ibValue(m_tableModel->GetRowAt(item)));
	}

	// …and the client may no longer name it. THE CURSOR STAYS IN ITS PLACE — on the row after it among the rows of its
	// level, the last row gone on the one before: what the desktop's data view did with its selection, the current line
	// does here, since the client's cursor is the current line.
	//
	// ⚠ NO ROW BESIDE IT — THE TABLE STANDS ON NOTHING. Kept, the line outlived its row: handed out again as the row stood
	// on, it was the handle the line added next in its place was found by (a table of a setting: a row is its place), so
	// that line was never said and the client stayed where it was (Max, 2026-12-01: "when I set a grouping, the current
	// row is not carried over").
	if (const std::int32_t handle = FindRowHandle(item)) {
		if (m_tableModel != nullptr && m_tableCurrentLine != nullptr && m_tableCurrentLine->GetLineItem() == item) {
			const auto beside = [handle](const auto& level) -> std::int32_t {
				const auto place = std::find(level.begin(), level.end(), handle);
				if (place == level.end())
					return 0;
				const auto next = std::next(place);
				return next != level.end() ? *next : place != level.begin() ? *std::prev(place) : 0;
			};
			const auto row = m_fetchedRows.find(handle);
			const auto parent = row != m_fetchedRows.end() ? m_fetchedRows.find(row->second.m_parent) : m_fetchedRows.end();
			const ibDataViewItem neighbour = FindRow(parent != m_fetchedRows.end() ? beside(parent->second.m_children) : beside(m_topRows));
			ApplyCurrentLine(neighbour.IsOk() ? m_tableModel->GetRowAt(neighbour) : nullptr);
		}
		ForgetRow(handle);
	}
}

//***********************************************************************************
//*                                  Update                                         *
//***********************************************************************************

void ibValueModelTableBox::OnUpdate(ibDataNode& state, ibVisualHost* host)
{
	ibValueWindowCompositeSearch::OnUpdate(state, host);

	state.SetValue(ibProtocol::ibForm::ibTable::ChoiceMode, IsChoiceMode());
	state.SetValue(ibProtocol::ibForm::ibTable::ViewMode, static_cast<std::int32_t>(GetViewMode()));

	// The studio's picture of the form must not attach the runtime data model (a read would issue SQL
	// against a metadata table that doesn't exist yet, or that the studio session has no runtime to query
	// against).
	if (host->IsStudioHost() || m_tableModel == nullptr) {
		state.SetValue(ibProtocol::ibForm::ibTable::Version, m_rowsVersion);
		return;
	}

	AttachModelView();

	// THE ROWS READ AGAIN on an update of the form — its Update command, an object written in a form it opened: the
	// desktop's table re-read at every update, and a client reads the rows only when their version moves.
	if (m_formOwner != nullptr && m_formOwner->GetUpdateCount() != m_formUpdates) {
		m_formUpdates = m_formOwner->GetUpdateCount();
		m_rowsVersion++;
	}

	if (m_formOwner != nullptr) {

		// Consume createdValue once per save — clearing prevents the same anchor from re-positioning the
		// user on every subsequent manual Refresh / sort / filter, bouncing back to the create row
		// indefinitely. The row it names comes into view with the next fetch, which reads around it.
		//
		// NO changedValue BRANCH. Re-writing an EXISTING element does not re-position the list on it: the
		// current row is a REFCOUNTED node that survives the re-read and re-locates itself by its own
		// row-key (Fetch matches it by identity). A CREATE earns its branch — that row did not exist, so
		// there was nothing to stand on and nothing to re-locate.
		const ibValue createdValue = m_formOwner->ConsumeCreatedValue();
		if (!createdValue.IsEmpty()) {
			if (ibValueModel::ibValueModelReturnLine* const line = ResolveLineByValue(m_tableModel, createdValue))
				ApplyCurrentLine(line);
		}
	}
	state.SetValue(ibProtocol::ibForm::ibTable::Version, m_rowsVersion);

	// THE FIRST PAGE RIDES THE FRAME THAT NAMES ITS VERSION — once. Same shape as Fetch (rows as children,
	// End, Before, Pictures). The client that reads Rows here skips the opening fetch; one that does not still asks.
	// Count matches the client's idle bootstrap default (viewport unknown → 100 + slack). Done before CurrentRow so
	// the handles this page hands out are the ones CurrentRow names. A Version already sent with its Rows stays light.
	//
	// …AND A LATER VERSION'S ROWS ARE THE LEVEL AROUND THE CURRENT ROW: a Version moved by what the person did (a cell's
	// Change, a row added, a refresh) is read anew by the client around its own cursor (its top row, its selection) —
	// a row this side does not know. So the read is done around the current row (Anchor) with as many rows ahead as after
	// it (Before; fewer — the top was reached). When that is the whole level — the top reached and End — the client
	// answers its own read anew from it, whatever row it reads around; any other read it fetches. The first Version, and
	// a later one whose current row has no handle yet (a choice form opened on a value, a row just added), are read as
	// the client's own opening read is — a reset with no anchor, Fetch's: from the top when the table stands on no row,
	// else around the row it stands on with as many rows ahead as the page, the page saying how many came (Before) and
	// whether it is the top (Begin). No Anchor on such a page: the client named none, and matches its own read by that.
	//
	// …AND NONE WHILE THE CLIENT STANDS IN A FOLDER — the Hierarchical view drilled into (m_drillItem): the page is of
	// the top, which the client does not read there, it reads its own level anew. And the top read anew forgot every row
	// handed out, the folder's too: the client's read of its folder was refused, the list showed it empty, and the drill
	// went back to the top, so the next element was created there (an element added in a folder, 2026-10-29). The
	// version is answered by the client's own read.
	//
	// ⭐ …AND THE FOLDER THE SERVER LEFT IS SAID FIRST, as the cursor it moved is (CurrentRow, below): the top, once the
	// client still stands in a folder the server is out of — a new setting (its groups were another arrangement's), a
	// model swapped. Unsaid, the client read its old group again: the flat rows under that group's crumb, or — the page
	// below having forgotten the group — "The folder is no longer in the list" (a grouping taken off, 2026-11-24). Asked
	// before that page: its read is the top's and says the client stands there.
	if (m_clientParent != 0 && !m_drillItem.IsOk()) {
		state.SetValue(ibProtocol::ibForm::ibTable::Parent, 0);
		m_clientParent = 0;
	}
	if (m_rowsSentVersion != m_rowsVersion && m_drillItem.IsOk())
		m_rowsSentVersion = m_rowsVersion;
	if (m_rowsSentVersion != m_rowsVersion) {
		m_changedRows = {};   // read anew, they are read as they are now
		std::int32_t anchor = 0;
		if (m_rowsSentVersion != -1 && m_tableCurrentLine != nullptr)
			anchor = FindRowHandle(m_tableCurrentLine->GetLineItem());
		const std::int32_t count = 105;   // 100 + kBufferSlack — the client's first page when the viewport is unset
		ibDataNode request, fetched;
		request.SetValue(ibProtocol::ibForm::ibTable::Direction, static_cast<std::int32_t>(ibProtocol::ibForm::ibTable::ibDirection::Reset));
		request.SetValue(ibProtocol::ibForm::ibTable::Anchor, anchor);
		request.SetValue(ibProtocol::ibForm::ibTable::Parent, 0);
		request.SetValue(ibProtocol::ibForm::ibTable::Count, count);
		if (anchor != 0)
			request.SetValue(ibProtocol::ibForm::ibTable::Before, count);
		// ⭐ A READ THAT FAILS IS SAID TO THE PERSON, here — Fetch throws and leaves it to its caller, and this caller let it
		// go through the frame: the client was answered "the frame could not be drawn" and nobody read why (a list whose
		// query a hierarchical view could not read, 2026-10-28). The version is answered with no rows, so the frames after
		// it do not say it again; a version moved by the person reads anew.
		//
		// ⚠ …AND THE ROW IT NAMES IS SAID IN THE STATE, below — not as this page's: the page is no read the client asked
		// for, it takes it only when its own read is the same one (m_firstDraw), and Fetch, taking it for one, counted the
		// row told. Named in the page alone, a table that came to stand on another row with a new set — its row taken out
		// by a filter, the first row read standing in — told its client nothing, and the client stood on nothing.
		const std::int32_t clientRow = m_clientRow;
		bool read = false;
		try {
			read = Fetch(request, fetched);
		}
		catch (const ibCoreException& err) {
			ibValueSystemFunction::Message(err.GetErrorDescription(), ibStatusMessage::ibStatusMessage_Error);
			ibDataNode& none = state.Child(ibProtocol::ibForm::ibTable::Rows);
			none.SetValue(ibProtocol::ibForm::ibTable::Begin, true);
			none.SetValue(ibProtocol::ibForm::ibTable::End, true);
			none.SetValue(ibProtocol::ibForm::ibTable::Before, 0);
			none.SetValue(ibProtocol::ibForm::ibTable::Count, count);
			m_rowsSentVersion = m_rowsVersion;
		}
		if (read) {
			if (anchor != 0)
				fetched.SetValue(ibProtocol::ibForm::ibTable::Anchor, anchor);
			fetched.SetValue(ibProtocol::ibForm::ibTable::Count, count);
			state.Child(ibProtocol::ibForm::ibTable::Rows) = std::move(fetched);
			m_rowsSentVersion = m_rowsVersion;
		}
		m_clientRow = clientRow;
	}

	// …and the rows written again in place since that Version was told (OnRowChanged).
	UpdateChangedRows(state);

	// The current row as the handle the client was given — HANDED OUT HERE when it was not yet (a choice form opened on
	// a value, a created row not read yet): the client reads around the row it names, the rows above it too. A client
	// that knew no row read "around the current one" as the top of the table, and never read above it.
	const std::int32_t currentRow = HandCurrentRow();
	// ⭐ ONLY A ROW THE SERVER MOVED TO — never the client's own said back: an answer drawn before the client told its
	// newer move put the cursor back where the person had left it, and the row "jumped".
	if (currentRow != 0 && currentRow != m_clientRow) {
		state.SetValue(ibProtocol::ibForm::ibTable::CurrentRow, currentRow);
		m_clientRow = currentRow;
	}
	// …and the column, the same way: one the server moved to (Find), not the client's own said back.
	if (m_currentColumn.IsOk() && m_currentColumn != m_clientColumn) {
		state.SetValue(ibProtocol::ibForm::ibTable::CurrentColumn, m_currentColumn);
		m_clientColumn = m_currentColumn;
	}

	// The cell whose editor is open — while its row is still one the client was given.
	if (m_editRow != 0 && m_fetchedRows.contains(m_editRow)) {
		ibDataNode& edit = state.Child(ibProtocol::ibForm::ibTable::Edit);
		edit.SetValue(ibProtocol::ibForm::ibTable::Row, m_editRow);
		edit.SetValue(ibProtocol::ibForm::ibTable::Column, m_editColumn);
	}

	UpdateContextMenu(state);
}

//***********************************************************************************
//*                              The rows handed out                                *
//***********************************************************************************

std::int32_t ibValueModelTableBox::HandRow(const ibDataViewItem& item, std::int32_t parentHandle, bool& added)
{
	// A row already handed out keeps its handle — the client may hold it — and hangs where it is handed out now: one read
	// at another level than before (the view switched to a list), the row a choice form opened on, handed out at the top
	// before the folders it lies in were (Fetch, Ancestors).
	const auto known = m_fetchedHandles.find(item.GetId());
	if (known != m_fetchedHandles.end()) {
		const std::int32_t handle = known->second;
		ibFetchedRow& row = m_fetchedRows.at(handle);
		// ⚠ NEVER UNDER ITSELF, nor under a row that hangs under it — one moved in the base into the folder that lay in it,
		// read there before its own level was read again; a level asked of a row of a flat list, which answers with that very
		// row. It stays where it was handed out: hung there, the rows made a ring, and the climb to the top one (Fetch) never
		// ended (2026-12-23).
		for (auto up = m_fetchedRows.find(parentHandle); up != m_fetchedRows.end(); up = m_fetchedRows.find(up->second.m_parent)) {
			if (up->first == handle) {
				added = false;
				return handle;
			}
		}
		added = row.m_parent != parentHandle;
		if (added) {
			if (row.m_parent == 0)
				std::erase(m_topRows, handle);
			else if (const auto parent = m_fetchedRows.find(row.m_parent); parent != m_fetchedRows.end())
				std::erase(parent->second.m_children, handle);
			row.m_parent = parentHandle;
			if (const auto parent = m_fetchedRows.find(parentHandle); parent != m_fetchedRows.end())
				parent->second.m_children.push_back(handle);
		}
		return handle;
	}

	const std::int32_t handle = m_nextRowHandle++;
	ibFetchedRow& row = m_fetchedRows[handle];
	row.m_item = item;
	row.m_parent = parentHandle;
	if (parentHandle != 0) {
		const auto parent = m_fetchedRows.find(parentHandle);
		if (parent != m_fetchedRows.end())
			parent->second.m_children.push_back(handle);
	}
	m_fetchedHandles[item.GetId()] = handle;
	added = true;
	return handle;
}

std::int32_t ibValueModelTableBox::HandCurrentRow()
{
	if (m_tableCurrentLine == nullptr)
		return 0;
	const ibDataViewItem item = m_tableCurrentLine->GetLineItem();
	std::int32_t handle = FindRowHandle(item);
	if (handle == 0 && item.IsOk()) {
		bool added = false;
		handle = HandRow(item, 0, added);
		if (added)
			m_topRows.push_back(handle);
	}
	return handle;
}

ibDataViewItem ibValueModelTableBox::FindRow(std::int32_t handle) const
{
	const auto found = handle != 0 ? m_fetchedRows.find(handle) : m_fetchedRows.end();
	return found != m_fetchedRows.end() ? found->second.m_item : ibDataViewItem();
}

std::vector<ibDataViewItem> ibValueModelTableBox::GetSelectedItems() const
{
	std::vector<ibDataViewItem> items;
	const ibDataViewItem current = m_tableCurrentLine != nullptr ? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	// How many it takes is the table's to say, whatever its client named: told of several, a table of one row marked them all.
	const bool isMultiRow = m_propertySelectionMode->GetValueAsEnum() == ibTableSelectionMode_MultiRow;
	if (isMultiRow && m_selectedRows.m_version == m_rowsVersion && current.IsOk() && FindRow(m_selectedRows.m_currentRow) == current)
		for (const std::int32_t handle : m_selectedRows.m_rows)
			items.push_back(FindRow(handle));
	if (items.empty())
		items.push_back(current);
	// A heading of a grouping is picked out on the way with Shift, and is no row: there is nothing of it to choose or to delete.
	std::erase_if(items, [](const ibDataViewItem& item) {
		ibString caption;
		return !item.IsOk() || item.GetGroupCaption(caption);
	});
	return items;
}

std::int32_t ibValueModelTableBox::FindRowHandle(const ibDataViewItem& item) const
{
	if (!item.IsOk())
		return 0;

	const auto known = m_fetchedHandles.find(item.GetId());
	if (known != m_fetchedHandles.end())
		return known->second;

	// …a row read again as a new object, or a restore stub carrying its key alone: the same row by its
	// identity (ibDataViewObject::IsEqualTo).
	for (const auto& row : m_fetchedRows) {
		if (row.second.m_item == item)
			return row.first;
	}
	return 0;
}

void ibValueModelTableBox::ForgetRow(std::int32_t handle)
{
	const auto found = m_fetchedRows.find(handle);
	if (found == m_fetchedRows.end())
		return;

	ForgetChildRows(handle);

	const std::int32_t parentHandle = found->second.m_parent;
	if (parentHandle == 0) {
		const auto top = std::find(m_topRows.begin(), m_topRows.end(), handle);
		if (top != m_topRows.end())
			m_topRows.erase(top);
	}
	else {
		const auto parent = m_fetchedRows.find(parentHandle);
		if (parent != m_fetchedRows.end()) {
			std::vector<std::int32_t>& siblings = parent->second.m_children;
			std::erase(siblings, handle);
		}
	}

	m_fetchedHandles.erase(found->second.m_item.GetId());
	m_fetchedRows.erase(found);
}

void ibValueModelTableBox::ForgetChildRows(std::int32_t handle)
{
	const auto found = m_fetchedRows.find(handle);
	if (found == m_fetchedRows.end())
		return;

	// Taken off first: each child, forgotten, would take itself off this list while it is walked.
	const std::vector<std::int32_t> children = std::move(found->second.m_children);
	found->second.m_children.clear();
	for (const std::int32_t child : children)
		ForgetRow(child);
}

void ibValueModelTableBox::ForgetAllRows()
{
	m_fetchedRows.clear();
	m_fetchedHandles.clear();
	m_topRows.clear();
}

void ibValueModelTableBox::TrimRows(bool fromBack, std::int32_t keep)
{
	while (m_fetchedRows.size() > s_maxFetchedRows && !m_topRows.empty()) {
		const std::int32_t handle = fromBack ? m_topRows.back() : m_topRows.front();
		if (handle == keep)
			break;
		ForgetRow(handle);
	}
}

//***********************************************************************************
//*                                    Fetch                                        *
//***********************************************************************************

namespace {

// ⭐ WHAT THE PERSON LOOKS FOR NARROWS A READ, AND ONLY THAT ONE — the scope of the read on the model's composer, as a
// drilled folder is, taken back however the read ends (a read that fails throws): a script walking the same rows between
// two reads walks every one of them. A read of the rows shown (Fetch) and a walk over them (OnFind) are scoped alike.
struct ibSearchScope {
	ibSearchScope(ibDataComposer& composer, const ibFilterNodeDescription& searched)
		: m_composer(composer), m_mark(composer.MarkScope())
	{
		if (!searched.m_children.empty())
			m_composer.ScopeTo(searched);
	}
	~ibSearchScope() { m_composer.RestoreScope(m_mark); }

	ibDataComposer&                     m_composer;
	const ibDataComposer::SettingsScope m_mark;
};

} // namespace

// THE CELLS ARE WRITTEN THROUGH EACH COLUMN'S FORMAT, found once for the whole fetch (finding it per
// cell was a third of preparing a value — paint probe, 2026-09-26) — and only for the columns shown.
class ibValueModelTableBox::ibRowWriter {
public:
	explicit ibRowWriter(const ibValueModelTableBox* table) : m_model(table->GetTableModel())
	{
		CollectColumns(table, m_columns);
		std::erase_if(m_columns, [](const ibValueModelTableBoxColumn* column) { return !column->IsColumnShown(); });
		m_formats.reserve(m_columns.size());
		m_masks.reserve(m_columns.size());
		m_editable.reserve(m_columns.size());
		for (const ibValueModelTableBoxColumn* column : m_columns) {
			const ibFormatString* format = column->GetCellFormat();
			m_formats.push_back(format != nullptr ? std::optional<ibFormatString>(*format) : std::nullopt);
			m_masks.push_back(column->GetMask());
			m_editable.push_back(!column->IsReadOnly());
		}
	}

	void WriteRow(const ibDataViewItem& item, ibDataNode& row) const
	{
		row.SetValue(ibProtocol::ibForm::ibTable::Container, item.IsContainer());

		ibString groupCaption;
		if (item.GetGroupCaption(groupCaption))   // …one of an empty value says so: said blank, it was no group to a client
			row.SetValue(ibProtocol::ibForm::ibTable::Group, !groupCaption.IsEmpty() ? groupCaption : ibString(_("<empty>")));

		// The row's state picture, by its id — the picture itself the client loads apart.
		const ibPictureId picture = m_model->GetRowPicture(item);
		if (picture != 0)
			row.SetValue(ibProtocol::ibForm::ibTable::Picture, ibBackendPicture::SendPicture(picture));

		// A row none of whose shown cells can be edited (a list row, a group heading) — the client opens
		// no inline editor on it, and a double-click goes to the table (OnRowActivated).
		bool rowEditable = false;
		for (size_t col = 0; col < m_columns.size() && !rowEditable; col++)
			rowEditable = m_editable[col]
				&& m_model->EditableLine(item, m_columns[col]->GetModelColumn());
		if (!rowEditable)
			row.SetValue(ibProtocol::ibForm::ibTable::ReadOnly, true);

		for (size_t col = 0; col < m_columns.size(); col++) {
			// A container's cells only where the model has a value — and always the first column shown, where the
			// data view draws a folder's own (the desktop's expander column). A cell not written is drawn empty.
			if (col != 0 && !m_model->HasValue(item, m_columns[col]->GetModelColumn()))
				continue;
			ibDataNode& cell = row.AddChild(0, m_columns[col]->GetControlId());
			m_columns[col]->UpdateCell(item, cell, m_formats[col].has_value() ? &*m_formats[col] : nullptr, m_masks[col], !m_editable[col]);
		}
	}

private:
	ibValueModel* const                        m_model;
	std::vector<ibValueModelTableBoxColumn*>   m_columns;
	std::vector<std::optional<ibFormatString>> m_formats;
	std::vector<ibInputMask>                   m_masks;
	std::vector<bool>                          m_editable;
};

void ibValueModelTableBox::UpdateChangedRows(ibDataNode& state)
{
	if (m_changedRows.m_version != m_rowsVersion || m_changedRows.m_rows.empty())
		return;

	// What the model says while they are written is no change of theirs.
	m_fetching = true;
	ibON_BLOCK_EXIT_SET(m_fetching, false);

	std::optional<ibRowWriter> writer;
	ibDataNode& changed = state.Child(ibProtocol::ibForm::ibTable::Changed);
	for (auto& [handle, written] : m_changedRows.m_rows) {
		const ibDataViewItem item = FindRow(handle);
		if (!item.IsOk())
			continue;   // let go of since: read as the client comes to it
		if (!written) {
			if (!writer)
				writer.emplace(this);
			writer->WriteRow(item, written.emplace(0, handle));
		}
		changed.AddChild(*written);
	}
}

bool ibValueModelTableBox::Fetch(const ibDataNode& request, ibDataNode& response)
{
	// Nothing is read in the studio (see Update).
	if (m_tableModel == nullptr || appData->StudioMode())
		return false;

	AttachModelView();

	// What the model says while this reads is this read's — not a change the client must read again for.
	m_fetching = true;
	ibON_BLOCK_EXIT_SET(m_fetching, false);

	// What the person looks for narrows this read (ibSearchScope) — over the whole of it, the cells too, a tabular
	// section's line number being the row's place among the rows found.
	const ibSearchScope searchScope(m_tableModel->GetModelComposer(), GetSearchCondition());

	const std::int32_t direction = request.GetValue<std::int32_t>(ibProtocol::ibForm::ibTable::Direction);

	// THE ROWS THE CLIENT HOLDS, written again — and nothing after this: a read moves the cursor and the folder, and
	// forgets the rows it did not read again.
	if (direction == static_cast<std::int32_t>(ibProtocol::ibForm::ibTable::ibDirection::Shown)) {
		const ibRowWriter writer(this);
		// …the ones still to write, the next one last: a row, the ones under it, then what follows it.
		std::vector<std::int32_t> handles(m_topRows.rbegin(), m_topRows.rend());
		while (!handles.empty()) {
			const std::int32_t handle = handles.back();
			handles.pop_back();
			const ibFetchedRow& shown = m_fetchedRows.at(handle);
			handles.insert(handles.end(), shown.m_children.rbegin(), shown.m_children.rend());

			ibDataNode& row = response.AddChild(0, handle);
			if (shown.m_parent != 0)
				row.SetValue(ibProtocol::ibForm::ibTable::Parent, shown.m_parent);
			writer.WriteRow(shown.m_item, row);
		}
		return true;
	}

	const std::int32_t anchorHandle = request.GetValue<std::int32_t>(ibProtocol::ibForm::ibTable::Anchor);
	const std::int32_t parentHandle = request.GetValue<std::int32_t>(ibProtocol::ibForm::ibTable::Parent);
	const int count = std::clamp<int>(request.GetValue<std::int32_t>(ibProtocol::ibForm::ibTable::Count), 1, s_maxFetchCount);

	// THE LEVEL — the container the client opened (a tree's expanded row, the folder drilled into), else
	// the top. A FLAT List view passes the ignore-parent SENTINEL, so the model walks the WHOLE table in one
	// order; any other view an EMPTY parent, so it returns the roots.
	ibDataViewItem parentItem;
	// …and one the table no longer holds (its data replaced while the client stood in it) is said: refused as no rows,
	// the client showed the folder empty.
	if (parentHandle != 0) {
		parentItem = FindRow(parentHandle);
		if (!parentItem.IsOk())
			ibBackendException::Error(_("The folder is no longer in the list."));
	}
	const ibDataViewViewMode viewMode = GetViewMode();
	const ibDataViewItem scope = parentItem.IsOk() ? parentItem
		: (viewMode == ibDataViewList ? s_constIgnoreParent : ibDataViewItem());

	// THE DIRECTION — a step needs a row to step from: an anchor the table does not know is a reset. The folders the anchor
	// lies in (Ancestors) are no level read, and no step.
	const ibDataViewItem anchorItem = FindRow(anchorHandle);
	const bool ancestors = direction == static_cast<std::int32_t>(ibProtocol::ibForm::ibTable::ibDirection::Ancestors);
	ibFetchDirection dir = direction > 0 ? ibFetchDirection::Forward
		: direction < 0 ? ibFetchDirection::Backward : ibFetchDirection::Reset;
	if (dir != ibFetchDirection::Reset && !anchorItem.IsOk())
		dir = ibFetchDirection::Reset;
	const bool reset = !ancestors && dir == ibFetchDirection::Reset;

	// A table read from nothing — no anchor, the top — is one the client built anew: it has no cursor, and is told the
	// current row whatever it stood on before.
	if (reset && anchorHandle == 0 && parentHandle == 0)
		m_clientRow = 0;

	// (A read that fails throws, and the throw is the caller's to put in front of the person — the rows
	// already handed out stay as they were.)
	ibDataViewItemArray items;
	unsigned int fetched = 0, ahead = 0;   // ahead — the rows read before the page (Before), first in `items`

	if (ancestors) {
		// THE FOLDERS THE ROW LIES IN, from the top — the model's answer (BuildAncestorBreadcrumb), which the client's own
		// model gives its data view to open a tree on the row or enter its folder (a choice form opened on a value in a
		// folder). A folder handed out already goes as the object it was handed out as; below, each hangs under the one
		// before it and the row under the last, so the reads of those folders that follow keep them and their handles.
		ibDataViewItemArray chain;
		if (anchorItem.IsOk())
			m_tableModel->BuildAncestorBreadcrumb(anchorItem, chain);
		for (size_t idx = chain.GetCount(); idx-- > 0;) {
			const std::int32_t known = FindRowHandle(chain[idx]);
			items.Add(known != 0 ? FindRow(known) : chain[idx]);
		}
		fetched = static_cast<unsigned int>(items.GetCount());
	}
	else switch (dir) {
	case ibFetchDirection::Forward:
		fetched = m_tableModel->GetNextFetch(scope, anchorItem, count, items);
		break;
	case ibFetchDirection::Backward:
		fetched = m_tableModel->GetPrevFetch(scope, anchorItem, count, items);
		break;
	default: {
		// A RESET READS AROUND THE CURRENT ROW when the client names no anchor — the row a filter, a
		// refresh or a created value left the table on comes back into view. Only a row of the level being
		// read, and not after a sort: its place was a place in the old order.
		ibDataViewItem around = anchorItem;
		if (!around.IsOk() && !m_fetchFromTop && m_tableCurrentLine != nullptr) {
			const ibDataViewItem current = m_tableCurrentLine->GetLineItem();
			if (scope == s_constIgnoreParent || current.GetParentItem() == parentItem)
				around = current;
		}
		// ⚠ …AND THE ROWS AHEAD OF THAT ROW COME WITH IT — as many as the page holds, or as the client asks (Before),
		// whichever is more — and the page says whether it is the top (Begin, below) whatever the client asked. The row
		// is one the client never named, and a page that started AT it was taken for the top of the table: a choice form
		// opened on a value showed the list from that row down (2026-10-21), a table standing on its last row came back to
		// a resumed session as that one row with no way up (2026-10-28) — and each client knew the rule, or did not
		// (Update worked around it, the web client too). Said here once, a reset with no anchor reads as any other does,
		// and the page is the top only when it is.
		const bool aroundCurrent = around.IsOk() && !anchorItem.IsOk();
		// The level is read anew — what was handed out at it is kept through the read and sorted out after it (below).
		if (parentHandle == 0)
			m_fetchFromTop = false;
		// The Hierarchical view shows one level, and the level read last is the one the client stands in.
		if (viewMode == ibDataViewHierarchical) {
			m_drillItem = parentItem;
			m_clientParent = parentHandle;
		}
		fetched = m_tableModel->GetFirstFetch(scope, around, count, items);
		bool top = !around.IsOk();
		// …AND ONE THAT FINDS NOTHING AROUND ITS ROW READS FROM THE TOP — the data view's own rule (its empty-fetch
		// fallback): a row a filter took away, or one the new order cannot be read around, leaves no blank table. Asked
		// here, since a client's own retry without an anchor would be read around the current row again.
		if (fetched == 0 && around.IsOk()) {
			items.Clear();
			fetched = m_tableModel->GetFirstFetch(scope, ibDataViewItem(), count, items);
			top = true;
		}
		// (protocol 4) …AND THE ROWS AHEAD OF THE PAGE, when the client asks for them (Before) — in the same answer, first,
		// so a row kept mid-view costs no second fetch — and when the page was read around the table's own row (above).
		int before = std::clamp<int>(request.GetValue<std::int32_t>(ibProtocol::ibForm::ibTable::Before), 0, s_maxFetchCount);
		if (aroundCurrent)
			before = std::max(before, count);
		if (before > 0) {
			unsigned int above = 0;
			if (fetched > 0) {
				ibDataViewItemArray rows;
				above = m_tableModel->GetPrevFetch(scope, items[0], before, rows);
				for (unsigned int idx = 0; idx < items.GetCount(); idx++)
					rows.Add(items[idx]);
				items = rows;
				ahead = above;
			}
			response.SetValue(ibProtocol::ibForm::ibTable::Before, static_cast<std::int32_t>(above));
			top = top || above < static_cast<unsigned int>(before);
		}
		// THE PAGE SAYS IT STANDS AT THE TOP (Begin) — read from it, or fewer rows came ahead than were read for — so a
		// client knows no rule of how many this side read ahead; a read around a row with none asked ahead says nothing.
		if (top)
			response.SetValue(ibProtocol::ibForm::ibTable::Begin, true);
		break;
	}
	}

	const ibRowWriter writer(this);

	// THE LEVEL READ ANEW: a row handed out at it before and read again keeps its handle — and the rows handed out under
	// it: the client may hold them (a tree's folder open, the folders a choice form's row lies in, Ancestors — the reads
	// that follow are of those very folders, the deepest first). The rest of the level goes, with what hangs under it, once
	// the rows read are handed out — a row read at another level than before keeps its handle too and is moved, not
	// forgotten (HandRow). Sorted out
	// here, after the read: through it every row handed out is held, so no object freed meanwhile comes back at the same
	// address as another row, and a read that fails leaves the rows as they were.
	std::vector<std::int32_t> levelBefore;
	std::unordered_set<std::int32_t> readAgain;
	if (reset) {
		if (parentHandle == 0) {
			levelBefore.assign(m_topRows.begin(), m_topRows.end());
			m_topRows.clear();   // …stood again in the order read
		}
		else {
			levelBefore = m_fetchedRows.at(parentHandle).m_children;   // FindRow found it above
		}
		std::erase_if(levelBefore, [this](std::int32_t handle) { return !m_fetchedRows.contains(handle); });

		// The same object (a table in memory hands out its own rows) is found by itself. A row read again as a new object
		// — a list read from a base hands out new objects at every read, while the client holds its rows by the handles it
		// was given, its top row the anchor of the read it asks next — is found by identity, as FindRowHandle finds a row,
		// and stands for the object read now. A read anew it did not ask for (a later Version's Rows) forgot them: its read
		// found no anchor and was read around the table's current row, and a list refreshed by its form came back with the
		// current row at the top (2026-11-13). Walked in step with the page — a row read again mostly follows the one
		// before it — and one not found in step is found by the number its identity hashes to (GetIdentityHash), the
		// level's rows filed by it at the first such miss: a re-read in a new order misses at nearly every row, and each
		// miss asked every row handed out — a sort after a scroll of 2000 rows, +280 ms (2026-11-14). Of the rows that are
		// the item, the first at the level.
		//
		// ⚠ …WHAT IS THE SAME ROW IS THE NODE'S OWN RULE (IsEqualTo), the one FindRowHandle asks — for a table in memory as
		// for a list: a row in memory is the same as no row but itself, a heading — its grouping makes them anew at every
		// read — the same as the one with its path. Asked of a list's rows alone (HasKeyedRows), a heading of a tabular
		// section was not found again: the folder the Ancestors had just handed out went with the read of its level, and
		// the read under it that followed was refused (Max, 2026-12-02: "The folder is no longer in the list." — a tabular
		// section grouped, its view switched).
		std::unordered_multimap<size_t, size_t> byIdentity;
		std::unordered_multimap<size_t, std::int32_t> elsewhere;
		size_t next = 0;
		for (size_t idx = 0; idx < items.GetCount(); idx++) {
			const ibDataViewItem& item = items[idx];
			if (!item.IsOk())
				continue;
			const auto same = m_fetchedHandles.find(item.GetId());
			if (same != m_fetchedHandles.end()) {
				readAgain.insert(same->second);
				continue;
			}
			const auto isItem = [&](size_t at) {
				return !readAgain.contains(levelBefore[at]) && m_fetchedRows.at(levelBefore[at]).m_item == item;
			};
			size_t found = levelBefore.size();
			if (next < levelBefore.size() && isItem(next)) {
				found = next;
			}
			else {
				if (byIdentity.empty()) {
					byIdentity.reserve(levelBefore.size());
					for (size_t at = 0; at < levelBefore.size(); at++)
						byIdentity.emplace(m_fetchedRows.at(levelBefore[at]).m_item.GetIdentityHash(), at);
				}
				const auto [first, last] = byIdentity.equal_range(item.GetIdentityHash());
				for (auto at = first; at != last; ++at)
					if (at->second < found && isItem(at->second))
						found = at->second;
			}
			// ⭐ …AND ONE HANDED OUT AT ANOTHER LEVEL IS THE SAME ROW THERE TOO — one row, one handle, moved to where it is read
			// now (HandRow), as a row of a table in memory is. Looked for at its level alone, a row read at another level got
			// a second handle, and the first stayed where the client had held it: a tree switched to a List handed its row out
			// anew, and the client's read stood on the handle it had and met none; back in the tree, the server's current
			// row and the client's were the two handles of one row (Max, 2026-12-04: "switched to the tree the current row is
			// lost", "to the list too"). Asked of every row handed out, filed by its identity at the first such miss.
			std::int32_t handle = found < levelBefore.size() ? levelBefore[found] : 0;
			if (handle != 0)
				next = found + 1;
			else {
				if (elsewhere.empty())
					for (const auto& [known, fetched] : m_fetchedRows)
						elsewhere.emplace(fetched.m_item.GetIdentityHash(), known);
				const auto [first, last] = elsewhere.equal_range(item.GetIdentityHash());
				for (auto at = first; at != last && handle == 0; ++at)
					if (!readAgain.contains(at->second) && m_fetchedRows.at(at->second).m_item == item)
						handle = at->second;
				if (handle == 0)
					continue;
			}
			ibFetchedRow& row = m_fetchedRows.at(handle);
			m_fetchedHandles.erase(row.m_item.GetId());
			row.m_item = item;
			m_fetchedHandles[item.GetId()] = handle;
			readAgain.insert(handle);
		}
	}

	const ibDataViewItem current = m_tableCurrentLine != nullptr
		? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	std::int32_t currentHandle = 0, firstHandle = 0;
	std::vector<std::int32_t> newTopRows;
	// The row a row read hangs under: the level's — a folder of the Ancestors under the one before it.
	std::int32_t under = ancestors ? 0 : parentHandle;

	for (size_t idx = 0; idx < items.GetCount(); idx++) {

		const ibDataViewItem& item = items[idx];
		if (!item.IsOk())
			continue;

		bool added = false;
		const std::int32_t handle = HandRow(item, under, added);
		if (under == 0 && (added || reset))
			newTopRows.push_back(handle);
		if (ancestors)
			under = handle;
		if (firstHandle == 0 && idx >= ahead)
			firstHandle = handle;   // the page's first, not a row read ahead of it

		// The current row handed out. Known only by its key (a restore stub) or by an older object, it
		// becomes this row — the current line reads what was just read.
		if (currentHandle == 0 && current.IsOk() && item == current) {
			currentHandle = handle;
			if (item.GetId() != current.GetId())
				m_tableCurrentLine = m_tableModel->GetRowAt(item);
		}

		writer.WriteRow(item, response.AddChild(0, handle));
	}

	// A backward portion stands BEFORE the rows the client has; the others after them.
	if (dir == ibFetchDirection::Backward)
		m_topRows.insert(m_topRows.begin(), newTopRows.begin(), newTopRows.end());
	else
		m_topRows.insert(m_topRows.end(), newTopRows.begin(), newTopRows.end());

	// …the row the folders were asked for hangs under the last of them (see above), and what the level read anew had
	// and did not read again goes.
	if (ancestors && under != 0) {
		bool added = false;
		HandRow(anchorItem, under, added);
	}
	for (const std::int32_t handle : levelBefore) {
		if (readAgain.contains(handle))
			continue;
		// ⚠ …BUT NOT THE ROW THE TABLE STANDS ON, handed out at the top ahead of the folders it lies in (OnUpdate's
		// CurrentRow) and not read here: it lies deeper, the client holds it, and its next question is those folders
		// (Ancestors). Forgotten by a read of the top already out when it was handed out, that question found no row, the
		// client read the top, and a list grouped stood on nothing once its sort changed from a table of its setting (Max,
		// 2026-12-01: "the problem with the grouping is still there"). It stays as it was handed out.
		// …THE ROW BY THE NODE'S OWN RULE, as OnUpdate named it (FindRowHandle): a List switched to a tree or a Hierarchical
		// view finds its line again by its key, another object than the row the List handed out. Asked for the same object,
		// the top read forgot the row it had just named, and the folders asked for it next were none (Max, 2026-12-07: "it
		// is lost when you change the view, from the hierarchy to the list or the tree").
		const auto row = m_fetchedRows.find(handle);
		if (parentHandle == 0 && currentHandle == 0 && current.IsOk() && row != m_fetchedRows.end()
			&& row->second.m_item == current) {
			m_topRows.push_back(handle);
			continue;
		}
		ForgetRow(handle);
	}

	// NO CURRENT ROW YET — the first one read becomes it, so the table stands where the client shows its
	// cursor (a choice "…" on that row would otherwise find no current line and skip the choice form).
	if (reset && m_tableCurrentLine == nullptr && firstHandle != 0) {
		ApplyCurrentLine(m_tableModel->GetRowAt(FindRow(firstHandle)));
		currentHandle = firstHandle;
	}

	// Over the limit, the rows furthest from where the client reads go — never the top-level row this
	// portion was read under (the folders' first).
	std::int32_t keep = under;
	for (auto up = m_fetchedRows.find(keep); up != m_fetchedRows.end() && up->second.m_parent != 0;
		up = m_fetchedRows.find(keep))
		keep = up->second.m_parent;
	TrimRows(dir == ibFetchDirection::Backward, keep);

	if (!ancestors && fetched < static_cast<unsigned int>(count))
		response.SetValue(ibProtocol::ibForm::ibTable::End, true);
	// …the same for a read: the row the server moved to, not the client's own.
	if (currentHandle != 0 && currentHandle != m_clientRow && m_fetchedRows.contains(currentHandle)) {
		response.SetValue(ibProtocol::ibForm::ibTable::CurrentRow, currentHandle);
		m_clientRow = currentHandle;
	}
	return true;
}

//***********************************************************************************
//*                                   Search                                        *
//***********************************************************************************

void ibValueModelTableBox::Search(const ibString& text)
{
	if (m_tableModel == nullptr)
		return;

	// ⭐ WHAT THE TEXT LOOKS FOR, read once, as it is typed: a reference is found the way typing it into a field finds
	// one, which asks the base — so here, not at every page read (Fetch). A row holding it in a column shown, an OR group:
	//   * a field holding text contains it (GetTextFields);
	//   * a column of numbers equals it, the text being a number as a whole ("40.000", not "12x" — as a string becomes
	//     a number, ibVariant::GetNumber);
	//   * a column of dates holds it, the text being a date as a date reads (ibDateTime::ToString): "01.01.2025 08:00:00"
	//     that moment, "01.01.2025" that day;
	//   * a column of references holds one of those typing it into a field of each of its kinds finds (FindValue: the
	//     manager's ChoiceDataGetProcessing, the searched fields, the presentation — what the cell shows and Copy gives);
	//     a kind over the quick choice's ceiling finds none, and its searched fields answer alone.
	m_searchTextCondition = ibFilterNodeDescription();
	m_searchTextCondition.m_kind = ibFilterNodeKind_Group;
	m_searchTextCondition.m_groupKind = ibFilterGroupKind_Or;
	// The ends trimmed: a space typed before the word is not what is looked for.
	const ibString looked = ibString(text).Trim(true).Trim(false);
	if (!looked.IsEmpty()) {
		ibNumber number;
		size_t length = 0;
		const bool isNumber = number.FromString(looked, length) && length == looked.length();
		ibDateTime date;
		const bool dated = date.FromString(looked);
		const bool isMoment = dated && date.ToString() == looked,
			isDay = dated && !isMoment && date == date.GetDayStart() && date.Format(ibT("%d.%m.%Y")) == looked;

		const ibMetaData* const metaData = GetMetaData();
		const ibDataNode textValue = ibStoreValue(ibValue(looked));
		std::vector<ibFilterNodeDescription>& any = m_searchTextCondition.m_children;
		std::set<ibString> contained, compared;   // a field two columns show is looked in once
		const ibDataComposer& composer = m_tableModel->GetModelComposer();
		std::vector<ibValueModelTableBoxColumn*> columns;
		CollectColumns(this, columns);
		for (const ibValueModelTableBoxColumn* column : columns) {
			if (!column->IsColumnShown())
				continue;
			// ⭐ ONLY WHAT THE SOURCE CARRIES IS LOOKED IN — asked of it as every holder of fields is asked (WalkPath, the
			// path laid out as the query carries it). A column it holds no field for — a tabular section's №, the row's
			// place among those shown, not a value of it — narrows nothing: read in memory, a condition on it is unknown
			// for every row, and in the OR group it let every row through (Max, 2026-11-17: "104.000" kept the whole
			// section).
			const ibString field = column->GetSourceFieldName();
			const ibQueryAstExprPtr path = !field.IsEmpty() ? ibQueryColumnFromPath(field) : nullptr;
			if (path == nullptr || path->m_path.empty() || composer.WalkPath(path->m_path).m_name.IsEmpty())
				continue;
			for (const ibString& one : GetTextFields(column)) {
				if (contained.insert(one).second)
					ibFilterDescription::Append(any, one, ibComparisonKind_Contains, textValue);
			}
			if (!compared.insert(field).second)
				continue;
			const ibTypeDescription& type = column->GetTypeValueDesc();
			if (isNumber && type.ContainType(ibValueTypes::TYPE_NUMBER))
				ibFilterDescription::Append(any, field, ibComparisonKind_Equal, ibStoreValue(ibValue(number)));
			if (isMoment && type.ContainType(ibValueTypes::TYPE_DATE))
				ibFilterDescription::Append(any, field, ibComparisonKind_Equal, ibStoreValue(ibValue(date)));
			if (isDay && type.ContainType(ibValueTypes::TYPE_DATE)) {
				ibFilterNodeDescription& day = ibFilterDescription::AppendGroup(any);
				ibFilterDescription::Append(day.m_children, field, ibComparisonKind_GreaterEqual, ibStoreValue(ibValue(date)));
				ibFilterDescription::Append(day.m_children, field, ibComparisonKind_Less, ibStoreValue(ibValue(date.AddDays(1))));
			}
			std::vector<ibValue> found;
			for (const ibClassId clsid : type.GetClsidList()) {
				if (metaData == nullptr || !::IsReference(clsid) || clsid_is_any(clsid))
					continue;
				std::vector<ibValue> ofKind;
				if (metaData->CreateObject(clsid).FindValue(looked, ibChoiceCondition(), ofKind))
					found.insert(found.end(), ofKind.begin(), ofKind.end());
			}
			if (!found.empty()) {
				ibFilterDescription::Append(any, field, ibComparisonKind_In, ibStoreValue(ibValueListOf(ibValue(new ibValueArray(found)))));
			}
		}
	}

	// Another set of rows altogether: read from the top, not around the row the cursor stood on before — and the folder
	// drilled into is left, the rows found being a flat list (GetViewMode). The model's reset says both
	// (ibTableModelView::AfterReset).
	m_tableModel->RefetchAll();
	// …AND THE CLIENT READS THEM ITSELF: the frame answering what was typed carries the new Version and no rows. The
	// narrowing is a read like any other, made on the client's reading thread with the table saying it is busy; read
	// into the frame, it would hold the window still until it was done, the field taking no keys meanwhile.
	m_rowsSentVersion = m_rowsVersion;

	// …and a list form's bar, which carries this table's commands, drawn again as the search goes on or off — Cancel
	// search available or not. It is drawn with the form, the whole of it: so at the turn, not at every letter typed.
	if (IsSearched() == m_searched)
		return;
	m_searched = !m_searched;
	ibFormVisualDocument* const document = GetVisualDocument();
	ibFormVisualEditView* const host = document != nullptr ? document->GetFirstView() : nullptr;
	if (host != nullptr && m_formOwner != nullptr && m_formOwner->GetCommandProvider() == this)
		host->UpdateControl(m_formOwner);
}

bool ibValueModelTableBox::IsSearched() const
{
	return !GetSearchText().IsEmpty() || !m_searchConditions.empty();
}

ibFilterNodeDescription ibValueModelTableBox::GetSearchCondition() const
{
	ibFilterNodeDescription all;
	all.m_kind = ibFilterNodeKind_Group;
	all.m_groupKind = ibFilterGroupKind_And;
	for (const auto& [column, condition] : m_searchConditions)
		all.m_children.push_back(condition);
	if (!m_searchTextCondition.m_children.empty())
		all.m_children.push_back(m_searchTextCondition);
	return all;
}

// ⭐ WHICH FIELDS A COLUMN IS LOOKED IN BY — the fields of what it shows that hold text, so the database is asked what
// the table in memory is:
//   * a column of text — itself;
//   * a column of a reference — the fields its kind is searched by (a catalog's code and description: what typing into
//     a field of that kind matches, GetSearchedAttributeObjectArray), those of them holding text; of several kinds (a
//     register's recorder) — each such field once, by its name: the walk through it reaches every kind that has it
//     (ibMetaIRBuilder::BuildPathExists);
//   * a column of a characteristic (a register's analytics) — as the types its chart lists (GetTypeValueDesc);
//   * a column whose type nobody declared (a value table's) — itself: the table in memory compares a value by its text.
// A number, a date, a flag is not looked in — a database is not asked for text in them (a number or a date typed is
// compared with them as one, Search).
std::vector<ibString> ibValueModelTableBox::GetTextFields(const ibValueModelTableBoxColumn* column) const
{
	std::vector<ibString> fields;
	const ibString field = column->GetSourceFieldName();
	if (field.IsEmpty())
		return fields;

	const ibTypeDescription& type = column->GetTypeValueDesc();
	if (type.GetClsidCount() == 0 || type.ContainType(ibValueTypes::TYPE_STRING))
		fields.push_back(field);
	const ibMetaData* const metaData = GetMetaData();
	if (metaData == nullptr)
		return fields;
	for (const ibClassId clsid : type.GetClsidList()) {
		if (!::IsReference(clsid))
			continue;
		const ibValueMetaObjectRecordDataRef* const kind =
			metaData->FindAnyObjectByFilter<ibValueMetaObjectRecordDataRef>(clsid_appMetaId(clsid));
		if (kind == nullptr)
			continue;
		for (const ibValueMetaObjectAttributeBase* attribute : kind->GetSearchedAttributeObjectArray()) {
			if (attribute == nullptr || !attribute->ContainType(ibValueTypes::TYPE_STRING))
				continue;
			const ibString walked = field + ibT(".") + attribute->GetName();
			if (std::find(fields.begin(), fields.end(), walked) == fields.end())
				fields.push_back(walked);
		}
	}
	return fields;
}

// ⭐ FIND WALKS THE ROWS SHOWN — read as Fetch reads them (the level the cursor stands in, the search's scope), a page at
// a time from the current row, each row's cells shown compared as they read (UpdateCell's text: a reference's
// presentation, a number as its format writes it), as the dialog asks: the case as written or aside, a word of its own or
// any part of a cell. The rows are not narrowed to the text: a read narrowed to it steps from an anchor it does not hold,
// which a list read from a base does (a keyset) and a table in memory does not (it reads from the top). Cell by cell, as
// the sheet's (ibGridEditor::FindText): the cells after the cursor's in its row first (before it, up), then the rows
// below (above), each row's cells in their order (back, up). The cell found becomes the current one, the client reading
// around its row (Update: CurrentRow, CurrentColumn).
void ibValueModelTableBox::OnFind(const ibDataNode& args)
{
	const ibString text = args.GetValue<ibString>(ibProtocol::ibEvent::Text);
	const bool down = args.GetValue<bool>(ibProtocol::ibEvent::Down),
		matchCase = args.GetValue<bool>(ibProtocol::ibEvent::MatchCase),
		wholeWord = args.GetValue<bool>(ibProtocol::ibEvent::WholeWord);
	const ibString looked = matchCase ? text : ibString(text).Lower();
	if (m_tableModel == nullptr || looked.IsEmpty() || appData->StudioMode())
		return;

	AttachModelView();
	m_fetching = true;
	ibON_BLOCK_EXIT_SET(m_fetching, false);
	const ibSearchScope searchScope(m_tableModel->GetModelComposer(), GetSearchCondition());

	// The level read — the whole table in a flat List, else the level of the current row (the folder drilled into).
	const ibDataViewItem current = m_tableCurrentLine != nullptr ? m_tableCurrentLine->GetLineItem() : ibDataViewItem();
	const ibDataViewItem scope = GetViewMode() == ibDataViewList ? s_constIgnoreParent
		: current.IsOk() ? current.GetParentItem() : m_drillItem;

	// The cells shown, each through its column's format, found once.
	std::vector<ibValueModelTableBoxColumn*> columns;
	CollectColumns(this, columns);
	std::erase_if(columns, [](const ibValueModelTableBoxColumn* column) { return !column->IsColumnShown(); });
	std::vector<std::optional<ibFormatString>> formats;
	std::vector<ibInputMask> masks;
	for (const ibValueModelTableBoxColumn* column : columns) {
		const ibFormatString* format = column->GetCellFormat();
		formats.push_back(format != nullptr ? std::optional<ibFormatString>(*format) : std::nullopt);
		masks.push_back(column->GetMask());   // a string is found as it is shown, through its mask
	}
	// A cell's text holds it — anywhere, or as a word of its own: no letter, digit or _ either side.
	const auto holdsText = [&](const ibString& written) {
		const ibString cellText = matchCase ? written : ibString(written).Lower();
		const auto inWord = [&](size_t at) { return at < cellText.length() && (ibIsAlnum(cellText[at]) || cellText[at] == ibT('_')); };
		for (size_t at = cellText.find(looked); at != ibString::npos; at = cellText.find(looked, at + 1)) {
			if (!wholeWord || ((at == 0 || !inWord(at - 1)) && !inWord(at + looked.length())))
				return true;
		}
		return false;
	};
	const auto cellHolds = [&](const ibDataViewItem& item, size_t col) {
		if (col != 0 && !m_tableModel->HasValue(item, columns[col]->GetModelColumn()))
			return false;
		ibDataNode cell;
		columns[col]->UpdateCell(item, cell, formats[col].has_value() ? &*formats[col] : nullptr, masks[col], true);
		return holdsText(cell.GetValue<ibString>(ibProtocol::ibForm::ibTable::Text));
	};
	// The first cell of a row holding it — from the place `from` on, down; from it back, up: its place, columns.size()
	// when none does.
	const size_t none = columns.size();
	const auto cellOf = [&](const ibDataViewItem& item, size_t from) {
		if (down) {
			for (size_t col = from; col < columns.size(); col++)
				if (cellHolds(item, col))
					return col;
		}
		else {
			for (size_t col = from + 1; col-- > 0; )
				if (cellHolds(item, col))
					return col;
		}
		return none;
	};

	// From the cell the cursor stands on — the rest of its row first.
	ibDataViewItem anchor = current, found;
	size_t foundColumn = none;
	if (current.IsOk()) {
		size_t at = none;
		for (size_t col = 0; col < columns.size(); col++) {
			if (columns[col]->GetControlId() == m_currentColumn)
				at = col;
		}
		if (at != none && (down ? at + 1 < columns.size() : at > 0)) {
			foundColumn = cellOf(current, down ? at + 1 : at - 1);
			if (foundColumn != none)
				found = current;
		}
	}
	// …then the rows after it — none: from the top, down; a page at a time, the rows of a page in their order (a page read
	// back is in display order, the nearest last).
	while (!found.IsOk()) {
		ibDataViewItemArray items;
		const unsigned int fetched = !anchor.IsOk() ? (down ? m_tableModel->GetFirstFetch(scope, ibDataViewItem(), s_maxFetchCount, items) : 0)
			: down ? m_tableModel->GetNextFetch(scope, anchor, s_maxFetchCount, items)
			: m_tableModel->GetPrevFetch(scope, anchor, s_maxFetchCount, items);
		const size_t count = items.GetCount();
		for (size_t idx = 0; idx < count && !found.IsOk(); idx++) {
			const ibDataViewItem& item = items[down ? idx : count - 1 - idx];
			if (!item.IsOk())
				continue;
			foundColumn = cellOf(item, down ? 0 : columns.size() - 1);
			if (foundColumn != none)
				found = item;
		}
		// …the last page read, or one that does not step on.
		const ibDataViewItem next = count > 0 ? items[down ? count - 1 : 0] : ibDataViewItem();
		if (fetched < static_cast<unsigned int>(s_maxFetchCount) || !next.IsOk() || next == anchor)
			break;
		anchor = next;
	}

	// None — said in a box over Find, as the thin client's text view says it, not a line in the messages (Max, 2026-11-15:
	// "do not litter the messages with them").
	if (!found.IsOk()) {
		ibValueSystemFunction::Alert(ibString::Format(_("\"%s\" not found!"), text));
		return;
	}
	m_currentColumn = columns[foundColumn]->GetControlId();
	ApplyCurrentLine(m_tableModel->GetRowAt(found));
}

//***********************************************************************************
//*                              What the client did                                *
//***********************************************************************************

bool ibValueModelTableBox::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	const bool onCell = args.Has(ibProtocol::ibEvent::Column);

	switch (event) {
	case ibProtocol::ibEvent::ibKind::Row: {
		const std::int32_t rowHandle = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Row);
		const ibFormId columnId = onCell ? args.GetValue<ibFormId>(ibProtocol::ibEvent::Column) : m_currentColumn;
		// The cursor moved off the cell being edited: its editor is closed, and what was typed and not
		// committed (Change) is dropped.
		if (rowHandle != m_editRow || columnId != m_editColumn)
			m_editRow = 0;
		// …the rows picked out with it first: the handler of the move reads them.
		m_selectedRows = { {}, rowHandle, m_rowsVersion };
		if (const auto rows = args.FindField(ibProtocol::ibEvent::Rows))
			for (const ibDataValue& row : rows->AsArray())
				m_selectedRows.m_rows.push_back(static_cast<std::int32_t>(row.AsInt()));
		OnCurrentRowChanged(rowHandle);
		if (onCell)
			OnCurrentColumnChanged(columnId);
		return true;
	}
	case ibProtocol::ibEvent::ibKind::Open:
		if (onCell)
			return OnCellEvent(event, args);
		OnRowActivated(args.GetValue<std::int32_t>(ibProtocol::ibEvent::Row));
		return true;
	case ibProtocol::ibEvent::ibKind::Input:
	case ibProtocol::ibEvent::ibKind::AutoComplete:
	case ibProtocol::ibEvent::ibKind::Change:
	case ibProtocol::ibEvent::ibKind::Toggle:
	case ibProtocol::ibEvent::ibKind::Select:
	case ibProtocol::ibEvent::ibKind::Clear:
		return OnCellEvent(event, args);
	case ibProtocol::ibEvent::ibKind::Sort:
		OnColumnClick(args.GetValue<ibFormId>(ibProtocol::ibEvent::Column));
		return true;
	case ibProtocol::ibEvent::ibKind::Move:
		return OnColumnMoved(args.GetValue<ibFormId>(ibProtocol::ibEvent::Column), args.GetValue<ibFormId>(ibProtocol::ibEvent::Holder),
			static_cast<unsigned int>(args.GetValue<std::int32_t>(ibProtocol::ibEvent::Position)));
	case ibProtocol::ibEvent::ibKind::Resize:
		if (!onCell)
			return ibValueWindowCompositeSearch::OnClientEvent(event, args);   // the table itself
		OnColumnResized(args.GetValue<ibFormId>(ibProtocol::ibEvent::Column), args.GetValue<std::int32_t>(ibProtocol::ibEvent::Width));
		return true;
	case ibProtocol::ibEvent::ibKind::Find:
		OnFind(args);
		return true;
	case ibProtocol::ibEvent::ibKind::Action: {
		// One of the commands its context menu offered — the desktop's OnCommandMenu; one it did not offer, or greyed
		// there, is not done.
		if (m_formOwner == nullptr)
			return false;
		const ibActionId id = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Id);
		const ibStandardCommandSet actions = GetStandardCommands(m_formOwner->GetTypeForm());
		bool offered = false;
		for (unsigned int idx = 0; idx < actions.GetCount() && !offered; idx++)
			offered = actions.GetId(idx) == id;
		if (!offered || (IsReadOnly() && actions.GetModifiesDataById(id)))
			return false;
		CallAsAction(id, m_formOwner);
		return true;
	}
	default:
		return ibValueWindowCompositeSearch::OnClientEvent(event, args);
	}
}

bool ibValueModelTableBox::IsSubscribed(ibProtocol::ibEvent::ibKind event) const
{
	switch (event) {
	// A cell's Input moves the current line as Row does, and only the handler of the move runs on it: the client knows
	// which cells take an editor (the frame's editable cells), so held, it rides with the Change it comes before.
	case ibProtocol::ibEvent::ibKind::Input:  return HasHandler(m_eventOnActivateRow);
	// …and the row the cursor moves to is the server's at once: it is the table's current row, and what the form shows
	// through it (Box.CurrentRow.X) the server redraws itself (ApplyCurrentLine).
	case ibProtocol::ibEvent::ibKind::Row:    return true;
	// …and a double click or Enter is the form's to answer first while it handles Selection: the client opens no editor
	// of its own on it — the server opens one (Edit) when the handler leaves the row to it (#883).
	case ibProtocol::ibEvent::ibKind::Open:   return HasHandler(m_eventSelection);
	default:                     return ibValueWindowCompositeSearch::IsSubscribed(event);
	}
}

bool ibValueModelTableBox::OnCellEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	const std::int32_t rowHandle = args.GetValue<std::int32_t>(ibProtocol::ibEvent::Row);
	ibValueModelTableBoxColumn* const column = FindColumn(args.GetValue<ibFormId>(ibProtocol::ibEvent::Column));
	if (column == nullptr || !OnCurrentRowChanged(rowHandle))
		return false;
	OnCurrentColumnChanged(column->GetControlId());

	switch (event) {
	case ibProtocol::ibEvent::ibKind::Input:
		// The client opened its editor on the cell — the table takes it, or the next frame (no Edit) closes it.
		if (OnCellEditStarting(rowHandle, column->GetControlId())) {
			m_editRow = rowHandle;
			m_editColumn = column->GetControlId();
		}
		else if (m_editRow == rowHandle && m_editColumn == column->GetControlId())
			m_editRow = 0;
		return true;
	case ibProtocol::ibEvent::ibKind::Toggle:
		// A flag's box clicked — an edit begun and committed at once, so asked of the table as an editor is (a read-only
		// column, a row the model does not let edit take none)…
		if (!OnCellEditStarting(rowHandle, column->GetControlId()))
			return true;
		[[fallthrough]];
	case ibProtocol::ibEvent::ibKind::Change:
		// …and the value committed into the current line's cell by the column's view, and the edit is over.
		m_editRow = 0;
		column->OnClientEvent(event, args);
		column->OnEditingDone();
		return true;
	case ibProtocol::ibEvent::ibKind::AutoComplete:
	case ibProtocol::ibEvent::ibKind::Select:
	case ibProtocol::ibEvent::ibKind::Open:
	case ibProtocol::ibEvent::ibKind::Clear:
		return column->OnClientEvent(event, args);
	default:
		return false;
	}
}

bool ibValueModelTableBox::OnCurrentRowChanged(std::int32_t rowHandle)
{
	// The client's cursor stands there now, whatever the script answers below.
	m_clientRow = rowHandle;

	const ibDataViewItem item = FindRow(rowHandle);
	if (!item.IsOk() || m_tableModel == nullptr)
		return false;

	// Already there — nothing moved, and the script hears only a move.
	if (m_tableCurrentLine != nullptr && m_tableCurrentLine->GetLineItem() == item)
		return true;

	// ⭐ THE ROW IS CURRENT FIRST, AND THEN IT IS SAID (#883): a handler reads CurrentRow, and so do the procedures it
	// shares with other places — heard before the move, they all read the row being left.
	const ibValuePtr<ibValueModel::ibValueModelReturnLine> line(m_tableModel->GetRowAt(item));
	ApplyCurrentLine(line);
	CallAsEvent(m_eventOnActivateRow,
		GetValue() // control
	);
	return true;
}

void ibValueModelTableBox::OnCurrentColumnChanged(const ibFormId& columnId)
{
	m_currentColumn = FindColumn(columnId) != nullptr ? columnId : ibFormId();
	m_clientColumn = m_currentColumn;
}

bool ibValueModelTableBox::OnColumnClick(const ibFormId& columnId)
{
	// Everything on the TABLE: its model's composer is poked and the rows re-read — the backend stays
	// blind (no sort method / no dispatch). The same shape the settings window uses (the setting on the
	// composer + a re-read); the column already knows its OWN bound field (GetSourceFieldName), and the
	// composer dot-walks it exactly as the cell resolves its value.
	ibValueModelTableBoxColumn* column = FindColumn(columnId);
	if (m_tableModel == nullptr || column == nullptr || appData->StudioMode()
		|| !m_tableModel->GetFeatures().Has(ibValueModel::Features::Sorting))
		return false;

	const ibString field = column->GetSourceFieldName();
	if (field.IsEmpty())
		return false;   // whole-attribute / foreign / unresolvable column — nothing to sort by

	ibDataComposer& composer = m_tableModel->GetModelComposer();
	// Single-column toggle read off the composer (the SSOT): already the sole sort on this field → flip; else asc.
	bool ascending = true;
	ibString curField; bool curAsc = true;
	if (composer.SortCount() == 1 && composer.GetSortAt(0, curField, curAsc) && curField == field)
		ascending = !curAsc;

	composer.ClearSorts();
	composer.Sort(field, ascending);

	// The header arrows are each column's to say (its OnUpdate reads the composer). A reset with no row named reads
	// from the top; the folder the client stands in and its row stay theirs, the arrangement being the same — it reads
	// its level anew around its own row (ibTableModelView::AfterReset).
	m_tableModel->RefetchAll();
	return true;
}

// A COLUMN LANDS WHERE IT WAS DROPPED — including in whose GROUP.
//
// The client says which holder the column is in now and at what place, and the CONTROL tree is brought to
// the same story: the column goes to that holder's control (a group, or the table itself — what "not in
// any group" means on a form) at that place. Two answers to "who holds it" is precisely how the tree and
// the form used to disagree.
bool ibValueModelTableBox::OnColumnMoved(const ibFormId& columnId, const ibFormId& holderId, unsigned int position)
{
	ibValueModelTableBoxColumn* column = FindColumn(columnId);
	if (column == nullptr)
		return false;

	ibValueFrame* holder = this;
	if (holderId.IsOk() && holderId != GetControlId()) {
		ibValueModelTableBoxColumnGroup* group =
			m_formOwner != nullptr ? dynamic_cast<ibValueModelTableBoxColumnGroup*>(FindControlById(holderId)) : nullptr;
		if (group == nullptr || group->GetOwner() != this)
			return false;
		holder = group;
	}

	// ONE PATH for both cases — a move inside the same holder and a move into another one
	// differ only in which parent it is taken off.
	ibValuePtr<ibValueFrame> keep(column);
	if (ibValueFrame* oldHolder = column->GetParent())
		oldHolder->RemoveChild(column);

	column->SetParent(holder);
	holder->AddChild(std::min(position, holder->GetChildCount()), column);
	return true;
}

void ibValueModelTableBox::OnColumnResized(const ibFormId& columnId, int width)
{
	// THE WIDTH THE COLUMN ASKS FOR, not the one it currently shows.
	//
	// What the form stores is a REQUEST — the width this column wants — and the client then stretches the
	// columns it has room for. Storing the stretched width instead made the request grow every time: a
	// column asking 80 and shown 126 came back as asking 126, so reopening the form (or narrowing it a
	// little) went straight to a scrollbar. The client sends the request; this only records it.
	if (ibValueModelTableBoxColumn* column = FindColumn(columnId); column != nullptr && width > 0)
		column->OnResized(width);
}

void ibValueModelTableBox::OnViewModeChanged(ibDataViewViewMode viewMode)
{
	// Written back onto the PROPERTY — the one the next fetch reads (a List view walks the whole table
	// flat) and the one the form is saved with. Not in the studio: there it is the author's choice. The mode in force
	// chosen again is no switch — the client stays where it is (its SetViewMode), so the server stays with it.
	if (appData->StudioMode() || viewMode == m_propertyViewMode->GetValueAsEnum())
		return;

	// …THROUGH THE PROPERTY'S DOOR, as the inspector writes it: the table hears it, and the next frame draws it with its
	// mode. Set past the door, the frame answering the switch drew nothing, and the client read its rows in the new mode
	// only when something else was drawn (2026-10-29).
	ibPropertyGate::SetValue(this, m_propertyViewMode, ibVariant(ibNumber(static_cast<long>(viewMode))));
	// ⭐ ANOTHER ARRANGEMENT OF THE ROWS when read flat or in folders again — the search's road (Search), said by the
	// model's reset (AfterReset): the folder drilled into is left, the row the table stands on is found again by its key.
	// A list's row is its key AND the group it stands in, so the row a tree or a Hierarchical view stood on is none of a
	// List's: the List's read did not stand on it, its client was named no row, and the List came up with none current
	// (Max, 2026-12-03: "switching from the hierarchy or the tree to the list, the current row is lost"). Between a tree
	// and a Hierarchical view the rows are the same, and so is the row. The client reads the rows itself, around its row.
	if (m_tableModel != nullptr) {
		m_tableModel->RefetchAll();
		m_rowsSentVersion = m_rowsVersion;
	}
	// The client left its folder by itself, so it is not told (Parent).
	m_clientParent = 0;
}

ibDataViewViewMode ibValueModelTableBox::GetViewMode() const
{
	return IsSearched() ? ibDataViewList : m_propertyViewMode->GetValueAsEnum();
}

void ibValueModelTableBox::OnRowActivated(std::int32_t rowHandle)
{
	// The row activated is the one the cursor stands on — a choice returns the current line.
	if (!OnCurrentRowChanged(rowHandle))
		return;

	// ⭐ THE SCRIPT IS ASKED BEFORE THE PLATFORM ACTS (#883): a row that opens something of its own — the card of the
	// product in the column clicked — says so with standard processing off, and the platform neither opens the row nor
	// edits it nor chooses it. Field is the column the cursor stands on, Undefined when it stands on none.
	const ibValueModelTableBoxColumn* const column = FindColumn(m_currentColumn);
	ibValue standardProcessing = true;
	CallAsEvent(m_eventSelection,
		GetValue(), // control
		ibValue(m_tableCurrentLine), // rowSelected
		column != nullptr ? column->GetValue() : ibValue(), // field
		standardProcessing // standardProcessing
	);
	if (!standardProcessing.GetBoolean())
		return;

	const ibFormId editColumn = ActivateRow(FindRow(rowHandle));
	if (editColumn.IsOk()) {
		m_editRow = rowHandle;
		m_editColumn = editColumn;
	}
}

// Double-click / Enter dispatch: choice → SELECT; a row with an editable cell → the client's inline editor
// (on the column answered); a read-only row → open its VALUE (the model's ActivateItem raises the object
// form — a list / register recorder).
ibFormId ibValueModelTableBox::ActivateRow(const ibDataViewItem& item)
{
	if (!item.IsOk() || m_tableModel == nullptr)
		return ibFormId();

	if (IsChoiceMode()) {
		Command_Choose(m_formOwner);
		return ibFormId();
	}

	// ⭐ THE CELL THE PERSON IS ON IS THE ONE MEANT. Picked cell by cell, a cell that takes no editor opens none: the row's
	// first that takes one was opened instead, and the cursor went there with it (Max, 2026-12-31). A row picked whole, and
	// the Edit command, are about the row - its current cell, else its first.
	const ibValueModelTableBoxColumn* const current = m_propertyRowSelectionMode->GetValueAsEnum() == ibDataViewSelectCell
		? FindColumn(m_currentColumn) : nullptr;
	if (const ibValueModelTableBoxColumn* const column = FindEditableColumn(item); column != nullptr && (current == nullptr || column == current))
		return column->GetControlId();               // editable cell → the client opens its editor there

	m_tableModel->ActivateItem(item, m_formOwner);  // none → open the row's value (a list opens its object form)
	return ibFormId();
}

bool ibValueModelTableBox::OnCellEditStarting(std::int32_t rowHandle, const ibFormId& columnId) const
{
	// A cell whose column is read-only (a dot-path / header column, a view-only form) or whose row the model
	// does not let edit (a group heading, a list row) takes no editor — the window's veto, said before it opens.
	const ibDataViewItem item = FindRow(rowHandle);
	const ibValueModelTableBoxColumn* column = FindColumn(columnId);
	return item.IsOk() && column != nullptr && column->IsCellEditable(item);
}

ibValueModelTableBoxColumn* ibValueModelTableBox::FindEditableColumn(const ibDataViewItem& item) const
{
	if (!item.IsOk() || m_tableModel == nullptr)
		return nullptr;

	// Prefer the column the cursor stands on; else the first shown column whose cell is editable (skips a
	// read-only one like the tabular line-number).
	ibValueModelTableBoxColumn* current = FindColumn(m_currentColumn);
	if (current != nullptr && current->IsColumnShown() && current->IsCellEditable(item))
		return current;

	std::vector<ibValueModelTableBoxColumn*> columns;
	CollectColumns(this, columns);
	for (ibValueModelTableBoxColumn* column : columns) {
		if (column->IsColumnShown() && column->IsCellEditable(item))
			return column;
	}
	return nullptr;
}

ibValueModelTableBoxColumn* ibValueModelTableBox::FindColumn(const ibFormId& columnId) const
{
	if (!columnId.IsOk())
		return nullptr;

	// Walked, not looked up on the form: a column of ANOTHER table carrying the id is not this table's.
	std::vector<ibValueModelTableBoxColumn*> columns;
	CollectColumns(this, columns);
	for (ibValueModelTableBoxColumn* column : columns) {
		if (column->GetControlId() == columnId)
			return column;
	}
	return nullptr;
}

//***********************************************************************************
//*                                  Property                                       *
//***********************************************************************************

bool ibValueModelTableBox::ReadData(const ibDataNode& node)
{
	m_propertySource->SetNodeValue(node.GetProperty(m_propertySource->GetName()));

	m_propertyHeader->SetNodeValue(node.GetProperty(m_propertyHeader->GetName()));
	m_propertyHeaderHeight->SetNodeValue(node.GetProperty(m_propertyHeaderHeight->GetName()));
	m_propertyFooter->SetNodeValue(node.GetProperty(m_propertyFooter->GetName()));
	m_propertyFooterHeight->SetNodeValue(node.GetProperty(m_propertyFooterHeight->GetName()));

	m_propertyFreezeRow->SetNodeValue(node.GetProperty(m_propertyFreezeRow->GetName()));
	m_propertyFreezeCol->SetNodeValue(node.GetProperty(m_propertyFreezeCol->GetName()));
	m_propertyHorizontalLines->SetNodeValue(node.GetProperty(m_propertyHorizontalLines->GetName()));
	m_propertyVerticalLines->SetNodeValue(node.GetProperty(m_propertyVerticalLines->GetName()));

	m_propertyReadOnly->SetNodeValue(node.GetProperty(m_propertyReadOnly->GetName()));
	m_propertySelectionMode->SetNodeValue(node.GetProperty(m_propertySelectionMode->GetName()));
	m_propertyRowSelectionMode->SetNodeValue(node.GetProperty(m_propertyRowSelectionMode->GetName()));
	m_propertyChoiceMode->SetNodeValue(node.GetProperty(m_propertyChoiceMode->GetName()));
	// 🛑 THE VIEW MODE WAS MISSING FROM BOTH LISTS. It is read at build time and written back when the
	// user switches list/tree at runtime — and then had no road to the file, so a studio's choice
	// came back as the default on the next open (audit, 2026-08-24). Both halves are explicit lists
	// here, so a property added to the class and not to them is silently not saved.
	m_propertyViewMode->SetNodeValue(node.GetProperty(m_propertyViewMode->GetName()));

	//events
	m_eventSelection->SetNodeValue(node.GetProperty(m_eventSelection->GetName()));
	m_eventBeforeAddRow->SetNodeValue(node.GetProperty(m_eventBeforeAddRow->GetName()));
	m_eventBeforeDeleteRow->SetNodeValue(node.GetProperty(m_eventBeforeDeleteRow->GetName()));
	m_eventOnActivateRow->SetNodeValue(node.GetProperty(m_eventOnActivateRow->GetName()));
	m_eventOnAddRow->SetNodeValue(node.GetProperty(m_eventOnAddRow->GetName()));
	m_eventOnDeleteRow->SetNodeValue(node.GetProperty(m_eventOnDeleteRow->GetName()));
	m_eventChoiceProcessing->SetNodeValue(node.GetProperty(m_eventChoiceProcessing->GetName()));

	// Chain to the composite base (reads the "Layers" block) → ibValueWindow.
	return ibValueWindowCompositeSearch::ReadData(node);
}

bool ibValueModelTableBox::WriteData(ibDataNode& node) const
{
	node.SetProperty(m_propertySource->GetName(), m_propertySource->GetNodeValue());

	node.SetProperty(m_propertyHeader->GetName(), m_propertyHeader->GetNodeValue());
	node.SetProperty(m_propertyHeaderHeight->GetName(), m_propertyHeaderHeight->GetNodeValue());
	node.SetProperty(m_propertyFooter->GetName(), m_propertyFooter->GetNodeValue());
	node.SetProperty(m_propertyFooterHeight->GetName(), m_propertyFooterHeight->GetNodeValue());

	node.SetProperty(m_propertyFreezeRow->GetName(), m_propertyFreezeRow->GetNodeValue());
	node.SetProperty(m_propertyFreezeCol->GetName(), m_propertyFreezeCol->GetNodeValue());
	node.SetProperty(m_propertyHorizontalLines->GetName(), m_propertyHorizontalLines->GetNodeValue());
	node.SetProperty(m_propertyVerticalLines->GetName(), m_propertyVerticalLines->GetNodeValue());

	node.SetProperty(m_propertyReadOnly->GetName(), m_propertyReadOnly->GetNodeValue());
	node.SetProperty(m_propertySelectionMode->GetName(), m_propertySelectionMode->GetNodeValue());
	node.SetProperty(m_propertyRowSelectionMode->GetName(), m_propertyRowSelectionMode->GetNodeValue());
	node.SetProperty(m_propertyChoiceMode->GetName(), m_propertyChoiceMode->GetNodeValue());
	node.SetProperty(m_propertyViewMode->GetName(), m_propertyViewMode->GetNodeValue());   // see ReadData

	//events
	node.SetProperty(m_eventSelection->GetName(), m_eventSelection->GetNodeValue());
	node.SetProperty(m_eventBeforeAddRow->GetName(), m_eventBeforeAddRow->GetNodeValue());
	node.SetProperty(m_eventBeforeDeleteRow->GetName(), m_eventBeforeDeleteRow->GetNodeValue());
	node.SetProperty(m_eventOnActivateRow->GetName(), m_eventOnActivateRow->GetNodeValue());
	node.SetProperty(m_eventOnAddRow->GetName(), m_eventOnAddRow->GetNodeValue());
	node.SetProperty(m_eventOnDeleteRow->GetName(), m_eventOnDeleteRow->GetNodeValue());
	node.SetProperty(m_eventChoiceProcessing->GetName(), m_eventChoiceProcessing->GetNodeValue());

	// Chain to the composite base (writes the "Layers" block) → ibValueWindow.
	return ibValueWindowCompositeSearch::WriteData(node);
}

//***********************************************************************************

enum prop {
	eTableValue,
	eCurrentRow,
	eSelectedRows,
};

const ibMetaData* ibValueModelTableBox::GetMetaData() const
{
	return m_formOwner != nullptr ?
		m_formOwner->GetMetaData() : nullptr;
}

void ibValueModelTableBox::FillControlMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Value"), eTableValue);
	helper.AppendProp(ibT("CurrentRow"), eCurrentRow);
	helper.AppendProp(ibT("SelectedRows"), true, false, eSelectedRows);
}

bool ibValueModelTableBox::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	bool refreshColumn = false;
	switch (m_members.GetPropData(lPropNum, this, &ibValueModelTableBox::FillControlMembers)) {
	case eTableValue:
		// Into the attribute it is bound to, as a field's is: the table shows what the attribute holds (AttachModelView).
		if (m_formOwner != nullptr && !m_propertySource->IsEmptyProperty())
			m_formOwner->SetValueByAttributePath(m_propertySource->GetValueAsSourceDesc(), varPropVal);
		m_tableModel = varPropVal.ConvertToType<ibValueModel>();
		m_tableCurrentLine.Reset();
		refreshColumn = true;
		break;
	case eCurrentRow: {
		ibValueModel::ibValueModelReturnLine* tableReturnLine = nullptr;
		if (varPropVal.ConvertToValue(tableReturnLine)
			&& m_tableModel == tableReturnLine->GetOwnerModel()) {
			ApplyCurrentLine(tableReturnLine);
		}
		else {
			// …or what stands for a row: a list's reference, a value of its rows. None of them: no row.
			ApplyCurrentLine(m_tableModel != nullptr ? ResolveLineByValue(m_tableModel, varPropVal) : nullptr);
		}
		break;
	}
	}

	// …and a SOURCE written at run time (`Table.Source = "Prices"`) is a new table too: the change makes the model
	// and its columns anew (OnPropertyChanged).
	if (const long idx = m_members.GetPropData(lPropNum, this, &ibValueFrame::FillFrameProperties);
		idx != ibNOT_FOUND && GetProperty(idx) == m_propertySource)
		m_tableCurrentLine.Reset();

	bool result = ibValueFrame::SetPropVal(lPropNum, varPropVal);

	if (refreshColumn && m_tableModel != nullptr && m_tableModel->AutoCreateColumn()) {
		ibValueModelTableBox::CreateColumnCollection();
	}

	return result;
}

bool ibValueModelTableBox::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (m_members.GetPropData(lPropNum, this, &ibValueModelTableBox::FillControlMembers)) {
	case eTableValue:
		pvarPropVal = m_tableModel;
		return true;
	case eCurrentRow:
		pvarPropVal = m_tableCurrentLine;
		return true;
	case eSelectedRows: {
		// Each as CurrentRow gives one.
		std::vector<ibValue> rows;
		for (const ibDataViewItem& item : GetSelectedItems())
			rows.push_back(ibValue(m_tableModel->GetRowAt(item)));
		pvarPropVal = new ibValueArray(rows);
		return true;
	}
	}
	return ibValueControl::GetPropVal(lPropNum, pvarPropVal);
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

ENUM_TYPE_REGISTER(ibValueEnumTableBoxSelectionMode, "TableSelectionMode", enum_to_clsid("EN_TBXSM"));
ENUM_TYPE_REGISTER(ibValueEnumTableBoxRowSelectionMode, "TableRowSelectionMode", enum_to_clsid("EN_TBXSL"));
ENUM_TYPE_REGISTER(ibValueEnumTableBoxViewMode, "TableViewMode", enum_to_clsid("EN_TBXVM"));
CONTROL_TYPE_REGISTER(ibValueModelTableBox, "Table", "Container", g_controlTableBoxCLSID);
