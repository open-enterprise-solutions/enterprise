////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : tabular sections
////////////////////////////////////////////////////////////////////////////

#include "tabularSection.h"

#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/reference/reference.h"
#include "backend/composition/dataComposer.h"   // GetModelComposer().GroupCount/GetGroupAt — grouped-add dim seeding
#include "backend/choiceLinkResolver.h"         // a column typed by its neighbour is narrowed on write
#include "backend/system/value/composition/valueComposerSettings.h"   // its filter, sort and grouping as tables

#include "backend/appData.h"
#include "backend/system/value/valueType.h"   // ibValueTypeDescription::AdjustValue — an added column's cell takes its type

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionDataObjectBase                          //
//////////////////////////////////////////////////////////////////////

#include "backend/metaData.h"
#include "backend/objCtor.h"

// A TABULAR SECTION'S FILTER, SORT AND GROUPING — the parts' bodies (valueComposerSettings.h) under the section's names,
// which is all they add: a script and the designer read whose setting a table shows.
class ibValueTabularSectionFilter : public ibValueModelFilter {
public:
	explicit ibValueTabularSectionFilter(ibValueModel* owner) : ibValueModelFilter(owner) {}
};

class ibValueTabularSectionSort : public ibValueModelSort {
public:
	explicit ibValueTabularSectionSort(ibValueModel* owner) : ibValueModelSort(owner) {}
};

class ibValueTabularSectionGrouping : public ibValueModelGrouping {
public:
	explicit ibValueTabularSectionGrouping(ibValueModel* owner) : ibValueModelGrouping(owner) {}
};

// A row's column BY ID — among the section's own column list, not the table's children. The list carries what
// the owner puts into the table as well: the account's kinds table shows a tick-box per breakdown accounting
// kind its chart declares, and a column the list shows is a column a row has.
static const ibValueMetaObjectAttributeBase* ibSectionColumnById(const ibValueMetaObjectTableData* table, const ibAppMetaId& id)
{
	for (const ibValueMetaObjectAttributeBase* attribute : table->GetGenericAttributeArrayObject())
		if (attribute != nullptr && attribute->GetAppMetaId() == id)
			return attribute;
	return nullptr;
}

// What a column says — asked of the attribute the section's own column map holds (one lookup, no list built
// per call: a row's clearing asks it of every column). One this section has not says nothing.
const ibChoiceTypeLinkDescription& ibValueTabularSectionDataObjectBase::GetTypeLink(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetTypeLink() : ibSourceDataObject::GetTypeLink(id);
}

const ibChoiceParameterLinksDescription& ibValueTabularSectionDataObjectBase::GetChoiceParameterLinks(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceParameterLinks() : ibSourceDataObject::GetChoiceParameterLinks(id);
}

const ibChoiceParametersDescription& ibValueTabularSectionDataObjectBase::GetChoiceParameters(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceParameters() : ibSourceDataObject::GetChoiceParameters(id);
}

const ibTranslateString& ibValueTabularSectionDataObjectBase::GetFormat(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetFormat() : ibSourceDataObject::GetFormat(id);
}

ibString ibValueTabularSectionDataObjectBase::GetMask(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetMask() : ibSourceDataObject::GetMask(id);
}

ibSelectMode ibValueTabularSectionDataObjectBase::GetSelectMode(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetSelectMode() : ibSourceDataObject::GetSelectMode(id);
}

ibAppMetaId ibValueTabularSectionDataObjectBase::GetChoiceForm(const ibSourceId& id) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	return attribute != nullptr ? attribute->GetChoiceForm() : ibSourceDataObject::GetChoiceForm(id);
}

ibValue ibValueTabularSectionDataObjectBase::AdjustValue(const ibSourceId& id, const ibValue& value) const
{
	const ibValueMetaObjectAttributeBase* attribute = m_recordColumnCollection->GetAttributeById(id);
	if (attribute != nullptr)
		return attribute->AdjustValue(value);
	// A column added to the rows takes its own type.
	if (const ibValueModelColumnCollection::ibValueModelColumnInfo* added = m_recordColumnCollection->GetAddedById(id))
		return ibValueTypeDescription::AdjustValue(added->GetColumnType(), value);
	return ibSourceDataObject::AdjustValue(id, value);
}

