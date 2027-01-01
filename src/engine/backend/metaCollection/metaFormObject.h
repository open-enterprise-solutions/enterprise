#ifndef _METAFORMOBJECT_H__
#define _METAFORMOBJECT_H__

#include "metaModuleObject.h"

#include "backend/uniqueKey.h"
#include "backend/backend_form.h"   // ibFormPtr — what a form is handed out by

#include <functional>

#define defaultFormType ibNOT_FOUND
#define formDefaultName ibT("Form")

// -----------------------------------------------------------------------
// ibBackendCommandItem
// -----------------------------------------------------------------------

class BACKEND_API ibBackendCommandItem {
public:

	virtual ~ibBackendCommandItem() {}

	// May the person open it - each kind by the right of its own: a catalog's reading, a form's or a command's use. What
	// may not be opened is not offered either (ibValueMetaObjectSection).
	virtual bool AccessRight_Show() const { return true; }

	// THE single execution entry (nav sites call it directly): show a form OR run the command's own code. Each
	// metaobject PREDEFINES its behaviour by OVERRIDING this — a form/data metaobject uses the default below (opens
	// its form via GetFormByCommandType); a command OVERRIDES Execute to run its runtime handler instead. srcForm /
	// commandParameter are the context an override may use (the default form path ignores them), so a bare
	// Execute(cmdType) is the common call.
	// CONST — the metaobject is CONST (found through a const application); execution does NOT mutate it: it opens a form
	// (a fresh form value) or, for a command, runs its handler in its module, which the session's module manager holds.
	// So a const command / object, resolved from the FORM's own const application, runs — no activeMetaData, no
	// const_cast.
	virtual bool Execute(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default,
	                     ibBackendValueForm* srcForm = nullptr, ibValue* commandParameter = nullptr) const;

	//get default form (the default Execute opens it; a command overrides Execute and returns nullptr here), opened with `request`
	virtual ibFormPtr<ibBackendValueForm> GetFormByCommandType(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default,
	                     const ibFormRequest& request = ibFormRequest()) const = 0;
};

// -----------------------------------------------------------------------
// ibValueMetaObjectFormBase
// -----------------------------------------------------------------------

class BACKEND_API ibSourceDataObject;

class BACKEND_API ibValueMetaObjectFormBase : public ibValueMetaObjectModuleBase {
	public:
private:


public:

#pragma region access_generic
	virtual bool AccessRight_Show() const { return true; }
	virtual bool AccessRight_Modify() const { return true; }
#pragma endregion

	ibValueMetaObjectFormBase(const ibString& strName = ibEmptyString, const ibString& synonym = ibEmptyString, const ibString& comment = ibEmptyString);

	bool LoadFormData(ibBackendValueForm* value) const;
	bool SaveFormData(ibBackendValueForm* value);

#pragma region _form_creator_h_

	// ⭐⭐ WHERE THE OPENING PARAMETERS ARE FIXED ONTO THE FORM. This is the one place a form object is
	// actually made, so it is the direct road for them: whatever the caller asked this opening for is
	// stamped on the form here, and the form's own module reads it afterwards (Max, 2026-09-23: "a
	// direct road to fixing the opening parameters"; "the front can pass parameters to the server which
	// then reach the form being opened, and it can read them there").
	//
	// The request is FIRST, as it is on the generic builder that calls this — one function name, one
	// place for the same argument.
	// 🛑 EVERY FORM IS MADE HERE, so what holds for each of them - the one open already under its key, its module, its event -
	// stands in this function and never before a call of it.
	static ibFormPtr<ibBackendValueForm> CreateAndBuildForm(const ibFormRequest& request, const ibValueMetaObjectFormBase* creator, const ibFormType& form_id,
		ibBackendControlFrame* ownerControl = nullptr,
		ibSourceDataObject* srcObject = nullptr);

	// …and the same without naming the KIND of form, which the creator already knows. Not an overload
	// "without the request" — every one of these takes it; this one only spares the caller a fact it
	// would have to read off the creator to repeat back.
	static ibFormPtr<ibBackendValueForm> CreateAndBuildForm(const ibFormRequest& request, const ibValueMetaObjectFormBase* creator,
		ibBackendControlFrame* ownerControl = nullptr,
		ibSourceDataObject* srcObject = nullptr);

#pragma endregion

#pragma region _form_builder_h_
	// MY form value, bound to whatever source my kind implies — the one verb, answered by each
	// kind for itself: a shared form stands alone, an object form asks the object that owns it.
	// A caller never asks "which kind are you" and then casts to say it; the access right is
	// answered by the same call.
	//
	// What it is opened with is the request, as every form getter takes it. Its `m_formGuid` is the form's
	// IDENTITY: empty lets it fall back to the source (the ordinary open), a supplied one gives this instance an
	// identity of its own — what an element placed on the start page needs, since it may sit there beside a twin.
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(),
		ibBackendControlFrame* ownerControl = nullptr) const = 0;
