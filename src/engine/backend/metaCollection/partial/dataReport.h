#ifndef __REPORT_H__
#define __REPORT_H__

#include "commonObject.h"
#include "backend/system/value/valueDataComposition.h"   // what the object carries for each composer

// ⭐ WHAT A REPORT'S FORM IS OPENED WITH — the report's own, so the report names it; each rides in the form's
// request (ibFormRequest::Set / Get), or in the run's (ibRuntimeRequest), which hands it to the form it opens.
namespace ibReportParameter {

	// Set by whoever opens one with nothing left to ask — a report over a schema (ibOpenReportOver, through its
	// run), the start page — and read by the grid showing it (ibValueGridBox::OnCreated).
	inline constexpr const ibChar* ComposeOnOpen = ibT("ComposeOnOpen");
}

class BACKEND_API ibValueMetaObjectReport : public ibValueMetaObjectRecordDataExt {
	public:

	// Its own menu ids — see the twin in dataTool.h.
	enum
	{
		ID_METATREE_OPEN_MODULE = 19000,
		ID_METATREE_OPEN_MANAGER,
	};

	enum
	{
		eFormReport = 1,
	};

	virtual ibFormTypeList GetFormType() const override {
		ibFormTypeList formList;
		formList.AppendItem(ibT("FormReport"), _("Form report"), eFormReport);
		return formList;
	}

public:

	ibAppMetaId GetDefFormObject() const {
		return m_propertyDefFormObject->GetValueAsInteger();
	}

	void SetDefFormObject(const ibAppMetaId& id) const {
		m_propertyDefFormObject->SetValue(id);
	}

	// ⭐ THE COMPOSERS THIS REPORT DECLARES — its templates of the composer kind. Declaring one is what makes
	// `Report.<Name>` exist; nobody adds an attribute beside it (Max, 2026-08-20: "an attribute you add
	// by hand; this one lives in the object").
	std::vector<ibValueMetaObjectTemplate*> GetComposerArrayObject(
		std::vector<ibValueMetaObjectTemplate*> array = std::vector<ibValueMetaObjectTemplate*>()) const {
		std::vector<ibValueMetaObjectTemplate*> templates;
		FillArrayObjectByFilter<ibValueMetaObjectTemplate>(templates, { g_metaTemplateCLSID });
		for (ibValueMetaObjectTemplate* metaTemplate : templates) {
			if (metaTemplate->GetTemplateDesc().GetType() == ibTemplateType::Composer)
				array.push_back(metaTemplate);
		}
		return array;
	}

	template <typename _T1>
	ibValueMetaObjectTemplate* FindComposerObjectByFilter(const _T1& id) const {
		ibValueMetaObjectTemplate* founded = FindObjectByFilter<ibValueMetaObjectTemplate>(id, { g_metaTemplateCLSID });
		return founded != nullptr && founded->GetTemplateDesc().GetType() == ibTemplateType::Composer ? founded : nullptr;
	}

	// THE DEFAULT COMPOSER — what makes the report a report. The generated form is built from it
	// (a grid over it plus its settings), and the object's Compose command exists BECAUSE it is
	// set: with no default composer there is nothing for the platform to compose, and a button
	// that composes nothing is worse than no button.
	ibAppMetaId GetDefComposer() const { return m_propertyDefComposer->GetValueAsInteger(); }

	void SetDefComposer(const ibAppMetaId& id) const {
		m_propertyDefComposer->SetValue(id);
	}

	// The FIRST composer declared becomes the default one, and removing the default one clears it —
	// the same two hooks a form already has (OnCreateFormObject / OnRemoveMetaForm), so a person
	// never has to know that "default" is a separate property to fill in.
	void OnCreateComposerObject(ibValueMetaObjectTemplate* metaComposer);
	void OnRemoveComposerObject(ibValueMetaObjectTemplate* metaComposer);

	ibValueMetaObjectReport();
	virtual ~ibValueMetaObjectReport();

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

	//create associate value
	virtual ibValueMetaObjectFormBase* GetDefaultFormById(const ibFormType& id) const;

#pragma region _form_builder_h_
	//support form
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const;
#pragma endregion

