////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : value table and key pair 
////////////////////////////////////////////////////////////////////////////

#include "valueTable.h"
#include "core/stringTokenizer.h"
#include <algorithm>
#include <unordered_map>   // GroupBy: a row's group by its cells
#include "backend/backend_exception.h"

// L5-1 composer — full type to bind the base m_composer to this table's source in the ctor (the RAM
// queryable itself now lives in model.cpp, generalised onto ibValueModelStorage).
#include "backend/composition/dataComposer.h"   // ibDataDBComposer — m_composer.FromSource(...)

// A VALUE TABLE'S FILTER, SORT AND GROUPING — the parts' bodies (valueComposerSettings.h) under the table's names, which
// is all they add: a script and the designer read whose setting a table shows.
class ibValueModelTableFilter : public ibValueModelFilter {
public:
	explicit ibValueModelTableFilter(ibValueModel* owner) : ibValueModelFilter(owner) {}
};

class ibValueModelTableSort : public ibValueModelSort {
public:
	explicit ibValueModelTableSort(ibValueModel* owner) : ibValueModelSort(owner) {}
};

class ibValueModelTableGrouping : public ibValueModelGrouping {
public:
	explicit ibValueModelTableGrouping(ibValueModel* owner) : ibValueModelGrouping(owner) {}
};

//////////////////////////////////////////////////////////////////////


//////////////////////////////////////////////////////////////////////

ibDataViewItem ibValueModelTableBase::FindRowValue(const ibValue& varValue, const ibString& colName) const
{
	ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = m_tableColumnCollection->GetColumnByName(colName);
	if (colInfo != nullptr) {

		// ⭐⭐ THE INDEX ANSWERS FIRST WHEN THE COLUMN ASKED FOR ONE, and this line is the WHOLE of
		// what this class has to say about indexing: the machinery is maintained one level up, by
		// the model that holds the rows (ibValueModelStorage), because a tabular section and a
		// record set hold theirs the same way and are searched the same way.
		//
		// What is decided HERE is only whether to ask — and the decision is the COLUMN'S
		// (`Indexing`), an author's statement about THIS column rather than a policy the table
		// imposes. The scan below stays as the answer for every column that declared none.
		if (colInfo->IsColumnIndexed())
			return GetRowByValue(colInfo->GetColumnId(), varValue);

		for (long row = 0; row < GetRowCount(); row++) {
			const ibDataViewItem& item = GetItem(row);
			ibComposerNode* node = GetViewData<ibComposerNode>(item);
			if (node != nullptr &&
				varValue == node->GetTableValue(colInfo->GetColumnId())) {
				return item;
			}
		}
	}
	return ibDataViewItem(nullptr);
}

ibValueModelTableBase::ibValueModelTableBase() : ibValueModelStorage(),
m_tableColumnCollection(new ibValueModelTableColumnCollection(this)), m_settingsTables(this)
{
	// (The RAM composer is auto-bound to this model's value-storage in ibValueModelStorage's ctor — no manual bind.)
	// It knows the columns it reads from the start (see ibValueTabularSectionDataObjectBase); a value table
	// belongs to no application, so there is none to hand it.
	Storage().SetColumns(m_tableColumnCollection);
}

ibValueModelTable::ibValueModelTable() : ibValueModelTableBase()
{
	m_members.Bind(this, &ibValueModelTable::FillMembers);
}

// ⭐ A COPY IS THE SAME COLUMNS AND THE SAME ROWS, AND NOTHING SHARED. It was `new ibValueModelTable(*this)`,
// and that copy constructor built no rows and took the original's column collection itself: `t.Clone()`
// came back EMPTY, and a column added to the copy was added to the original (read 2026-09-21; no test
// had asked). The columns are declared again - name, type, caption, width, index - and each row's
// cells are carried across by the column they stand in; the values themselves are copied as values, so a
// reference in a cell is the same reference in both.
ibValuePtr<ibValueModelTable> ibValueModelTable::Clone() const
{
	ibValuePtr<ibValueModelTable> copy(new ibValueModelTable());
	const std::vector<std::pair<ibModelId, ibModelId>> columns = CloneColumns(*copy);

	for (long row = 0; row < GetRowCount(); ++row) {
		ibComposerNode* const from = GetViewData<ibComposerNode>(GetItem(row));
		if (from == nullptr)
			continue;
		const long at = copy->AppendRow();
		ibComposerNode* const to = copy->GetViewData<ibComposerNode>(copy->GetItem(at));
		if (to == nullptr)
			continue;
		for (const std::pair<ibModelId, ibModelId>& column : columns)
			to->SetValue(column.second, from->GetTableValue(column.first));
	}
	return copy;
}

std::vector<std::pair<ibModelId, ibModelId>> ibValueModelTableBase::CloneColumns(ibValueModelTableBase& copy) const
{
	std::vector<std::pair<ibModelId, ibModelId>> columns;   // a column here -> the same column there
	for (unsigned int i = 0; i < m_tableColumnCollection->GetColumnCount(); ++i) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const from = m_tableColumnCollection->GetColumnInfo(i);
		if (from == nullptr)
			continue;
		ibValueModelColumnCollection::ibValueModelColumnInfo* const made = copy.m_tableColumnCollection->AddColumn(
			from->GetColumnName(), from->GetColumnType(), from->GetColumnCaption(), from->GetColumnWidth());
		if (made == nullptr)
			continue;
		made->SetColumnIndexed(from->IsColumnIndexed());
		columns.emplace_back(from->GetColumnId(), made->GetColumnId());
	}
	return columns;
}

