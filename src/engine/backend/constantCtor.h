#ifndef __CONST_CTOR_H__
#define __CONST_CTOR_H__

#include "objCtor.h"

//const-object class
class ibCtorMetaValueTypeConstantObject :
	public ibCtorMetaValueType {
public:

	ibCtorMetaValueTypeConstantObject(ibValueMetaObjectStoredValue* recordRef) : ibCtorMetaValueType(), m_metaObject(recordRef) {
		m_classType = object_to_clsid(m_metaObject->GetAppMetaId(), clsid_metaclass(m_metaObject->GetClassType()));
	}

	ibString GetClassName() const {
		return m_metaObject->GetClassName() + prefixObject +
			m_metaObject->GetName();
	}

	virtual ibClassId GetClassType() const { return m_classType; }
	virtual ibValue CreateObject() const;
	virtual const ibValueMetaObject* GetMetaObject() const { return m_metaObject; }
	virtual ibCtorObjectMetaType GetMetaTypeCtor() const { return ibCtorObjectMetaType::ibCtorObjectMetaType_Object; }
	// A constant's write raises BeforeWrite / OnWrite in its own module — what an event handler of it offers.
	virtual const ibValueMetaObjectModuleBase* GetEventModule() const override { return m_metaObject->GetObjectModule(); }

protected:
	ibClassId m_classType;
	ibValueMetaObjectStoredValue* m_metaObject;
};

#define registerConstObject()\
	m_metaData->RegisterCtor(new ibCtorMetaValueTypeConstantObject(this))
#define unregisterConstObject()\
	m_metaData->UnRegisterCtor(object_to_clsid(GetAppMetaId(), clsid_metaclass(GetClassType())))

//const-manager class 
class ibCtorMetaValueTypeConstantManager :
	public ibCtorMetaValueType {
public:

	ibCtorMetaValueTypeConstantManager(class ibValueMetaObjectStoredValue* recordRef) : ibCtorMetaValueType(), m_metaObject(recordRef) {
		m_classType = manager_to_clsid(m_metaObject->GetAppMetaId(), clsid_metaclass(m_metaObject->GetClassType()));
	}

	virtual ibString GetClassName() const {
		return m_metaObject->GetClassName() + prefixManager + m_metaObject->GetName();
	}

	virtual ibClassId GetClassType() const { return m_classType; }
	virtual ibValue CreateObject() const;
	virtual const ibValueMetaObject* GetMetaObject() const { return m_metaObject; }
	virtual ibCtorObjectMetaType GetMetaTypeCtor() const { return ibCtorObjectMetaType::ibCtorObjectMetaType_Manager; }

protected:
	ibClassId m_classType;
	ibValueMetaObjectStoredValue* m_metaObject;
};

#define registerConstManager()\
	m_metaData->RegisterCtor(new ibCtorMetaValueTypeConstantManager(this))
#define unregisterConstManager()\
	m_metaData->UnRegisterCtor(manager_to_clsid(GetAppMetaId(), clsid_metaclass(GetClassType())))

#endif 