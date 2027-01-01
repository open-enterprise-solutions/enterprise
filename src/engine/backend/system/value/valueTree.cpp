////////////////////////////////////////////////////////////////////////////
//	Description : value tree
////////////////////////////////////////////////////////////////////////////

#include "valueTree.h"
#include "backend/backend_exception.h"
#include "backend/backend_picture.h"

#include <algorithm>
#include <functional>
#include <unordered_map>

//////////////////////////////////////////////////////////////////////
//                         ibValueModelTree                         //
//////////////////////////////////////////////////////////////////////

ibValueModelTree::ibValueModelTree() : ibValueModelTableBase()
{
	m_members.Bind(this, &ibValueModelTree::FillMembers);
	Storage().SetHierarchy(eCellKey, eCellParent);
}

ibValueModel::ibValueModelReturnLine* ibValueModelTree::GetRowAt(const ibDataViewItem& line)
{
	if (!line.IsOk())
		return nullptr;
	return new ibValueModelTreeReturnLine(this, line);
}

ibValue ibValueModelTree::GetEmptyRow()
{
	return new ibValueModelTreeReturnLine(this, ibDataViewItem(nullptr));
}

void ibValueModelTree::CopyRow(const ibDataViewItem& row)
{
	const ibComposerNode* const node = StorageRowOf(row);
	if (node == nullptr)
		return;
	// The cells a person sees and the parent; the key stays empty — the rows under the original stay under it.
	ibComposerNode* const rowData = NewRow();
	for (unsigned int i = 0; i < m_tableColumnCollection->GetColumnCount(); ++i) {
		const ibModelId col = m_tableColumnCollection->GetColumnInfo(i)->GetColumnId();
		rowData->AppendTableValue(col, node->GetTableValue(col));
	}
	rowData->AppendTableValue(eCellParent, node->GetTableValue(eCellParent));
	ibValueModelStorage::Insert(rowData, row, !ibBackendException::IsEvalMode());
}

void ibValueModelTree::DeleteRow(const ibDataViewItem& row)
{
	ibComposerNode* const node = StorageRowOf(row);
	if (node == nullptr || ibBackendException::IsEvalMode())
		return;
	// The row and every row under it, gathered before any goes: the walk asks the tree as it stands.
	std::vector<ibComposerNode*> doomed{ node };
	for (size_t i = 0; i < doomed.size(); ++i)
		if (const std::vector<ibDataViewItem>* const children = GetChildRows(ibDataViewItem(doomed[i])))
			for (const ibDataViewItem& child : *children)
				doomed.push_back(GetViewData<ibComposerNode>(child));
	for (ibComposerNode* one : doomed)
		ibValueModelStorage::Remove(one, false);
	// A view takes a deleted row from under the root; a row under another is somewhere else — so the view reads again.
	NotifyStructuralChange(true);
}

void ibValueModelTree::MoveValue(const ibDataViewItem& row, int delta)
{
	ibComposerNode* const node = StorageRowOf(row);
	if (node == nullptr)
		return;
	const std::vector<ibDataViewItem>* const level = GetChildRows(GetParentRow(row));
	if (level == nullptr)
		return;
	const auto at = std::find(level->begin(), level->end(), ibDataViewItem(node));
	if (at == level->end())
		return;
	// The row takes the place of the row of its level it passes; the rows of other levels between them stay.
	const long from = static_cast<long>(at - level->begin());
	const long to = std::clamp<long>(from + delta, 0, static_cast<long>(level->size()) - 1);
	if (to == from)
		return;
	ibComposerNode* const passed = GetViewData<ibComposerNode>((*level)[to]);
	Move(node, static_cast<int>(Storage().IndexOf(passed) - Storage().IndexOf(node)));
}

void ibValueModelTree::DescribeReturnLine(ibMemberTable& helper) const
{
	ibValueModelTableBase::DescribeReturnLine(helper);
	helper.AppendProp(ibT("Rows"), true, false, ibValueModelTreeReturnLine::ePropRows);
	helper.AppendProp(ibT("Parent"), true, false, ibValueModelTreeReturnLine::ePropParent);
	helper.AppendFunc(ibT("Level"), 0, ibT("Level() : number"), ibValueModelTreeReturnLine::eMethodLevel, ibNOT_FOUND);
}

