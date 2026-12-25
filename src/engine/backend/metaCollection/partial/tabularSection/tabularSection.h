#ifndef _VALUETABLEPART_H__

#include "backend/tabularModel.h"
#include "core/picturePredefined.h"                 // g_pic*CLSID — this model emits its own standard command icons
#include "backend/valueInfo.h"

#include "backend/metaCollection/table/metaTableObject.h"

// A tabular section is OWNED by its object (valueInfo.h, #645): holding the section holds the object, and the
// object keeps it by its id (ibValueDataObject::SetObjectValue) with a hold that does not count the object.
class BACKEND_API ibValueTabularSectionDataObjectBase : public ibValueHoldingOwner<ibValueModelStorage> {
	public:
protected:

	enum Func {
		enAddValue = 0,
		enCount,
		enFind,
		enDelete,
		enClear,
		enLoad,
		enUnload,
		enGetMetadata,
		// The position of a row (0-based); -1 for a row of another section.
		enIndex,
		enTotal,
		enUnloadColumn,
		enFindRows,
		// A new line at its place, and a line moved among the lines — a value table's Insert and Move (#713).
		enInsert,
		enMove,
		// The lines in the order of one column — a value table's Sort, and the order the write stores.
		enSort,
	};

	enum {
		eTabularSection,
	};


public:

	// NOT transferable across sessions. A tabular section is not a table of its
	// own — it is PART of an object (m_objectValue below), the lines of a document
	// or a catalog item that is open and being edited. Handing it over would hand
	// a second session a live piece of somebody else's object, which is refused
	// for the same reason the object itself is.
	//
	// A value table copied out of it (Unload) travels perfectly well: at that
	// point the rows are a self-contained runtime value and belong to nobody.
	virtual bool IsTransferable() const override { return false; }

