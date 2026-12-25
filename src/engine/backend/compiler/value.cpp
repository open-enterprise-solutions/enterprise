////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : base value  
////////////////////////////////////////////////////////////////////////////

#include "value.h"
#include "backend/backend_exception.h"
#include "backend/backend_mainFrame.h"   // ibBackendDocFrame::ShowModalMessage - a value with no window of its own, shown
#include "backend/session/session.h"
#include "protocol/protocol.h"           // ibStyle - that window's button


//**********************************************************************
//*                       Value implementation                         *
//**********************************************************************

#if defined(DEBUG)
#define DEBUG_VALUE
#endif

#ifdef DEBUG_VALUE
#include <atomic>
#include <iostream>
#include <sstream>
#include <thread>
#include "core/diagnostics/debugTrace.h"
#include "core/localization/numberSeparator.h"   // ibThreadDecimalSeparator - a number typed as it is shown

// Atomic counter — Create/Delete can race across the HTTP and worker
// threads on the web build, and even on desktop if the studio's debug
// thread manipulates values. A plain unsigned int would UB.
static std::atomic<unsigned int> s_nCreateCount{0};

// Cross-platform debugger sink. wxLogDebug already does the right
// thing per OS:
//   MSW  — OutputDebugString (visible in VS Output pane) + default
//          wxLogStderr sink when no wxApp (we have wxInitializer only).
//   GTK  — stderr.
//   OSX  — NSLog (visible in Xcode Console).
// Writing std::cerr on top of that duplicates every line on MSW.
static inline void DebugValueEmit(const char* tag, unsigned int count) {
	std::ostringstream os;
	os << tag << ' ' << count
	   << " tid=" << std::this_thread::get_id();
	ibJournalInfo(ibT("value"),ibT("%s"), ibString::FromUTF8(os.str().c_str()));
}

// OFF unless OES_TRACE_VALUES says otherwise — see utils/debugTrace.h. The counter itself keeps
// running either way: it costs one atomic, and it is what makes a later "how many are alive?"
// answerable without a rebuild. Only the ~18000 lines per run are conditional.
//
// ⚠ HELD BY A FUNCTION, NOT AT FILE SCOPE, the way that header asks and the way valueFactory.cpp
// now does: a value is created and destroyed during the STATIC INITIALISATION of other translation
// units, so a file-scope flag here would be read before its own initialiser had run. Its twin in
// valueFactory.cpp was doing exactly that, and ASan named it on 2026-09-22.
static bool TraceValues()
{
	static const bool s_traceValues = ibDebugTraceEnabled("OES_TRACE_VALUES");
	return s_traceValues;
}

// What DEBUG_VALUE_CREATE / DEBUG_VALUE_DELETE (value.h) reach from every constructor and the destructor.
void ibValue::DebugValueCreate() noexcept
{
	const unsigned int alive = s_nCreateCount.fetch_add(1) + 1;
	if (TraceValues()) DebugValueEmit("Create", alive);
}

void ibValue::DebugValueDelete() noexcept
{
	const unsigned int alive = s_nCreateCount.fetch_sub(1) - 1;
	if (TraceValues()) DebugValueEmit("Delete", alive);
}
#endif

//**********************************************************************
BACKEND_API const ibValue ibEmptyValue;
//**********************************************************************

// THE LIFECYCLE IS THE VARIANT'S, and the constructors, the destructor and the assignments that pass it on are in
// value.h with it. Here only the one that refuses something.

// A VARIANT INTO THE RUNTIME — its word as it is. An object comes along only when it is one of the runtime's own:
// GetRef here answers with an ibValue, and an object made elsewhere (a property's live one) has no members to call.
ibValue::ibValue(const ibVariant& variant)
	: ibVariant()
{
	// Refused aloud, not left empty: a property's variant that reached the runtime is a mistake on the road that
	// brought it, and an empty value would carry that mistake on unseen. GetRef() is a static_cast on this.
	const ibVariant* held = variant.GetRef();
	if (held->m_typeClass >= ibValueTypes::TYPE_REFFER && dynamic_cast<const ibValue*>(held) == nullptr)
		ibBackendException::Error(_("The value is not a value of the runtime"));
	Copy(variant);
	DEBUG_VALUE_CREATE();
}

