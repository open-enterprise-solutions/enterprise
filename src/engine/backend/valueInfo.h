#ifndef __VALUE_INFO_H__
#define __VALUE_INFO_H__

#include "backend/uniqueKey.h"
#include "backend/compiler/value.h"

#include <variant>

//reference data — the _RRRef storage key is a PURE 16-byte object guid: identity only, NO type. The type
//lives in the SEPARATE _RTRef (clsid) column beside it (query/columnLayout.cpp) and, at runtime, in the
//reference's metaObject. So an empty reference is simply an all-zero guid — no special-casing, full 128-bit
//uniqueness, and a retype touches only _RTRef, never this blob. (Earlier this baked the metaID into Data1,
//which duplicated _RTRef and made an unset key look non-empty; that stamping is gone.) sizeof == 16.
struct ibReference {

	ibReference(const ibGuidImpl& guid) : m_guid(guid) {}

	ibGuidImpl m_guid;   // pure object identity; the type is read from the _RTRef column, not from here
};

///////////////////

// The data of an object — its fields by id, its key, its tabular sections — as a value: a record object, a
// reference and a selector's row are each one, and a tabular section holds the one it is part of (#645).
class BACKEND_API ibValueDataObject : public ibValueDynamicMembers {
public:

	ibValueDataObject(const ibGuid& objGuid = ibNullGuid, bool newObject = true,
		ibValueTypes type = ibValueTypes::TYPE_VALUE, bool readOnly = false) :
		ibValueDynamicMembers(type, readOnly), m_newObject(newObject), m_objGuid(objGuid) {}

	// Not copyable: the sections are this object's alone (ibOwnedHold is move-only). Said out loud
	// because the class is exported, and MSVC defines every implicit member of an exported class — the
	// copy it would define copies the table of holds and does not compile. Nothing copies one: a derived
	// copy (ibValueRecordDataObject's) builds a fresh base, a new object with sections of its own.
	ibValueDataObject(const ibValueDataObject&) = delete;
	ibValueDataObject& operator = (const ibValueDataObject&) = delete;

	// THE ONE DOOR to what the object holds by id — a field or a tabular section alike; the caller never asks
	// which. Get hands a section out counted (holding it holds this object), NULL for a section this kind does
	// not use; false when nothing is held by the id. Set writes a field and refuses a section: its rows are
	// written, it is not assigned.
	virtual bool SetValueByMetaID(const ibMetaID& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaID(const ibMetaID& id, ibValue& pvarMetaVal) const;

	//get unique identifier — the key as it lies; its raw guid is GetGuid().GetGuid()
	virtual const ibUniqueKey& GetGuid() const { return m_objGuid; }

	//is new object?
	virtual bool IsNewObject() const { return m_newObject; }

	//get metaData from object 
	virtual const class ibValueMetaObjectGenericData* GetMetaObject() const = 0;

	//set modify 
	virtual void Modify(bool mod) {}

protected:

	// ------------------------------------------------------------------------
	// ibOwnedHold<T>: the OWNER's hold on a value it owns — an ibValuePtr that counts that value alone, through
	// the qualified ibValue::IncrRef / DecrRef, which are not ibValueHoldingOwner's overrides
	// (value_holding_owner.h), so the owner never counts itself. Being an ibValue, it is read as one
	// (GetObjectValue below): a copy taken from it is an ordinary counted value, and holds the owner. Move-only:
	// a value has one owner. Its own assignments are the ones below, so the pointer's, which count through the
	// overrides, are not reached.
	// ------------------------------------------------------------------------
	template <class T>
	class ibOwnedHold : public ibValuePtr<T> {
	public:

		ibOwnedHold() = default;
		explicit ibOwnedHold(T* owned) {
			if (owned != nullptr) {
				this->m_typeClass = ibValueTypes::TYPE_REFFER;
				this->m_pRef = owned;
				owned->ibValue::IncrRef();
			}
		}

		ibOwnedHold(const ibOwnedHold&) = delete;
		ibOwnedHold& operator = (const ibOwnedHold&) = delete;

		// Moved as it is — the count stays the one the owner took; what this one held goes with the other.
		ibOwnedHold(ibOwnedHold&& other) noexcept {
			std::swap(this->m_typeClass, other.m_typeClass);
			std::swap(this->m_pRef, other.m_pRef);
		}
		ibOwnedHold& operator = (ibOwnedHold&& other) noexcept {
			std::swap(this->m_typeClass, other.m_typeClass);
			std::swap(this->m_pRef, other.m_pRef);
			return *this;
		}

		~ibOwnedHold() {
			if (this->m_typeClass == ibValueTypes::TYPE_REFFER) {
				ibValue* const owned = static_cast<ibValue*>(this->m_pRef);
				this->m_typeClass = ibValueTypes::TYPE_EMPTY;   // ~ibValue below has nothing to let go
				this->m_pRef = nullptr;
				owned->ibValue::DecrRef();
			}
		}
	};

	// THE PROJECTION IN MEMORY — what the object itself lays down by id, past the door: a field's value (any
	// reference among them; NULL for a section this kind does not use)…
	void SetObjectValue(const ibMetaID& id, const ibValue& value);
	// …or a value it OWNS (ibValueHoldingOwner — a tabular section), held as its own: the hold counts
	// that value alone, never this object, which would hold itself. The one that stood there is let go (whoever
	// else holds it keeps it, and this object with it).
	template <class Base>
	void SetObjectValue(const ibMetaID& id, ibValueHoldingOwner<Base>* value) {
		m_listObjectValue.insert_or_assign(id, ibOwnedHold<ibValue>(value));
	}
	
	// What lies by the id, as it lies — a field or an owned value alike, not counted; empty when nothing does.
	const ibValue& GetObjectValue(const ibMetaID& id) const;
	
	// Everything held let go — before the object is filled again (prepared, read, copied, a selector's next row).
	void ClearAll();

	bool m_newObject;
	ibUniqueKey m_objGuid;

private:

	// ONE table by id: a field as its value, an owned value by the owner's hold (ibOwnedHold above).
	ibRowValues<ibMetaID, std::variant<ibValue, ibOwnedHold<ibValue>>> m_listObjectValue;
};

#define reference_size_t int(sizeof(ibReference))

#endif