#pragma endregion

	//set module code — see the two implementations below: a form's cell holds this text AND the
	//form data, so the write names which half is meant
	virtual ibString GetModuleText() const = 0;

	//set form data 
	virtual void SetFormData(const ibMemoryBuffer& formData) const = 0;   // const: only mutates *m_propertyForm, not `this`
	virtual ibMemoryBuffer GetFormData() const = 0;
	// Nothing laid out yet: a new form, built from its kind when it is opened.
	bool IsEmptyForm() const { return GetFormData().IsEmpty(); }

	// copy form data — the LIVE form's control tree AS a transparent node (Child), not a
	// blob: pull the live form, save it to a node directly (no base64 round-trip).
	ibDataValue CopyFormData() const;
	bool PasteFormData();

	// node <-> runtime-blob shim: the form blob already IS the binary-provider
	// node format, so the adapter is ONE provider round-trip. This lets the runtime stay
	// blob-based (SaveForm / LoadForm, the property cell, the prop-grid variant) while the
	// metadata serializes a transparent node tree — no base64 lump on disk / in JSON.
	static ibDataValue   FormBlobToNode(const ibMemoryBuffer& blob);
	static ibMemoryBuffer FormNodeToBlob(const ibDataValue& formNode);

	/**
	* Get type form
	*/
	virtual ibFormType GetTypeForm() const = 0;

	// Its own events; the form adds what reaches it from its main attribute (ibValueForm::GetStandartProcedures).
	virtual void GetStandartProcedures(ibStandartProcedureList& list, ibStandartProcedureKind kind = ibStandartProcedureKind::Object) const override;

	//prepare menu for item
	virtual bool CollectContextMenu(std::vector<ibMetaMenuItem>& items);
};

// -----------------------------------------------------------------------
// ibDeferredForm — lazy form-construction marker stored in the compile-value cache.
// -----------------------------------------------------------------------
// Eager form-build at OnAfterRunMetaObject time would assert on a null mm (the form's compile module must parent to
// the session root, which isn't compiled yet). The cache registers this descriptor instead and materializes the form
// on first FindCompileModule lookup. Lives HERE (not metaData.h): the form type is complete, so the constructor reads
// IsPasteMode inline — recording whether the form is being pasted right now, while the mark is still live.

class BACKEND_API ibValueMetaObjectGenericData;

class BACKEND_API ibDeferredForm {
public:
	// `build` = how THIS form materialises its runtime value. Both form kinds are DEFERRED (the build only
	// runs on first FindCompileModule, AFTER the whole application has run and every metaobject is registered) so
	// a form can safely resolve its attribute types / source hops against objects that register later in the
	// pass. The two kinds differ only in the entry: an OBJECT form goes through its owning GenericData (which
	// binds the source object), a SHARED form builds standalone — both land on CreateAndBuildForm underneath.
	// The form ptr is kept for the paste re-home: Construct reads its LIVE paste mark at build time.
	ibDeferredForm(ibValueMetaObjectFormBase* form, std::function<ibFormPtr<ibBackendValueForm>()> build) noexcept
		: m_form(form), m_build(std::move(build)) {}

	// Runs `build()` and answers with the form as a value — what the compile cache keeps (out-of-line). If the
	// form's metaobject is marked as a paste at build time, the built controls re-home (PasteNode) and the stored
	// blob is normalized to raw. The paste completion (ibValueMetaObject::PasteObject) forces this build while the
	// mark is still live, so there is no captured flag — the live mark is the signal.
	ibValue Construct() const;

	ibValueMetaObjectFormBase* Form() const { return m_form; }

private:
	ibValueMetaObjectFormBase*           m_form;
	std::function<ibFormPtr<ibBackendValueForm>()> m_build;
};

// -----------------------------------------------------------------------
// ibValueMetaObjectForm
// -----------------------------------------------------------------------

class BACKEND_API ibValueMetaObjectForm : public ibValueMetaObjectFormBase {
	public:

#pragma region access_generic
	// AN OBJECT'S FORM IS SHOWN WHEN ITS OBJECT IS — the right is the owner's (a catalog's Read, a data tool's Use),
	// asked of it here, so whoever asks a form before opening it (the start page) gets the answer the opening gets.
	// It answered true, and the refusal came only from opening: a page of desks showed a person every desk their
	// roles deny as «Form is not available», with an access error each (2026-12-17). Body out-of-line: the owner's
	// type must be complete.
	virtual bool AccessRight_Show() const override;
#pragma endregion

public:

	ibValueMetaObjectForm(const ibString& strName = ibEmptyString, const ibString& synonym = ibEmptyString, const ibString& comment = ibEmptyString);

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	/**
	* Property events
	*/
	virtual void OnPropertyCreated(ibProperty* property);
	virtual void OnPropertySelected(ibProperty* property);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//get property
	virtual ibProperty* GetModuleProperty() const { return m_propertyForm; }

