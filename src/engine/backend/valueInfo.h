#ifndef __VALUE_INFO_H__
#define __VALUE_INFO_H__

#include "backend/uniqueKey.h"
#include "backend/compiler/value.h"

#include <variant>

//reference data — the _RRRef storage key is a PURE 16-byte object guid: identity only, NO type. The type
//lives in the SEPARATE _RTRef (clsid) column beside it (query/columnLayout.cpp) and, at runtime, in the
//reference's metaObject. So an empty reference is simply an all-zero guid — no special-casing, full 128-bit
//uniqueness, and a retype touches only _RTRef, never this blob. (Earlier this baked the metaId into Data1,
//which duplicated _RTRef and made an unset key look non-empty; that stamping is gone.) sizeof == 16.
struct ibReference {

	ibReference(const ibGuidImpl& guid) : m_guid(guid) {}

	ibGuidImpl m_guid;   // pure object identity; the type is read from the _RTRef column, not from here
};

// ⭐ THE WIDTH OF EVERY _RRRef COLUMN IS THIS SIZE (reference_size_t): a member added here widens every table made after
// it and leaves the ones made before, their keys never matched again (2026-08-07: 20 → 16 went so, silently).
static_assert(sizeof(ibReference) == 16, "an _RRRef column is 16 bytes in every base: a change is a format step");

///////////////////

// The data of an object — its fields by id, its key, its tabular sections — as a value: a record object, a
// reference and a selector's row are each one, and a tabular section holds the one it is part of (#645).
class BACKEND_API ibValueDataObject : public ibValue {
public:

	ibValueDataObject(const ibGuid& objGuid = ibNullGuid, bool newObject = true,
		ibValueTypes type = ibValueTypes::TYPE_VALUE, bool readOnly = false) :
		ibValue(type, readOnly), m_newObject(newObject), m_objGuid(objGuid) {}

	// Not copyable: the sections are this object's alone (ibValueHoldPtr is move-only). Said out loud
	// because the class is exported, and MSVC defines every implicit member of an exported class — the
	// copy it would define copies the table of holds and does not compile. Nothing copies one: a derived
	// copy (ibValueRecordDataObject's) builds a fresh base, a new object with sections of its own.
	ibValueDataObject(const ibValueDataObject&) = delete;
	ibValueDataObject& operator = (const ibValueDataObject&) = delete;

	// THE ONE DOOR to what the object holds by id — a field or a tabular section alike; the caller never asks
	// which. Get hands a section out counted (holding it holds this object), NULL for a section this kind does
	// not use; false when nothing is held by the id. Set writes a field and refuses a section: its rows are
	// written, it is not assigned.
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const;

	//get unique identifier — the key as it lies; its raw guid is GetGuid().GetGuid()
	virtual const ibUniqueKey& GetGuid() const { return m_objGuid; }

	//is new object?
	virtual bool IsNewObject() const { return m_newObject; }

	// A load writes as it is given (DataExchange.Load, ibValueDataExchange) — what the object and its parts ask before
	// they check, number or post what they write. Only an object that is written has one.
	virtual bool IsDataExchange() const { return false; }

	//get metaData from object 
	virtual const class ibValueMetaObjectGenericData* GetMetaObject() const = 0;

	//set modify 
	virtual void Modify(bool mod) {}

protected:

	// THE PROJECTION IN MEMORY — what the object itself lays down by id, past the door: a field's value (any
	// reference among them; NULL for a section this kind does not use)…
	void SetObjectValue(const ibAppMetaId& id, const ibValue& value);
	// …or a value it OWNS (ibValueHoldingOwner — a tabular section), held as its own: the hold counts
	// that value alone, never this object, which would hold itself. The one that stood there is let go (whoever
	// else holds it keeps it, and this object with it).
	template <class Base>
	void SetObjectValue(const ibAppMetaId& id, ibValueHoldingOwner<Base>* value) {
		m_listObjectValue.insert_or_assign(id, ibValueHoldPtr<ibValue>(value));
	}
	
	// What lies by the id, as it lies — a field or an owned value alike, not counted; empty when nothing does.
	const ibValue& GetObjectValue(const ibAppMetaId& id) const;

	// Everything held let go — before the object is filled again (prepared, read, copied, a selector's next row).
	void ClearAll();

	bool m_newObject;
	ibUniqueKey m_objGuid;

private:

	// ONE table by id: a field as its value, an owned value by the owner's hold (ibValueHoldPtr, value_holding_owner.h).
	ibRowValues<ibAppMetaId, std::variant<ibValue, ibValueHoldPtr<ibValue>>> m_listObjectValue;
};

// …AND ONE WITH A TABLE OF NAMES OF ITS OWN — a record object: its module's exports are among them, and those are the
// object's; a selection of records. A reference answers by its metaobject's.
class BACKEND_API ibValueDataObjectDynamicMembers : public ibValueDataObject {
public:
	using ibValueDataObject::ibValueDataObject;
protected:
	mutable ibMemberTable m_members;
	virtual ibMemberTable* DoGetPMethods() const override { return &m_members; }
};

#define reference_size_t int(sizeof(ibReference))

#endif