void ibValueTabularSectionDataObjectBase::SetAddedColumns(const std::vector<ibValuePtr<ibValueModelColumnCollection::ibValueModelColumnInfo>>& columns)
{
	// A column no longer given takes its cells with it; one given anew makes its cell when it is first written (a row
	// without the cell reads the type's empty value — GetValueByMetaId), so the rows read from the base need nothing.
	for (const auto& was : m_recordColumnCollection->m_listAddedColumn) {
		const ibModelId id = was->GetColumnId();
		const bool kept = std::any_of(columns.begin(), columns.end(),
			[id](const ibValuePtr<ibValueModelColumnCollection::ibValueModelColumnInfo>& column) { return column->GetColumnId() == id; });
		if (kept)
			continue;
		for (long row = 0; row < GetRowCount(); row++)
			if (ibComposerNode* node = GetViewData<ibComposerNode>(GetItem(row)))
				node->EraseValue(id);
	}
	m_recordColumnCollection->m_listAddedColumn = columns;
	// The names of the rows and the empty row a new one copies are made of the columns — made again, as a value table's
	// are when its columns change (ibValueModelTableBase::OnColumnsChanged); the composer reads them by name.
	Storage().SetColumns(m_recordColumnCollection);
	m_methodHelperReturnLine.Invalidate();
	InvalidateNewRow();
}

// The columns come from the section's OWN column collection — each column-info is its attribute's source-column
// descriptor — then each column of numbers' total after them, a field; as a value table's (valueTable.cpp).
const ibSourceDataObject::ibSourceExplorer* ibValueTabularSectionDataObjectBase::GetSourceExplorer() const
{
	ibSourceExplorer& table =
		m_sourceExplorer.Reset(GetClassName(), GetClassName(), GetMetaId(), GetClassType(), /*tableSection*/true);
	for (const auto& [id, column] : m_recordColumnCollection->m_listColumnInfo) {
		if (column != nullptr)
			table.AppendColumn(column, id);
	}
	// …the columns added to its rows after them, each under its own id: a table box binds to one as to the others.
	for (const auto& column : m_recordColumnCollection->m_listAddedColumn)
		table.AppendColumn(column, column->GetColumnId());
	for (const auto& [id, column] : m_recordColumnCollection->m_listColumnInfo) {
		if (column == nullptr || !column->IsAllowed() || m_metaTable->IsLineNumber(id))
			continue;   // …not the row number: the platform counts the rows with it, a sum of it says nothing
		const ibTypeDescription type = column->GetColumnType();
		if (type.GetClsidList().size() == 1 && type.ContainType(ibValueTypes::TYPE_NUMBER))
			table.AppendField(ibT("Total") + column->GetColumnName(), ibString::Format(_("Total %s"), column->GetColumnCaption()),
				SyntheticId(ibSyntheticKind::Total, id), type);
	}
	return &m_sourceExplorer;
}

const ibUniqueKey& ibValueTabularSectionDataObjectBase::GetSourceGuid() const
{
	static const ibUniqueKey s_none;
	return m_objectValue != nullptr ? m_objectValue->GetGuid() : s_none;
}

// A total — its id converted back to its column's: that column added up, as a value table's (valueTable.cpp).
bool ibValueTabularSectionDataObjectBase::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	ibSourceId id = 0;
	if (SyntheticValue(ibSyntheticKind::Total, hop.m_id, id)) {
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const column = GetColumnCollection()->GetColumnById(id);
		if (column == nullptr)
			return false;
		out = TotalOf(column->GetColumnName());
		return true;
	}
	return ibTabularDataObject::GetValueBySourceHop(hop, out);
}

// The columns linked to `edited`, in one walk over the section's own column map — as the record set answers
// (ibValueRecordSetObject::GetLinked): taken by index, every column was a walk of this map from its start.
std::vector<ibSourceId> ibValueTabularSectionDataObjectBase::GetLinked(const ibSourceId& edited) const
{
	std::vector<ibSourceId> linked;
	const ibSourceDescription changed(edited);
	for (const auto& column : m_recordColumnCollection->m_listColumnInfo) {
		const ibSourceId id = column.first;
		if (id != edited && ibChoiceLinkResolver::IsLinked(GetTypeLink(id), GetChoiceParameterLinks(id), changed))
			linked.push_back(id);
	}
	return linked;
}

