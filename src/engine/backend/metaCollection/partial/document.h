#ifndef __DOCUMENT_H__
#define __DOCUMENT_H__

#include "commonObject.h"

#include "documentEnum.h"
#include "backend/propertyManager/property/propertyMetaObjectChoice.h"

class ibValueMetaObjectDocumentNumerator;

//********************************************************************************************
//*                                  Factory & metaData                                      *
//********************************************************************************************

// A DOCUMENT IS A RECORDER PLUS ONE FACT: whether it is posted. Everything else that made a document
// a document — the number, the date, the moment it sits at, the registers it writes into — is what
// RECORDING means, and lives on ibValueMetaObjectRecordDataRecorderRef with the value-side twin that
// has always been there (ibValueRecordDataObjectRecorderRef).
class ibValueMetaObjectDocument : public ibValueMetaObjectRecordDataRecorderRef {
	public:
private:

	enum
	{
		eFormObject = 1,
		eFormList,
		eFormSelect
	};

	virtual ibFormTypeList GetFormType() const override {
		ibFormTypeList formList;
		formList.AppendItem(ibT("FormObject"), _("Form object"), eFormObject);
		formList.AppendItem(ibT("FormList"), _("Form list"), eFormList);
		formList.AppendItem(ibT("FormSelect"), _("Form select"), eFormSelect);
		return formList;
	}

public:

	// (The record description, the number and the date live on the RECORDER base — see it for why.)
	ibValueMetaObjectAttributePredefined* GetDocumentPosted() const { return m_propertyAttributePosted->GetMetaObject(); }

	// Year / quarter / month / day: the next number is the next one inside that period of the
	// document's date. Nonperiodical (the default, and every document saved before the setting
	// existed) keeps the one series the document already had.
	// …unless the document numbers from a NUMERATOR, which then says it for every document of its series.
	virtual ibNumberPeriodicity GetNumberPeriodicity() const override;

	// The numerator this document takes its numbers from, or null: a series of its own (documentNumerator.h).
	BACKEND_API const ibValueMetaObjectDocumentNumerator* GetNumerator() const;


	//default constructor
	ibValueMetaObjectDocument();
	virtual ~ibValueMetaObjectDocument();

	enum {                          // this document's OWN posting commands (add to the inherited writeable set)
		ePostValue = 5,             // WriteObject Posting
		eClearPostingValue = 6,     // WriteObject UndoPosting
	};

	// source COMMANDS — the writeable-ref base set PLUS Post / ClearPosting. CallAsCommand loads the document by
	// key and writes it in the posting / undo-posting mode; the rest delegates to the base. Bodies in documentAction.cpp.
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	// The row's state picture: the document marked for deletion, posted, or neither (documentAction.cpp).
	virtual ibPictureId GetRowPicture(const ibRowMetaValues& rowValues) const override;
	virtual void CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, const std::vector<ibUniqueKey>& selected, ibBackendValueForm* srcForm) const override;

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	/**
	* Property events
	*/
	// While a numerator is named, the document's own periodicity and Number type give way to it and are not shown.
	virtual void OnPropertyRefresh() override;
	virtual void OnPropertyCreated(ibProperty* property);
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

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

	// (the attribute a "code" means here — the NUMBER — is answered by the recorder base)

	//create associate value 
	virtual ibValueMetaObjectFormBase* GetDefaultFormById(const ibFormType& id) const;

#pragma region _form_builder_h_
	//support form 
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetListForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
	virtual ibFormPtr<ibBackendValueForm> GetSelectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
#pragma endregion
	//get module object in compose object
	virtual const ibValueMetaObjectModule* GetObjectModule() const { return m_propertyObjectModule->GetMetaObject(); }
	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const { return m_propertyManagerModule->GetMetaObject(); }
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind) const override;

	//prepare menu for item
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items);

