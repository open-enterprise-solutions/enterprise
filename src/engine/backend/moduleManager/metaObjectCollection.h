#ifndef __META_OBJECT_COLLECTION_H__
#define __META_OBJECT_COLLECTION_H__

#include "backend/compiler/value.h"

class ibMetaData;
class ibValueMetaObject;

void ibValueMetaObjectCollection_BindNames(ibValue::ibMemberTable& helper, const ibValue* ctx);

// ⭐ THE METAOBJECTS OF ONE KIND, BY NAME (Max, 2026-11-04) — the one road three namespaces took each on its own: the
// managers of the global context (`Catalogs.Goods`), the metadata (`Metadata.Catalogs.Goods`) and the data sources
// (`Data.Catalogs.Goods`). Each was a Structure filled on every read, name -> what it hands out, and they differed in
// nothing but what it handed out.
//
// So the collection holds the METAOBJECTS, and hands out the objects themselves: `Metadata.Catalogs`, and what one of them consists
// of - a catalog's Attributes, a register's Dimensions; whoever hands the list out names its objects. An heir hands out something
// made of one (ElementValue) - its manager, its data source - when it is asked for, so `Catalogs.Goods` makes one manager, not one
// for every catalog of the application; and which objects of the kind are among its own it answers as it fills itself.
//
// A name is read after a dot or in brackets, and it is a NAME: case does not matter (`Catalogs.goods`). Two objects may
// share one while an application is being edited (it is refused only when saved): the first answers it. Get and [ ]
// take a position as well; Count counts; For Each hands out the elements, not name-and-element pairs. Find answers a name
// nothing has with Undefined, where Get and [ ] refuse it.
class BACKEND_API ibValueMetaObjectCollection
	: public ibValueCollection<ibValueMetaObject*, &ibValueMetaObjectCollection_BindNames> {
public:

	explicit ibValueMetaObjectCollection(ibMetaData* metaData = nullptr);
	template <typename T>
	ibValueMetaObjectCollection(const std::vector<T*>& objects, ibMetaData* metaData) : ibValueMetaObjectCollection(metaData) {
		m_listValue.assign(objects.begin(), objects.end());
	}

	// After the collection's own (FillCollection) - the binder appends them in this order.
	enum {
		enFind = enCollectionFuncs,
	};

	// The names, straight off the objects — the member table carries only the methods.
	virtual long FindProp(const ibString& strPropName) const override;
	virtual long GetNProps() const override { return (long)m_listValue.size(); }
	virtual const ibString& GetPropName(const long lPropNum) const override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	virtual bool IsPropReadable(const long lPropNum) const override { return lPropNum >= 0 && lPropNum < GetNProps(); }
	virtual bool IsPropWritable(const long /*lPropNum*/) const override { return false; }

	// [name] as the dot reads; [position] as every collection does.
	virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

protected:

	virtual ibValue ElementValue(ibValueMetaObject* const& object) const override;

	ibMetaData* m_metaData;
};

#endif