// A primitive is read out of the text, and has no fields for a condition to narrow by.
bool ibValue::FindValue(const ibString& input, const ibChoiceCondition& condition, std::vector<ibValue>& out) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->FindValue(input, condition, out);

	try {
		if (m_typeClass == ibValueTypes::TYPE_BOOLEAN) {
			// The word typed first, the other after it; nothing typed — the quick choice's question — False first. A text
			// that is neither word is no flag and is refused: read as False, a True spelled otherwise wrote False silently.
			ibBoolean flag;
			if (!flag.FromString(input) && !input.IsEmpty())
				return false;
			out.emplace_back(static_cast<bool>(flag));
			out.emplace_back(!flag);
			return true;
		}
		else if (m_typeClass == ibValueTypes::TYPE_NUMBER || m_typeClass == ibValueTypes::TYPE_DATE) {
			// A text that is no number, no date is refused, as a flag's is: its failed read is an EMPTY value, which
			// went into the field as found — a date typed `99.10.2026` emptied it.
			// …A NUMBER TYPED AS IT IS SHOWN: with the decimal separator of the language the thread speaks, a comma in
			// Ukrainian (ibFormatString::Apply), as well as with the point (#955). Only where that separator is not the
			// point, and only in a text with no point of its own: in English `1,234` is never read as one and a quarter.
			ibString typed = input;
			const ibChar separator = m_typeClass == ibValueTypes::TYPE_NUMBER ? ibThreadDecimalSeparator() : ibT('.');
			if (separator != ibT('.') && typed.find(ibT('.')) == ibString::npos)
				typed.Replace(ibString(separator), ibString(ibT(".")), false);
			ibValue& read = out.emplace_back();
			const bool taken = m_typeClass == ibValueTypes::TYPE_NUMBER ? read.SetNumber(typed) : read.SetDate(input);
			if (!taken && !input.IsEmpty()) {
				out.pop_back();
				return false;
			}
			return true;
		}
		else if (m_typeClass == ibValueTypes::TYPE_STRING) {
			out.emplace_back().SetString(input);
			return true;
		}
	}
	catch (...) {
		return false;
	}

	return false;
}

// An object of the runtime reads as its class's name — the factory's; everything else as the variant reads it.
ibString ibValue::GetString() const
{
	switch (m_typeClass)
	{
	case ibValueTypes::TYPE_ENUM:
	case ibValueTypes::TYPE_OLE:
	case ibValueTypes::TYPE_VALUE:
	case ibValueTypes::TYPE_FUNCTION:
	case ibValueTypes::TYPE_ITERATOR:
		return GetClassName();
	default:
		return ibVariant::GetString();
	}
}

void ibValue::ShowValue()
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->ShowValue();

	// NO WINDOW OF ITS OWN — a number, a string, a date: a small one says what the value is. It did until 2023-02-26, when
	// the primitives were lost from here and Open on them did nothing (Max, 2026-12-29). Undefined says nothing.
	const ibString text = GetString();
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame != nullptr && !text.IsEmpty())
		frame->ShowModalMessage(text, _("Value"), ibProtocol::ibRequest::ibMessage::ibStyle::OK);
}

//*************************************************************

ibString ibValue::GetClassName() const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetClassName();
	const ibClassId& clsid = GetClassType();
	if (clsid == 0) ibBackendException::Error(_("Class not registered"));
	return ibValue::GetNameObjectFromId(clsid);
}

ibClassId ibValue::GetClassType() const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetClassType();
	if (m_typeClass < ibValueTypes::TYPE_REFFER)
		return ibValue::GetIdByVT(m_typeClass);
	return ibValue::GetTypeIdByRef(this);
}

//*************************************************************
//*                        array support                      *
//*************************************************************

bool ibValue::SetAt(const ibValue& varKeyValue, const ibValue& varValue)
{
	if (m_pRef && m_typeClass == ibValueTypes::TYPE_REFFER)
		return GetRef()->SetAt(varKeyValue, varValue);
	const long lPropNum = FindProp(varKeyValue.GetString());
	if (lPropNum != ibNOT_FOUND)
		return SetPropVal(lPropNum, varValue);
	return false;
}

bool ibValue::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	if (m_pRef && IsReference())
		return GetRef()->GetAt(varKeyValue, pvarValue);
	const long lPropNum = FindProp(varKeyValue.GetString());
	if (lPropNum != ibNOT_FOUND)
		return GetPropVal(lPropNum, pvarValue);
	return false;
}

//*************************************************************
//*                    iterator support                       *
//*************************************************************