protected:

	// Additive contract — chains to the RECORDER, which already contributed the number and the date.
	// A document adds the one fact that is its own: whether it is posted.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		ibValueMetaObjectRecordDataRecorderRef::FillArrayObjectByPredefinedAttribute(array);
		array.push_back(m_propertyAttributePosted->GetMetaObject());
		return true;
	}

	//create manager
	virtual ibValuePtr<ibValueManagerDataObject> CreateManagerDataObjectValue() const;

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectRef> CreateObjectRefValue(const ibGuid& objGuid = ibNullGuid) const;

	//create object data with meta form
	virtual ibSourcePtr<ibSourceDataObject> CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const;

	//load & save metaData from DB

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	bool FillFormObject(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormObject == object->GetTypeForm()) {
				prop->AppendItem(
					object->GetName(),
					object->GetAppMetaId(),
					object->GetClassType(),
					object);
			}
		}
		return true;
	}

	bool FillFormList(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormList == object->GetTypeForm()) {
				prop->AppendItem(
					object->GetName(),
					object->GetAppMetaId(),
					object->GetClassType(),
					object);
			}
		}
		return true;
	}

	bool FillFormSelect(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormSelect == object->GetTypeForm()) {
				prop->AppendItem(
					object->GetName(),
					object->GetAppMetaId(),
					object->GetClassType(),
					object);
			}
		}
		return true;
	}

	ibPropertyInnerModule<ibValueMetaObjectModule>* m_propertyObjectModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectModule>>(m_categoryContext, ibT("ObjectModule"), _("Object module"), _("Code of one document: its handlers - BeforeWrite, OnWrite, Posting (forms the movements in RegisterRecords), UndoPosting, SetNewNumber, filling on generation - and the procedures they call. Runs wherever the document is written or posted: a form, a script or a background job."));
	ibPropertyInnerModule<ibValueMetaObjectManagerModule>* m_propertyManagerModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectManagerModule>>(m_categoryContext, ibT("ManagerModule"), _("Manager module"), _("Code of the document kind as a whole rather than of one document: its exported procedures and functions are called on the manager, as Documents.<Name>.<Function>()."));

	ibPropertyCategory* m_categoryForm = ibPropertyObject::CreatePropertyCategory(ibT("PresetValues"), _("Preset values"));

	ibPropertyList* m_propertyDefFormObject = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormObject"), _("Default Object Form"), _("The form a document opens with. Empty: the form is generated from the document's attributes and tabular sections."), &ibValueMetaObjectDocument::FillFormObject);
	ibPropertyList* m_propertyDefFormList = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormList"), _("Default List Form"), _("The form the document list opens with. Empty: the list form is generated."), &ibValueMetaObjectDocument::FillFormList);
	ibPropertyList* m_propertyDefFormSelect = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormSelect"), _("Default Select Form"), _("The form used to choose a document for a field of this type. Empty: the list form opens in choice mode."), &ibValueMetaObjectDocument::FillFormSelect);

	// (the record description, the number and the date are the RECORDER's — see the base class)

	//create default attributes
	ibPropertyPredefined<>* m_propertyAttributePosted = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateBoolean(ibT("Posted"), _("Posted"), _("Set by the platform while the document is posted - its movements stand in the registers. Written by posting and by undoing it, never by hand.")));

	// ⭐ ONE SERIES FOR SEVERAL KINDS (#622). Named: this document takes the next number of the numerator's series, of
	// the numerator's type, checked against every document that names it; its own periodicity and Number type wait.
	ibPropertyMetaObjectChoice* m_propertyNumerator = ibPropertyObject::CreateProperty<ibPropertyMetaObjectChoice>(m_categoryData, ibT("Numerator"), _("Numerator"), _("The document numerator this document takes its numbers from. Empty (the default): the document numbers on its own. Named: its numbers are the next ones of the numerator's series, shared with every document that names the same numerator, of the numerator's type and length and restarting with the numerator's periodicity - this document's own Number periodicity and Number type are not used while it is set."), g_metaDocumentNumeratorCLSID);

	// Hands the document's Number to the numerator's type, or takes it back — on run and when Numerator changes.
	void RestateNumerator();

	ibPropertyEnum<ibValueEnumNumberPeriodicity>* m_propertyNumberPeriodicity = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumNumberPeriodicity>>(m_categoryData, ibT("NumberPeriodicity"), _("Number periodicity"), _("When the document's numbers start again. Nonperiodical (the default): one series for the life of the document. Year, quarter, month or day: the next number is the next one inside that period of the document's date, and a new period starts again at one. A document saved before this setting existed stays nonperiodical, on the series it already has."), ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical);

	friend class ibValueRecordDataObjectDocument;
	friend class ibMetaData;
};