ibDataViewItem ibValueTabularSectionDataObjectBase::FindRowValue(const ibValue& varValue, const ibString& colName) const
{
	const ibModelId id = GetColumnIdByName(colName);
	if (id != ibNOT_FOUND) {
		for (long row = 0; row < GetRowCount(); row++) {
			const ibDataViewItem item = GetItem(row);
			ibValue cell;
			if (GetValueByMetaId(item, id, cell) && varValue == cell)
				return item;
		}
	}
	return ibDataViewItem(nullptr);
}

ibModelId ibValueTabularSectionDataObjectBase::GetColumnIdByName(const ibString colName) const
{
	const ibValueMetaObjectAttributeBase* const lineNumber = m_metaTable->GetLineNumber();
	return stringUtils::IsSameAs(colName, lineNumber->GetName())
		? lineNumber->GetColumnId() : ibValueModelStorage::GetColumnIdByName(colName);
}

bool ibValueTabularSectionDataObjectBase::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	long index = varKeyValue.GetUInteger();
	if (index >= GetRowCount() && !appData->StudioMode()) {
		ibBackendRuntimeException::Error(_("Array index out of bounds"));
		return false;
	}

	pvarValue = new ibValueTabularSectionDataObjectReturnLine(this, GetItem(index));
	return true;
}

ibClassId ibValueTabularSectionDataObjectBase::GetClassType() const
{
	return m_metaTable->IsAllowed() ? m_metaTable->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection) : ibClassId(0);
}

ibString ibValueTabularSectionDataObjectBase::GetClassName() const
{
	return m_metaTable->IsAllowed() ? m_metaTable->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection)
		: ibString(_("<deleted metaobject>"));
}

ibString ibValueTabularSectionDataObjectBase::GetString() const
{
	return GetClassName();
}

bool ibValueTabularSectionDataObjectBase::SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal)
{
	if (m_readOnly || m_metaTable->IsLineNumber(id))
		return false;

	// ⭐ A ROW THAT EXISTS IS WRITTEN, IN THE STUDIO TOO. The studio's shape of a row — an edit-time object asked
	// what a column holds — has no node and takes nothing; a row added in the studio is a row (choice_preview
	// fills its neighbours through here, and was refused every one while this asked the studio mode instead).
	ibComposerNode* node = GetViewData<ibComposerNode>(item);
	if (node == nullptr)
		return false;

	// A column added to the rows: its own type, no link, and the cell made by the first write.
	if (const ibValueModelColumnCollection::ibValueModelColumnInfo* added = m_recordColumnCollection->GetAddedById(id)) {
		const ibValue settled = ibValueTypeDescription::AdjustValue(added->GetColumnType(), varMetaVal);
		if (!node->HasColumnValue(id))
			node->AppendTableValue(id, ibValueTypeDescription::AdjustValue(added->GetColumnType()));
		return node->SetValue(id, settled, true);
	}

	const ibValueMetaObjectAttributeBase* attribute = ibSectionColumnById(m_metaTable, id);
	ibASSERT(attribute);
	if (attribute == nullptr) return false;
	// …narrowed by the column's link, with THIS ROW as the holder — a value column typed by the
	// kind column beside it takes the kind of its OWN row (choiceLinkResolver.h).
	ibValue settled;
	if (!ibChoiceLinkResolver::Adjust(ibChoiceHolder(this, item), attribute->GetTypeLink(), varMetaVal, settled))
		settled = attribute->AdjustValue(varMetaVal);

	ibValue previous;
	const bool changed = !node->GetValue(id, previous) || !(previous == settled);

	const bool ok = node->SetValue(id, settled, true);

	// …and the cells chosen within this one go with it — within THIS ROW. A column emptying a
	// neighbour would otherwise reach across every other row, which is somebody else's line.
	//
	// ⚠ ON A CHANGE, NOT ON A WRITE, for the reason spelled out at the object's own write
	// (commonObject.cpp): re-choosing what is already in the cell makes nothing stale.
	if (ok && changed) {
		ibChoiceHolder holder(this, item);
		ibChoiceLinkResolver::ClearLinked(holder, id);
	}

	return ok;
}