bool ibValueModelTree::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	switch (lPropNum)
	{
	case enColumns:
		pvarPropVal = m_tableColumnCollection;
		return true;
	case enRows:
		pvarPropVal = new ibValueModelTreeRowCollection(this);
		return true;
	}

	return false;
}

ibPicture ibValueModelTree::GetIcon() const
{
	return GetIconGroup();
}

const std::vector<ibDataViewItem>* ibValueModelTree::GetChildRows(const ibDataViewItem& parent) const
{
	if (!parent.IsOk())
		return GetRowsByValue(eCellParent, ibValue());
	// A row no row was ever put under has no key — and its empty key is not the top's empty parent.
	const ibComposerNode* const node = GetViewData<ibComposerNode>(parent);
	if (node == nullptr || node->IsEmptyValue(eCellKey))
		return nullptr;
	return GetRowsByValue(eCellParent, node->GetTableValue(eCellKey));
}

ibDataViewItem ibValueModelTree::GetParentRow(const ibDataViewItem& row) const
{
	const ibComposerNode* const node = GetViewData<ibComposerNode>(row);
	if (node == nullptr || node->IsEmptyValue(eCellParent))
		return ibDataViewItem();
	return GetRowByValue(eCellKey, node->GetTableValue(eCellParent));
}

unsigned int ibValueModelTree::GetRowLevel(const ibDataViewItem& row) const
{
	// No deeper than the rows there are, as the breadcrumb walks it (tabularModelRam.cpp).
	unsigned int level = 0;
	for (ibDataViewItem up = GetParentRow(row); up.IsOk() && level < static_cast<unsigned int>(GetRowCount()); up = GetParentRow(up))
		++level;
	return level;
}

void ibValueModelTree::FillMembers(ibMemberTable& helper) const
{
	helper.AppendProp(ibT("Columns"));
	helper.AppendProp(ibT("Rows"));
	helper.AppendFunc(ibT("Clone"), ibT("Clone() : ValueTree"));
}

bool ibValueModelTree::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enClone:
		pvarRetValue = Clone();
		return true;
	}
	return false;
}

ibValuePtr<ibValueModelTree> ibValueModelTree::Clone() const
{
	ibValuePtr<ibValueModelTree> copy(new ibValueModelTree());
	const std::vector<std::pair<ibModelId, ibModelId>> columns = CloneColumns(*copy);

	// Level by level from the top: a row goes in under the copy of its parent, at the end of that level, so each level
	// keeps its order.
	const std::function<void(const ibDataViewItem&, const ibDataViewItem&)> copyLevel =
		[&](const ibDataViewItem& from, const ibDataViewItem& into) {
			const std::vector<ibDataViewItem>* const rows = GetChildRows(from);
			if (rows == nullptr)
				return;
			for (const ibDataViewItem& item : *rows) {
				const ibComposerNode* const node = GetViewData<ibComposerNode>(item);
				if (node == nullptr)
					continue;
				ibComposerNode* const made = copy->Storage().GetNode(copy->AppendRow(0, into));
				if (made == nullptr)
					continue;
				for (const std::pair<ibModelId, ibModelId>& column : columns)
					made->SetValue(column.second, node->GetTableValue(column.first));
				copyLevel(item, ibDataViewItem(made));
			}
		};
	copyLevel(ibDataViewItem(), ibDataViewItem());
	return copy;
}

bool ibValueModelTree::DoDeserialize(const ibDataNode& node)
{
	if (!ibValueModelTableBase::DoDeserialize(node))
		return false;
	for (long row = 0; row < GetRowCount(); ++row)
		if (const ibComposerNode& read = *Storage().GetNode(row); !read.IsEmptyValue(eCellKey))
			m_lastKey = std::max(m_lastKey, read.GetTableValue(eCellKey).GetUInteger());
	return true;
}

ibPicture ibValueModelTree::GetIconGroup()
{
	return ibBackendPicture::GetPicture(g_picHierarchyCLSID);
}

void ibValueModelTree::InheritRow(ibComposerNode& row, ibComposerNode& context)
{
	if (!context.HasColumnValue(eCellKey)) {
		ibValueModelTableBase::InheritRow(row, context);
		return;
	}
	row.SetValue(eCellParent, KeyOf(context));
}

