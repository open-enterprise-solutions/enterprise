#ifndef __VALUE_TREE_H__
#define __VALUE_TREE_H__

#include "valueTable.h"   // ibValueModelTableBase — the columns, as a table of values has them

#include <memory>
#include <vector>

// ⭐⭐ A TREE OF VALUES — rows that know their parent, over columns of its own (ibValueModelTableBase, as a table of values
// has them). Two cells no column shows: the row's key (minted the first time a row is put under it) and its parent's key
// (empty at the top). The storage is told which two they are (ibRamValueStorage::SetHierarchy), and from then on it answers
// what a source's tree answers: the views draw it as a tree, as they draw a catalog's. Its own is how it is filled and
// walked — Rows, a row's Rows, Parent and Level — and the commands, which keep a row with the rows under it.
//
// 🛑 THE PARENT IS A KEY, NOT A ROW. A row object holds its model (HoldOwnerModel): kept in a cell, it would hold the tree
// that holds it, and the two would never be freed; and an index keyed by it hashes every row alike.
class BACKEND_API ibValueModelTree : public ibValueModelTableBase {
public:

	// The rows standing under one row — or at the top: what `Rows` hands out, a tree's and a row's alike.
	class ibValueModelTreeRowCollection : public ibValueDynamicMembers {
	public:

		ibValueModelTreeRowCollection(ibValueModelTree* ownerTree = nullptr, const ibDataViewItem& parent = ibDataViewItem());
		virtual ~ibValueModelTreeRowCollection();

		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;   // Add, Insert, Count, Index, Find, FindRows, Total, UnloadColumn
		virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;                          // Delete, Clear, Sort, Move
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;                                                 // Rows[i]
		// The rows as they stand when the walk begins: a row added or deleted inside the loop does not move it.
		virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor

	private:

		// Positions in the member table (FillMembers), listed in this order; a new verb is appended, as a table's is.
		enum Func { enAdd = 0, enInsert, enCount, enIndex, enDelete, enClear, enFind, enFindRows, enTotal, enUnloadColumn, enSort, enMove };

		ibValuePtr<ibValueModelTree> m_ownerTree;   // held, as a row holds its model
		ibDataViewItem               m_parent;      // whose rows; empty — the top
	};

	class ibValueModelTreeReturnLine : public ibValueModelReturnLine {
	public:

		// Outside any column id, as a calculation line's GetBase is.
		enum { ePropRows = 0x53000001, ePropParent, eMethodLevel };

		ibValueModelTreeReturnLine(ibValueModelTree* ownerTree = nullptr, const ibDataViewItem& line = ibDataViewItem(nullptr));
		virtual ~ibValueModelTreeReturnLine();

		virtual ibValueModel* GetOwnerModel() const override { return m_ownerTree; }

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
		// Rows and Parent are read: a row is put under another by that row's Rows, never by assigning its Parent — so no
		// assignment can ring the tree.
		virtual bool IsPropWritable(const long lPropNum) const override;
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;   // Level

	private:

		ibValueModelTree* m_ownerTree;
	};

	// The two cells — outside any column id, as the row's own members are.
	enum { eCellKey = 0x53000101, eCellParent };

	// Its own command, after the table's (1…8): a row put UNDER the selected one. Add puts a row where a person stands —
	// inside a row that has rows under it, beside one that has none; under that one only this puts a row.
	enum { eAddChild = 9 };

	ibValueModelTree();
	ibValueModelTree(const ibValueModelTree& val) = delete;

	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) override;
	virtual ibValue GetEmptyRow() override;
	// Add child first, then the table's — as a catalog's Add folder stands before its Add.
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override {
		commands.emplace_back(eAddChild, ibT("AddChild"), _("Add child"), g_picAddFolderCLSID, ibT("Ctrl+F9"), true).SetRowAction(ibRowAction::Add);
		ibValueModelTableBase::GetCommandCollection(formType, commands);
	}
	// Add child is Add with the selected row as the anchor: the new row goes after it, and inherits it as its parent.
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm) override {
		if (lNumAction == eAddChild) {
			AddValue(ctx.m_selection, ctx.m_selection);
			return;
		}
		ibValueModelTableBase::CallAsCommand(lNumAction, ctx, srcForm);
	}
	virtual void CopyRow(const ibDataViewItem& row) override;                 // under the same parent, after it; its rows stay its own
	virtual void DeleteRow(const ibDataViewItem& row) override;               // with every row under it
	virtual void MoveValue(const ibDataViewItem& row, int delta) override;    // past the next row of its level
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;   // the columns, then Rows, Parent, Level
	// Under one of its rows: that row's key, as its parent. A heading of a grouping holds no key — under it, the table's.
	// Open, and not only to the table's AppendRow: a tree filled from elsewhere (QueryResult.Unload) puts each row under
	// its parent by it, before the row goes in.
	virtual void InheritRow(ibComposerNode& row, ibComposerNode& context) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;   // Columns, Rows
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;   // Clone
	virtual ibClassId GetSourceClassType() const override { return g_valueTreeCLSID; }
	virtual ibPicture GetIcon() const override;

	// The rows under `parent` (empty — the top), in row order; null when there are none. The index's own vector: a change
	// of the tree leaves it stale, so whoever changes the tree while walking takes a copy first.
	const std::vector<ibDataViewItem>* GetChildRows(const ibDataViewItem& parent) const;
	ibDataViewItem GetParentRow(const ibDataViewItem& row) const;   // empty at the top
	unsigned int   GetRowLevel(const ibDataViewItem& row) const;    // 0 at the top

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor

	// The table's Clone: the same columns and the same rows, each under the copy of the row it stood under, nothing shared.
	ibValuePtr<ibValueModelTree> Clone() const;

	static ibPicture GetIconGroup();

protected:

	virtual bool DoDeserialize(const ibDataNode& node) override;   // …and the keys go on after the last one read

private:

	enum Prop { enColumns = 0, enRows };
	enum Func { enClone = 0 };

	// The row's key — minted the first time a row is put under it.
	ibValue KeyOf(ibComposerNode& row);

	unsigned int m_lastKey = 0;
};

#endif