bool ibValueTabularSectionDataObjectBase::GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	if (m_metaTable->IsLineNumber(id)) {
		// The SAME number the display reads — the row's place in what is shown (DisplayNumberOf). A group
		// header is synthetic and carries none; a row outside the filter is shown nowhere and carries none.
		// Both answer empty rather than a bogus "0".
		const long number = DisplayNumberOf(item);
		if (number <= 0) { pvarMetaVal = ibValue(); return true; }
		pvarMetaVal = ibValue(ibNumber(static_cast<int>(number)));
		return true;
	}

	// A row that exists answers with its cell, in the studio too (SetValueByMetaId above says why) — and a column added to
	// the rows that this row has not been given yet with its type's empty value.
	ibComposerNode* node = GetViewData<ibComposerNode>(item);
	const ibValueModelColumnCollection::ibValueModelColumnInfo* added = m_recordColumnCollection->GetAddedById(id);
	if (node != nullptr && (added == nullptr || node->HasColumnValue(id)))
		return node->GetValue(id, pvarMetaVal);
	if (added != nullptr && (node != nullptr || appData->StudioMode())) {
		pvarMetaVal = ibValueTypeDescription::AdjustValue(added->GetColumnType());
		return true;
	}

	// …and the studio's shape of a row, which has none, with the column's empty value: what it holds.
	if (appData->StudioMode()) {
		const ibValueMetaObjectAttributeBase* attribute = ibSectionColumnById(m_metaTable, id);
		if (attribute == nullptr)
			return false;   // not found, or switched off — as SetValueByMetaId above answers it
		pvarMetaVal = attribute->CreateValue();
		return true;
	}

	return false;
}

bool ibValueTabularSectionDataObjectBase::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	const long lMethodAlias = m_members.GetMethodAlias(lMethodNum);
	if (lMethodAlias != eTabularSection)
		return false;

	const long lMethodData = m_members.GetMethodData(lMethodNum);
	switch (lMethodData)
	{
	case enAddValue:
		pvarRetValue = new ibValueTabularSectionDataObjectReturnLine(this, GetItem(AppendRow()));
		return true;
	case enInsert:
	{
		// A line made as Add makes it, put at its place: 0 is the first, Count() after the last (#713). A place past
		// that raises before a line is made. The line numbers are the lines' places, so they follow.
		const long at = paParams[0]->GetInteger();
		const long count = GetRowCount();
		if (at < 0 || at > count)
			ibBackendRuntimeException::Error(_("Index goes beyond array"));
		const ibValue line = new ibValueTabularSectionDataObjectReturnLine(this, GetItem(AppendRow()));
		MoveRow(line, at - count);
		pvarRetValue = line;
		return true;
	}
	case enMove:
		MoveRow(*paParams[0], paParams[1]->GetInteger());
		return true;
	case enFind:
		pvarRetValue = FindRow(*paParams[0], paParams[1]->GetString());
		return true;
	case enCount:
		pvarRetValue = (unsigned int)GetRowCount();
		return true;
	case enDelete:
		// A line of this section or its place, as a value table's Delete takes it (StorageRowOf).
		DeleteValue(ibDataViewItem(StorageRowOf(*paParams[0])));
		return true;
	case enClear:
		Clear();
		return true;
	case enLoad:
		ibValueTabularSectionDataObjectBase::LoadDataFromTable(paParams[0]->ConvertToType<ibValueModel>());
		return true;
	case enUnload:
		pvarRetValue = SaveDataToTable();
		return true;
	case enGetMetadata:
		pvarRetValue = m_metaTable;
		return true;
	// The RAM base's, as a table of values answers them - the rows are held there.
	case enIndex:
		pvarRetValue = static_cast<int>(IndexOf(*paParams[0]));
		return true;
	case enTotal:
		pvarRetValue = TotalOf(paParams[0]->GetString());
		return true;
	case enUnloadColumn:
		pvarRetValue = UnloadColumn(paParams[0]->GetString());
		return true;
	case enFindRows:
		pvarRetValue = FindRows(*paParams[0]);
		return true;
	}

	return false;
}

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionDataObject                          //
//////////////////////////////////////////////////////////////////////

ibValueTabularSectionDataObject::ibValueTabularSectionDataObject() {}

ibValueTabularSectionDataObject::ibValueTabularSectionDataObject(ibValueRecordDataObject* recordObject, const ibValueMetaObjectTableData* tableObject) :
	ibValueTabularSectionDataObjectBase(recordObject, tableObject)
{
}

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionDataObjectRef                       //
//////////////////////////////////////////////////////////////////////

ibValueTabularSectionDataObjectRef::ibValueTabularSectionDataObjectRef() : m_readAfter(false) {}

