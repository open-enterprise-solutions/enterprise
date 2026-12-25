#ifndef __COMMON_OBJECT_MANAGER_H__
#define __COMMON_OBJECT_MANAGER_H__

// THE MANAGERS' OWN LAYERS — `Catalogs.<Name>`, `InformationRegisters.<Name>`: what every manager answers alike, and what
// each family of them does (the hierarchy's, the recorder's, the register's). A metatype's manager is beside its metatype
// (catalogManager.h). Apart from commonObject.h, which the whole engine includes: a verb added here is built with the
// managers and nothing else. The bodies: commonObjectManager.cpp, the reads - commonObjectManagerQuery.cpp.

#include "commonObject.h"

class BACKEND_API ibValueManagerObject : public ibValueDynamicMembers {
	public:

	ibValueManagerObject() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true) {}
	virtual ~ibValueManagerObject() {}

	// NOT transferable across sessions — declared once here, so every manager
	// (catalog, document, information / accumulation / accounting register)
	// inherits it.
	//
	// A manager looks like a stateless door onto a metaobject, and that is the
	// trap: it is bound to the SESSION's runtime. Its methods run in the manager
	// module compiled for that session (CompileRoot builds one per session), and
	// what it reads it reads through that session's connection and its RLS policy.
	// Handed to a job, it would either run one session's bytecode on another's
	// interpreter or read under rights that are not the job's.
	//
	// The job resolves its own manager by name on its own side — that costs
	// nothing and gets the right runtime, the right connection and the right
	// rights in one step.
	virtual bool IsTransferable() const override { return false; }

	virtual const ibValueMetaObject* GetMetaObject() const = 0;
};

class BACKEND_API ibValueManagerDataObject : public ibValueManagerObject {
	public:

	// Helper + NVI DoGetPMethods come from ibValueDynamicMembers. The base fills its own — the
	// manager module's methods (FillMembers) — and each subclass binds its own verbs. The order is the
	// base's: it binds first, and a subclass switches on the rows its own binder appended (GetMethodData with its
	// filler).
	ibValueManagerDataObject() : ibValueManagerObject() {
		m_members.Bind(this, &ibValueManagerDataObject::FillMembers);
	}
	virtual ~ibValueManagerDataObject() {}

	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const = 0;
	virtual const ibValueMetaObjectGenericData*  GetMetaObject()    const = 0;

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);//method call
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call
	virtual bool GetParamDefValue(const long lMethodNum, const long lParamNum, ibValue& pvarParamDefValue) const override;

	// Scoped — a non-public method of the manager module: asked of the module, as a call is.
	virtual bool IsMethodScoped(const long lMethodNum) const override;

	//Get ref class
	virtual ibClassId GetClassType() const;

	virtual ibString GetClassName() const;
	virtual ibString GetString() const;

	void FillMembers(ibMemberTable& helper) const;
};

class BACKEND_API ibValueManagerDataObjectPredefined : public ibValueManagerDataObject {
	public:

	ibValueManagerDataObjectPredefined() { m_members.Bind(this, &ibValueManagerDataObjectPredefined::FillPredefined); }

	virtual const ibValueMetaObjectRecordDataHierarchyMutableRef* GetMetaObject() const = 0;

	// THE FIRST ITEM WITH THIS CODE / DESCRIPTION, as a reference — empty when none has it. A description may
	// be asked for not exactly (`exact` False): then it is the first item whose description BEGINS with it.
	// `exact` arrives as the script's VALUE and is read once, in the body — not given (Undefined) is exact.
	// Here once, for every manager whose items have both (catalog, the three charts, the parameterized
	// job): each of them carried its own copy, and every copy handed back freed memory (see the body).
	// A VALUE, not a pointer — the reference found is held by the value that carries it out.
	ibValue FindByCode(const ibValue& code) const;
	ibValue FindByDescription(const ibValue& description, const ibValue& exact) const;
	// …and by ANY of its attributes, named: the first item whose `name` holds `value`, exactly — under `parent` and of
	// `owner`, each when given (refused where the items have none). A name the items do not have, or a string of no
	// length, is refused.
	ibValue FindByAttribute(const ibValue& name, const ibValue& value, const ibValue& parent, const ibValue& owner) const;
	// THE ITEMS UNDER `parent`, OF `owner`, WITH THE FIELDS OF `filter` — a selection; each argument narrows it when
	// given (Undefined narrows nothing), and one the items cannot be selected by is refused. Here once, for every
	// manager whose items are a hierarchy (the catalog, the charts, the job).
	ibValue Select(const ibValue& parent, const ibValue& owner, const ibValue& filter) const;

	void FillPredefined(ibMemberTable& helper) const;    // predefined-value props (composes onto FillMembers)

	// `const ibValue&`, matching the base. Declared as a plain `ibValue&` this did not
	// override ibValue::SetPropVal at all — it HID it, so a virtual call through the base
	// (value.cpp: m_pRef->SetPropVal) never reached this class. It stayed harmless only
	// because predefined properties register as read-only (AppendProp(..., true, false)),
	// so nothing ever tried to write one. `override` is what keeps the two in step.
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;   //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;        //attribute value
};

// THE MANAGER OF A RECORDER — a document's: what every manager of the family answers alike, as the one above is the
// hierarchy's. Its items have no parent and no owner, so its search by an attribute is by the attribute alone.
class BACKEND_API ibValueManagerDataObjectRecorder : public ibValueManagerDataObject {
	public:

	virtual const ibValueMetaObjectRecordDataRecorderRef* GetMetaObject() const = 0;

	// THE FIRST DOCUMENT WHOSE ATTRIBUTE `name` HOLDS `value`, exactly — the empty reference when none does. A name the
	// documents do not have, or a string of no length, is refused.
	ibValue FindByAttribute(const ibValue& name, const ibValue& value) const;
	// THE DOCUMENTS DATED FROM `from` TO `to`, both included, WITH THE FIELDS OF `filter` — a selection; each argument
	// narrows it when given.
	ibValue Select(const ibValue& from, const ibValue& to, const ibValue& filter) const;
};

// THE MANAGER OF A REGISTER — of the four and of the sequence, a register's heir: what every one of them answers alike.
class BACKEND_API ibValueManagerDataObjectRegister : public ibValueManagerDataObject {
	public:

	virtual const ibValueMetaObjectRegisterData* GetMetaObject() const = 0;

	// THE RECORDS FROM `from` TO `to`, both included, WITH THE FIELDS OF `filter` — a selection; each argument narrows it
	// when given. `period` is the attribute the register dates its records by: a bound given where it has none (an
	// information register of no periodicity) is refused.
	ibValue Select(const ibValueMetaObjectAttributeBase* period, const ibValue& from, const ibValue& to, const ibValue& filter) const;
};

#endif