ibValueModelTableBase::~ibValueModelTableBase()
{
	// 🛑 THE COLUMNS OUTLIVE THE TABLE, so the table says goodbye rather than leaving a pointer at
	// itself. `t.Columns` hands the collection out as a value: whoever holds it keeps it alive, and
	// its back-pointer here was BARE — after the table went, AddColumn walked the rows of freed
	// memory (measured 2026-09-08 from a crash dump, on `c = t.Columns.AddColumn("Code"); c.`).
	//
	// ⚠ The row's fix — hold the owner — cannot be used here: the table OWNS the collection, so an
	// owning back-pointer is a cycle and the table would never be freed. Detaching is the honest
	// shape for that direction, and it is the one the row base already uses for a detached line: an
	// object that has outlived its owner answers "no owner", it does not dereference one.
	//
	// 🛑 …AND SO DO ITS COLUMNS. AddColumn gives each column this table as its attach owner
	// (SetAttachOwner, not AttachPropertyObject — see there), so the property object's own teardown
	// does not know them, and a column that died after the table asked the freed table to forget it
	// (crash dump 2026-09-27: completion held `Total.Columns` after `Total` had gone).
	if (m_tableColumnCollection != nullptr) {
		for (const auto& colInfo : m_tableColumnCollection->m_listColumnInfo)
			colInfo->SetAttachOwner(nullptr);
		m_tableColumnCollection->DetachOwnerTable();
	}
}

// NOTE: a table-of-values is a RAM model — it has NO source queryable. The RAM composer (ibDataRamComposer)
// filters/sorts/groups ibValueModelStorage's ibRamValueStorage (the live nodes) IN PLACE. There is no RAM
// query-text / SQL / ibRamTableQueryable door any more.

void ibValueModelTable::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Add"), ibT("Add()"));
	helper.AppendFunc(ibT("Clone"), ibT("Clone()"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));
	helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, column = \"\" : string)"));
	helper.AppendFunc(ibT("Delete"), 1, ibT("Delete(row : tableRow)"));
	helper.AppendFunc(ibT("Clear"), ibT("Clear()"));
	helper.AppendFunc(ibT("Sort"), 2, ibT("Sort(column : string, ascending = true : boolean)"));
	helper.AppendFunc(ibT("UnloadColumn"), 1, ibT("UnloadColumn(column : string) : array"));
	helper.AppendFunc(ibT("Total"), 1, ibT("Total(column : string) : number"));
	helper.AppendFunc(ibT("FindRows"), 1, ibT("FindRows(filter : structure) : array"));
	helper.AppendFunc(ibT("Index"), 1, ibT("Index(row : tableRow) : number"));
	helper.AppendFunc(ibT("GroupBy"), 2, ibT("GroupBy(groupColumns : string, sumColumns = \"\" : string)"));
	helper.AppendFunc(ibT("FillValues"), 2, ibT("FillValues(value : any, columns = \"\" : string)"));
	helper.AppendFunc(ibT("Insert"), 1, ibT("Insert(index : number) : tableRow"));
	helper.AppendFunc(ibT("Move"), 2, ibT("Move(row : tableRow | number, offset : number)"));

	helper.AppendProp(ibT("Columns"));
}

bool ibValueModelTable::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enColumns:
		pvarPropVal = m_tableColumnCollection;
		return true;
	}

	return false;
}

void ibValueModelTable::DispatchLinqMethod(ibLinqMethod method, ibValue& ret, ibValue** args, long n)
{
	if (method == ibLinqMethod::GroupBy && n >= 1 && args != nullptr && args[0] != nullptr
		&& args[0]->GetType() == ibValueTypes::TYPE_STRING
		&& (n < 2 || (args[1] != nullptr && (args[1]->GetType() == ibValueTypes::TYPE_STRING || args[1]->GetType() == ibValueTypes::TYPE_EMPTY)))) {
		GroupBy(ibString(args[0]->GetString()), n > 1 ? ibString(args[1]->GetString()) : ibString());
		return;
	}
	ibValue::DispatchLinqMethod(method, ret, args, n);
}

