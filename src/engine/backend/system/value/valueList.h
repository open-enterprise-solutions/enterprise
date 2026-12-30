#ifndef __VALUE_LIST_H__
#define __VALUE_LIST_H__

#include "backend/tabularModel.h"
#include "backend/srcDataObject.h"       // ibSourceDataObject — a value list is a form's data source, as a table is
#include "backend/srcColumn.h"          // ibBackendSourceColumn — a column of the list describes itself to a form
#include "backend/propertyManager/propertyObject.h"          // ibPropertyObject — the type of its values, a property
#include "backend/propertyManager/property/propertyType.h"   // ibPropertyType, and its owner (ibBackendTypeApplicationFactory)

constexpr ibClassId g_valueListItemCLSID = system_to_clsid("VL_VLIT");

// ⭐ A VALUE LIST IS A TABLE OF ONE KIND: its rows are the model's rows, kept where a value table keeps them
// (ibValueModelStorage), and its columns are the kind's own — the value the list is about, and the presentation,
// the check and the picture a row adds on top of it. Nobody declares them and nobody adds to them. So the list
// reads, moves, sorts and walks its rows the way a table does, and a form shows it as one: a table box, the
// current row, the table's commands, the same protocol.
// ⭐ …AND A PROPERTY OBJECT, as a value table is: the type of its values is a property, so an attribute of a form that holds
// a list shows it in the inspector and saves it with the form (#852).
class BACKEND_API ibValueValueList : public ibValueModelStorage, public ibPropertyObject, public ibBackendTypeApplicationFactory {
	enum Func {
		enAdd = 0, enInsert, enCount, enGet, enDelete, enClear, enFindByValue,
		enUnloadValues, enLoadValues, enCopy, enSortByValue, enSortByPresentation, enFillChecks, enMove, enIndex, enChooseFromMenu,
	};
public:
	// The columns of the kind, by their ids.
	enum Column : unsigned int { eValue = 1, ePresentation, eCheck, ePicture };

	class ibValueValueListColumnCollection : public ibValueModelColumnCollection {
	public:
		class ibValueValueListColumnInfo : public ibValueModelColumnCollection::ibValueModelColumnInfo {
		public:
			ibValueValueListColumnInfo() = default;
			ibValueValueListColumnInfo(ibModelId id, const ibString& name, const ibString& caption, const ibTypeDescription& type) :
				m_columnId(id), m_name(name), m_caption(caption), m_type(type) {}
			// …the Value column: its type is the list's, asked of it.
			ibValueValueListColumnInfo(ibModelId id, const ibString& name, const ibString& caption, const ibValueValueList* list) :
				m_columnId(id), m_name(name), m_caption(caption), m_list(list) {}

			virtual ibModelId GetColumnId() const override { return m_columnId; }
			virtual ibString GetColumnName() const override { return m_name; }
			virtual ibString GetColumnCaption() const override { return m_caption; }
			virtual const ibTypeDescription GetColumnType() const override { return GetTypeDesc(); }

			virtual ibString GetName() const override { return m_name; }
			virtual ibString GetSynonym() const override { return m_caption; }
			virtual ibTypeDescription& GetTypeDesc() const override { return m_list != nullptr ? m_list->GetTypeDesc() : m_type; }

		private:
			const ibValueValueList* m_list = nullptr;   // whose column it is, which holds it
			ibModelId m_columnId = 0;
			ibString m_name, m_caption;
			mutable ibTypeDescription m_type;
		};

		explicit ibValueValueListColumnCollection(const ibValueValueList* list = nullptr);
		virtual ibValueModelColumnInfo* GetColumnInfo(unsigned int idx) const override {
			return idx < m_columns.size() ? static_cast<ibValueValueListColumnInfo*>(m_columns[idx]) : nullptr;
		}
		virtual unsigned int GetColumnCount() const override { return static_cast<unsigned int>(m_columns.size()); }

	private:
		std::vector<ibValuePtr<ibValueValueListColumnInfo>> m_columns;
	};

	// An item of the list is the model's row; its properties are the columns.
	class ibValueValueListItem : public ibValueModelReturnLine {
	public:
		ibValueValueListItem(ibValueValueList* ownerList = nullptr, const ibDataViewItem& line = ibDataViewItem(nullptr));
		virtual ibValueModel* GetOwnerModel() const override { return m_ownerList; }
		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	private:
		ibValueValueList* m_ownerList;
	};

	ibValueValueList();
	virtual ~ibValueValueList();

