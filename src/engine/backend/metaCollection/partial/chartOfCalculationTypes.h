#ifndef __CHART_OF_CALCULATION_TYPES_H__
#define __CHART_OF_CALCULATION_TYPES_H__

#include "commonObject.h"
#include "reference/reference.h"
#include "chartOfCalculationTypesEnum.h"
#include "chartOfCalculationTypesRelationTable.h"
#include "backend/propertyManager/property/propertyChartOfCalculationTypes.h"

#include <array>
#include <vector>

//********************************************************************************************
//*                                  Factory & metaData                                      *
//********************************************************************************************

class ibValueMetaObjectChartOfCalculationTypes :
	public ibValueMetaObjectRecordDataHierarchyMutableRef {
	public:
private:
	enum
	{
		ID_METATREE_OPEN_MODULE = 19000,
		ID_METATREE_OPEN_MANAGER = 19001,
		ID_METATREE_EDIT_PREDEFINED = 19002,
	};

	enum
	{
		eFormObject = 1,
		eFormList,
		eFormSelect,
		eFormFolder,
		eFormFolderSelect
	};

	virtual ibFormTypeList GetFormType() const override {
		ibFormTypeList formList;
		formList.AppendItem(ibT("FormObject"), _("Form object"), eFormObject);
		formList.AppendItem(ibT("FormFolder"), _("Form group"), eFormFolder);
		formList.AppendItem(ibT("FormList"), _("Form list"), eFormList);
		formList.AppendItem(ibT("FormSelect"), _("Form select"), eFormSelect);
		formList.AppendItem(ibT("FormGroupSelect"), _("Form group select"), eFormFolderSelect);
		return formList;
	}

public:

	// ⭐ HOW THIS CHART'S TYPES ARE COMPUTED — three answers of the chart, each with the reader it had
	// been written for and never had (two of them were saved and loaded, and nothing asked):
	//   UseActionPeriod — the types are in force over DAYS, not only registered in a month. A register on
	//                     this chart may keep action periods only if this says so (it refuses to save
	//                     otherwise), which is also what gives the Displacing relation a reader.
	//   BaseDependence  — which period of a base record puts it into a base (GetBase).
	//   BaseCharts      — the other charts whose types the Base and Leading sections may name; this
	//                     chart's own types always may (TypeBaseAndLeading).
	// The sections themselves stay whatever these say: a section's table is not switched on and off with
	// a flag, since that would drop its rows with it — a flag decides what the rows MEAN, not whether they exist.
	bool IsUseActionPeriod() const { return m_propertyUseActionPeriod->GetValueAsBoolean(); }
	ibBaseDependence GetBaseDependence() const { return m_propertyBaseDependence->GetValueAsEnum(); }
	const ibMetaDescription& GetBaseCharts() const { return m_propertyBaseCharts->GetValueAsMetaDesc(); }

	// THE THREE RELATIONS, each a predefined section on every calculation type — the same shape a chart
	// of accounts uses for its analytics kinds. One row is one edge from the type that owns the row to
	// the type the row names:
	//   Displacing — "this type is displaced by the named one". The fact reads these edges AS THEY ARE
	//                (it joins the section, calculationRegister.h) — no rank is folded out of them,
	//                because a rank turns this partial relation into a total one.
	//   Base       — "the named type's results are part of this type's base" (GetBase).
	//   Leading    — "a change to the named type's records makes this type's records stale"
	//                (the recalculations).
	// Each is read as a TABLE, joined where the register's records meet it, and not filtered by the
	// reader's rights: a relation is a property of the CHART, and one that narrows per user is a payroll
	// that computes differently depending on who asks.
	ibValueMetaObjectCalculationTypeRelationTable* GetDisplacingTable() const { return m_propertyDisplacingTable->GetMetaObject(); }
	ibValueMetaObjectCalculationTypeRelationTable* GetBaseTable() const { return m_propertyBaseTable->GetMetaObject(); }
	ibValueMetaObjectCalculationTypeRelationTable* GetLeadingTable() const { return m_propertyLeadingTable->GetMetaObject(); }

	//default constructor
	ibValueMetaObjectChartOfCalculationTypes();
	virtual ~ibValueMetaObjectChartOfCalculationTypes();

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//for studio
	virtual bool OnReloadMetaObject();

	//module manager is started or exit
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//form events
	virtual void OnCreateFormObject(ibValueMetaObjectFormBase* metaForm);
	virtual void OnRemoveMetaForm(ibValueMetaObjectFormBase* metaForm);

	//get attribute code
	virtual ibValueMetaObjectAttributeBase* GetAttributeForCode() const {
		return m_propertyAttributeCode->GetMetaObject();
	}

	//create associate value
	virtual ibValueMetaObjectFormBase* GetDefaultFormById(const ibFormType& id) const;

#pragma region _form_builder_h_
	//support form
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetFolderForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetListForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetSelectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetFolderSelectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
#pragma endregion

	//descriptions...
	ibString GetDataPresentation(const ibValueDataObject* objValue) const;

	//get module object in compose object
	virtual const ibValueMetaObjectModule* GetObjectModule() const { return m_propertyObjectModule->GetMetaObject(); }
	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const { return m_propertyManagerModule->GetMetaObject(); }
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind) const override;

	/**
	* Property events
	*/
	virtual void OnPropertyCreated(ibProperty* property);
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

	// Declares this chart's tables, and adds to the base's check of its table what a predefined calculation type's
	// relations must be: each line naming a type its section may name. Body in chartOfCalculationTypesMetadataSchema.cpp.
	virtual void ContributeTables(class ibSchemaSnapshot& out) const override;

