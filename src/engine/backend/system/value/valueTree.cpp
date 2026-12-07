////////////////////////////////////////////////////////////////////////////
//	Description : value tree
////////////////////////////////////////////////////////////////////////////

#include "valueTree.h"
#include "backend/backend_exception.h"
#include "backend/backend_picture.h"

#include <algorithm>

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
		const unsigned int col = m_tableColumnCollection->GetColumnInfo(i)->GetColumnID();
		rowData->AppendTableValue(col, node->GetTableValue(col));
	}
	rowData->AppendTableValue(eCellParent, node->GetTableValue(eCellParent));
	ibValueModelStorage::Insert(rowData, StorageIndexOf(row) + 1, !ibBackendException::IsEvalMode());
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

void ibValueModelTree::DescribeNewRow(ibNewRowColumns& columns) const
{
	ibValueModelTableBase::DescribeNewRow(columns);
	columns.push_back({ eCellKey, []() { return ibValue(); } });
	columns.push_back({ eCellParent, []() { return ibValue(); } });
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
	helper.AppendFunc(ibT("Find"), 2, ibT("Find(value : any, column : string) : treeRow"));
	helper.AppendFunc(ibT("FindRows"), 1, ibT("FindRows(filter : structure) : array"));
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
		if (m_parent.IsOk() && !m_parent.GetID()->IsAttached())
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
	// other row are not looked at, however deep this group goes.
	case enFind:
	{
		// The table's Find (FindRowValue): the column's index answers first where it keeps one, else these rows are
		// looked through. No such column, or no rows here — nothing is found.
		ibValueModelColumnCollection* const columns = tree->GetColumnCollection();
		const ibValueModelColumnCollection::ibValueModelColumnInfo* const colInfo =
			columns != nullptr ? columns->GetColumnByName(paParams[1]->GetString()) : nullptr;
		if (colInfo == nullptr || rows == nullptr)
			return true;
		const ibMetaID id = static_cast<ibMetaID>(colInfo->GetColumnID());
		const ibValue& value = *paParams[0];
		const std::vector<ibDataViewItem>* const candidates = colInfo->IsColumnIndexed()
			? tree->GetRowsByValue(colInfo->GetColumnID(), value) : rows;
		if (candidates != nullptr)
			for (const ibDataViewItem& item : *candidates) {
				const ibComposerNode* const node = tree->GetViewData<ibComposerNode>(item);
				if (node != nullptr && value == node->GetTableValue(id) && tree->GetParentRow(item) == m_parent) {
					pvarRetValue = tree->GetRowAt(item);
					break;
				}
			}
		return true;
	}
	case enFindRows:
	{
		// The table's FindRows (ibValueModelStorage::FindRows: its columns checked, an index asked, every term to match),
		// the rows that stand under another row left out.
		const ibValue matched = tree->FindRows(*paParams[0]);
		std::vector<ibValue> here;
		ibValueArray* found = nullptr;
		if (matched.ConvertToValue(found))
			for (const ibValue& row : found->Values()) {
				ibValueModelReturnLine* line = nullptr;
				if (row.ConvertToValue(line) && tree->GetParentRow(line->GetLineItem()) == m_parent)
					here.push_back(row);
			}
		ibValuePtr<ibValueArray> inGroup(new ibValueArray(here));   // born held (development.md)
		pvarRetValue = inGroup;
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
	return SetValueByMetaID(m_ownerTree->m_methodHelperReturnLine.GetPropData(lPropNum), varPropVal);
}

bool ibValueModelTree::ibValueModelTreeReturnLine::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const long id = m_ownerTree->m_methodHelperReturnLine.GetPropData(lPropNum);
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

	return GetValueByMetaID(id, pvarPropVal);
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