	//get module object in compose object
	virtual const ibValueMetaObjectModule* GetObjectModule() const { return m_propertyObjectModule->GetMetaObject(); }
	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const { return m_propertyManagerModule->GetMetaObject(); }
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind) const override;

	//prepare menu for item
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items);

	//get command section
	virtual ibInterfaceCommandSection GetCommandSection() const { return ibInterfaceCommandSection::ibInterfaceCommandSection_Report; }

protected:

	//create manager
	virtual ibValuePtr<ibValueManagerDataObject> CreateManagerDataObjectValue() const;

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectExt> CreateObjectExtValue() const;  //create object

	//create object data with meta form
	virtual ibSourcePtr<ibSourceDataObject> CreateSourceObject(const ibCreateRequest& request, const ibFormType& form_id) const;

	//load & save metaData from DB

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	bool FillFormObject(ibPropertyList* prop) {
		for (auto object : GetFormArrayObject()) {
			if (!object->IsAllowed()) continue;
			if (eFormReport == object->GetTypeForm()) {
				prop->AppendItem(
					object->GetName(),
					object->GetAppMetaId(),
					object->GetClassType(),
					object);
			}
		}

		return true;
	}

	ibPropertyInnerModule<ibValueMetaObjectModule>* m_propertyObjectModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectModule>>(m_categoryContext, ibT("ObjectModule"), _("Object module"), _("Code of one report object: its attributes' handlers and procedures - what prepares parameters and runs the composer when the report is built from its form or from code."));
	ibPropertyInnerModule<ibValueMetaObjectManagerModule>* m_propertyManagerModule = ibPropertyObject::CreateProperty<ibPropertyInnerModule<ibValueMetaObjectManagerModule>>(m_categoryContext, ibT("ManagerModule"), _("Manager module"), _("Code of the report kind as a whole rather than of one report object: its exported procedures and functions are called on the manager, as Reports.<Name>.<Function>()."));

	// The default composer is offered from the report's OWN composers — the same shape the default
	// form is chosen with, so the two questions are answered by one kind of control.
	bool FillComposer(ibPropertyList* prop) {
		for (auto object : GetComposerArrayObject()) {
			if (!object->IsAllowed()) continue;
			prop->AppendItem(
				object->GetName(),
				object->GetAppMetaId(),
				object->GetClassType(),
				object);
		}

		return true;
	}

	ibPropertyCategory* m_categoryForm = ibPropertyObject::CreatePropertyCategory(ibT("PresetValues"), _("Preset values"));
	ibPropertyList* m_propertyDefFormObject = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultFormObject"), _("Default Object Form"), _("The form the report opens with. Empty: a generated form with the report's settings and a result area."), &ibValueMetaObjectReport::FillFormObject);
	ibPropertyList* m_propertyDefComposer = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("DefaultComposer"), _("Default composer"), _("Which of the report's composers (its query, fields, groupings and variants) the report builds with when none is named - the one its form shows and Compose uses."), &ibValueMetaObjectReport::FillComposer);

	friend class ibValueRecordDataObjectReport;
	friend class ibMetaData;
};

#define default_meta_id 10 //for reports

class ibValueMetaObjectExternalReport : public ibValueMetaObjectReport {
	public:
	ibValueMetaObjectExternalReport() : ibValueMetaObjectReport() {
		m_metaId = default_meta_id;
	}

	//create from file?
	virtual bool IsExternalCreate() const { return true; }
};

//********************************************************************************************
//*                                      Object                                              *
//********************************************************************************************

class ibValueRecordDataObjectReport : public ibValueRecordDataObjectExt {
	public:

	// ⭐⭐ A REPORT DOES NOT COMPOSE — IT REDIRECTS. Made the main view, it points at the child
	// composition, and THAT has a model of its own (Max, 2026-08-24). So there is no Compose here,
	// no Composing handler and no DoStandardCompose hook: an owner that forwards owns no verb.
	//
	// Nor are the events re-homed here — a report object has no window and no document. Done
	// properly they belong to the BOX, TableBox / GridBox: the control drives the run and owns the
	// sheet it goes into, so that is the only place a "before / after composing" could be caught
	// with anything real in hand. Not built yet, and deliberately not stubbed.
	ibValueRecordDataObjectReport(const ibValueRecordDataObjectReport& source);
	ibValueRecordDataObjectReport(const ibValueMetaObjectReport* metaObject);