	virtual ibValueModelColumnCollection* GetColumnCollection() const override { return m_recordColumnCollection; }
	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) {
		if (!line.IsOk())
			return nullptr;
		return new ibValueTabularSectionDataObjectReturnLine(this, line);
	}
	// Every attribute of the section; the line number is read, never written.
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;

	virtual bool HasDefaultCompare() const override { return false; }

	// TabularSection — RAM-backed (inherited) + user filter row +
	// column sort UI.  BuildVisibleView on the base picks up
	// m_filterRow / m_sortOrder so the GUI's filter/sort affordances
	// drive Get*Fetch slicing automatically.
	virtual Features GetFeatures() const override {
		auto f = ibValueModelStorage::GetFeatures();
		f.flags |= Features::Filters | Features::Sorting | Features::Grouping;
		return f;
	}

	virtual ibDataViewItem FindRowValue(const ibValue& varValue, const ibString& colName = ibEmptyString) const;

	// The line number too, which is none of the columns: a row's field as they are, only worked out (GetValueByMetaId).
	virtual ibModelId GetColumnIdByName(const ibString colName) const override;

	//set meta/get meta
	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const;

	virtual ibValue GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id) const {
		ibValue retValue;
		if (GetValueByMetaId(item, id, retValue))
			return retValue;
		return ibValue();
	}

	class ibValueTabularSectionDataObjectColumnCollection : public ibValueModel::ibValueModelColumnCollection {
	public:
		class ibValueTabularSectionColumnInfo : public ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo {
	public:

			virtual ibModelId GetColumnId() const { return m_metaAttribute->GetColumnId(); }
			virtual ibString GetColumnName() const { return m_metaAttribute->GetName(); }
			virtual ibString GetColumnCaption() const { return m_metaAttribute->GetSynonym(); }
			virtual const ibTypeDescription GetColumnType() const { return m_metaAttribute->GetTypeDesc(); }
			virtual ibValue CreateValue() const override { return m_metaAttribute->CreateValue(); }
			virtual const ibFormatString& GetColumnFormat() const {
				return ibBackendTypeApplicationFactory::GetFormatFromColumn(m_metaAttribute->GetFormat(), m_metaAttribute->GetTypeDesc());
			}
			virtual ibString GetColumnMask() const override { return m_metaAttribute->GetMask(); }
			virtual bool IsColumnAvailable() const override { return m_metaAttribute->IsAvailable(); }

			// The column's answers (ibBackendSourceColumn) — the attribute's own.
			virtual ibString GetName() const override { return m_metaAttribute->GetName(); }
			virtual ibString GetSynonym() const override { return m_metaAttribute->GetSynonym(); }
			virtual ibString GetComment() const override { return m_metaAttribute->GetComment(); }
			virtual ibTypeDescription& GetTypeDesc() const override { return m_metaAttribute->GetTypeDesc(); }
			virtual ibTypeDescription& GetTypeValueDesc() const override { return m_metaAttribute->GetTypeValueDesc(); }
			virtual bool IsAllowed() const override { return m_metaAttribute->IsAllowed(); }
			virtual bool IsAvailable() const override { return m_metaAttribute->IsAvailable(); }
			virtual ibPictureDescription GetColumnPicture() const override { return m_metaAttribute->GetColumnPicture(); }

			ibValueTabularSectionColumnInfo();
			ibValueTabularSectionColumnInfo(ibValueMetaObjectAttributeBase* attribute);
			virtual ~ibValueTabularSectionColumnInfo();

		private:
			ibValueMetaObjectAttributeBase* m_metaAttribute;
			friend ibValueTabularSectionDataObjectColumnCollection;
		};

	public:

		ibValueTabularSectionDataObjectColumnCollection();
		ibValueTabularSectionDataObjectColumnCollection(ibValueTabularSectionDataObjectBase* ownerTable);
		virtual ~ibValueTabularSectionDataObjectColumnCollection();

		// The section's attributes, then the columns added to its rows from outside (SetAddedColumns), in that order.
		virtual ibValueModelColumnInfo* GetColumnInfo(unsigned int idx) const {
			if (idx < m_listColumnInfo.size()) {
				auto it = m_listColumnInfo.begin();
				std::advance(it, idx);
				return it->second;
			}
			idx -= static_cast<unsigned int>(m_listColumnInfo.size());
			return idx < m_listAddedColumn.size() ? static_cast<ibValueModelColumnInfo*>(m_listAddedColumn[idx]) : nullptr;
		}

		virtual unsigned int GetColumnCount() const { return static_cast<unsigned int>(m_listColumnInfo.size() + m_listAddedColumn.size()); }

		//array support 
		virtual bool SetAt(const ibValue& varKeyValue, const ibValue& varValue);
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue);

		// The attribute a column is, by its id — out of this map, as the record set's collection answers.
		const ibValueMetaObjectAttributeBase* GetAttributeById(const ibModelId& id) const {
			const auto found = m_listColumnInfo.find(id);
			return found != m_listColumnInfo.end() ? found->second->m_metaAttribute : nullptr;
		}

		// …and the column added to the rows of that id — none for an attribute's.
		const ibValueModelColumnInfo* GetAddedById(const ibModelId& id) const {
			for (const auto& column : m_listAddedColumn)
				if (column->GetColumnId() == id)
					return column;
			return nullptr;
		}

		friend class ibValueTabularSectionDataObjectBase;

	protected:

		ibValueTabularSectionDataObjectBase* m_ownerTable;
		std::map<ibModelId, ibValuePtr<ibValueTabularSectionColumnInfo>> m_listColumnInfo;
		// Whoever added them owns them (a form's attribute declares them); the section reads them, held so that a row
		// outliving the form still reads its cell's column.
		std::vector<ibValuePtr<ibValueModelColumnInfo>> m_listAddedColumn;
	};

	class ibValueTabularSectionDataObjectReturnLine : public ibValueModelReturnLine {
	public:

		ibValueTabularSectionDataObjectReturnLine(ibValueTabularSectionDataObjectBase* ownerTable = nullptr, const ibDataViewItem& line = ibDataViewItem(nullptr));
		virtual ~ibValueTabularSectionDataObjectReturnLine();

		virtual ibValueModel* GetOwnerModel() const { return m_ownerTable; }

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal); //setting attribute
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal); //attribute value

		//Get ref class
		virtual ibClassId GetClassType() const;

		virtual ibString GetClassName() const;
		virtual ibString GetString() const;

		friend class ibValueTabularSectionDataObjectBase;
	private:
		ibValueTabularSectionDataObjectBase* m_ownerTable;
	};

	const ibValueMetaObjectTableData* GetMetaObject() const { return m_metaTable; }
	ibAppMetaId GetMetaId() const { return m_metaTable != nullptr ? m_metaTable->GetAppMetaId() : ibAppMetaId(); }

	// ⭐ COLUMNS ADDED TO THE ROWS FROM OUTSIDE — by a form that shows the section (#785): values each row holds while
	// the section is open, computed by whoever added them, never stored with the object. They stand after the
	// section's attributes in its column collection and its explorer, a row reads and writes them by name, and
	// LoadData / SaveData do not know them: a re-read drops them, a write keeps nothing of them, and writing one
	// does not modify the object. Each id must be none of the attributes' (ibSyntheticKind::Added). Given again
	// whole: a column no longer given goes, its cells with it.
	void SetAddedColumns(const std::vector<ibValuePtr<ibValueModelColumnCollection::ibValueModelColumnInfo>>& columns);
	const ibValueModelColumnCollection::ibValueModelColumnInfo* GetAddedColumn(const ibModelId& id) const {
		return m_recordColumnCollection != nullptr ? m_recordColumnCollection->GetAddedById(id) : nullptr;
	}