bool ibValueModelTable::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAddRow:
		pvarRetValue = GetRowAt(AppendRow());
		return true;
	case enInsert:
	{
		// A row made as Add makes it, put at its place: 0 is the first, Count() after the last (#713). A place past
		// that raises before a row is made.
		const long at = paParams[0]->GetInteger();
		const long count = GetRowCount();
		if (at < 0 || at > count)
			ibBackendRuntimeException::Error(_("Index goes beyond array"));
		const ibValue row = GetRowAt(AppendRow());
		MoveRow(row, at - count);
		pvarRetValue = row;
		return true;
	}
	case enMove:
		MoveRow(*paParams[0], paParams[1]->GetInteger());
		return true;
	case enClone:
		pvarRetValue = Clone();
		return true;
	case enFind:
		pvarRetValue = FindRow(*paParams[0], paParams[1]->GetString());
		return true;
	case enCount:
		pvarRetValue = (unsigned int)GetRowCount();
		return true;
	case enDelete:
		// A row of this table or its place: another table's row, a place past the end or any other value raises, as
		// Move does (StorageRowOf).
		DeleteValue(ibDataViewItem(StorageRowOf(*paParams[0])));
		return true;
	case enIndex:
		pvarRetValue = static_cast<int>(IndexOf(*paParams[0]));
		return true;
	case enClear:
		Clear();
		return true;

	// ⭐⭐ THE BARE VALUES OF ONE COLUMN, ASKED FOR EXPLICITLY. This is the other half of "a result is
	// always a table": a caller that wants plain values says so, instead of the pipeline guessing
	// from context whether to hand back a row, a reference or a scalar. In row order, so it lines up
	// with the table it came from.
	case enUnloadColumn:
		pvarRetValue = UnloadColumn(paParams[0]->GetString());
		return true;

	case enSort: {
		// ONE MEANING OF "SORT" for this table: the script's Sort() re-seats the rows, exactly as the two
		// order commands do. A script that sorts a table and then walks it must walk it sorted.
		//
		// 🛑 ONE COLUMN. An order over several keys is a query's to say - `from r in t orderby r.A, r.B` - and not
		// a second, smaller query language parsed out of a string argument here.
		ibDataViewColumnItem column;
		column.m_name = paParams[0]->GetString();
		if (m_tableColumnCollection->GetColumnByName(column.m_name) == nullptr)
			ibBackendRuntimeException::Error(_("Table column '%s' not found"), column.m_name);
		// (⚠ It read paParams[1] whenever there was ANY argument - `Sort("A")` looked one past what was given.)
		SortValue(column, lSizeArray > 1 ? paParams[1]->GetBoolean() : true);
		return true;
	}

	// ⭐⭐ THE TOTAL OF A COLUMN and THE ROWS THAT MATCH - the RAM base's TotalOf and FindRows, which a tabular
	// section and a record set answer the same way.
	case enTotal:
		pvarRetValue = TotalOf(paParams[0]->GetString());
		return true;

	case enFindRows:
		pvarRetValue = FindRows(*paParams[0]);
		return true;

	case enGroupBy:
		GroupBy(paParams[0]->GetString(), lSizeArray > 1 ? ibString(paParams[1]->GetString()) : ibString());
		return true;
	case enFillValues:
		FillValues(*paParams[0], lSizeArray > 1 ? ibString(paParams[1]->GetString()) : ibString());
		return true;
	}

	return false;
}

#include "backend/appData.h"

bool ibValueModelTable::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	const long index = varKeyValue.GetUInteger();
	// No studio exemption, here or for the columns below: only the running indexer reaches these, and the
	// studio runs none — its caret walk reads a table through a sample row (census, 2026-10-01).
	if (index >= GetRowCount()) {
		ibBackendRuntimeException::Error(_("Array index out of bounds"));
		return false;
	}
	pvarValue = new ibValueModelTableReturnLine(this, GetItem(index));
	return true;
}

//////////////////////////////////////////////////////////////////////
//   ibValueModelTableBase as a form data source + property object   //
//////////////////////////////////////////////////////////////////////

#include "core/serialize/dataBuilder.h"   // ibDataNode — column collection round-trip
#include "core/description/typeDescription.h"         // ibTypeDescriptionMemory — column type node round-trip
#include "backend/metadataSerialization.h"   // ibDeserializeValue — a cell read back through the application
#include "backend/metadataApplication.h"   // ibMetaDataApplicationBase : ibMetaData — GetActiveMetaData() base cast

const ibMetaData* ibValueModelTableBase::GetSourceMetaData() const
{
	// A RAM table has no metaobject of its own → expose the ACTIVE application, so reference-typed columns resolve
	// their targets. Mirrors the dynamic list, which gets real application metaData from its queryable; a value-table
	// has none of its own, so it falls to active.
	return ibApplicationInstance::GetActiveMetaData();
}

const ibUniqueKey& ibValueModelTableBase::GetSourceGuid() const
{
	// Minted once in the ctor (m_guid, in-class initializer) — stable + unique per RAM-table instance.
	return m_guid;
}

const ibSourceDataObject::ibSourceExplorer* ibValueModelTableBase::GetSourceExplorer() const
{
	// The columns come from the value-table's OWN column collection. Each column-info IS its own source-
	// column descriptor (ibBackendSourceColumn), so vend it through the descriptor-carrying AppendColumn —
	// the SAME path metadata / dynamic-list columns use. That descriptor (m_col) is what WalkColumns returns
	// as the leaf, so the bound tablebox resolves the header (GetSynonym = Caption) and type LIVE, per-render.
	// Root flagged a TABLE SECTION so the metadata-free IsTableSource() (GetSourceExplorer()->IsTableSection())
	// reports true — a value-table attribute is then draggable AS a tablebox and its columns resolve as table
	// columns, not standalone textboxes.
	ibSourceExplorer& table =
		m_sourceExplorer->Reset(GetObjectTypeName(), GetObjectTypeName(), ibNOT_FOUND, GetSourceClassType(), /*tableSection*/true);
	for (auto& col : m_tableColumnCollection->m_listColumnInfo) {
		if (col == nullptr)
			continue;
		// The column-info IS the source-column descriptor: col (ibValuePtr) -> the column-info* (operator T*)
		// -> its ibBackendSourceColumn base. id passed explicitly (a RAM source column has no query id of its own).
		const ibBackendSourceColumn* descriptor = col;
		table.AppendColumn(descriptor, col->GetColumnId());
	}
	// …then each column of numbers' total after them, a field.
	for (auto& col : m_tableColumnCollection->m_listColumnInfo) {
		if (col == nullptr)
			continue;
		const ibTypeDescription type = col->GetColumnType();
		if (type.GetClsidList().size() == 1 && type.ContainType(ibValueTypes::TYPE_NUMBER))
			table.AppendField(ibT("Total") + col->GetColumnName(), ibString::Format(_("Total %s"), col->GetColumnCaption()),
				SyntheticId(ibSyntheticKind::Total, col->GetColumnId()), type);
	}
	// ⭐ ITS FILTER, SORT AND GROUPING, AS TABLES OF THEIR OWN (Max, 2026-12-01: "the same as the list") — a form takes
	// one out from under the table as a table box (GetValueBySourceHop hands it over).
	m_settingsTables.FillSourceExplorer(table);
	return m_sourceExplorer;
}