	virtual ibValueModelColumnCollection* GetColumnCollection() const override { return m_columns; }
	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) override {
		return line.IsOk() ? new ibValueValueListItem(this, line) : nullptr;
	}
	virtual ibValue GetEmptyRow() override { return new ibValueValueListItem(this, ibDataViewItem(nullptr)); }

	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal) override;
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const override;
	virtual void GetValueByRow(ibVariant& variant, const ibDataViewItem& row, ibModelId col) const override;
	virtual bool SetValueByRow(const ibVariant& variant, const ibDataViewItem& row, ibModelId col) override;

	// The table's commands, on the list's rows.
	enum { eAddValue = 1, eDeleteValue = 4, eMoveUpValue = 5, eMoveDownValue, eSortAscValue, eSortDescValue };
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm) override;
	virtual Features GetFeatures() const override {
		Features f;
		f.flags |= Features::Filters | Features::Sorting;
		return f;
	}

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	// list[index] is the item there, as Get answers.
	virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;
	virtual bool IsEmpty() const override { return GetRowCount() == 0; }
	// Its items' presentations, in its order, by "; " — what a sheet's cell, Message and a string joined with it show.
	virtual ibString GetString() const override;

	// WHAT ITS VALUES ARE MEANT TO BE — the type of the Value column, primitives and references, a String until it is set: a
	// table over the list picks values of it. It narrows the picking alone: Add, Insert and LoadValues take whatever they are given.
	const ibTypeDescription& GetValueType() const { return GetTypeDesc(); }

	virtual ibTypeDescription& GetTypeDesc() const override { return m_propertyValueType->GetValueAsTypeDesc(); }
	virtual const ibMetaData* GetMetaData() const override { return GetSourceMetaData(); }

	virtual ibString GetClassName() const override { return ibValue::GetClassName(); }   // both bases have one
	virtual ibString GetObjectTypeName() const override { return GetClassName(); }
	virtual bool IsEditable() const override { return true; }
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;
	virtual bool WriteProperty(ibDataNode& node) const override;
	virtual bool ReadProperty(const ibDataNode& node) override;
	virtual bool GetListValues(std::vector<ibValue>& out) const override { return UnloadValues().GetListValues(out); }

	ibValue Add(const ibValue& value, const ibString& presentation, bool check, const ibValue& picture);
	ibValue Insert(unsigned int index, const ibValue& value, const ibString& presentation, bool check, const ibValue& picture);
	ibValue Get(unsigned int index);
	// An item of this list removes that item, a number is an index; anything else is refused.
	void Delete(const ibValue& item);
	ibValue FindByValue(const ibValue& value);
	ibValue UnloadValues() const;
	void LoadValues(const ibValue& source);
	// A new list with new items holding the same value, presentation, check and picture.
	ibValue Copy() const;
	void FillChecks(bool check);
	// The item (or the item at that index) moves by offset places; a negative offset moves it up.
	void Move(const ibValue& item, long offset);
	// The items as a popup menu at the cursor, a checked one ticked: the item picked, or none — dismissed, or nobody to ask.
	ibValue ChooseFromMenu();

#pragma region _source_data_
	virtual ibClassId GetSourceClassType() const override { return g_valueListCLSID; }
	virtual const ibMetaData* GetSourceMetaData() const override;
	virtual const ibSourceExplorer* GetSourceExplorer() const override;
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_guid; }
#pragma endregion

protected:

	// A child an item: the value, packed as itself, and what the list adds to it in fields beside — Presentation, Check, Picture.
	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:
	void FillMembers(ibMemberTable& helper) const;
	// Where an item of this list sits, or the index a number names. Anything else is refused.
	ibComposerNode* RowOf(const ibValue& item) const;

	ibPropertyCategory* m_categoryList = ibPropertyObject::CreatePropertyCategory(ibT("ValueList"), _("Value list"));
	ibPropertyType* m_propertyValueType = ibPropertyObject::CreateProperty<ibPropertyType>(m_categoryList, ibT("ValueType"), _("Value type"),
		_("What the list's values are meant to be: a table over the list picks values of this type. Code may still add a value of another type."),
		g_valueStringCLSID);

	ibValuePtr<ibValueValueListColumnCollection> m_columns;
	ibUniqueKey m_guid = ibNewUniqueGuid;
};

// SEVERAL VALUES GIVEN AS ONE — an array, of a script or of several rows chosen: a new list of them, each with how it reads, as what a
// condition compares with is kept and shown. Anything else is itself.
BACKEND_API ibValue ibValueListOf(const ibValue& given);

#endif