ibValueTabularSectionDataObjectRef::ibValueTabularSectionDataObjectRef(ibValueReferenceDataObject* reference, const ibValueMetaObjectTableData* tableObject, bool readAfter) :
	ibValueTabularSectionDataObjectBase(reference, tableObject, true), m_readAfter(readAfter)
{
}

ibValueTabularSectionDataObjectRef::ibValueTabularSectionDataObjectRef(ibValueDataObject* objectValue, const ibValueMetaObjectTableData* tableObject) :
	ibValueTabularSectionDataObjectBase(objectValue, tableObject), m_readAfter(false)
{
}

#include "backend/system/value/valueTable.h"

bool ibValueTabularSectionDataObjectBase::LoadDataFromTable(ibValueModel* srcTable)
{
	if (m_readOnly)
		return false;

	ibValueModelColumnCollection* colData = srcTable ?
		srcTable->GetColumnCollection() : nullptr;

	if (colData == nullptr)
		return false;

	std::vector<ibString> columnName;
	for (unsigned int idx = 0; idx < colData->GetColumnCount(); idx++) {
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colData->GetColumnInfo(idx);
		ibASSERT(colInfo);
		if (m_recordColumnCollection->GetColumnByName(colInfo->GetColumnName()) != nullptr) {
			columnName.push_back(colInfo->GetColumnName());
		}
	}

	unsigned int rowCount = srcTable->GetRowCount();
	for (unsigned int row = 0; row < rowCount; row++) {
		const ibDataViewItem& srcItem = srcTable->GetItem(row);
		const ibDataViewItem& dstItem = GetItem(AppendRow());
		for (auto colName : columnName) {
			ibValue cRetValue;
			if (srcTable->GetValueByMetaId(srcItem, srcTable->GetColumnIdByName(colName), cRetValue)) {
				const ibModelId id = GetColumnIdByName(colName);
				if (id != ibNOT_FOUND) SetValueByMetaId(dstItem, id, cRetValue);
			}
		}
	}

	return true;
}

ibValuePtr<ibValueModel> ibValueTabularSectionDataObjectBase::SaveDataToTable() const
{
	const ibValuePtr<ibValueModelTable> valueTable(new ibValueModelTable());
	ibValueModelColumnCollection* colData = valueTable->GetColumnCollection();
	// EVERY column of the section's: the row number is none of them already (the collection leaves it out), and the
	// `- 1` that stood here for it dropped the last attribute instead — and wrapped round on a section of none (2026-12-02).
	for (unsigned int idx = 0; idx < m_recordColumnCollection->GetColumnCount(); idx++) {
		ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = m_recordColumnCollection->GetColumnInfo(idx);
		ibASSERT(colInfo);
		ibValueModelColumnCollection::ibValueModelColumnInfo* newColInfo = colData->AddColumn(
			colInfo->GetColumnName(), colInfo->GetColumnType(), colInfo->GetColumnCaption(), colInfo->GetColumnWidth()
		);
		newColInfo->SetColumnId(colInfo->GetColumnId());
	}
	valueTable->InvalidateNames();
	for (long row = 0; row < GetRowCount(); row++) {
		const ibDataViewItem& srcItem = GetItem(row);
		const ibDataViewItem& dstItem = valueTable->GetItem(valueTable->AppendRow());
		for (unsigned int col = 0; col < colData->GetColumnCount(); col++) {
			ibValueModelColumnCollection::ibValueModelColumnInfo* colInfo = colData->GetColumnInfo(col);
			ibASSERT(colInfo);
			ibValue cRetValue;
			if (GetValueByMetaId(srcItem, colInfo->GetColumnId(), cRetValue)) {
				const ibModelId id = GetColumnIdByName(colInfo->GetColumnName());
				if (id != ibNOT_FOUND) valueTable->SetValueByMetaId(dstItem, id, cRetValue);
			}
		}
	}

	return valueTable;
}