//********************************************************************************************
//*                                      Object                                              *
//********************************************************************************************

class BACKEND_API ibValueRecordDataObjectDocument : public ibValueRecordDataObjectRecorderRef {
	public:
	ibValueRecordDataObjectDocument(const ibValueMetaObjectDocument* metaObject = nullptr, const ibGuid& guid = ibNullGuid);
	ibValueRecordDataObjectDocument(const ibValueRecordDataObjectDocument& source);
	virtual ~ibValueRecordDataObjectDocument();

	// ibRecorderRegister + m_registerRecords + ClearRecordSet /
	// UpdateRecordSet + WriteObject / DeleteObject / SaveModify
	// scaffold all live on ibValueRecordDataObjectRecorderRef.
	// Document only contributes leaf-specific hook overrides below.

	// Hook overrides for Document-specific posting semantics. See
	// ibValueRecordDataObjectRecorderRef in commonObject.h.
	virtual bool IsPosted() const override;
	virtual void SetPosted(bool posted) override;
	virtual const ibMetaDescription* GetRecordDescription(ibRecorderWrites of) const override;

	// A written document is said by its presentation, which already names its kind ("Shipment 0001 of 02.01.2020"):
	// the family's "Synonym: presentation" read "Shipment: Shipment 0001 of …" on every document's tab.
	virtual ibString GetSourceCaption() const override {
		return IsNewObject() ? ibValueRecordDataObjectRecorderRef::GetSourceCaption() : GetString();
	}

	//****************************************************************************
	//*                              Support methods                             *
	//****************************************************************************

	// Document's own methods (bound in the ctor). Data members come from the base
	// FillDataAttributes / FillDataTables. ThisObject.RegisterRecords is surfaced with the module's names
	// (ibValueModuleDataObject::FillMembers, moduleInfo.h), not by a contributor here.
	void FillMethods(ibMemberTable& helper) const;

	//****************************************************************************
	//*                              Override attribute                          *
	//****************************************************************************

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray) override;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const;
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;

	// ShowFormValue / GetFormValue inherited from base. Document has
	// a single form-id (no folder/item branching) — hook below.
protected:
	virtual ibFormType GetCurrentObjectFormId() const override {
		return ibValueMetaObjectDocument::eFormObject;
	}

	// The series the next number is taken from: the document's date, folded to its periodicity.
	virtual ibNumberSeriesKey NumberSeriesKey() const override;

	// Bound to a numerator that checks: a number another document of the series has in this period is refused,
	// naming that document. Under the series row, so two writers of one series are checked one after the other.
	virtual void RefuseTakenNumber(bool generated) override;

	// The metaobject as the DOCUMENT it is: this object is constructed from one and from nothing else (the ctor
	// takes an ibValueMetaObjectDocument), so the recorder base's pointer is narrowed by construction, not tested.
	const ibValueMetaObjectDocument* GetDocumentMetaObject() const { return static_cast<const ibValueMetaObjectDocument*>(GetMetaObject()); }
public:

	//support actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType);
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm);

	// SetDeletionMark inherited from ibValueRecordDataObjectRecorderRef
	// (un-post then base SetDeletionMark) — common algorithm across
	// recorder-flavour ref-objects.

private:
	friend class ibValue;
};

#endif