#ifndef _MANAGER_CATALOG_H__
#define _MANAGER_CATALOG_H__

#include "catalog.h"
#include "commonObjectManager.h"

class ibValueManagerDataObjectCatalog :
	public ibValueManagerDataObjectPredefined {
	public:

	ibValueReferenceDataObject* EmptyRef() const;

	ibValueManagerDataObjectCatalog(const ibValueMetaObjectCatalog* metaObject = nullptr) : m_metaObject(metaObject) {
		m_members.Bind(this, &ibValueManagerDataObjectCatalog::FillManagerMethods);
	}
	virtual ~ibValueManagerDataObjectCatalog() {}

	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const;
	virtual const ibValueMetaObjectCatalog* GetMetaObject() const { return m_metaObject; }

	void FillManagerMethods(ibMemberTable& helper) const;  // composes onto FillMembers + FillPredefined
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call

protected:
	const ibValueMetaObjectCatalog* m_metaObject;
private:
};

#endif 