std::shared_ptr<ibValueIteratorState> ibValue::CreateIterator()
{
	if (m_pRef && IsReference())
		return GetRef()->CreateIterator();
	return nullptr;
}

//*************************************************************
//*                    compare support                        *
//*************************************************************

// THE ORDER IS THE VARIANT'S (core/variant.cpp, CompareValueLS and KindRank): an object of the runtime orders as
// its text, and its text is GetString above. What the runtime adds is '==' for an object: its presentation AND its
// class, which only the factory knows.
bool ibValue::CompareValueEQ(const ibVariant& cParam) const
{
	switch (m_typeClass)
	{
	case ibValueTypes::TYPE_ENUM:
	case ibValueTypes::TYPE_OLE:
	case ibValueTypes::TYPE_VALUE:
	case ibValueTypes::TYPE_FUNCTION:
	case ibValueTypes::TYPE_ITERATOR:
		return GetString() == cParam.GetString() &&
			GetClassType() == cParam.GetClassType();
	default:
		return ibVariant::CompareValueEQ(cParam);
	}
}

//*************************************************************
//*          identity — the hash bound to the order           *
//*************************************************************

// Placed AFTER the whole compare family, not inside it: the contract this obeys
// is stated over CompareValueLS (see value.h), so it reads in order — the
// ordering first, then the hash that has to agree with it.

size_t ibValue::GetValueHash() const
{
	switch (m_typeClass)
	{
	// Both "no scalar payload" tags order equal to each other and below
	// everything, so they share one bucket.
	case ibValueTypes::TYPE_EMPTY:
	case ibValueTypes::TYPE_NULL:
		return 0;

	// EACH SCALAR KIND HASHES ITS OWN PAYLOAD, exactly, because each is its own
	// rank in the order now (see KindRank) — a boolean is never order-equal to a
	// number, so nothing forces their hashes together and neither has to be
	// blurred to meet the other. A date keeps its full count for the same
	// reason: the /1000 it used to carry existed only to meet GetNumber(). Each
	// payload hashes itself (GetHash): a number by its value, 1 and 1.0 together.
	case ibValueTypes::TYPE_BOOLEAN:
		return (size_t)m_bData.GetHash();
	case ibValueTypes::TYPE_DATE:
		return (size_t)m_dData.GetHash();
	case ibValueTypes::TYPE_NUMBER:
		return (size_t)m_fData.GetHash();

	case ibValueTypes::TYPE_CONST_REFFER:
	case ibValueTypes::TYPE_REFFER:
		return GetRef()->GetValueHash();   // a reference hashes as what it references

	// Text, and the object kinds that ORDER as text (CompareValueLS routes them
	// through CompareAsText) — so an enum and the string of its presentation land
	// in the same bucket, which is what their order says about them.
	default:
		if (m_typeClass == ibValueTypes::TYPE_STRING)
			return (size_t)m_sData.GetHash();   // a string's own text, read in place
		return (size_t)GetString().GetHash();
	}
}

const ibValue& ibValue::operator+(const ibValue& cParam)
{
	switch (m_typeClass)
	{
	case ibValueTypes::TYPE_NUMBER:
		m_fData = m_fData + cParam.GetNumber();
		break;
	case ibValueTypes::TYPE_DATE:
		// The operand moves the date by its distance from the empty date: a number is that many seconds
		// (GetDate), a date its own count - the arithmetic a date on the right always had.
		m_dData = m_dData.AddMilliseconds(cParam.GetDate() - ibDateTime());
		break;
	case ibValueTypes::TYPE_STRING:
		// Text is joined, as the script's own '+' joins it (procUnit.cpp, AddValue). Without this
		// branch a string was left as it was, and Sum() of "1", "2", "3" answered "1".
		m_sData += cParam.GetString();
		break;
	default:
		break;      // '+' is defined for number, date and string; others unchanged
	}

	return *this;
}

const ibValue& ibValue::operator-(const ibValue& cParam)
{
	switch (m_typeClass)
	{
	case ibValueTypes::TYPE_NUMBER:
		m_fData = m_fData - cParam.GetNumber();
		break;
	case ibValueTypes::TYPE_DATE:
		m_dData = m_dData.AddMilliseconds(-(cParam.GetDate() - ibDateTime()));   // as '+', the other way
		break;
	default:
		break;      // '-' is defined for number and date only; others unchanged
	}
	return *this;
}

//*************************************************************
//				WORK AS AN AGGREGATE OBJECT                   *
//*************************************************************