ibValue ibValueModelTree::KeyOf(ibComposerNode& row)
{
	if (!row.IsEmptyValue(eCellKey))
		return row.GetTableValue(eCellKey);
	const ibValue key(++m_lastKey);
	row.SetValue(eCellKey, key);
	BumpViewGeneration();   // a cell past the model: the index over the keys is stale now
	return key;
}

//////////////////////////////////////////////////////////////////////
//                   ibValueModelTreeRowCollection                  //
//////////////////////////////////////////////////////////////////////

ibValueModelTree::ibValueModelTreeRowCollection::ibValueModelTreeRowCollection(ibValueModelTree* ownerTree, const ibDataViewItem& parent) :
	ibValueDynamicMembers(), m_ownerTree(ownerTree), m_parent(parent)
{
	m_members.Bind(this, &ibValueModelTreeRowCollection::FillMembers);
}

ibValueModelTree::ibValueModelTreeRowCollection::~ibValueModelTreeRowCollection()
{
}

void ibValueModelTree::ibValueModelTreeRowCollection::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Add"), ibT("Add() : treeRow"));
	helper.AppendFunc(ibT("Insert"), 1, ibT("Insert(index : number) : treeRow"));
	helper.AppendFunc(ibT("Count"), ibT("Count() : number"));
	helper.AppendFunc(ibT("Index"), 1, ibT("Index(row : treeRow) : number"));
	helper.AppendProc(ibT("Delete"), 1, ibT("Delete(row : treeRow)"));
	helper.AppendProc(ibT("Clear"), ibT("Clear()"));
	helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, column = \"\" : string) : treeRow"));
	helper.AppendFunc(ibT("FindRows"), 2, ibT("FindRows(filter : structure, deep = false : boolean) : array"));
	helper.AppendFunc(ibT("Total"), 1, ibT("Total(column : string) : number"));
	helper.AppendFunc(ibT("UnloadColumn"), 1, ibT("UnloadColumn(column : string) : array"));
	helper.AppendProc(ibT("Sort"), 2, ibT("Sort(column : string, ascending = true : boolean)"));
	helper.AppendProc(ibT("Move"), 2, ibT("Move(row : treeRow | number, offset : number)"));
}