bool ibValueModelTableBase::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	// A total — its synthetic id converted back to its column's: that column added up. A column it no longer has — none.
	ibSourceId id = 0;
	if (SyntheticValue(ibSyntheticKind::Total, hop.m_id, id)) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const column = m_tableColumnCollection->GetColumnById(id);
		if (column == nullptr)
			return false;
		out = TotalOf(column->GetColumnName());
		return true;
	}

	return m_settingsTables.GetValueBySourceHop(hop, out) || ibTabularDataObject::GetValueBySourceHop(hop, out);
}

// The value-table exposes no editable ibProperty of its own (its config IS its columns, edited through the
// tablebox) — nothing to recompute when a property changes.
void ibValueModelTableBase::OnPropertyChanged(ibProperty* /*property*/, const ibVariant& /*oldValue*/, const ibVariant& /*newValue*/)
{
}

// A column changed — edited in the inspector, the one place a column is renamed or given another type. The rows are
// named after the columns and a new row is made of them, so both are made again at the next question; the news goes
// on up to the holder.
void ibValueModelTableBase::OnChildChanged()
{
	OnColumnsChanged();
	ibPropertyObject::OnChildChanged();
}

bool ibValueModelTableBase::WriteProperty(ibDataNode& node) const
{
	// ⭐⭐ THE TABLE'S OWN IDENTITY, WRITTEN DOWN. It is minted in the ctor, so an unserialised table gets
	// a fresh one every run — and anything that ADDRESSES the table by it then addresses a different
	// table each time. Saved settings are exactly that: the shelf is keyed by what is shown, so a reader
	// who kept an arrangement for this table found the shelf empty on the next open, the entry still
	// sitting under last run's guid (Max, 2026-08-29: *"you write this guid there, and when it is read it
	// is restored from there, and it stands stable"*).
	//
	// It rides with the COLUMNS because it is a fact about the same thing they are — what the studio
	// declared. A table created in a SCRIPT is never written, keeps the minted one, and is unaddressable
	// by design: nobody declared it, so nobody can have kept anything for it.
	node.SetValue(ibT("Guid"), m_guid.GetGuid());

	return m_tableColumnCollection->WriteProperty(node);
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::WriteProperty(ibDataNode& node) const
{
	// One child node per column; the column-info serializes ITSELF through the unified property mechanism
	// (its own WriteProperty — Name / Caption / Type / Indexing via each property's GetNodeValue, + id / width). No
	// hand-rolled field writing / ibTypeDescriptionMemory here — the same path ibFormAttribute uses.
	for (auto& col : m_listColumnInfo) {
		if (col == nullptr)
			continue;
		ibDataNode& colNode = node.AddChild(m_ownerTable->GetSourceClassType(), col->GetColumnId());
		col->WriteProperty(colNode);
	}
	return true;
}

bool ibValueModelTableBase::ReadProperty(const ibDataNode& node)
{
	// …AND TAKEN BACK, so the table is the same table it was last time. Kept ONLY when something was
	// written: an application saved before this existed carries no guid, and overwriting the minted one
	// with a null would give every such table one shared address — which is worse than a fresh one.
	const ibGuid stored = node.GetValue<ibGuid>(ibT("Guid"));
	if (stored.isValid())
		m_guid = stored;
	return m_tableColumnCollection->ReadProperty(node);
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::ReadProperty(const ibDataNode& node)
{
	// Rebuild the column collection from the serialized child nodes. Clear first so a re-read stays
	// idempotent; add an empty column, then let it read ITSELF back through its property serialization (no
	// rows exist yet, so AddColumn's per-row cell-fill is a no-op).
	m_listColumnInfo.clear();
	for (const ibDataNode& colNode : node.Children()) {
		if (AddColumn(ibEmptyString, ibTypeDescription(), ibEmptyString) != nullptr)
			m_listColumnInfo.back()->ReadProperty(colNode);
	}
	// The columns were emptied and each read its name and type AFTER it was added — so the rows' names and the
	// empty row are forgotten once, here, over what the table now is.
	m_ownerTable->OnColumnsChanged();
	return true;
}

namespace {
// Where the columns and the rows stand in the packed form.
const ibChar* const kPackedColumns = ibT("Columns");
const ibChar* const kPackedRows    = ibT("Rows");
} // namespace

// ⭐ A ROW IS ITS CELLS, each under its number — and a tree's row has two more, its key and its parent's, by which the tree stands
// together again. False — a cell has no packed form, and then neither has the table.
bool ibValueModelTableBase::DoSerialize(ibDataNode& node) const
{
	m_tableColumnCollection->WriteProperty(node.Child(kPackedColumns));
	ibDataNode& rows = node.Child(kPackedRows);
	for (long row = 0; row < GetRowCount(); ++row) {
		ibDataNode& cells = rows.AddChild(GetSourceClassType(), row);
		for (const auto& [column, value] : Storage().GetNode(row)->GetTableValues())
			if (!value.Serialize(cells.AddChild(value.GetClassType(), column)))
				return false;
	}
	return true;
}

bool ibValueModelTableBase::DoDeserialize(const ibDataNode& node)
{
	const std::optional<ibDataNode> columns = node.FindChild(kPackedColumns), rows = node.FindChild(kPackedRows);
	if (!columns || !rows)
		return false;
	ibValueModelStorage::Clear();
	m_tableColumnCollection->ReadProperty(*columns);
	for (const ibDataNode& row : rows->Children()) {
		std::vector<std::pair<ibModelId, ibValue>> cells;
		for (const ibDataNode& cell : row.Children())
			cells.emplace_back(cell.GetMetaId(), ibDeserializeValue(cell));
		AppendRow(cells);
	}
	return true;
}

//////////////////////////////////////////////////////////////////////
//               ibValueModelTableColumnCollection                        //
//////////////////////////////////////////////////////////////////////


ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnCollection(ibValueModelTableBase* ownerTable) : ibValueModelColumnCollection(),
m_ownerTable(ownerTable)
{
	m_members.Bind(this, &ibValueModelTableColumnCollection::FillMembers);
}

ibValueModelTableBase::ibValueModelTableColumnCollection::~ibValueModelTableColumnCollection() {
}

void ibValueModelTableBase::ibValueModelTableColumnCollection::FillMembers(ibMemberTable& helper) const
{
	// The verb's own name. An omitted type names no type: the cell keeps whatever is written.
	helper.AppendFunc(ibT("AddColumn"), 4, ibT("AddColumn(name : string, type : typeDescription = any, caption, width)"));
	helper.AppendProc(ibT("RemoveColumn"), 1, ibT("RemoveColumn(name : string)"));
}

#include "valueType.h"

bool ibValueModelTableBase::ibValueModelTableColumnCollection::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enRemoveColumn:
	{
		const ibString columnName = paParams[0]->GetString();
		if (ibValueModelColumnInfo* colInfo = GetColumnByName(columnName))
			RemoveColumn(colInfo->GetColumnId());
		return true;
	}
	}
	return false;
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAddColumn:
	{
		// ⚠ NO TYPE GIVEN MEANS ANY. `AddColumn("A")` used to build a string column, so a number
		// written into the cell came back as text, and a filter compared it as text. A table built
		// that way — the usual way in ported code — then stringified every number and date.
		//
		// An omitted type, and Undefined passed as the type, name none, and the column is its own default,
		// Any: the cell keeps the value that was written. A caller who wants the old text comparison passes
		// `TypeDescription("String")`. A type that is neither a Type nor a TypeDescription still
		// refuses, as it did.
		ibTypeDescription type;
		if (lSizeArray > 1 && paParams[1]->GetType() != ibValueTypes::TYPE_EMPTY) {
			ibValueType* valueType = nullptr;
			ibValueTypeDescription* described = nullptr;
			if (paParams[1]->ConvertToValue(valueType))
				type = valueType->GetOwnerTypeDescription();
			else if (paParams[1]->ConvertToValue(described))
				type = described->GetTypeDesc();
			else
				type = *paParams[1]->ConvertToType<ibValueTypeDescription>();
		}
		const ibString name = paParams[0]->GetString();
		const ibString caption = lSizeArray > 2 ? ibString(paParams[2]->GetString()) : name;
		const int width = lSizeArray > 3 ? paParams[3]->GetInteger() : 0;   // not set: the column asks by its type
		pvarRetValue = AddColumn(name, type, caption, width);
		return true;
	}
	}

	return ibValueModelColumnCollection::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::SetAt(const ibValue& varKeyValue, const ibValue& varValue) // read-only column collection - no-op (writes are not supported)
{
	return false;
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::GetAt(const ibValue& varKeyValue, ibValue& pvarValue) // read a column-info entry by its index
{
	unsigned int index = varKeyValue.GetUInteger();
	if (index >= m_listColumnInfo.size()) {
		ibBackendRuntimeException::Error(_("Index goes beyond array")); 
		return false;
	}
	auto it = m_listColumnInfo.begin();
	std::advance(it, index);
	pvarValue = *it;
	return true;
}

//////////////////////////////////////////////////////////////////////
//               ibValueModelTableColumnInfo                              //
//////////////////////////////////////////////////////////////////////


ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::ibValueModelTableColumnInfo() : ibValueModelColumnInfo() {
}

ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::ibValueModelTableColumnInfo(ibModelId colId, const ibString& colName, const ibTypeDescription& typeDescription, const ibString& caption, int width) :
	ibValueModelColumnInfo(), m_columnId(colId), m_columnWidth(width) {
	// The property variants ARE the storage (no parallel members) — seed them from the ctor args.
	m_propertyName->SetValue(colName);
	m_propertyCaption->SetValue(caption);
	// A type not given leaves the column's own, Any (m_propertyType): a caller that names none — a script's
	// AddColumn, a query's output whose type is not certain — gets a column that keeps what is written.
	if (typeDescription.IsOk())
		m_propertyType->SetValue(typeDescription);
}

ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::~ibValueModelTableColumnInfo() {
}

const ibMetaData* ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::GetMetaData() const
{
	// The column has no metaobject of its own — expose the active application so a reference-typed
	// column resolves its targets (mirror ibValueModelTableBase::GetSourceMetaData / ibFormAttribute).
	return ibApplicationInstance::GetActiveMetaData();
}

void ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::OnPropertyChanged(ibProperty* /*property*/, const ibVariant& /*oldValue*/, const ibVariant& /*newValue*/)
{
	// Nothing to sync: the property variants ARE the storage, so an inspector edit is already the live value
	// every reader (GetColumnType / GetTypeDesc / GetSynonym / the source explorer) returns. A TYPE change is
	// NOT swept over the rows here — the value-table coerces each cell to the column's CURRENT type LAZILY on
	// read (ibValueModelTableBase::GetValueByMetaId / GetValueByRow), so a stale-typed cell reads back retyped with
	// no eager loop (there are usually no rows at design time anyway).
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::WriteProperty(ibDataNode& node) const
{
	// Serialize through the UNIFIED property mechanism (each property writes itself via GetNodeValue —
	// the same path ibFormAttribute uses, so the Type round-trips through ibPropertyType, not a hand-rolled
	// ibTypeDescriptionMemory), plus the non-property id / width.
	node.SetValue<std::int64_t>(ibT("id"), m_columnId);
	node.SetValue<std::int32_t>(ibT("width"), m_columnWidth);
	node.SetProperty(m_propertyName->GetName(), m_propertyName->GetNodeValue());
	node.SetProperty(m_propertyCaption->GetName(), m_propertyCaption->GetNodeValue());
	node.SetProperty(m_propertyType->GetName(), m_propertyType->GetNodeValue());
	node.SetProperty(m_propertyIndexed->GetName(), m_propertyIndexed->GetNodeValue());
	return ibPropertyObject::WriteProperty(node);
}

bool ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo::ReadProperty(const ibDataNode& node)
{
	m_columnId = node.GetValue<std::int64_t>(ibT("id"));
	m_columnWidth = node.GetValue<std::int32_t>(ibT("width"));
	m_propertyName->SetNodeValue(node.GetProperty(m_propertyName->GetName()));
	m_propertyCaption->SetNodeValue(node.GetProperty(m_propertyCaption->GetName()));
	m_propertyType->SetNodeValue(node.GetProperty(m_propertyType->GetName()));
	m_propertyIndexed->SetNodeValue(node.GetProperty(m_propertyIndexed->GetName()));
	return ibPropertyObject::ReadProperty(node);
}

//////////////////////////////////////////////////////////////////////
//               ibValueModelTableReturnLine                              //
//////////////////////////////////////////////////////////////////////


ibValueModelTable::ibValueModelTableReturnLine::ibValueModelTableReturnLine(ibValueModelTable* ownerTable, const ibDataViewItem& line) :
	ibValueModelReturnLine(line), m_ownerTable(ownerTable) {
	HoldOwnerModel(ownerTable);   // the row speaks through the table; see the base
}

ibValueModelTable::ibValueModelTableReturnLine::~ibValueModelTableReturnLine() {
}

bool ibValueModelTable::ibValueModelTableReturnLine::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return SetValueByMetaId(
		m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum),
		varPropVal
	);
}