#pragma region _source_data_

	//get metaData from object
	virtual const ibValueMetaObjectCompositeData* GetSourceMetaObject() const override { return m_metaTable; }

	//get metaData: the section's own application via its meta object; no object -> the active application, so reference-
	//typed columns still resolve their targets. Mirrors ibValueModelTable / the object list.
	virtual const ibMetaData* GetSourceMetaData() const override {
		const ibValueMetaObjectCompositeData* mo = GetSourceMetaObject();
		return mo != nullptr ? mo->GetMetaData() : nullptr;
	}

	//Get ref class
	virtual ibClassId GetSourceClassType() const { return GetClassType(); }

	// The source: its own columns and each column of numbers' total after them, a field — as a value table's.
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	// Its guid is its object's — a section is no record of its own. Its kind is its table's (ibTabularDataObject).
	virtual const ibUniqueKey& GetSourceGuid() const override;

	// What a column says about its value — its attribute's own answer (ibSourceDataObject).
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const override;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const override;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const override;
	virtual ibString GetMask(const ibSourceId& id) const override;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const override;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const override;
	virtual ibValue AdjustValue(const ibSourceId& id, const ibValue& value) const override;
	virtual std::vector<ibSourceId> GetLinked(const ibSourceId& edited) const override;   // one walk over its column map

	// A column's total (SyntheticId) — the column added up; any other hop the table's.
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;