	// ⭐ IT KNOWS WHAT IT IS. A report object is built from a report metaobject and can be built
	// from nothing else, so it says so — a caller asking "is this a report?" with a dynamic_cast
	// would be re-deriving what the constructor already guaranteed.
	virtual const ibValueMetaObjectReport* GetMetaObject() const override {
		return static_cast<const ibValueMetaObjectReport*>(ibValueRecordDataObjectExt::GetMetaObject());
	}
public:

	// ShowFormValue / GetFormValue inherited from base. Report has a
	// single form-id.
protected:
	virtual ibFormType GetCurrentObjectFormId() const override {
		return ibValueMetaObjectReport::eFormReport;
	}
public:

	// ⭐ THE OBJECT CARRIES ITS COMPOSITIONS. Each composer the report declares becomes a live
	// composition on the object, seeded from what the metaobject holds — which is the DEFAULT of the
	// user's settings, not a separate author's copy. `Report.<Name>` reaches any of them, and
	// `Report.Composer` the default one (the SAME object, not a second copy: two names, one value,
	// or a filter set through one of them would be invisible through the other).
	// BACKEND_API on the methods, not the class: these two are what the FRONTEND reaches (the
	// gridbox resolves a report object to its default composer), and the class itself carries
	// members no export boundary needs to see.
	BACKEND_API ibValueDataComposition* GetComposition(const ibAppMetaId& id) const;
	BACKEND_API ibValueDataComposition* GetDefaultComposition() const;

	// No command surface of its own — the base already answers "no standard commands" and "nothing
	// to run", and Compose lives on the box, which carries it whenever its source resolves to a
	// composition. A report object resolving to its default composer IS that resolution.

	// WHAT THE OBJECT PUBLISHES — its attributes and tables (the base) plus its COMPOSITIONS by
	// name, and `Composer` for the default one.
	void FillDataComposers(class ibMemberTable& helper) const;

	// …and what a FORM sees of it. The composers are nodes here too, which is what puts a gridbox
	// on the generated form without anybody drawing one (Max, 2026-08-20: "the form is not made —
	// there is a composer, so no form has to be made").
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	// A report's MAIN node is its DEFAULT composer — the one a generated form is built from, and the
	// one whose control speaks for the whole form.
	virtual bool IsMainSourceNode(const ibSourceId& id) const override;

	// The composers' rows — FillDataComposers appended them, so this class reads them; every other row is the base's.
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	// (GetValueByMetaId is NOT overridden: a composition is a FIELD of the object, so the base finds
	//  it where it finds every other one.)
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal) override;

protected:

	// ⭐ WHERE A COMPOSITION IS BORN — the object's own filler, beside the attributes and the tabular
	// sections, into the same store (Max, 2026-08-20: "it is created, initialised, the whole cycle,
	// like a tabular section"). No map of its own: a second store beside m_listObjectValue would be
	// a second lifecycle, and the two would part company at the first re-read.
	virtual void PrepareEmptyObject() override;

	friend class ibValue;
	friend class ibValueMetaObjectReport;
	friend class ibValueModuleRuntimeManagerExternalReport;
};

// External report value object: regular report behaviour + a reference to the external metadata container it works
// in, held at runtime (ibExternalOwnerHelper). Embedded / application reports use the plain ibValueRecordDataObjectReport.
class ibValueRecordDataObjectExternalReport :
	public ibValueRecordDataObjectReport,
	public ibExternalOwnerHelper {
public:
	ibValueRecordDataObjectExternalReport(const ibValueMetaObjectReport* metaObject, std::shared_ptr<ibMetaData> externalMetadata = nullptr)
		: ibValueRecordDataObjectReport(metaObject), ibExternalOwnerHelper(std::move(externalMetadata)) {}
};

#endif
