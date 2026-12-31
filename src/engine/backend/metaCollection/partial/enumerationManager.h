#ifndef _ENUMERATION_MANAGER_H__
#define _ENUMERATION_MANAGER_H__

#include "enumeration.h"
#include "commonObjectManager.h"

class ibValueManagerDataObjectEnumeration :
	public ibValueManagerDataObject {
	public:

	ibValueManagerDataObjectEnumeration(const ibValueMetaObjectEnumeration* metaObject = nullptr) : m_metaObject(metaObject) {
		m_members.Bind(this, &ibValueManagerDataObjectEnumeration::FillManagerMethods);
	}
	virtual ~ibValueManagerDataObjectEnumeration() {}

	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const;
	virtual const ibValueMetaObjectEnumeration* GetMetaObject() const { return m_metaObject; }

	// The empty reference of this enumeration. Catalog and document managers
	// already answer this; an enumeration value is a reference too.
	ibValueReferenceDataObject* EmptyRef() const;

	void FillManagerMethods(ibMemberTable& helper) const;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;        //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);                   //attribute value

	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override;              //its values, in their order

protected:
	const ibValueMetaObjectEnumeration* m_metaObject;
private:
};

#endif 