#pragma endregion

	ibValueTabularSectionDataObjectBase() : ibValueHoldingOwner(nullptr),
		m_readOnly(false), m_metaTable(nullptr),
		m_objectValue(nullptr),
		m_recordColumnCollection(nullptr) {
		m_members.Bind(this, &ibValueTabularSectionDataObjectBase::FillMembers);
	}

	ibValueTabularSectionDataObjectBase(ibValueDataObject* objectValue, const ibValueMetaObjectTableData* tableObject, bool readOnly = false) :
		ibValueHoldingOwner(objectValue), m_readOnly(readOnly), m_metaTable(tableObject),
		m_objectValue(objectValue),
		m_recordColumnCollection(new ibValueTabularSectionDataObjectColumnCollection(this)) {
		m_members.Bind(this, &ibValueTabularSectionDataObjectBase::FillMembers);
		// (The RAM composer is auto-bound to this model's value-storage in ibValueModelStorage's ctor — no manual
		// source binding needed; ibDataRamComposer reads the storage's nodes in place.) ⭐ AND IT KNOWS WHAT IT
		// READS FROM THE START: the storage's columns — a question asked before the first page (IsGroupedModel, a
		// quick filter) gets the answer a page gets — and the application its paths are walked in, the section's
		// own (ibDataRamComposer::IsAvailable).
		Storage().SetColumns(m_recordColumnCollection);
		GetModelComposer().SetMetaData(tableObject != nullptr ? tableObject->GetMetaData() : nullptr);
		// (No m_filterRow template population — the filter lives in L5 (ListSettings->Filter) now; the
		// filter dialog offers the columns from the metadata / column collection directly.)
	}

	virtual ~ibValueTabularSectionDataObjectBase() {}

	virtual void GetValueByRow(ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) const override;
	virtual bool SetValueByRow(const ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) override;

	// ⭐⭐ THE NUMBER A PERSON READS — the row's place in WHAT IS SHOWN, 1-based; 0 when the row is not shown
	// (a group header, a row outside the filter, a row of another table). It says how the rows stand one
	// after another right now, and it must read 1, 2, 3, 4, 5, 6 however the order has been played with
	// (Max, 2026-08-29).
	//
	// 🛑 It used to be the STORAGE index. Truthful about the data and wrong on the screen: under a sort it
	// came out jumbled — 1,2,3,4,6,5 — and under a filter it counted rows nobody could see. The stored line
	// number is still the storage order (that is what SaveData writes); this column is simply not that.
	//
	// The display order is the composer's, so it is asked of the composer — and cached against the VIEW
	// GENERATION, because it is asked once per painted cell and the answer only moves when the view does.
	long DisplayNumberOf(const ibDataViewItem& row) const;

	virtual bool AutoCreateColumn() const { return false; }
	virtual bool EditableLine(const ibDataViewItem& item, ibModelId col) const {
		return ibValueModel::EditableLine(item, col) && !m_metaTable->IsLineNumber(col);
	}


	// `row` = WHERE it goes (the selection); `anchor` = the group it is INSIDE, whose dimensions it inherits.
	// Empty anchor (the root of a hierarchical view) = inherits nothing and forms its own empty group.
	void AddValue(const ibDataViewItem& row, const ibDataViewItem& anchor = ibDataViewItem());
	virtual void CopyValue(const ibDataViewItem& row);
	void EditValue(const ibDataViewItem& row);
	virtual void DeleteValue(const ibDataViewItem& row);
	// VIRTUAL for the same reason Copy and Delete are: a section that belongs to a REFERENCE object has to
	// mark that object modified, and the base has no object to mark. The bodies are one line each — the RAM
	// base's physical call — and the Ref subclass wraps them.
	virtual void MoveValue(const ibDataViewItem& row, int delta);
	virtual void SortValue(const ibDataViewColumnItem& column, bool ascending);

	// Command store (ibStandardCommandTabular): a tabular section defines its OWN Add / Copy / Edit / Delete and runs
	// them by id on the front-passed row (no shared base set — each model ships its own).
	enum { eAddValue = 1, eCopyValue, eEditValue = 3 | eStartEditingFlag, eDeleteValue = 4,
		eMoveUpValue = 5, eMoveDownValue, eSortAscValue, eSortDescValue };   // Edit's id carries the front-edit flag
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override {
		commands.emplace_back(eAddValue,    ibT("Add"),    _("Add"),    g_picAddCLSID,    ibT("Insert"), true);
		commands.emplace_back(eCopyValue,    ibT("Copy"),   _("Copy"),   g_picCopyCLSID,   ibT("F9"));
		commands.emplace_back(eEditValue,    ibT("Edit"),   _("Edit"),   g_picEditCLSID,   ibT("F2"));
		commands.emplace_back(eDeleteValue,  ibT("Delete"), _("Delete"), g_picDeleteCLSID, ibT("Delete"));
		commands.emplace_back();   // separator — what follows is about the ORDER, not about the rows
		commands.emplace_back(eMoveUpValue,   ibT("MoveUp"),   _("Move up"),   g_picMoveUpCLSID);
		commands.emplace_back(eMoveDownValue, ibT("MoveDown"), _("Move down"), g_picMoveDownCLSID);
		// …and a separator BETWEEN THE TWO PAIRS: moving is done BY HAND to one row, ordering is done BY
		// A COLUMN to all of them — two questions, two groups.
		commands.emplace_back();
		// All four keep the DEFAULT modify flag (Max, 2026-08-29): in a view-only form they show and grey out.
		commands.emplace_back(eSortAscValue,  ibT("SortAsc"),  _("Sort ascending"),  g_picSortAscCLSID);
		commands.emplace_back(eSortDescValue, ibT("SortDesc"), _("Sort descending"), g_picSortDescCLSID);
	}
	// Flat tabular section: no hierarchy, so only the SELECTED row matters — m_anchor is ignored.
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm) override {
		switch (lNumAction) {
		case eAddValue:    AddValue(ctx.m_selection, ctx.m_anchor);   break;   // where it goes · what it inherits
		case eCopyValue:   CopyValue(ctx.m_selection);   break;
		case eEditValue:   EditValue(ctx.m_selection);   break;   // no-op on the backend; Edit's id carries eStartEditingFlag → the FRONT opens the real inline editor
		case eDeleteValue:
			for (const ibDataViewItem& item : ctx.m_selectedItemArray)
				DeleteValue(item);
			break;
		// The four order verbs — through this class's own virtuals, so a section owned by a reference object
		// can mark it modified, exactly as Copy and Delete do.
		case eMoveUpValue:   MoveValue(ctx.m_selection, -1); break;
		case eMoveDownValue: MoveValue(ctx.m_selection, +1); break;
		case eSortAscValue:  SortValue(ctx.m_column, true);  break;
		case eSortDescValue: SortValue(ctx.m_column, false); break;
		}
	}

	//append new row
	virtual long AppendRow(unsigned int before = 0, const ibDataViewItem& contextRow = ibDataViewItem());

	virtual bool LoadData(const ibGuid& srcGuid, bool createData = true) { return true; }
	virtual bool SaveData() { return true; }
	virtual bool DeleteData() { return true; }

	virtual bool LoadDataFromTable(ibValueModel* srcTable);
	virtual ibValuePtr<ibValueModel> SaveDataToTable() const;

	//****************************************************************************
	//*                              Support methods                             *
	//****************************************************************************

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);       // method call

	//array
	virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue);

	//Get ref class 
	virtual ibClassId GetClassType() const;

	virtual ibString GetClassName() const;
	virtual ibString GetString() const;

	// Iterator runtime path lives on ibValueModel (cursor over Get*Fetch
	// → BuildVisibleView for filter+sort consistency with the GUI).
	// GetEmptyRow yields the typed skeleton for IntelliSense type hint.
	virtual ibValue GetEmptyRow() override {
		return new ibValueTabularSectionDataObjectReturnLine(this, ibDataViewItem(nullptr));
	}