long ibValue::GetNProps() const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetNProps();
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetNProps();
	return 0;
}

long ibValue::FindProp(const ibString& strPropName) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->FindProp(strPropName);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->FindProp(strPropName);
	return ibNOT_FOUND;
}

const ibString& ibValue::GetPropName(const long lPropNum) const
{
	static const ibString s_absent;
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetPropName(lPropNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetPropName(lPropNum);
	return s_absent;
}

bool ibValue::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetPropVal(lPropNum, pvarPropVal);
	return false;
}

bool ibValue::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	// Write path: a const reference must not mutate the non-owned object's field.
	// A plain (owned) reference still delegates — it may be a transparent
	// read-only wrapper over a mutable object. The assert catches a future
	// caller loudly in Debug; the Error keeps Release graceful.
	ibASSERT_MSG(!IsConstReference(), ibT("SetPropVal on a const reference (TYPE_CONST_REFFER)"));
	if (m_typeClass == ibValueTypes::TYPE_CONST_REFFER)
		ibBackendRuntimeException::Error(_("Attempt to write to a field of a read-only (const) object"));
	if (m_pRef != nullptr && m_typeClass == ibValueTypes::TYPE_REFFER)
		return GetRef()->SetPropVal(lPropNum, varPropVal);
	return false;
}

bool ibValue::IsPropReadable(const long lPropNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->IsPropReadable(lPropNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->IsPropReadable(lPropNum);
	return true;
}

bool ibValue::IsPropWritable(const long lPropNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->IsPropWritable(lPropNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->IsPropWritable(lPropNum);
	return true;
}

bool ibValue::IsPropScoped(const long lPropNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->IsPropScoped(lPropNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->IsPropScoped(lPropNum);
	return false;
}

bool ibValue::IsMethodScoped(const long lMethodNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->IsMethodScoped(lMethodNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->IsMethodScoped(lMethodNum);
	return false;
}

long ibValue::ibMemberTable::AppendProp(const ibString& strPropName, bool readable, bool writable, bool scoped, const std::int64_t lPropNum, const long lPropAlias)
{
	const unsigned int flags =
		(readable ? eProp_Readable : 0u) |
		(writable ? eProp_Writable : 0u) |
		(scoped   ? eProp_Scoped   : 0u);
	return AppendProp(strPropName, flags, lPropNum, lPropAlias);
}

long ibValue::GetNMethods() const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetNMethods();
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetNMethods();
	return 0;
}

// Per-class method resolver. LINQ pipeline ops bypass this entirely —
// compile-side emits OPER_CALL_LINQ via FindLinqMethodByName before
// reaching the OPER_CALL_METHOD path.
long ibValue::FindMethod(const ibString& strMethodName) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->FindMethod(strMethodName);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr) {
		const long n = methodHelper->FindMethod(strMethodName);
		if (n >= 0) return n;
	}
	return ibNOT_FOUND;
}

const ibString& ibValue::GetMethodName(const long lMethodNum, uint32_t* hash) const
{
	static const ibString s_absent;
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetMethodName(lMethodNum, hash);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetMethodName(lMethodNum, hash);
	if (hash != nullptr) *hash = 0;
	return s_absent;
}

const ibString& ibValue::GetMethodHelper(const long lMethodNum) const
{
	static const ibString s_absent;
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetMethodHelper(lMethodNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetMethodHelper(lMethodNum);
	return s_absent;
}

long ibValue::GetNParams(const long lMethodNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetNParams(lMethodNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->GetNParams(lMethodNum);
	return 0;
}

bool ibValue::GetParamDefValue(const long lMethodNum,
	const long lParamNum,
	ibValue& pvarParamDefValue) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetParamDefValue(lMethodNum, lParamNum, pvarParamDefValue);
	return false;
}

bool ibValue::HasRetVal(const long lMethodNum) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->HasRetVal(lMethodNum);
	ibMemberTable* const methodHelper = GetPMethods();
	if (methodHelper != nullptr)
		return methodHelper->HasRetVal(lMethodNum);
	return false;
}

bool ibValue::CallAsProc(const long lMethodNum,
	ibValue** paParams, const long lSizeArray)
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->CallAsProc(lMethodNum, paParams, lSizeArray);
	return false;
}

bool ibValue::CallAsFunc(const long lMethodNum,
	ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->CallAsFunc(lMethodNum, pvarRetValue, paParams, lSizeArray);
	return false;
}