bool ibValueModelTable::ibValueModelTableReturnLine::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	// ⚠ NOT ASKED WHETHER THIS IS THE STUDIO. That question guarded nothing: the studio's caret walk reads
	// a column off a SAMPLE row, one with no item, and the table answers false for a row without an item by
	// itself (GetViewData). It also asked the current base, which a thread working for none cannot answer —
	// and before that, in a host with no application at all, it dereferenced null (2026-09-09, oes_tests).
	return GetValueByMetaId(
		m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum), pvarPropVal
	);
}

//**********************************************************************

namespace {
// A filter line DETERMINES a value only when it SAYS one: an equality, switched on, on a plain column (a
// dotted path walks into a reference — there is no cell of this table to write it into), against a literal
// rather than another field. `>` / `LIKE` / `IN` narrow without deciding, and an OR-group decides nothing at
// all — so neither contributes, and an OR is not walked into. The literal is restored against `metaData`.
void ibCollectFilterDefaults(const std::vector<ibFilterNodeDescription>& nodes, const ibMetaData* metaData,
	std::vector<std::pair<ibString, ibValue>>& out)
{
	for (const ibFilterNodeDescription& node : nodes) {
		if (!node.m_use)
			continue;
		if (node.m_kind == ibFilterNodeKind_Group) {
			if (node.m_groupKind == ibFilterGroupKind_And)
				ibCollectFilterDefaults(node.m_children, metaData, out);
			continue;
		}
		if (node.m_comparison != ibComparisonKind_Equal) continue;
		if (!node.m_left.IsField() || node.m_right.IsField()) continue;
		if (node.m_left.m_path.Find(ibT('.')) != ibNOT_FOUND) continue;
		out.emplace_back(node.m_left.m_path, ibStoredValue(node.m_right.m_value, metaData));
	}
}
}   // namespace

