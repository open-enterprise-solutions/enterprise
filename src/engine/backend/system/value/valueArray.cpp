////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : array value   
////////////////////////////////////////////////////////////////////////////

#include "valueArray.h"
#include "backend/backend_exception.h"
#include "backend/compiler/procUnit.h"        // InvokeLambdaWithArg for selector overloads
#include "backend/compiler/procUnitLambda.h"  // CopyValue / SetTypeNumber / SetTypeBoolean / IsHasValue

#include <algorithm>   // lexicographical_compare / equal — the element walk



//////////////////////////////////////////////////////////////////////

bool ibValueArray::Init()
{
	return true;
}

bool ibValueArray::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;

	if (paParams[0]->GetType() == ibValueTypes::TYPE_NUMBER) {
		const ibNumber& number = paParams[0]->GetNumber();
		if (number > 0) {
			m_listValue.resize(number.ToUInt());
			return true;
		}
	}
	ibBackendRuntimeException::Error(_("Array: New Array(3) makes one of three elements, and '%s' is no number of them; the elements themselves are put in with Add"), paParams[0]->GetString());
}

// Insert BEFORE `index`; index == size appends. The valid range is [0, size],
// one wider than element access — never `insert(begin() + oob)`, which is UB.
void ibValueArray::Insert(unsigned int index, const ibValue& varValue)
{
	if (index > m_listValue.size()) {
		ibBackendRuntimeException::Error(_("Index goes beyond array"));
		return;
	}
	m_listValue.insert(m_listValue.begin() + index, varValue);
}

// Erase the element AT `index` ([0, size)) — never `erase(begin() + oob)`.
void ibValueArray::Remove(unsigned int index)
{
	if (index >= m_listValue.size())
		ThrowErrorIndexBeyond();
	m_listValue.erase(m_listValue.begin() + index);
}

//working with an array as an aggregate object
//listing string keys
// Type-invariant contributor (Shared<>). Build() Clear()s first; ctx unused.
void ibValueArray_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(1, ibT("Array(num : number)"));

	ibValueArray::FillCollection(helper);   // Count, Get - first, as the numbers say

	helper.AppendFunc(ibT("Add"), 1, ibT("Add(value : any)"));
	helper.AppendFunc(ibT("Insert"), 2, ibT("Insert(index, value : any)"));

	helper.AppendFunc(ibT("Find"), 1, ibT("Find(value : any)"));
	helper.AppendFunc(ibT("Clear"), ibT("Clear()"));
	helper.AppendFunc(ibT("Set"), 2, ibT("Set(index, value : any)"));
	helper.AppendFunc(ibT("Remove"), 1, ibT("Remove(index : number)"));
	helper.AppendFunc(ibT("Contains"), 1, ibT("Contains(value : any)"));
	helper.AppendFunc(ibT("Sort"), 1, ibT("Sort(descending : bool)"));
	helper.AppendFunc(ibT("SortByKeys"), 2, ibT("SortByKeys(keys : Array, descending : bool)"));

	// Aggregations — no-arg form operates element-wise via ibValue
	// arithmetic / comparison; optional selector lambda projects
	// each element through λ(x) → numeric before accumulation.
	// Empty array returns TYPE_EMPTY.
	helper.AppendFunc(ibT("Sum"),     1, ibT("Sum(selector? : Function)"));
	helper.AppendFunc(ibT("Min"),     1, ibT("Min(selector? : Function)"));
	helper.AppendFunc(ibT("Max"),     1, ibT("Max(selector? : Function)"));
	helper.AppendFunc(ibT("Average"), 1, ibT("Average(selector? : Function)"));
}

bool ibValueArray::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAdd: 
		Add(*paParams[0]);
		return true;
	case enInsert:
		Insert(paParams[0]->GetUInteger(), *paParams[1]);
		return true;
	case enFind:
		pvarRetValue = Find(*paParams[0]);
		return true;
	case enClear:
		Clear();
		return true;
	case enSet:
		return SetAt(*paParams[0], *paParams[1]);
	case enRemove:
		Remove(paParams[0]->GetUInteger());
		return true;
	case enContains:
		pvarRetValue = ibValue(Contains(*paParams[0]));
		return true;
	case enSort:
		Sort(lSizeArray > 0 ? paParams[0]->GetBoolean() : false);
		return true;
	case enSortByKeys:
	{
		ibValueArray* keys = paParams[0]->ConvertToType<ibValueArray>();
		if (keys != nullptr) {
			SortByKeys(*keys, paParams[1]->GetBoolean());
		}
		return true;
	}
	// …the sequence's own, one body for a collection and a pipeline.
	case enSum:     DispatchLinqMethod(ibLinqMethod::Sum, pvarRetValue, paParams, lSizeArray);     return true;
	case enMin:     DispatchLinqMethod(ibLinqMethod::Min, pvarRetValue, paParams, lSizeArray);     return true;
	case enMax:     DispatchLinqMethod(ibLinqMethod::Max, pvarRetValue, paParams, lSizeArray);     return true;
	case enAverage: DispatchLinqMethod(ibLinqMethod::Average, pvarRetValue, paParams, lSizeArray); return true;
	}

	return ibValueCollection::CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
}