	//set module code — the typed setter, because this cell also holds the form data
	virtual void SetModuleText(const ibString& moduleText) override {
		m_propertyForm->SetValue(moduleText); InvalidateBuiltFromText();
	}
	virtual ibString GetModuleText() const { return m_propertyForm->GetValueAsString(); }

	//set form data 
	virtual void SetFormData(const ibMemoryBuffer& formData) const { m_propertyForm->SetValue(formData); }
	virtual ibMemoryBuffer GetFormData() const { return m_propertyForm->GetValueAsMemoryBuffer(); }

	/**
	* Get type form
	*/
	virtual ibFormType GetTypeForm() const {
		return static_cast<ibFormType>(m_properyFormType->GetValueAsInteger());   // a kind: the list holds ibFormType values
	}

#pragma region _form_builder_h_
	// An object form belongs to a business object, and THAT object knows which source my kind
	// implies — a list form gets the list, an object form a NEW object. Body out-of-line: the
	// owner's type must be complete.
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(),
		ibBackendControlFrame* ownerControl = nullptr) const override;
#pragma endregion

protected:

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	bool FillGenericFormType(ibPropertyList* prop);
	bool FillFormType(ibPropertyList* prop) {
		prop->AppendItem(formDefaultName, defaultFormType, GetClassType());
		return FillGenericFormType(prop);
	}

	ibPropertyForm* m_propertyForm = ibPropertyObject::CreateProperty<ibPropertyForm>(m_categoryContext, ibT("FormData"), _("Form"),
		_("The form itself: its layout (controls, attributes, commands) and its module code, kept together in one cell. Edited in the form designer; the code runs on the client with the form open."));
	ibPropertyCategory* m_categoryForm = ibPropertyObject::CreatePropertyCategory(ibT("Form"), _("Form"));
	ibPropertyList* m_properyFormType = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryForm, ibT("FormType"), _("Type"),
		_("Which role the form plays for its owner (object form, list form, choice form, folder form and so on). The type decides what data source the form gets when opened - a list form gets the list, an object form an object - and which default-form slot of the owner it can fill."),
		&ibValueMetaObjectForm::FillFormType);
};

// -----------------------------------------------------------------------
// ibValueMetaObjectSharedForm
// -----------------------------------------------------------------------

class BACKEND_API ibValueMetaObjectSharedForm :
	public ibValueMetaObjectFormBase, public ibBackendCommandItem {
	public:

	// A shared form can be checked into a section — it opens from the navigation panel.
	// (A form belonging to an object cannot: it is reached through that object.)
	virtual bool IsInterfaceAllowed() const override { return true; }

#pragma region access_generic
	virtual bool AccessRight_Show() const { return AccessRight_Use(); }
	virtual bool AccessRight_Modify() const { return AccessRight_Use(); }
#pragma endregion

#pragma region access
	bool AccessRight_Use() const { return IsFullAccess() || AccessRight(m_roleUse); }
#pragma endregion

	ibValueMetaObjectSharedForm(const ibString& strName = ibEmptyString, const ibString& synonym = ibEmptyString, const ibString& comment = ibEmptyString);

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//get property
	virtual ibProperty* GetModuleProperty() const { return m_propertyForm; }

	//set module code — the typed setter, because this cell also holds the form data
	virtual void SetModuleText(const ibString& moduleText) override {
		m_propertyForm->SetValue(moduleText); InvalidateBuiltFromText();
	}
	virtual ibString GetModuleText() const { return m_propertyForm->GetValueAsString(); }

	//set form data 
	virtual void SetFormData(const ibMemoryBuffer& formData) const { m_propertyForm->SetValue(formData); }
	virtual ibMemoryBuffer GetFormData() const { return m_propertyForm->GetValueAsMemoryBuffer(); }

	/**
	* Get type form
	*/
	virtual ibFormType GetTypeForm() const { return defaultFormType; }

#pragma region _form_builder_h_
	//support form
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(),
		ibBackendControlFrame* ownerControl = nullptr) const override;
#pragma endregion

protected:

	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	//get default form
	virtual ibFormPtr<ibBackendValueForm> GetFormByCommandType(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default,
		const ibFormRequest& request = ibFormRequest()) const {

		if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_Default)
			return GetObjectForm(request);

		return GetObjectForm(request);
	}

private:

	ibPropertyForm* m_propertyForm = ibPropertyObject::CreateProperty<ibPropertyForm>(m_categoryContext, ibT("FormData"), _("Form"),
		_("The shared form itself: its layout (controls, attributes, commands) and its module code, kept together in one cell. A shared form belongs to no object; it is opened by name or from a section of the navigation panel."));

#pragma region role
	ibRole* m_roleUse = ibValueMetaObject::CreateRole(ibT("Use"), ibGETTEXT_IN_CONTEXT("access right", "Use"));
#pragma endregion
};

#endif 