// Grouped add: the new row inherits the dimension values of the group the user is INSIDE — the drilled-into
// folder the front passes as the context — so it lands in that group instead of losing the value. At the
// ROOT it inherits nothing and therefore forms an empty group of its own, which a person can step into and
// fill; filling it re-folds the view on the spot. Ungrouped → no dims → no-op; a dotted dim is skipped.
void ibValueModelTableBase::InheritRow(ibComposerNode& row, ibComposerNode& context)
{
	for (size_t i = 0; i < GetModelComposer().GroupCount(); ++i) {
		ibString field; ibQueryDimUnfold kind = ibQueryDimUnfold::Elements;
		if (!GetModelComposer().GetGroupAt(i, field, kind) || field.IsEmpty()) continue;
		const ibModelId col = GetColumnIdByName(field);
		if (col != ibNOT_FOUND)
			row.AppendTableValue(col, context.GetTableValue(col));
	}
}

long ibValueModelTableBase::AppendRow(unsigned int before, const ibDataViewItem& contextRow)
{
	// A copy of the table's own empty row (ibValueModelStorage::NewRow) — made once, from the columns as they stand.
	ibComposerNode* rowData = NewRow();

	if (ibComposerNode* ctx = GetViewData<ibComposerNode>(contextRow))
		InheritRow(*rowData, *ctx);

	// ⭐⭐ …AND WHAT THE FILTER IN FORCE HAS ALREADY DECIDED. Not a convenience: the new row is empty, the filter
	// does not pass it, and the RAM composer drops it from the order in the same breath — the row a person just
	// added is gone before they see it. Filled HERE, before the notify, so the first order computed after the
	// insert already contains the row. Adjusted to the COLUMN's type, like every other cell of this table.
	std::vector<std::pair<ibString, ibValue>> defaults;
	ibCollectFilterDefaults(GetModelComposer().GetCurrentFilterDesc().m_nodes, GetModelComposer().GetMetaData(), defaults);
	for (const std::pair<ibString, ibValue>& one : defaults) {
		const ibModelId col = GetColumnIdByName(one.first);
		if (col != ibNOT_FOUND)
			rowData->AppendTableValue(col,
				ibValueTypeDescription::AdjustValue(m_tableColumnCollection->GetColumnTypeDesc(col), one.second));
	}

	// Insert AFTER the active row when AddValue passes a position (before > 0); before == 0 → append at the bottom
	// (the script Add() path). Mirrors the tabular section so both editable tables place a new row the same way.
	if (before > 0)
		return ibValueModelStorage::Insert(rowData, before, !ibBackendException::IsEvalMode());
	return ibValueModelStorage::Append(rowData, !ibBackendException::IsEvalMode());
}