bool ibValueTabularSectionDataObjectRef::SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal)
{
	// 🛑⭐ "DID IT CHANGE" IS ASKED OF WHAT WAS STORED, NOT OF WHAT WAS HANDED IN. This compared the RAW
	// incoming value with the cell and returned before the write when they matched — ahead of the base,
	// which is where the value is narrowed by its link. So a clearing that wrote Undefined into a cell
	// already Undefined never reached the narrowing, the cell never became the empty value of the type
	// its kind settles, and a characteristic in a NEW ROW stayed Undefined for good: the control then had
	// no type to read typed text by and threw it away (Max, 2026-09-23: "in the tabular section the
	// characteristics do not work at all"; the journal showed the clearing with no `choice.type` after it).
	//
	// The write always goes through the base; whether the OBJECT changed is read off the cell afterwards.
	// A column added to the rows is not the object's: writing it changes nothing the object stores.
	if (GetAddedColumn(id) != nullptr)
		return ibValueTabularSectionDataObjectBase::SetValueByMetaId(item, id, varMetaVal);

	const ibValue before = ibValueTabularSectionDataObjectBase::GetValueByMetaId(item, id);
	const bool result = ibValueTabularSectionDataObjectBase::SetValueByMetaId(item, id, varMetaVal);

	// A LINE THAT CHANGED CHANGES ITS OBJECT — through the object, the way AppendRow does it: its own Modify
	// tells an open window too, and its flag is what the object's write asks before writing the lines
	// again (ibValueRecordDataObjectRef::SaveData). Telling only the window left the object believing
	// itself unchanged.
	if (result && !ibBackendException::IsEvalMode()
		&& !(before == ibValueTabularSectionDataObjectBase::GetValueByMetaId(item, id)))
		m_objectValue->Modify(true);
	return result;
}

bool ibValueTabularSectionDataObjectRef::GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const
{
	return ibValueTabularSectionDataObjectBase::GetValueByMetaId(item, id, pvarMetaVal);
}

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionDataObjectReturnLine                //
//////////////////////////////////////////////////////////////////////

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::ibValueTabularSectionDataObjectReturnLine(ibValueTabularSectionDataObjectBase* ownerTable, const ibDataViewItem& line)
	: ibValueModelReturnLine(line), m_ownerTable(ownerTable) {
	HoldOwnerModel(ownerTable);   // the row speaks through the section; see the base
}

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::~ibValueTabularSectionDataObjectReturnLine() {
}

void ibValueTabularSectionDataObjectBase::DescribeReturnLine(ibMemberTable& helper) const
{
	if (m_metaTable == nullptr)
		return;

	//set object name
	ibString objectName;

	for (const auto object : m_metaTable->GetGenericAttributeArrayObject()) {
		if (object->IsDeleted())
			continue;
		if (!object->GetObjectNameAsString(objectName))
			continue;
		helper.AppendProp(
			objectName,
			true,
			!m_metaTable->IsLineNumber(object->GetAppMetaId()),
			object->GetAppMetaId()
		);
	}
	// …and the columns added to the rows, read and written by name as the others.
	for (const auto& column : m_recordColumnCollection->m_listAddedColumn)
		helper.AppendProp(column->GetColumnName(), true, true, column->GetColumnId());
}

bool ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return SetValueByMetaId(m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum), varPropVal);
}

bool ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	return GetValueByMetaId(m_ownerTable->m_methodHelperReturnLine.GetPropData(lPropNum), pvarPropVal);
}

ibClassId ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::GetClassType() const
{
	return m_ownerTable->GetMetaObject()->GetTypeId(ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection_String);
}

ibString ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::GetClassName() const
{
	return m_ownerTable->GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection_String);
}

ibString ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectReturnLine::GetString() const
{
	return m_ownerTable->GetMetaObject()->GetTypeName(ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection_String);
}

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionDataObjectColumnCollection          //
//////////////////////////////////////////////////////////////////////


ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionDataObjectColumnCollection() :
	ibValueModelColumnCollection(),
	m_ownerTable(nullptr)
{
}

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionDataObjectColumnCollection(ibValueTabularSectionDataObjectBase* ownerTable) :
	ibValueModelColumnCollection(),
	m_ownerTable(ownerTable)
{
	const ibValueMetaObjectTableData* metaTable = m_ownerTable->GetMetaObject();
	ibASSERT(metaTable);
	for (const auto object : metaTable->GetGenericAttributeArrayObject()) {
		if (metaTable->IsLineNumber(object->GetAppMetaId()))
			continue;
		m_listColumnInfo.insert_or_assign(object->GetColumnId(),
			new ibValueTabularSectionColumnInfo(object)
		);
	}
}

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::~ibValueTabularSectionDataObjectColumnCollection()
{
}

