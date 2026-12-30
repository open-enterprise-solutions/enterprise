#ifndef _VALUE_CAST_H__
#define _VALUE_CAST_H__

#include "backend_core.h"

//*************************************************************************************************************************************
//*                                                           value casting                                                           *
//*************************************************************************************************************************************

#if defined(_USE_CONTROL_VALUECAST)
extern BACKEND_API void ThrowErrorTypeOperation(const class ibVariant* fromValue, const std::type_info& typeInfo);
#endif

template <typename T, typename U>
static inline T* CastValue(U* ptr) {
	if (ptr != nullptr) {
		if (ptr->IsReference()) {
			T* cast_value = dynamic_cast<T*>(ptr->GetRef());
			if (cast_value != nullptr) return cast_value;
		}
		else if (ptr->m_typeClass != ibValueTypes::TYPE_EMPTY) {
			T* cast_value = dynamic_cast<T*>(ptr);
			if (cast_value != nullptr) return cast_value;
		}
	}
#if defined(_USE_CONTROL_VALUECAST)
	ThrowErrorTypeOperation(ptr, typeid(T));
#endif
	return nullptr;
};

template <typename T, typename U>
static inline T* CastValue(const U* ptr) {

	if (ptr != nullptr) {
		if (ptr->IsReference()) {
			T* cast_value = dynamic_cast<T*>(ptr->GetRef());
			if (cast_value != nullptr) return cast_value;
		}
		else if (ptr->m_typeClass != ibValueTypes::TYPE_EMPTY) {
			T* cast_value = dynamic_cast<T*>(const_cast<U*>(ptr));
			if (cast_value != nullptr) return cast_value;
		}

#if defined(_USE_CONTROL_VALUECAST)
		ThrowErrorTypeOperation(ptr, typeid(T));
#endif
	}

	return nullptr;
};

template <typename T, typename U>
static inline T* CastValue(U& ptr) {
	return CastValue<T>(ptr.GetRef());
};

template <typename T, typename U>
static inline T* CastValue(const U& ptr) {
	return CastValue<T>(ptr.GetRef());
};

// The argument of a call at `index`; null where it was left out: `GetForm("Name", , id)` hands over an empty value in its
// place, not a shorter array.
template <typename T, typename U>
static inline T* CastValue(U** paParams, const long lSizeArray, const long index) {
	return lSizeArray > index && !paParams[index]->IsEmpty() ? CastValue<T>(paParams[index]) : nullptr;
};

#endif