long ibValueModelTableBase::AppendRow(const std::vector<std::pair<ibModelId, ibValue>>& values)
{
	// The table's empty row first, as for a row a script adds: a column the values do not name holds its type's empty
	// value rather than no value at all.
	ibComposerNode* rowData = NewRow();
	for (const std::pair<ibModelId, ibValue>& one : values)
		rowData->AppendTableValue(one.first,
			ibValueTypeDescription::AdjustValue(m_tableColumnCollection->GetColumnTypeDesc(one.first), one.second));
	return ibValueModelStorage::Append(rowData, !ibBackendException::IsEvalMode());
}

void ibValueModelTableBase::SortValue(const ibDataViewColumnItem& column, bool ascending)
{
	if (!ibBackendException::IsEvalMode())
		SortRows(column, ascending);
}

// The columns a comma-separated list names, in the order it names them - asked alike by GroupBy and FillValues.
// Blanks around a name and empty entries are nothing; a name that is not a column raises before anything changes.
std::vector<ibModelId> ibValueModelTable::ColumnsOf(const ibString& names) const
{
	std::vector<ibModelId> ids;
	ibStringTokenizer tokens(names, ibT(","));
	while (tokens.HasMoreTokens()) {
		const ibString name = tokens.GetNextToken().Trim(true).Trim(false);
		if (name.IsEmpty())
			continue;
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo =
			m_tableColumnCollection != nullptr ? m_tableColumnCollection->GetColumnByName(name) : nullptr;
		if (colInfo == nullptr)
			ibBackendRuntimeException::Error(_("Table column '%s' not found"), name);
		ids.push_back(colInfo->GetColumnId());
	}
	return ids;
}

// ⭐ GROUPBY - in place: the rows that hold equal values in every group column become one row, each sum column holds
// the total of the rows it stands for, and every other column is gone. A name that is not a column is refused by
// name; a column named as both is refused too. Rows keep the order in which their group was first met. A sum cell
// that is not a number adds nothing.
void ibValueModelTable::GroupBy(const ibString& groupColumns, const ibString& sumColumns)
{
	const std::vector<ibModelId> groups = ColumnsOf(groupColumns);
	const std::vector<ibModelId> sums = ColumnsOf(sumColumns);
	for (const ibModelId id : sums)
		if (std::find(groups.begin(), groups.end(), id) != groups.end())
			ibBackendRuntimeException::Error(_("GroupBy: a column cannot be both grouped and summed"));

	// A row finds its group by the group cells - their hash and `==`, the one key policy (value.h) - not by a walk
	// of every group found so far.
	struct Group { std::vector<ibValue> m_keys; std::vector<ibNumber> m_sums; };
	std::vector<Group> found;
	std::unordered_map<std::vector<ibValue>, size_t, ibValueSeqHash, ibValueSeqEqual> groupOf;
	for (long row = 0; row < GetRowCount(); ++row) {
		ibComposerNode* const node = Storage().GetNode(row);
		if (node == nullptr)
			continue;
		std::vector<ibValue> keys(groups.size());
		for (size_t i = 0; i < groups.size(); ++i)
			node->GetValue(groups[i], keys[i]);
		const auto placed = groupOf.emplace(keys, found.size());
		if (placed.second)
			found.push_back(Group{ std::move(keys), std::vector<ibNumber>(sums.size(), ibNumber(0)) });
		Group& into = found[placed.first->second];
		for (size_t i = 0; i < sums.size(); ++i) {
			ibValue cell;
			if (node->GetValue(sums[i], cell) && cell.GetType() == ibValueTypes::TYPE_NUMBER)
				into.m_sums[i] += cell.GetNumber();
		}
	}

	Clear();
	std::vector<ibModelId> drop;
	for (unsigned int i = 0; i < m_tableColumnCollection->GetColumnCount(); ++i) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo = m_tableColumnCollection->GetColumnInfo(i);
		if (colInfo == nullptr)
			continue;
		const ibModelId id = colInfo->GetColumnId();
		if (std::find(groups.begin(), groups.end(), id) == groups.end() && std::find(sums.begin(), sums.end(), id) == sums.end())
			drop.push_back(colInfo->GetColumnId());
	}
	for (const ibModelId id : drop)
		m_tableColumnCollection->RemoveColumn(id);

	for (const Group& group : found) {
		const long at = AppendRow();
		ibComposerNode* const node = GetViewData<ibComposerNode>(GetItem(at));
		if (node == nullptr)
			continue;
		for (size_t i = 0; i < groups.size(); ++i)
			node->SetValue(groups[i], group.m_keys[i]);
		for (size_t i = 0; i < sums.size(); ++i)
			node->SetValue(sums[i], ibValue(group.m_sums[i]));
	}
	RefetchAll();   // another set of rows, and of columns — the new rows' cells were written past the model (FillValues)
}