// LINQ virtual-dispatch override — see header. Intercepted ops
// short-circuit to direct vector access; rest delegates to base.
void ibValueArray::DispatchLinqMethod(ibLinqMethod method, ibValue& ret,
                                       ibValue** args, long n)
{
	using M = ibLinqMethod;
	switch (method) {
		case M::Count: // O(1) via m_listValue.size()
		{
			SetTypeNumber(ret, (long)m_listValue.size());
			return;
		}
		case M::ToArray: // array already materialised; return fresh shallow copy
		{
			ibValueArray* dst = new ibValueArray();
			for (const auto& v : m_listValue) dst->Add(v);
			CopyValue(ret, ibValue(dst));
			return;
		}
		case M::ElementAt:          // O(1) direct index
		case M::ElementAtOrDefault:
		{
			if (n < 1 || args == nullptr || args[0] == nullptr)
				ibBackendRuntimeException::Error(_("LINQ: ElementAt requires an index"));
			const long idx = (long)args[0]->GetNumber().ToInt64();
			if (idx < 0 || idx >= (long)m_listValue.size()) {
				if (method == M::ElementAt)
					ibBackendRuntimeException::Error(_("LINQ: ElementAt - index out of range"));
				CopyValue(ret, ibValue());
				return;
			}
			CopyValue(ret, m_listValue[idx]);
			return;
		}
		case M::Contains: // linear via ibValue::operator==
		{
			if (n < 1 || args == nullptr || args[0] == nullptr)
				ibBackendRuntimeException::Error(_("LINQ: Contains requires a value"));
			const ibValue& target = *args[0];
			for (const auto& v : m_listValue) {
				if (v == target) { SetTypeBoolean(ret, true); return; }
			}
			SetTypeBoolean(ret, false);
			return;
		}
		case M::Last:
		case M::LastOrDefault:
		{
			if (m_listValue.empty()) {
				if (method == M::Last)
					ibBackendRuntimeException::Error(_("LINQ: Last() on empty sequence"));
				CopyValue(ret, ibValue());
				return;
			}
			CopyValue(ret, m_listValue.back());
			return;
		}
		case M::First:
		case M::FirstOrDefault:
		{
			if (m_listValue.empty()) {
				if (method == M::First)
					ibBackendRuntimeException::Error(_("LINQ: First() on empty sequence"));
				CopyValue(ret, ibValue());
				return;
			}
			CopyValue(ret, m_listValue.front());
			return;
		}
		case M::Any: // O(1) empty check
		{
			SetTypeBoolean(ret, !m_listValue.empty());
			return;
		}
		default:
			// Fall through to base impl — handles Where/Select/OrderBy/
			// GroupBy/Join/Skip/Take/Aggregate/etc via CreateIterator
			// + state-class machinery.
			ibValue::DispatchLinqMethod(method, ret, args, n);
			return;
	}
}

bool ibValueArray::SetAt(const ibValue& varKeyValue, const ibValue& varValue)//array index must start from 0
{
	const unsigned int index = varKeyValue.GetUInteger();
	if (index >= m_listValue.size())
		ThrowErrorIndexBeyond();
	m_listValue[index] = varValue;
	return true;
}



////////////////////////////////////////////////////////////////////////////
// Serialization — the array packs its elements, and they pack themselves
////////////////////////////////////////////////////////////////////////////
//
// The header (the type) is written by the base; this fills in the contents. Each
// element becomes a CHILD NODE and is asked the same question — so the walk
// continues by itself, one class deep at a time, and this class never learns
// what its elements contain.
//
// No lengths, no separators: the tree carries the structure that a flat string
// would have had to encode by hand.