// Out-of-line: a member contributor (ibNameFiller) is called on the owning value,
// which must be complete here. Free contributors get (helper, ctx); member
// contributors are dispatched as (value->*fn)(helper).
void ibValue::ibMemberTable::Build()
{
	if (!HasBinders())
		return;
	ClearHelper();
	const auto run = [this](const ibBoundNames& b) {
		m_binderLevel = b.m_level;
		m_lBinderMethods = 0;
		if (b.m_freeFn != nullptr)
			b.m_freeFn(*this, b.m_ctx);
		else if (b.m_memberFn != nullptr)
			(b.m_ctx->*b.m_memberFn)(*this);
	};
	ForEachBinder(run);
	m_binderLevel = ibNOT_FOUND;
	// Release — pairs with the acquire load in EnsureBuilt(), so any thread that sees
	// kBuilt (fast path or the wait loop) also sees every m_props/m_methods write above.
	m_buildState.store(kBuilt, std::memory_order_release);
}

//get the current value (relevant for aggregate objects or dialog objects)
ibValue ibValue::GetValue(bool getThis) const
{
	if (getThis)
		return const_cast<ibValue*>(this);  // legacy: returns this-as-pointer-via-converting-ctor
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetValue(true); // true - a sign of creating a new variable - a reference to an aggregate object
	return *this;
}

bool ibValue::GetListValues(std::vector<ibValue>& out) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->GetListValues(out);
	const std::shared_ptr<ibValueIteratorState> iterator = const_cast<ibValue*>(this)->CreateIterator();
	if (iterator == nullptr)
		return false;
	for (ibValue element; iterator->MoveNext(element); )
		out.push_back(element);
	return true;
}

// ⭐ AN ORDINARY VALUE NARROWS TO ITS OWN CLASS, and that is the whole of the default: a field governed
// by this one may hold what THIS is, and nothing else. What came in comes back out untouched — there is
// nothing to narrow it to beyond being of that class. The two values that mean something more — a type
// description, and a reference whose metaobject governs it — say so by overriding; nobody else has to
// know they exist.
//
// ⚠ THROUGH THE REFERENCE, as GetClassType above does it. A slot holds an object as TYPE_REFFER, so
// asking the slot must reach the object, or every answer here would be "a reference" — the class of
// the wrapper rather than of what stands in it.
bool ibValue::AdjustOutValue(const ibValue& varValue, ibValue& out) const
{
	if (m_pRef != nullptr && IsReference())
		return GetRef()->AdjustOutValue(varValue, out);

	const ibClassId& limit = GetClassType();
	if (varValue.GetClassType() == limit) {
		out = varValue;
		return true;
	}

	// ⚠ …AND OTHERWISE THE EMPTY VALUE OF THE LIMIT, not nothing: whoever asked gets a value of the
	// right type either way, so the type of the answer is the answer to "what does this narrow to"
	// without a second question being asked (Max, 2026-09-24). A class the registry cannot make — a
	// application whose metaobjects were described but not registered, a headless tool before it
	// opens a base — is the undefined value, as it is everywhere else this asks.
	out = IsRegisterCtor(limit) ? CreateObject(limit) : ibValue();
	return false;
}

bool ibChoiceCondition::Matches(const ibValue& value) const
{
	ibValue judged = value;   // a field's value is not read through a const one
	for (const std::pair<const ibString, ibValue>& parameter : m_parameters) {
		const long place = judged.FindProp(parameter.first);
		ibValue held;
		if (place != ibNOT_FOUND && !(judged.GetPropVal(place, held) && held.CompareValueEQ(parameter.second)))
			return false;
	}
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

// The primitives' names are the core's one table (core/core.h, GetNameObjectFromVT).
PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_EMPTY), ibValueTypes::TYPE_EMPTY, g_valueUndefinedCLSID);

PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_BOOLEAN), ibValueTypes::TYPE_BOOLEAN, g_valueBooleanCLSID);
PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_NUMBER), ibValueTypes::TYPE_NUMBER, g_valueNumberCLSID);
PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_DATE), ibValueTypes::TYPE_DATE, g_valueDateCLSID);
PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_STRING), ibValueTypes::TYPE_STRING, g_valueStringCLSID);

PRIMITIVE_TYPE_REGISTER(ibValue, GetNameObjectFromVT(ibValueTypes::TYPE_NULL), ibValueTypes::TYPE_NULL, g_valueNullCLSID);