bool ibValueModelTree::ibValueModelTreeRowCollection::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	ibValueModelTree* const tree = m_ownerTree;
	if (tree == nullptr)
		return false;

	const std::vector<ibDataViewItem>* const rows = tree->GetChildRows(m_parent);
	const long count = rows != nullptr ? static_cast<long>(rows->size()) : 0;

	switch (lMethodNum)
	{
	case enAdd:
	case enInsert:
	{
		// A row gone from the tree has nothing to stand under: a row put there would hang under a key no row holds.
		if (m_parent.IsOk() && !m_parent.GetId()->IsAttached())
			ibBackendRuntimeException::Error(_("The row has been deleted from the tree"));
		const long at = lMethodNum == enInsert ? paParams[0]->GetInteger() : count;
		if (at < 0 || at > count)
			ibBackendRuntimeException::Error(_("Index goes beyond array"));
		// The row now at that place, read before the tree changes (the index is the tree as it stands).
		ibComposerNode* const before = at < count ? tree->GetViewData<ibComposerNode>((*rows)[at]) : nullptr;
		ibComposerNode* const node = tree->Storage().GetNode(tree->AppendRow(0, m_parent));
		if (before != nullptr)
			tree->Storage().MoveValue(tree, node, static_cast<int>(tree->Storage().IndexOf(before) - tree->Storage().IndexOf(node)),
				!ibBackendException::IsEvalMode());
		pvarRetValue = tree->GetRowAt(ibDataViewItem(node));
		return true;
	}
	case enCount:
		pvarRetValue = static_cast<unsigned int>(count);
		return true;
	case enIndex:
	{
		// Its place among these rows; -1 for a row standing elsewhere, or of another tree.
		long index = ibNOT_FOUND;
		ibValueModelReturnLine* line = nullptr;
		if (rows != nullptr && paParams[0]->ConvertToValue(line) && line->GetOwnerModel() == tree) {
			const auto it = std::find(rows->begin(), rows->end(), line->GetLineItem());
			if (it != rows->end())
				index = static_cast<long>(it - rows->begin());
		}
		pvarRetValue = static_cast<int>(index);
		return true;
	}

	// ⭐ A GROUP IS SEARCHED, NOT WHAT IS UNDER IT — the table's two searches, asked of these rows: the rows under some
	// other row are not looked at, however deep this group goes — unless FindRows is asked to go there (`deep`).
	case enFind:
	{
		// The table's Find (FindRow): in the column named — its index answers first where it keeps one, else these rows
		// are looked through — or, none named, in any column; a name that is not a column raises. No rows here — nothing
		// is found.
		ibValueModelColumnCollection* const columns = tree->GetColumnCollection();
		const ibString column = paParams[1]->GetString();
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo =
			columns != nullptr && !column.IsEmpty() ? columns->GetColumnByName(column) : nullptr;
		if (!column.IsEmpty() && colInfo == nullptr)
			ibBackendRuntimeException::Error(_("Table column '%s' not found"), column);
		if (rows == nullptr || columns == nullptr)
			return true;
		const ibValue& value = *paParams[0];
		const auto holds = [&](const ibComposerNode& node) {
			if (colInfo != nullptr)
				return value == node.GetTableValue(colInfo->GetColumnId());
			for (unsigned int i = 0; i < columns->GetColumnCount(); ++i) {
				const ibValueModelColumnCollection::ibValueModelColumnInfo* const one = columns->GetColumnInfo(i);
				if (one != nullptr && value == node.GetTableValue(one->GetColumnId()))
					return true;
			}
			return false;
		};
		const std::vector<ibDataViewItem>* const candidates = colInfo != nullptr && colInfo->IsColumnIndexed()
			? tree->GetRowsByValue(colInfo->GetColumnId(), value) : rows;
		if (candidates != nullptr)
			for (const ibDataViewItem& item : *candidates) {
				const ibComposerNode* const node = tree->GetViewData<ibComposerNode>(item);
				if (node != nullptr && holds(*node) && tree->GetParentRow(item) == m_parent) {
					pvarRetValue = tree->GetRowAt(item);
					break;
				}
			}
		return true;
	}
	case enFindRows:
	{
		// The table's FindRows (ibValueModelStorage::FindRows: its columns checked, an index asked, every term to match),
		// the rows that stand under another row left out — or, `deep`, every match below this level's row, in the order
		// a walk of the level meets them: a row, then the rows under it.
		const bool deep = lSizeArray > 1 && paParams[1]->GetBoolean();
		const ibValue matched = tree->FindRows(*paParams[0]);
		std::vector<ibValue> here;
		ibValueArray* found = nullptr;
		if (!deep) {
			if (matched.ConvertToValue(found))
				for (const ibValue& row : found->Values()) {
					ibValueModelReturnLine* line = nullptr;
					if (row.ConvertToValue(line) && tree->GetParentRow(line->GetLineItem()) == m_parent)
						here.push_back(row);
				}
		}
		else if (matched.ConvertToValue(found) && found->Count() > 0) {
			std::unordered_map<const void*, ibValue> matches;   // by the row itself: a row in memory is its pointer
			for (const ibValue& row : found->Values()) {
				ibValueModelReturnLine* line = nullptr;
				if (row.ConvertToValue(line))
					matches.emplace(line->GetLineItem().GetId(), row);
			}
			const std::function<void(const ibDataViewItem&)> walk = [&](const ibDataViewItem& parent) {
				const std::vector<ibDataViewItem>* const under = tree->GetChildRows(parent);
				if (under == nullptr)
					return;
				for (const ibDataViewItem& item : *under) {
					if (const auto match = matches.find(item.GetId()); match != matches.end())
						here.push_back(match->second);
					walk(item);
				}
			};
			walk(m_parent);
		}
		ibValuePtr<ibValueArray> inGroup(new ibValueArray(here));   // born held (development.md)
		pvarRetValue = inGroup;
		return true;
	}

	// ⭐ A LEVEL'S TOTAL AND ITS VALUES — the table's Total and UnloadColumn, over these rows: the rows under them are not
	// counted (#829, #835).
	case enTotal:
	{
		const std::vector<ibDataViewItem> none;   // no rows here
		pvarRetValue = tree->TotalOf(paParams[0]->GetString(), rows != nullptr ? *rows : none);
		return true;
	}
	case enUnloadColumn:
	{
		const std::vector<ibDataViewItem> none;   // no rows here
		pvarRetValue = tree->UnloadColumn(paParams[0]->GetString(), rows != nullptr ? *rows : none);
		return true;
	}
	}

	return false;
}