bool ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::SetAt(const ibValue& varKeyValue, const ibValue& varValue) // read-only column collection - no-op (writes are not supported)
{
	return false;
}

bool ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::GetAt(const ibValue& varKeyValue, ibValue& pvarValue) // read a column-info entry by its index
{
	unsigned int index = varKeyValue.GetUInteger();
	// `index` is unsigned, so `index < 0` was dead code, and && binds tighter than ||
	// — the condition already meant "out of range AND not in the studio". Spelled out;
	// the studio-mode exemption is preserved, not introduced (see docs/portability.md).
	if (index >= m_listColumnInfo.size() && !appData->StudioMode()) {
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
		return false;
	}
	auto it = m_listColumnInfo.begin();
	std::advance(it, index);
	pvarValue = it->second;
	return true;
}

//////////////////////////////////////////////////////////////////////
//               ibValueTabularSectionColumnInfo                     //
//////////////////////////////////////////////////////////////////////


ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionColumnInfo::ibValueTabularSectionColumnInfo() :
	ibValueModelColumnInfo(), m_metaAttribute(nullptr)
{
}

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionColumnInfo::ibValueTabularSectionColumnInfo(ibValueMetaObjectAttributeBase* attribute) :
	ibValueModelColumnInfo(), m_metaAttribute(attribute)
{
}

ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionColumnInfo::~ibValueTabularSectionColumnInfo()
{
}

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

void ibValueTabularSectionDataObjectBase::DescribeNewRow(ibNewRowColumns& columns) const
{
	for (const auto object : m_metaTable->GetGenericAttributeArrayObject())
		if (!m_metaTable->IsLineNumber(object->GetAppMetaId()))
			columns.push_back({ object->GetColumnId(), [object]() { return object->CreateValue(); } });
	for (const auto& column : m_recordColumnCollection->m_listAddedColumn) {
		const ibTypeDescription type = column->GetColumnType();
		columns.push_back({ column->GetColumnId(), [type]() { return ibValueTypeDescription::AdjustValue(type); } });
	}
}

long ibValueTabularSectionDataObjectBase::AppendRow(unsigned int before, const ibDataViewItem& contextRow)
{
	// A copy of the section's own empty line (ibValueModelStorage::NewRow) — made once, from its attributes.
	ibComposerNode* rowData = NewRow();

	// Grouped add: the new row inherits the dimension values of the group the user is INSIDE — the drilled-into
	// folder, which the front passes as the context — so it lands in that group instead of losing the value.
	// ⭐ AND AT THE ROOT IT INHERITS NOTHING, which is the point: standing at the top of a hierarchical view,
	// a new row starts with its dimensions EMPTY and therefore forms a group of its own, empty, that a person
	// can step into and fill (Max, 2026-08-29). Filling it re-folds the view on the spot, because a cell edit
	// bumps the view generation. No context / ungrouped → no dims → no-op; a dotted dim is skipped.
	if (ibComposerNode* ctx = GetViewData<ibComposerNode>(contextRow)) {
		for (size_t i = 0; i < GetModelComposer().GroupCount(); ++i) {
			ibString field; ibQueryDimUnfold kind = ibQueryDimUnfold::Elements;
			if (!GetModelComposer().GetGroupAt(i, field, kind) || field.IsEmpty()) continue;
			const ibModelId col = GetColumnIdByName(field);
			if (col != ibNOT_FOUND && !m_metaTable->IsLineNumber(col))   // …a line holds no number of its own
				rowData->AppendTableValue(col, ctx->GetTableValue(col));
		}
	}

	// ⭐⭐ …AND WHAT THE FILTER IN FORCE HAS ALREADY DECIDED. This is not a convenience: the new row is empty,
	// the filter does not pass it, and the RAM composer drops it from the order in the same breath — the row a
	// person just added is gone before they see it (Max, 2026-08-29: *"it has to supply the value already,
	// because it falls out at once"*). So it is filled HERE, before the notify, and the first order computed
	// after the insert already contains the row.
	std::vector<std::pair<ibString, ibValue>> defaults;
	ibCollectFilterDefaults(GetModelComposer().GetCurrentFilterDesc().m_nodes, GetModelComposer().GetMetaData(), defaults);
	for (const std::pair<ibString, ibValue>& one : defaults) {
		const ibModelId col = GetColumnIdByName(one.first);
		if (col != ibNOT_FOUND && !m_metaTable->IsLineNumber(col))
			rowData->AppendTableValue(col, one.second);
	}

	if (before > 0)
		return ibValueModelStorage::Insert(rowData, before, !ibBackendException::IsEvalMode());

	return ibValueModelStorage::Append(rowData, !ibBackendException::IsEvalMode());
}