protected:

	//get metadata
	virtual const ibMetaData* GetMetaData() const { return m_metaData; }
	virtual ibMetaData* GetMetaData() { return m_metaData; }

	//searched array
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		array = {
			m_propertyAttributeCode->GetMetaObject(),
			m_propertyAttributeDescription->GetMetaObject(),
		};
		return true;
	}

	virtual bool FillArrayObjectByPredefinedTable(
		std::vector<ibValueMetaObjectTableData*>& array) const {
		array.clear();
		for (ibValueMetaObjectCalculationTypeRelationTable* table : GetRelationTables())
			if (table->IsEnabled())   // a section never saved is not a table yet — see StampIfNeverSaved
				array.push_back(table);
		return true;
	}

	//create manager
	virtual ibValuePtr<ibValueManagerDataObject> CreateManagerDataObjectValue() const;

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectHierarchyRef> CreateObjectRefValue(ibObjectMode mode, const ibGuid& guid = ibNullGuid) const;

	//create object data with meta form
	virtual ibSourcePtr<ibSourceDataObject> CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const;

	//load & save metaData from DB

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	//prepare menu for item
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items);
	virtual void ProcessCommand(unsigned int id);

private:

	// The three sections, for the doors that treat them alike (the life cycle, the typing of their
	// column, the table list). Each door used to name the one section there was; a list named once is
	// what keeps the second and third from being forgotten at one of ten doors.
	std::array<ibValueMetaObjectCalculationTypeRelationTable*, 3> GetRelationTables() const {
		return { m_propertyDisplacingTable->GetMetaObject(), m_propertyBaseTable->GetMetaObject(), m_propertyLeadingTable->GetMetaObject() };
	}

	// The types the Base and Leading sections may name: this chart's own and those of every chart
	// BaseCharts lists. Asked at run, after every chart has registered its reference type, and again
	// when the list is edited — one method, so the two moments cannot type the sections differently.
	void TypeBaseAndLeading();
	std::array<ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>*, 3> GetRelationProperties() const {
		return { m_propertyDisplacingTable, m_propertyBaseTable, m_propertyLeadingTable };
	}

	bool FillFormObject(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormObject == object->GetTypeForm()) {
				prop->AppendItem(object->GetName(), object->GetAppMetaId(), object->GetClassType(), object);
			}
		}
		return true;
	}

	bool FillFormFolder(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormFolder == object->GetTypeForm()) {
				prop->AppendItem(object->GetName(), object->GetAppMetaId(), object->GetClassType(), object);
			}
		}
		return true;
	}

	bool FillFormList(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormList == object->GetTypeForm()) {
				prop->AppendItem(object->GetName(), object->GetAppMetaId(), object->GetClassType(), object);
			}
		}
		return true;
	}

	bool FillFormSelect(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormSelect == object->GetTypeForm()) {
				prop->AppendItem(object->GetName(), object->GetAppMetaId(), object->GetClassType(), object);
			}
		}
		return true;
	}

	bool FillFormFolderSelect(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormFolderSelect == object->GetTypeForm()) {
				prop->AppendItem(object->GetName(), object->GetAppMetaId(), object->GetClassType(), object);
			}
		}
		return true;
	}

	ibPropertyInnerModule<ibValueMetaObjectModule>* m_propertyObjectModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectModule>>(m_categoryContext, ibT("ObjectModule"), _("Object module"), _("Code of one calculation type: its write handlers (BeforeWrite, OnWrite, SetNewCode...) and the procedures they call."));
	ibPropertyInnerModule<ibValueMetaObjectManagerModule>* m_propertyManagerModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectManagerModule>>(m_categoryContext, ibT("ManagerModule"), _("Manager module"), _("Code of the chart as a whole rather than of one type: its exported procedures and functions are called on the manager, as ChartsOfCalculationTypes.<Name>.<Function>()."));

	ibPropertyCategory* m_categoryData = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertyBoolean* m_propertyUseActionPeriod = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryData, ibT("UseActionPeriod"), _("Use action period"), _("The types are in force over DAYS, not only registered in a month. A calculation register on this chart may keep action periods only when this is on (it refuses to save otherwise), and only then does the Displacing section cut anything."), false);
	ibPropertyEnum<ibValueEnumBaseDependence>* m_propertyBaseDependence = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumBaseDependence>>(m_categoryData, ibT("BaseDependence"), _("Base dependence"), _("Which period of a base record puts it into a base (GetBase). By action period: the days the base record is in force that fall inside the base period, prorated. By registration period: a base record counts whole when it is registered inside the base period. No base (the default): the types take no base."), ibBaseDependence::eBaseNone);
	ibPropertyChartOfCalculationTypes* m_propertyBaseCharts = ibPropertyObject::CreateProperty<ibPropertyChartOfCalculationTypes>(m_categoryData, ibT("BaseCharts"), _("Base charts of calculation types"), _("The other charts whose types this chart's Base and Leading sections may name - a tax chart whose base is the accruals of another chart, say. This chart's own types may always be named."), ibPropertyChoiceMode::Mult);

	/////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Predefined tabular sections "Displacing", "Base", "Leading" — one meta class, named by the property.
	// Created manually because ibPropertyPredefined template can't pass args to non-default constructor via wxClassInfo
	ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>* m_propertyDisplacingTable =
		ibPropertyObject::CreateProperty<ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>>(m_categoryData, ibT("Displacing"), _("Displacing calculation types"), _("For each type, the types that displace it: a record of a named type cuts the days it overlaps out of this type's record for the same dimension values (a sick leave out of a salary). Read as it stands - a change applies at once to records already written."));
	ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>* m_propertyBaseTable =
		ibPropertyObject::CreateProperty<ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>>(m_categoryData, ibT("Base"), _("Base calculation types"), _("For each type, the types whose results make up its base: GetBase sums the records of the named types over the base period, the way the base dependence says (a vacation paid from the salary and bonuses before it)."));
	ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>* m_propertyLeadingTable =
		ibPropertyObject::CreateProperty<ibPropertyPredefined<ibValueMetaObjectCalculationTypeRelationTable>>(m_categoryData, ibT("Leading"), _("Leading calculation types"), _("For each type, the types whose change makes its records stale: a record of a named type written for the same dimension values and meeting in time marks this type's records for recalculation (in a register that keeps recalculation)."));

	ibPropertyCategory* m_categoryForm = ibPropertyObject::CreatePropertyCategory(ibT("PresetValues"), _("Preset values"));

	ibPropertyList* m_propertyDefFormObject = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormObject"), _("Default Object Form"), _("The form a calculation type opens with. Empty: the form is generated from its attributes and sections."), &ibValueMetaObjectChartOfCalculationTypes::FillFormObject);
	ibPropertyList* m_propertyDefFormFolder = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormFolder"), _("Default Folder Form"), _("The form a folder of calculation types opens with. Empty: a generated form."), &ibValueMetaObjectChartOfCalculationTypes::FillFormFolder);
	ibPropertyList* m_propertyDefFormList = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormList"), _("Default List Form"), _("The form the chart's list opens with. Empty: the list form is generated."), &ibValueMetaObjectChartOfCalculationTypes::FillFormList);
	ibPropertyList* m_propertyDefFormSelect = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormSelect"), _("Default Select Form"), _("The form used to choose a calculation type for a field of this type. Empty: the list form opens in choice mode."), &ibValueMetaObjectChartOfCalculationTypes::FillFormSelect);
	ibPropertyList* m_propertyDefFormFolderSelect = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormFolderSelect"), _("Default Folder Select Form"), _("The form used to choose a folder - for a type's Parent. Empty: the list form opens showing folders only."), &ibValueMetaObjectChartOfCalculationTypes::FillFormFolderSelect);

	friend class ibValueRecordDataObjectChartOfCalculationTypes;
	friend class ibMetaData;
};

