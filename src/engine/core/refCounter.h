#ifndef _CORE_REF_COUNTER_H__
#define _CORE_REF_COUNTER_H__

#include "core/coreApi.h"

#include <atomic>
#include <utility>   // std::exchange, std::swap

////////////////////////////////////////////////////////////////////////////
// A COUNT OF ITS HOLDERS, the object deleted by the last one: what wx calls wxRefCounter (wx/object.h), forked so
// the tabular model's items and models carry no wx. The verbs are wx's: a client's wxObjectDataPtr holds a model
// by IncRef / DecRef.
//
// Two departures from wx. The count is atomic (wx's is a plain int): an item is copied on the fetch thread as well,
// and a count shared between threads is what failed with "m_count > 0 failed in DecRef()" on 2026-10-06 - its
// neighbours ibVariant, ibString and ibMemoryBuffer count atomically too. And DecRef asserts nothing yet: wx's
// check of a count above zero comes back with the core's own assert.
////////////////////////////////////////////////////////////////////////////

class CORE_API_VTABLE ibRefCounter {
public:

	ibRefCounter() = default;
	ibRefCounter(const ibRefCounter&) = delete;
	ibRefCounter& operator=(const ibRefCounter&) = delete;

	int GetRefCount() const { return m_count.load(); }

	void IncRef() { ++m_count; }
	void DecRef() { if (--m_count == 0) delete this; }

protected:

	// Never deleted directly: only by the last DecRef.
	virtual ~ibRefCounter() = default;

private:

	std::atomic<int> m_count{ 1 };   // the one who made it holds it
};

////////////////////////////////////////////////////////////////////////////
// ibSharedValue — A VALUE MANY HOLD AND ONE CHANGES: a single pointer, however large the value. A copy is one more
// holder of the same value; whoever changes it (Edit) has one of its own first, and the others keep theirs. One that
// was never changed holds nothing and reads as a new T — nothing is allocated for it.
//
// For what is the same in thousands of places and differs in few: the look of a sheet's cells. Copies of one value may be
// held by several threads, each of them its own (ibRefCounter counts for all of them).
////////////////////////////////////////////////////////////////////////////

template <class T>
class ibSharedValue {
public:

	ibSharedValue() noexcept = default;
	ibSharedValue(const T& value) : m_held(new ibHeld(value)) {}
	ibSharedValue(const ibSharedValue& src) noexcept : m_held(src.m_held) {
		if (m_held != nullptr)
			m_held->IncRef();
	}
	ibSharedValue(ibSharedValue&& src) noexcept : m_held(std::exchange(src.m_held, nullptr)) {}
	ibSharedValue& operator=(ibSharedValue src) noexcept {
		std::swap(m_held, src.m_held);
		return *this;
	}
	~ibSharedValue() {
		if (m_held != nullptr)
			m_held->DecRef();
	}

	const T& operator*() const { return m_held != nullptr ? m_held->m_value : Default(); }
	const T* operator->() const { return &**this; }

	// To be changed: this holder's own from here on.
	T& Edit() {
		if (m_held == nullptr || m_held->GetRefCount() != 1)
			*this = ibSharedValue(**this);
		return m_held->m_value;
	}

	// The same one held, or an equal one: the first is what most answers are.
	bool operator==(const ibSharedValue& rhs) const { return m_held == rhs.m_held || **this == *rhs; }

private:

	struct ibHeld : ibRefCounter {
		explicit ibHeld(const T& value) : m_value(value) {}
		T m_value;
	};

	static const T& Default() {
		static const T s_default{};
		return s_default;
	}

	ibHeld* m_held = nullptr;
};

#endif