long ibValueTabularSectionDataObjectRef::AppendRow(unsigned int before, const ibDataViewItem& contextRow)
{
	if (!ibBackendException::IsEvalMode())
		m_objectValue->Modify(true);
	return ibValueTabularSectionDataObjectBase::AppendRow(before, contextRow);
}

//****************************************************************************
//*                              Support methods                             *
//****************************************************************************

void ibValueTabularSectionDataObjectBase::FillMembers(ibMemberTable& helper) const
{
	if (m_readOnly) {
		helper.AppendFunc(ibT("Count"), ibT("Count()"), enCount, eTabularSection);
		helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, columnName = \"\" : string)"), enFind, eTabularSection);
		helper.AppendFunc(ibT("Unload"), ibT("Unload()"), enUnload, eTabularSection);
		helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"), enGetMetadata, eTabularSection);
		helper.AppendFunc(ibT("Index"), 1, ibT("Index(row : tabularSectionRow) : number"), enIndex, eTabularSection);
		helper.AppendFunc(ibT("Total"), 1, ibT("Total(columnName : string) : number"), enTotal, eTabularSection);
		helper.AppendFunc(ibT("UnloadColumn"), 1, ibT("UnloadColumn(columnName : string) : array"), enUnloadColumn, eTabularSection);
		helper.AppendFunc(ibT("FindRows"), 1, ibT("FindRows(filter : structure) : array"), enFindRows, eTabularSection);
	}
	else {
		helper.AppendFunc(ibT("Add"), ibT("Add()"), enAddValue, eTabularSection);
		helper.AppendFunc(ibT("Insert"), 1, ibT("Insert(index : number) : tabularSectionRow"), enInsert, eTabularSection);
		helper.AppendFunc(ibT("Move"), 2, ibT("Move(row : tabularSectionRow | number, offset : number)"), enMove, eTabularSection);
		helper.AppendFunc(ibT("Count"), ibT("Count()"), enCount, eTabularSection);
		helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, columnName = \"\" : string)"), enFind, eTabularSection);
		helper.AppendFunc(ibT("Delete"), 1, ibT("delete(row : tabularSectionRow)"), enDelete, eTabularSection);
		helper.AppendFunc(ibT("Clear"), ibT("Clear()"), enClear, eTabularSection);
		helper.AppendFunc(ibT("Load"), 1, ibT("Load(table : any table)"), enLoad, eTabularSection);
		helper.AppendFunc(ibT("Unload"), ibT("Unload()"), enUnload, eTabularSection);
		helper.AppendFunc(ibT("GetMetadata"), ibT("GetMetadata()"), enGetMetadata, eTabularSection);
		helper.AppendFunc(ibT("Index"), 1, ibT("Index(row : tabularSectionRow) : number"), enIndex, eTabularSection);
		helper.AppendFunc(ibT("Total"), 1, ibT("Total(columnName : string) : number"), enTotal, eTabularSection);
		helper.AppendFunc(ibT("UnloadColumn"), 1, ibT("UnloadColumn(columnName : string) : array"), enUnloadColumn, eTabularSection);
		helper.AppendFunc(ibT("FindRows"), 1, ibT("FindRows(filter : structure) : array"), enFindRows, eTabularSection);
	}
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection, "TabularSectionColumn", system_to_clsid("VL_TSCL"));
SYSTEM_TYPE_REGISTER(ibValueTabularSectionDataObjectBase::ibValueTabularSectionDataObjectColumnCollection::ibValueTabularSectionColumnInfo, "TabularSectionColumnInfo", system_to_clsid("VL_CI"));
// The parts of its setting, as tables a form shows.
SYSTEM_TYPE_REGISTER(ibValueTabularSectionFilter,   "TabularSectionFilter",   system_to_clsid("VL_TSFL"));
SYSTEM_TYPE_REGISTER(ibValueTabularSectionSort,     "TabularSectionSort",     system_to_clsid("VL_TSSR"));
SYSTEM_TYPE_REGISTER(ibValueTabularSectionGrouping, "TabularSectionGrouping", system_to_clsid("VL_TSGR"));