bool ibValueModelTree::ibValueModelTreeRowCollection::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	ibValueModelTree* const tree = m_ownerTree;
	if (tree == nullptr)
		return false;

	switch (lMethodNum)
	{
	case enDelete:
	{
		// One of these rows, or its place among them; a row standing elsewhere is not deleted from here.
		const std::vector<ibDataViewItem>* const rows = tree->GetChildRows(m_parent);
		ibDataViewItem item;
		ibValueModelReturnLine* line = nullptr;
		if (paParams[0]->ConvertToValue(line)) {
			if (rows != nullptr && line->GetOwnerModel() == tree
				&& std::find(rows->begin(), rows->end(), line->GetLineItem()) != rows->end())
				item = line->GetLineItem();
		}
		else {
			const long at = paParams[0]->GetInteger();
			if (rows != nullptr && at >= 0 && at < static_cast<long>(rows->size()))
				item = (*rows)[at];
		}
		if (!item.IsOk())
			ibBackendRuntimeException::Error(_("The row does not stand among these rows"));
		tree->DeleteValue(item);
		return true;
	}
	case enClear:
	{
		// At the top — the whole tree; under a row — each row under it, with its own.
		if (!m_parent.IsOk()) {
			if (!ibBackendException::IsEvalMode())
				tree->ibValueModelStorage::Clear();
			return true;
		}
		std::vector<ibDataViewItem> rows;
		if (const std::vector<ibDataViewItem>* const level = tree->GetChildRows(m_parent))
			rows = *level;
		for (const ibDataViewItem& item : rows)
			tree->DeleteValue(item);
		return true;
	}

	// ⭐ THE TABLE'S SORT, OVER THESE ROWS (#835): one column, the second argument its way; the rows under each row stay
	// under it, and the other levels as they were. An order over several keys is a query's (`orderby A, B`), as it is for
	// a table.
	case enSort:
	{
		ibDataViewColumnItem column;
		column.m_name = paParams[0]->GetString();
		if (tree->GetColumnIdByName(column.m_name) == ibNOT_FOUND)
			ibBackendRuntimeException::Error(_("Table column '%s' not found"), column.m_name);
		std::vector<ibDataViewItem> rows;   // a copy: the sort changes the tree the index's vector stands for
		if (const std::vector<ibDataViewItem>* const level = tree->GetChildRows(m_parent))
			rows = *level;
		if (!ibBackendException::IsEvalMode())
			tree->SortRows(column, lSizeArray > 1 ? paParams[1]->GetBoolean() : true, rows);
		return true;
	}
	// ⭐ THE TABLE'S MOVE, AMONG THESE ROWS (ibValueModelStorage::MoveRow): the row given as itself or as its place from 0,
	// the offset counted among the rows of this group. It takes the place of the row it passes, as the tree's own move
	// does (MoveValue); the rows under it go with it, the rows of other groups stay.
	case enMove:
	{
		const std::vector<ibDataViewItem>* const rows = tree->GetChildRows(m_parent);
		const long count = rows != nullptr ? static_cast<long>(rows->size()) : 0;
		long from = ibNOT_FOUND;
		ibValueModelReturnLine* line = nullptr;
		if (paParams[0]->ConvertToValue(line)) {
			if (rows != nullptr && line->GetOwnerModel() == tree) {
				const auto it = std::find(rows->begin(), rows->end(), line->GetLineItem());
				if (it != rows->end())
					from = static_cast<long>(it - rows->begin());
			}
			if (from < 0)
				ibBackendRuntimeException::Error(_("The row does not stand among these rows"));
		}
		else if (paParams[0]->GetType() == ibValueTypes::TYPE_NUMBER)
			from = paParams[0]->GetInteger();
		else
			ibBackendRuntimeException::Error(_("Expected a row or an index"));

		const long offset = paParams[1]->GetInteger();
		const long to = from + offset;
		if (from < 0 || from >= count || to < 0 || to >= count)
			ibBackendRuntimeException::Error(_("Index goes beyond array"));
		if (offset != 0) {
			ibComposerNode* const node = tree->GetViewData<ibComposerNode>((*rows)[from]);
			ibComposerNode* const passed = tree->GetViewData<ibComposerNode>((*rows)[to]);
			tree->Move(node, static_cast<int>(tree->Storage().IndexOf(passed) - tree->Storage().IndexOf(node)),
				!ibBackendException::IsEvalMode());
		}
		return true;
	}
	}

	return false;
}