//********************************************************************************************
//*                                      Object                                              *
//********************************************************************************************

class ibValueRecordDataObjectChartOfCalculationTypes : public ibValueRecordDataObjectHierarchyRef {
	public:
	ibValueRecordDataObjectChartOfCalculationTypes(const ibValueMetaObjectChartOfCalculationTypes* metaObject, const ibGuid& objGuid = ibNullGuid, ibObjectMode objMode = ibObjectMode::OBJECT_ITEM);
	ibValueRecordDataObjectChartOfCalculationTypes(const ibValueRecordDataObjectChartOfCalculationTypes& source);
public:

	//****************************************************************************
	//*                              Support id's                                *
	//****************************************************************************

	// SaveModify / FillObject / CopyObject / WriteObject / DeleteObject
	// inherited from ibValueRecordDataObjectHierarchyRef and
	// ibValueRecordDataObjectRef.

	//****************************************************************************
	//*                              Support methods                             *
	//****************************************************************************

	// Own methods (data members come from the base FillDataAttributes / FillDataTables); bound in the ctor.
	void FillMethods(ibMemberTable& helper) const;

	//****************************************************************************
	//*                              Override attribute                          *
	//****************************************************************************

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const;

	// ShowFormValue / GetFormValue inherited from HierarchyRef.
protected:
	virtual ibFormType GetCurrentObjectFormId() const override {
		return m_objMode == ibObjectMode::OBJECT_ITEM
			? ibValueMetaObjectChartOfCalculationTypes::eFormObject
			: ibValueMetaObjectChartOfCalculationTypes::eFormFolder;
	}
public:

	//support actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType);
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm);

protected:
	friend class ibValue;
	friend class ibValueMetaObjectChartOfCalculationTypes;
};

#endif
