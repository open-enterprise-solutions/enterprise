#ifndef __CHART_OF_CHARACTERISTIC_TYPES_H__
#define __CHART_OF_CHARACTERISTIC_TYPES_H__

#include "commonObject.h"
#include "reference/reference.h"
#include "backend/system/value/valueType.h"   // g_valueTypeDescriptionCLSID — the characteristic's own Type

//********************************************************************************************
//*                                  Factory & metaData                                      *
//********************************************************************************************

class ibValueMetaObjectChartOfCharacteristicTypes :
	public ibValueMetaObjectRecordDataHierarchyMutableRef,
	public ibBackendTypeApplicationFactory {
	public:
private:
	enum
	{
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

	// THE CONTOUR — every value a characteristic of this chart may ever take.
	//
	// Public because it is what the OUTSIDE asks for: an accounting register types its dimension
	// VALUE slots by it, and an editor offers it as the permitted set. `GetTypeDesc` says the same
	// thing but stays protected — it is the type-factory override, an internal contract, and a
	// caller reaching for it would be borrowing a mechanism instead of asking a question.
	ibTypeDescription& GetTypesOfCharacteristics() const { return m_propertyTypesOfCharacteristics->GetValueAsTypeDesc(); }

	ibValueMetaObjectAttributePredefined* GetDataType() const { return m_propertyAttributeType->GetMetaObject(); }
	virtual bool IsDataType(const ibAppMetaId& id) const { return id == (*m_propertyAttributeType)->GetAppMetaId(); }

	// ⭐⭐ A KIND OF THIS CHART LIMITS WHAT ITS VALUE MAY BE, and here that is said to the runtime. The
	// element is read for its own `Type` — the same reading a posting makes for an account dimension
	// (accountingRegisterObject.cpp) — and that value does the limiting itself.
	//
	// ⭐ SO THERE IS NO CAST AND NO SCHEMA IN SIGHT. What sits in `Type` is an ibValueTypeDescription,
	// and asked to narrow a value it answers with what it describes, qualifiers included (valueType.h).
	// The same verb, one step further down the chain.
	virtual bool AdjustOutValue(const ibValueDataObject& element, const ibValue& varValue, ibValue& out) const override;

	//default constructor
	ibValueMetaObjectChartOfCharacteristicTypes();
	virtual ~ibValueMetaObjectChartOfCharacteristicTypes();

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

	// Declares this chart's tables, and adds to the base's check of its table what a predefined characteristic must
	// declare (#278): its Type, filled in. Body in chartOfCharacteristicTypesMetadataSchema.cpp.
	virtual void ContributeTables(class ibSchemaSnapshot& out) const override;

protected:

	//get type desc
	virtual ibTypeDescription& GetTypeDesc() const { return m_propertyTypesOfCharacteristics->GetValueAsTypeDesc(); }

	//get metadata
	virtual const ibMetaData* GetMetaData() const { return m_metaData; }
	virtual ibMetaData* GetMetaData() { return m_metaData; }

	// Additive contract — chains to HierarchyMutableRef. ChartOfChar
	// adds only its Type attribute on top of the inherited set.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		ibValueMetaObjectRecordDataHierarchyMutableRef::FillArrayObjectByPredefinedAttribute(array);
		array.push_back(m_propertyAttributeType->GetMetaObject());
		return true;
	}

	//searched array
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		array = {
			m_propertyAttributeCode->GetMetaObject(),
			m_propertyAttributeDescription->GetMetaObject(),
		};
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

	ibPropertyInnerModule<ibValueMetaObjectModule>* m_propertyObjectModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectModule>>(m_categoryContext, ibT("ObjectModule"), _("Object module"), _("Code of one characteristic type: its write handlers (BeforeWrite, OnWrite, SetNewCode...) and the procedures they call."));
	ibPropertyInnerModule<ibValueMetaObjectManagerModule>* m_propertyManagerModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectManagerModule>>(m_categoryContext, ibT("ManagerModule"), _("Manager module"), _("Code of the chart as a whole rather than of one item: its exported procedures and functions are called on the manager, as ChartsOfCharacteristicTypes.<Name>.<Function>()."));

	ibPropertyCategory* m_categoryType = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertyType* m_propertyTypesOfCharacteristics = ibPropertyObject::CreateProperty<ibPropertyType>(m_categoryType, ibT("TypesOfCharacteristics"), _("Types of Characteristics"), _("Every type a characteristic of this chart may ever hold - the contour. Each item narrows it with its own Type; a field typed by a characteristic (an account dimension, an extra attribute) takes values of the item's type."), ibValueTypes::TYPE_STRING);

	ibPropertyCategory* m_categoryForm = ibPropertyObject::CreatePropertyCategory(ibT("PresetValues"), _("Preset values"));

	ibPropertyList* m_propertyDefFormObject = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormObject"), _("Default Object Form"), _("The form a characteristic type opens with. Empty: the form is generated from its attributes."), &ibValueMetaObjectChartOfCharacteristicTypes::FillFormObject);
	ibPropertyList* m_propertyDefFormFolder = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormFolder"), _("Default Folder Form"), _("The form a folder of characteristic types opens with. Empty: a generated form."), &ibValueMetaObjectChartOfCharacteristicTypes::FillFormFolder);
	ibPropertyList* m_propertyDefFormList = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormList"), _("Default List Form"), _("The form the chart's list opens with. Empty: the list form is generated."), &ibValueMetaObjectChartOfCharacteristicTypes::FillFormList);
	ibPropertyList* m_propertyDefFormSelect = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormSelect"), _("Default Select Form"), _("The form used to choose a characteristic type for a field of this type. Empty: the list form opens in choice mode."), &ibValueMetaObjectChartOfCharacteristicTypes::FillFormSelect);
	ibPropertyList* m_propertyDefFormFolderSelect = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormFolderSelect"), _("Default Folder Select Form"), _("The form used to choose a folder - for an item's Parent. Empty: the list form opens showing folders only."), &ibValueMetaObjectChartOfCharacteristicTypes::FillFormFolderSelect);

	//default array
	// THE CHARACTERISTIC'S OWN TYPE — a filter over what this chart declares, held as a type
	// description rather than a value. FILL-CHECKED: a characteristic must name a concrete type,
	// and empty is an ERROR rather than "everything the contour allows". Without that, a
	// characteristic with no type would let a value of any kind into a slot the kind was supposed
	// to narrow — which is the whole purpose of this second tier.
	ibPropertyPredefined<>* m_propertyAttributeType = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateSpecialType(ibT("Type"), _("Type"), _("The type of this characteristic's values - chosen from the chart's Types of characteristics. A field typed by this characteristic holds values of this type only. Required."), g_valueTypeDescriptionCLSID, /*fillCheck*/ true, ibValue(), ibItemMode::ibItemMode_Item));

	friend class ibValueRecordDataObjectChartOfCharacteristicTypes;
	friend class ibMetaData;
};

//********************************************************************************************
//*                                      Object                                              *
//********************************************************************************************

class ibValueRecordDataObjectChartOfCharacteristicTypes : public ibValueRecordDataObjectHierarchyRef {
	public:
	ibValueRecordDataObjectChartOfCharacteristicTypes(const ibValueMetaObjectChartOfCharacteristicTypes* metaObject, const ibGuid& objGuid = ibNullGuid, ibObjectMode objMode = ibObjectMode::OBJECT_ITEM);
	ibValueRecordDataObjectChartOfCharacteristicTypes(const ibValueRecordDataObjectChartOfCharacteristicTypes& source);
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
			? ibValueMetaObjectChartOfCharacteristicTypes::eFormObject
			: ibValueMetaObjectChartOfCharacteristicTypes::eFormFolder;
	}
public:

	//support actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType);
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm);

protected:
	friend class ibValue;
	friend class ibValueMetaObjectChartOfCharacteristicTypes;
};

#endif