void ibValueModelTableBase::EditRow(const ibDataViewItem& row)
{
	// Inline editing is opened by the TableBox on the control (front, OnItemActivated → EditItem) — the model no
	// longer tells the control to start editing. (Was RowValueStartEdit → notifier StartEditing, now gone.)
	(void)row;
}

void ibValueModelTableBase::CopyRow(const ibDataViewItem& row)
{
	const ibComposerNode* const node = StorageRowOf(row);
	if (node == nullptr)
		return;
	ibComposerNode* const rowData = new ibComposerNode();
	for (unsigned int i = 0; i < m_tableColumnCollection->GetColumnCount(); ++i) {
		const ibModelId col = m_tableColumnCollection->GetColumnInfo(i)->GetColumnId();
		rowData->AppendTableValue(col, node->GetTableValue(col));
	}
	ibValueModelStorage::Insert(rowData, row, !ibBackendException::IsEvalMode());
}

void ibValueModelTableBase::DeleteRow(const ibDataViewItem& row)
{
	ibDataViewItem currentItem = row;
	if (!currentItem.IsOk())
		return;
	// The displayed item is a composer COPY — Remove needs the REAL storage row (resolved via the bridge).
	ibComposerNode* node = StorageRowOf(currentItem);
	if (node == nullptr)
		return;
	ibValueModelStorage::Remove(node, !ibBackendException::IsEvalMode());
}

void ibValueModelTable::FillValues(const ibValue& value, const ibString& columns)
{
	if (m_tableColumnCollection == nullptr)
		return;
	std::vector<ibModelId> ids = ColumnsOf(columns);
	if (ids.empty())
		for (unsigned int i = 0; i < m_tableColumnCollection->GetColumnCount(); i++)
			ids.push_back(m_tableColumnCollection->GetColumnInfo(i)->GetColumnId());
	for (long row = 0; row < GetRowCount(); row++) {
		ibComposerNode* const node = Storage().GetNode(row);
		if (node == nullptr)
			continue;
		for (const ibModelId id : ids)
			node->SetValue(id, value);
	}
	NotifyReset();   // the cells were written past the model: an index or a view built before is stale now
}

void ibValueModelTable::Clear()
{
	if (ibBackendException::IsEvalMode())
		return;
	ibValueModelStorage::Clear();
}

// THE COLUMNS A PERSON SETS — the two values of this family, whose columns are their own (ibValueModelTableBase): the
// studio's attribute tree offers them Add column, MCP's form_set sets them. Any other model's columns are what it is — a
// value list's, a dynamic list's — said and not set. Asked by the class the value is, as the studio always asked it.
bool ibIsColumnsEditable(const ibValue& value)
{
	const ibClassId held = value.GetClassType();
	return held == g_valueTableCLSID || held == g_valueTreeCLSID;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueModelTable, "ValueTable", g_valueTableCLSID);

SYSTEM_TYPE_REGISTER(ibValueModelTableBase::ibValueModelTableColumnCollection, "ValueTableColumns", system_to_clsid("VL_TCLM"));
SYSTEM_TYPE_REGISTER(ibValueModelTableBase::ibValueModelTableColumnCollection::ibValueModelTableColumnInfo, "ValueTableColumn", system_to_clsid("VL_TCLI"));
SYSTEM_TYPE_REGISTER(ibValueModelTable::ibValueModelTableReturnLine, "ValueTableRow", system_to_clsid("VL_TROW"));
// The parts of its setting, as tables a form shows.
SYSTEM_TYPE_REGISTER(ibValueModelTableFilter,   "ValueTableFilter",   system_to_clsid("VL_VTFL"));
SYSTEM_TYPE_REGISTER(ibValueModelTableSort,     "ValueTableSort",     system_to_clsid("VL_VTSR"));
SYSTEM_TYPE_REGISTER(ibValueModelTableGrouping, "ValueTableGrouping", system_to_clsid("VL_VTGR"));