bool ibValueModelTree::ibValueModelTreeRowCollection::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	ibValueModelTree* const tree = m_ownerTree;
	const std::vector<ibDataViewItem>* const rows = tree != nullptr ? tree->GetChildRows(m_parent) : nullptr;
	const long index = varKeyValue.GetInteger();
	if (rows == nullptr || index < 0 || index >= static_cast<long>(rows->size()))
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
	pvarValue = tree->GetRowAt((*rows)[index]);
	return true;
}

std::shared_ptr<ibValueIteratorState> ibValueModelTree::ibValueModelTreeRowCollection::CreateIterator()
{
	std::vector<ibDataViewItem> rows;
	if (m_ownerTree != nullptr)
		if (const std::vector<ibDataViewItem>* const level = m_ownerTree->GetChildRows(m_parent))
			rows = *level;

	// The items hold their rows: one deleted inside the loop is handed out gone, not freed.
	class State : public ibValueIteratorState {
	public:
		State(ibValueModelTree* tree, std::vector<ibDataViewItem>&& rows) : m_tree(tree), m_rows(std::move(rows)) {}
		bool MoveNext(ibValue& current) override {
			if (m_pos >= m_rows.size())
				return false;
			current = m_tree->GetRowAt(m_rows[m_pos++]);
			return true;
		}
		void Reset() override { m_pos = 0; }
		long Remaining() const override { return static_cast<long>(m_rows.size() - m_pos); }
		bool PeekSample(ibValue& current) const override {
			if (m_tree == nullptr)
				return false;
			current = m_tree->GetEmptyRow();
			return true;
		}
	private:
		ibValuePtr<ibValueModelTree> m_tree;
		std::vector<ibDataViewItem>  m_rows;
		size_t                       m_pos = 0;
	};
	return std::make_shared<State>(m_ownerTree, std::move(rows));
}

//////////////////////////////////////////////////////////////////////
//                    ibValueModelTreeReturnLine                    //
//////////////////////////////////////////////////////////////////////

ibValueModelTree::ibValueModelTreeReturnLine::ibValueModelTreeReturnLine(ibValueModelTree* ownerTree, const ibDataViewItem& line) :
	ibValueModelReturnLine(line), m_ownerTree(ownerTree)
{
	HoldOwnerModel(ownerTree);   // the row speaks through the tree; see the base
}

ibValueModelTree::ibValueModelTreeReturnLine::~ibValueModelTreeReturnLine()
{
}

bool ibValueModelTree::ibValueModelTreeReturnLine::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	return SetValueByMetaId(m_ownerTree->m_methodHelperReturnLine.GetPropData(lPropNum), varPropVal);
}

bool ibValueModelTree::ibValueModelTreeReturnLine::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const std::int64_t id = m_ownerTree->m_methodHelperReturnLine.GetPropData(lPropNum);
	switch (id)
	{
	case ePropRows:
		pvarPropVal = new ibValueModelTreeRowCollection(m_ownerTree, m_lineItem);
		return true;
	case ePropParent:
	{
		const ibDataViewItem parent = m_ownerTree->GetParentRow(m_lineItem);
		if (parent.IsOk())
			pvarPropVal = m_ownerTree->GetRowAt(parent);
		else
			pvarPropVal = ibValue();
		return true;
	}
	}

	return GetValueByMetaId(id, pvarPropVal);
}

bool ibValueModelTree::ibValueModelTreeReturnLine::IsPropWritable(const long lPropNum) const
{
	return IsLineAttached() && ibValue::IsPropWritable(lPropNum);
}

bool ibValueModelTree::ibValueModelTreeReturnLine::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	if (m_ownerTree->m_methodHelperReturnLine.GetMethodData(lMethodNum) != eMethodLevel)
		return ibValueModelReturnLine::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
	pvarRetValue = m_ownerTree->GetRowLevel(m_lineItem);
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueModelTree, "ValueTree", g_valueTreeCLSID);

SYSTEM_TYPE_REGISTER(ibValueModelTree::ibValueModelTreeRowCollection, "ValueTreeRows", system_to_clsid("VL_TRRS"));
SYSTEM_TYPE_REGISTER(ibValueModelTree::ibValueModelTreeReturnLine, "ValueTreeRow", system_to_clsid("VL_TRRW"));