#include "core/serialize/dataBuilder.h"
#include "backend/metadataSerialization.h"   // ibDeserializeValue — an element, as the application reads it


bool ibValueArray::DoSerialize(ibDataNode& node) const
{
	node.SetValue(ibT("n"), (std::int32_t)m_listValue.size());

	for (const ibValue& element : m_listValue) {
		ibDataNode& child = node.AddChild(element.GetClassType(), 0);
		// AN ELEMENT THAT CANNOT TRAVEL VOIDS THE ARRAY. Writing a hole instead
		// would restore into something that looks whole and quietly lost a row —
		// the failure nobody notices until a report comes up short.
		if (!element.Serialize(child))
			return false;
	}

	return true;
}

bool ibValueArray::DoDeserialize(const ibDataNode& node)
{
	m_listValue.clear();

	// The declared count is a CROSS-CHECK, not the loop bound: the children are
	// what actually exist, and trusting a number over the structure is how a
	// truncated blob turns into a silently shorter array.
	const std::int32_t declared = node.GetValue<std::int32_t>(ibT("n"));

	for (const ibDataNode& child : node.Children())
		m_listValue.push_back(ibDeserializeValue(child));

	return (std::int32_t)m_listValue.size() == declared;
}

//**********************************************************************
//*                          ordering                                  *
//**********************************************************************

// THE TYPE CHECK IS A dynamic_cast, AND THAT IS THE MEASURED CHOICE — do not
// "optimise" it into a class-id compare. That was tried: the id looks like the
// cheap question (one integer against another) but GETTING it is a virtual call
// that ends in GetTypeIdByRef for an object kind, and the bench says
//
//     type check: id vs cast    id=59.7ns   cast=7.9ns   x7.6
//
// (DISABLED_TypeCheckCost, Release, 2026-08-15). The cast walks RTTI once; the
// id walks a registry. Both comparators below sit on the per-row path of a join
// or a sort — and on the per-ELEMENT path for a nested array — so this is the
// difference between a check that disappears and one that dominates.
const ibValueArray* ibValueArray::AsArray(const ibVariant& cParam) const
{
	return dynamic_cast<const ibValueArray*>(cParam.GetRef());
}

// See the declaration in valueArray.h for WHY these exist.
//
// The WALK is std::lexicographical_compare / std::equal over the elements — the
// vector's own comparison, handed the element comparator to use. Writing the
// loop by hand would restate what those already say (common prefix first, then
// length) and give the off-by-one somewhere to hide.
int ibValueArray::CompareValueLS(const ibVariant& cParam) const
{
	const ibValueArray* rhs = AsArray(cParam);
	if (rhs == nullptr)
		return ibValue::CompareValueLS(cParam);   // not an array — the base places it by KIND


	const auto less = [](const ibValue& a, const ibValue& b) { return a.CompareValueLS(b) < 0; };
	if (std::lexicographical_compare(m_listValue.begin(), m_listValue.end(),
	                                 rhs->m_listValue.begin(), rhs->m_listValue.end(), less))
		return -1;
	if (std::lexicographical_compare(rhs->m_listValue.begin(), rhs->m_listValue.end(),
	                                 m_listValue.begin(), m_listValue.end(), less))
		return 1;
	return 0;
}

// The elements decide this too, in order — two arrays that compare equal walk
// the same elements pairwise, so hashing them in sequence agrees by
// construction. The LENGTH goes in as well: [1,2] and [1,2,0] are not equal, and
// mixing the count in keeps them apart without a second walk.
size_t ibValueArray::GetValueHash() const
{
	std::uint64_t h = ibHashCombine(kIbHashBasis, m_listValue.size());
	for (const ibValue& element : m_listValue)
		h = ibHashCombine(h, element.GetValueHash());
	return (size_t)h;
}

// Equality asks the elements for EQUALITY, not for order-equal: the EQ family is
// type-strict where the order family is not, and an array must not quietly
// upgrade its elements to the looser rule.
bool ibValueArray::CompareValueEQ(const ibVariant& cParam) const
{
	const ibValueArray* rhs = AsArray(cParam);
	if (rhs == nullptr)
		return false;  // type-strict, as everywhere in the EQ family

	return m_listValue.size() == rhs->m_listValue.size()
		&& std::equal(m_listValue.begin(), m_listValue.end(), rhs->m_listValue.begin(),
		              [](const ibValue& a, const ibValue& b) { return a.CompareValueEQ(b); });
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueArray, "Array", g_valueArrayCLSID);
