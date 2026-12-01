#ifndef _VALUE_HOLDING_OWNER_H__
#define _VALUE_HOLDING_OWNER_H__

// Included at the end of compiler/value.h, as value_ptr.h and value_cast.h are: it is built on a complete ibValue.

// ---------------------------------------------------------------------------
// A VALUE THAT HOLDS ITS OWNER: holding it holds the owner (#645).
//
// A tabular section is its object's, and a document's RegisterRecords are the document's. Each speaks through
// its owner on every write (it marks the object modified, it reads its guid), so one that outlives its owner
// points at freed memory: `Ref.GetObject().Goods.Add()` let go of the object as soon as `.Goods` was read, and
// the row was added through a dangling pointer.
//
//   owner
//     owned       — holds itself and the owner
//       its row   — holds the owned value (ibValueModelReturnLine::HoldOwnerModel), which holds the owner
//
// IncrRef raises the owned value's count and then the owner's; DecrRef lowers its own count first (which may
// end it) and then the owner's, so the owner is always the last to go.
//
// The owner's own hold on what it owns is NOT counted on the owner — that would be the owner holding itself.
// It is the owned value's count alone, taken and let go through the qualified ibValue::IncrRef / DecrRef
// (ibValueDataObject's hold, valueInfo.h). So whenever anybody but the owner holds an owned value, the owner's
// count is above zero; when the owner ends, every value it still keeps has only that count left and ends with
// it. A value the owner has put aside (a section read again, the next row of a selector) and somebody still
// holds keeps the owner alive until it is let go.
// ---------------------------------------------------------------------------
template <class Base>
class ibValueHoldingOwner : public Base {
public:

	// The owner first, then the base's own arguments (as ibValueModuleDataObject takes its module first).
	template <class... TArgs>
	ibValueHoldingOwner(ibValue* owner, TArgs&&... args) : Base(std::forward<TArgs>(args)...), m_ownerValue(owner) {}

	virtual void IncrRef() noexcept override {
		Base::IncrRef();
		if (m_ownerValue != nullptr)
			m_ownerValue->IncrRef();
	}

	virtual void DecrRef() noexcept override {
		ibValue* const owner = m_ownerValue;   // read first: this value may end below
		Base::DecrRef();
		if (owner != nullptr)
			owner->DecrRef();
	}

private:

	// The value that owns this one. Typed as ibValue because only its count is wanted here; the TYPED pointer
	// stays with the subclass that knows which owner it is (as a row's HoldOwnerModel). Null for one made with
	// no owner (a type's sample row).
	ibValue* m_ownerValue;
};

// ---------------------------------------------------------------------------
// ibValueHoldPtr<T>: the OWNER's hold on a value it owns — an ibValuePtr that counts that value alone, through
// the qualified ibValue::IncrRef / DecrRef, which are not ibValueHoldingOwner's overrides above, so the owner
// never counts itself. Being an ibValue, it is read as one: a copy taken from it is an ordinary counted value,
// and holds the owner. Move-only: a value has one owner. Its own assignments are the ones below, so the
// pointer's, which count through the overrides, are not reached. Held by an object for its tabular sections
// (valueInfo.h), by a document for its records, by a dynamic list for its setting's tables.
// ---------------------------------------------------------------------------
template <class T>
class ibValueHoldPtr : public ibValuePtr<T> {
public:

	ibValueHoldPtr() = default;
	explicit ibValueHoldPtr(T* owned) {
		if (owned != nullptr) {
			this->m_typeClass = ibValueTypes::TYPE_REFFER;
			this->m_pRef = owned;
			owned->ibValue::IncrRef();
		}
	}

	ibValueHoldPtr(const ibValueHoldPtr&) = delete;
	ibValueHoldPtr& operator = (const ibValueHoldPtr&) = delete;

	// Moved as it is — the count stays the one the owner took; what this one held goes with the other.
	ibValueHoldPtr(ibValueHoldPtr&& other) noexcept {
		std::swap(this->m_typeClass, other.m_typeClass);
		std::swap(this->m_pRef, other.m_pRef);
	}
	ibValueHoldPtr& operator = (ibValueHoldPtr&& other) noexcept {
		std::swap(this->m_typeClass, other.m_typeClass);
		std::swap(this->m_pRef, other.m_pRef);
		return *this;
	}

	~ibValueHoldPtr() {
		if (this->m_typeClass == ibValueTypes::TYPE_REFFER) {
			ibValue* const owned = static_cast<ibValue*>(this->m_pRef);
			this->m_typeClass = ibValueTypes::TYPE_EMPTY;   // ~ibValue below has nothing to let go
			this->m_pRef = nullptr;
			owned->ibValue::DecrRef();
		}
	}
};

#endif