protected:

	bool m_readOnly;

	// The display order, as of the view generation it was read at and the tree scopes it was read under (a table's
	// search: its fetch reads under it, a script's walk does not) — see DisplayNumberOf.
	mutable std::vector<long> m_displayOrder;
	mutable uint32_t          m_displayOrderGeneration = 0;
	mutable size_t            m_displayOrderScopes = 0;
	mutable bool              m_displayOrderRead = false;

	const ibValueMetaObjectTableData* m_metaTable;

	// The object that owns this section. Not counted here: the section's own count is the object's too
	// (ibValueHoldingOwner), so the object is alive for as long as the section is.
	ibValueDataObject* m_objectValue;
	ibValuePtr<ibValueTabularSectionDataObjectColumnCollection> m_recordColumnCollection;
};

class BACKEND_API ibValueTabularSectionDataObject : public ibValueTabularSectionDataObjectBase {
	public:

	ibValueTabularSectionDataObject();
	ibValueTabularSectionDataObject(class ibValueRecordDataObject* recordObject, const ibValueMetaObjectTableData* tableObject);
	virtual ~ibValueTabularSectionDataObject() {}
};

class BACKEND_API ibValueTabularSectionDataObjectRef : public ibValueTabularSectionDataObjectBase {
	public:

	// ⭐⭐ A READ IS STILL PENDING — there are rows in the database that have not been fetched into this
	// section yet. True from birth for an EXISTING object (a new one has nothing to read), true again
	// when a load could not run, and false once the rows are here. Whoever hands the section out reads on
	// it, exactly once (reference.cpp, GetPropVal).
	//
	// ⚠ ASKED ONCE FOR A REASON: LoadData begins by CLEARING the model, and a cleared model detaches
	// every row already handed out — including the row a `foreach` is standing on.
	bool IsReadAfter() const { return m_readAfter; }

	ibValueTabularSectionDataObjectRef();
	ibValueTabularSectionDataObjectRef(class ibValueReferenceDataObject* reference, const ibValueMetaObjectTableData* tableObject, bool readAfter = false);
	ibValueTabularSectionDataObjectRef(ibValueDataObject* objectValue, const ibValueMetaObjectTableData* tableObject);

	virtual ~ibValueTabularSectionDataObjectRef() {}

	virtual void CopyValue(const ibDataViewItem& row);
	virtual void DeleteValue(const ibDataViewItem& row);
	// ⭐ ORDERING ROWS IS A DATA CHANGE, so the object they belong to is modified by it — exactly as by an
	// add, a copy or a delete. Both verbs re-seat the rows physically, and the row order is what the write
	// stores (SaveData numbers by it), so a document sorted or re-ordered and then closed unsaved would
	// have lost a real edit without ever saying it had one (Max, 2026-08-29).
	virtual void MoveValue(const ibDataViewItem& row, int delta) override;
	virtual void SortValue(const ibDataViewColumnItem& column, bool ascending) override;
	// …and so are the script's Clear and Move, which take rows out of the storage directly; their object is marked here.
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	//append new row
	virtual long AppendRow(unsigned int before = 0, const ibDataViewItem& contextRow = ibDataViewItem());

	//load/save/delete data
	virtual bool LoadData(const ibGuid& srcGuid, bool createData = true);
	virtual bool SaveData();
	virtual bool DeleteData();

	//set meta/get meta
	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const;

protected:
	bool m_readAfter;
};

#endif // !_VALUEUUID_H__
