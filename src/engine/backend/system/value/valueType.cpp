////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : type unit
////////////////////////////////////////////////////////////////////////////

#include "valueType.h"
#include "valueGuid.h"   // ibValueGuid — an identifier's empty value, and its text
#include "valueArray.h"

//////////////////////////////////////////////////////////////////////


//////////////////////////////////////////////////////////////////////

ibValueType::ibValueType(const ibClassId& clsid) :
	ibValue(ibValueTypes::TYPE_VALUE, true)
{
	m_clsid = clsid;
}

#include "backend/metadataApplication.h"
#include "core/stringTokenizer.h"   // ibSplit — the type names a call lists
#include "core/serialize/dataBuilder.h"   // the packed form (DoSerialize / DoDeserialize)

ibValueType::ibValueType(const ibString& typeName) :
	ibValue(ibValueTypes::TYPE_VALUE, true)
{
	m_clsid = activeMetaData->GetIdObjectFromString(typeName);
}

ibValueType::ibValueType(const ibValue& cObject) :
	ibValue(ibValueTypes::TYPE_VALUE, true)
{
	m_clsid = cObject.GetClassType();
}

ibValueType::ibValueType(const ibValueType& cType) :
	ibValue(ibValueTypes::TYPE_VALUE, true)
{
	m_clsid = cType.m_clsid;
}

ibString ibValueType::GetString() const
{
	return activeMetaData->GetNameObjectFromId(m_clsid);
}

// The empty type packs nothing, as the client's own empty one comes (Advanced search over a column of types).
bool ibValueType::DoSerialize(ibDataNode& node) const
{
	if (m_clsid == 0)
		return true;
	ibDataValue described;
	if (!ibTypeDescriptionMemory::WriteNode(described, GetOwnerTypeDescription()))
		return false;
	node.AddField(kValueFieldData, described);   // the payload, as every value's is
	return true;
}

bool ibValueType::DoDeserialize(const ibDataNode& node)
{
	const auto described = node.FindField(kValueFieldData);
	if (!described) {
		m_clsid = 0;
		return true;
	}
	ibTypeDescription read;
	if (!ibTypeDescriptionMemory::ReadNode(*described, read) || read.GetClsidCount() != 1)
		return false;
	m_clsid = read.GetFirstClsid();
	return true;
}

// The same naming door a single type uses, once per admitted type. Asked of the METADATA, so a
// application-specific reference reads as "CatalogRef.Goods" rather than a number.
ibString ibValueTypeDescription::GetString() const
{
	ibString presentation;
	for (const ibClassId& clsid : m_typeDesc.GetClsidList()) {
		if (!presentation.IsEmpty())
			presentation << ibT(", ");
		// …with no application open, the value registry's own: a primitive, a table (AdjustValue, below, the same).
		presentation << (activeMetaData != nullptr ? activeMetaData->GetNameObjectFromId(clsid) : ibValue::GetNameObjectFromId(clsid));
	}
	return presentation;
}

bool ibValueTypeDescription::CompareValueEQ(const ibVariant& cParam) const
{
	ibValueTypeDescription* other = nullptr;
	return cParam.ConvertToValue(other) && m_typeDesc == other->m_typeDesc;
}

//////////////////////////////////////////////////////////////////////

#include "backend/system/systemManager.h"

// A DESCRIPTION ALLOWS WHAT ONE OF ITS TYPES ALLOWS — each asked by its own gate
// (ibCtorAbstractType::AllowValue), so a family answers for its members and a characteristic for the
// types of its chart.
//
// ⭐ A DYNAMIC TYPE ANSWERS FROM ITS ID, its gate not looked up. Each admits its own class, and a barrier
// (`CatalogRef`, `AnyRef`) the classes its bits spell — clsid_admits, the comparison those gates make
// themselves; the lookup was paid on every write of a reference and every event raised. A characteristic
// admits the types of its chart, which no bit says: its gate is asked.
bool ibValueTypeDescription::AllowValue(const ibTypeDescription& typeDescription, const ibClassId& clsid, const ibMetaData* source)
{
	for (const ibClassId& declared : typeDescription.GetClsidList()) {
		if (IsMetaValue(declared) && !IsCharacteristic(declared)) {
			if (clsid_admits(declared, clsid))
				return true;
			continue;
		}
		const ibCtorAbstractType* gate = source != nullptr
			? source->GetAvailableCtor(declared) : ibValue::GetAvailableCtor(declared);
		if (gate != nullptr && gate->AllowValue(clsid))
			return true;
	}
	return false;
}

ibValue ibValueTypeDescription::AdjustValue(const ibTypeDescription& typeDescription,
	const ibMetaData* metaData)
{
	if (!typeDescription.IsOk())
		return ibEmptyValue;

	if (typeDescription.GetClsidCount() == 1) {

		const ibClassId& clsid = typeDescription.GetFirstClsid();

		// 🛑 THE PROCESS MAY HAVE NO ACTIVE APPLICATION AT ALL - a headless tool before it opens one, a test.
		// This went to `activeMetaData->` unasked, and the column codec reached here with the metadata it had
		// been handed left behind (columnCodec.cpp), so reading a cell whose tag the result does not carry was
		// an access violation instead of the typed empty value it is documented to answer (2026-09-20). What
		// the value registry can make by itself - a primitive - it makes; anything that needs an application
		// and has none is the empty value.
		//
		// ⭐ AND THE QUESTION IS ASKED ON EVERY ROAD, not only that one. A class the registry does not know
		// cannot be made by any of the three, and asking for it anyway is a refusal thrown at a caller that
		// only wanted to know what an empty cell of this column looks like: an application whose metaobjects
		// were built without runtime objects has the type DESCRIBED and not REGISTERED, and the IN-set fold
		// met exactly that (ComputedServerFix.In_AnEmptyReferenceAmongTheValuesGoesPairByPair, 2026-09-24).
		//
		// 🛑 …ASKED OF THE ONE THAT WILL MAKE IT, as the overload below already asks. An application's own
		// types - a catalog's reference, an enumeration's member - are registered in ITS image, and the value
		// registry has never heard of them: asked there, every reference column's typed empty came back
		// untyped, and a ledger balance split one item into two rows over a currency stored empty in two ways
		// (TypedEmpty tests, 2026-09-26). The metadata answers for its own image and falls through to the
		// value registry itself.
		if (const ibMetaData* const owner = (metaData != nullptr) ? metaData : activeMetaData)
			return owner->IsRegisterCtor(clsid) ? owner->CreateObject(clsid) : ibValue();   // …given nothing, the empty value of the type

		// …and with no application, what the class makes, not initialised: that is `New`'s, and `New Guid` is an identifier just made.
		const ibCtorAbstractType* const typeCtor = ibValue::GetAvailableCtor(clsid);
		return typeCtor != nullptr ? typeCtor->CreateObject() : ibValue();
	}

	return ibEmptyValue;
}

// A description that says nothing hands the value back untouched (below), so a value its caller is done
// with goes back without a copy: a table loaded from rows that die with it (ibQueryRamTable::ToValueTable)
// moves every cell of an untyped column — a LINQ answer's columns are all untyped, and a value table's column
// given no type is Any, which is the description that lists nothing. Anything else the description says is
// answered by the overload below, as for any other value.
ibValue ibValueTypeDescription::AdjustValue(const ibTypeDescription& typeDescription, ibValue&& varValue,
	const ibMetaData* metaData)
{
	if (!typeDescription.IsOk())
		return std::move(varValue);
	return AdjustValue(typeDescription, static_cast<const ibValue&>(varValue), metaData);
}

ibValue ibValueTypeDescription::AdjustValue(const ibTypeDescription& typeDescription, const ibValue& varValue,
	const ibMetaData* metaData)
{
	if (!typeDescription.IsOk())
		return varValue;

	if (typeDescription.ContainType(varValue.GetClassType())) {
		ibValueTypes vt = ibValue::GetVTById(varValue.GetClassType());
		if (vt < ibValueTypes::TYPE_REFFER) {
			if (vt == ibValueTypes::TYPE_NUMBER)
				return ibValue(typeDescription.Adjust(varValue.GetNumber()));
			else if (vt == ibValueTypes::TYPE_DATE)
				return ibValue(typeDescription.Adjust(varValue.GetDate()));
			else if (vt == ibValueTypes::TYPE_STRING)
				return ibValue(typeDescription.Adjust(varValue.GetString()));
		}
		return varValue;
	}

	// The same rule as the overload above: the metadata handed in, else the active one - and with neither
	// (a headless tool before it opens a base, a test) what the value registry can make by itself.
	const ibMetaData* const source = metaData != nullptr ? metaData : activeMetaData;

	// ⭐ NOT NAMED IS NOT REFUSED. A declared type may admit a class that is not its own — a family
	// (`AnyRef`, `DocumentRef`) its members, a characteristic the types of its chart — and the type's own
	// gate says so: AllowValue, the question the interpreter asks a typed variable (OPER_SET_TYPE). A value
	// a declared type admits passes as it is.
	//
	// 🛑 IT WAS NOT ASKED HERE (#157). A reference written into an attribute declared `DocumentRef` is a
	// `DocumentRef.Other`, not the family's own id, so the search above missed and the branch below built
	// the family's empty value in its place. A value the declared types do not admit — a catalog's
	// reference there — still becomes empty, as it does in a composite declaration.
	//
	// The empty value is not put to the gates — every one lets it through — and becomes below the empty
	// value of what is declared (0, an empty date, an empty reference).
	const ibClassId clsid = varValue.GetClassType();
	if (clsid != g_valueUndefinedCLSID && AllowValue(typeDescription, clsid, source))
		return varValue;

	if (typeDescription.GetClsidCount() == 1) {

		if (source != nullptr ? source->IsRegisterCtor(typeDescription.GetFirstClsid())
			: ibValue::IsRegisterCtor(typeDescription.GetFirstClsid())) {

			ibValueTypes vt = ibValue::GetVTById(typeDescription.GetFirstClsid());
			if (vt < ibValueTypes::TYPE_REFFER) {
				// 🛑 A VALUE THAT IS *NOT* OF THE TYPE reaches here, and is read as it first - an unlimited string
				// handed back an Undefined as it came, where its siblings handed back a number and a date: a
				// characteristic whose kind says "string" was cleared to Undefined instead of "", and the cell threw
				// away whatever was typed into it, having nothing to read it by (2026-09-23)
				// ⭐ …AND AN EMPTY TEXT IS NO FIGURE, so it reads as the empty number. Read as a figure it is refused
				// since #646 (a text that is not wholly a number), and a form attribute changed from String to Number
				// threw half-way through and stayed in the form (2026-11-14). A text that IS something and is not a
				// number is still refused, as everywhere a figure is read.
				if (vt == ibValueTypes::TYPE_NUMBER)
					return ibValue(typeDescription.Adjust(varValue.IsEmpty() ? ibNumber() : varValue.GetNumber()));
				else if (vt == ibValueTypes::TYPE_DATE)
					return ibValue(typeDescription.Adjust(varValue.GetDate()));
				else if (vt == ibValueTypes::TYPE_STRING)
					return ibValue(typeDescription.Adjust(varValue.GetString()));
				// …and a Boolean reads the value as one, as its three siblings do. It fell through to the empty
				// Boolean below, so a 1 written into a Boolean field — or `CAST(1 AS Boolean)` — was `False`.
				else if (vt == ibValueTypes::TYPE_BOOLEAN) {
					return ibValue(varValue.GetBoolean());
				}
			}
			// …and an identifier its text, one that spells none refused as a figure's is (GuidOf).
			else if (typeDescription.GetFirstClsid() == g_valueGuidCLSID && varValue.GetType() == ibValueTypes::TYPE_STRING)
				return new ibValueGuid(GuidOf(varValue));

			return AdjustValue(typeDescription, source);   // nothing of it fits: the empty value of what is declared
		}
	}
	return ibEmptyValue;
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////

// ⭐⭐ A TYPE NAMED AT RUN TIME WITHOUT A QUALIFIER LIMITS NOTHING. `ibTypeData`'s own defaults — ten digits
// and no fraction, ten characters, a date without its time — are what the studio gives a NEW ATTRIBUTE,
// and they reached every description a script built: `New TypeDescription("String")` cut a text to ten
// characters, "Number" rounded to a whole number, "Date" dropped the time, and a value table's column added
// without a type kept the first ten characters of whatever was written into it (measured 2026-09-21).
//
// No qualifier means no limit: precision 0 (AdjustValue does not round), a date with its time, length 0
// (already "unlimited" to AdjustValue). The studio's defaults stay where they belong — on a new attribute,
// whose type becomes a column in the database and has to say how wide it is.
ibTypeDescription::ibTypeData ibValueTypeDescription::Unqualified()
{
	return ibTypeDescription::ibTypeData(ibQualifierNumber(0, 0),
		ibQualifierDate(ibDateFractions::ibDateFractions_DateTime), ibQualifierString(0));
}

ibTypeDescription ibValueType::GetOwnerTypeDescription() const
{
	return ibTypeDescription(GetOwnerTypeClass(), ibValueTypeDescription::Unqualified());
}

ibValueTypeDescription::ibValueTypeDescription() :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true){
}

ibValueTypeDescription::ibValueTypeDescription(ibValueType* valueType) :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_typeDesc({ valueType ? valueType->GetOwnerTypeClass() : 0 }, Unqualified()){
}

ibValueTypeDescription::ibValueTypeDescription(ibValueType* valueType, ibValueQualifierNumber* qNumber, ibValueQualifierDate* qDate, ibValueQualifierString* qString) :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_typeDesc({ valueType ? valueType->GetOwnerTypeClass() : 0 },
		(qNumber ? *qNumber : Unqualified().GetNumberQualifier()), (qDate ? *qDate : Unqualified().GetDateQualifier()), (qString ? *qString : Unqualified().GetStringQualifier())){
}

ibValueTypeDescription::ibValueTypeDescription(const ibTypeDescription& typeDescription)
	: ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_typeDesc(typeDescription){
}

ibValueTypeDescription::ibValueTypeDescription(const std::vector<ibClassId>& array) :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_typeDesc(array, Unqualified()){
}

ibValueTypeDescription::ibValueTypeDescription(const std::vector<ibClassId>& array, ibValueQualifierNumber* qNumber, ibValueQualifierDate* qDate, ibValueQualifierString* qString) :
	ibValueStaticMembers(ibValueTypes::TYPE_VALUE, true), m_typeDesc(array,
		(qNumber ? *qNumber : Unqualified().GetNumberQualifier()), (qDate ? *qDate : Unqualified().GetDateQualifier()), (qString ? *qString : Unqualified().GetStringQualifier())){
}

ibValueTypeDescription::~ibValueTypeDescription()
{
}

// `given` taken as the qualifier of this kind, once: a second of the same is none.
template <typename T>
static bool TakeQualifier(const ibValue& given, T*& qualifier)
{
	return qualifier == nullptr && given.ConvertToValue(qualifier);
}

bool ibValueTypeDescription::Init(ibValue** paParams, const long lSizeArray)
{
	if (lSizeArray < 1)
		return false;

	// A qualifier not given limits nothing (Unqualified); the ones given override it — the same three whatever names
	// the types. EACH SAYS ITSELF WHAT IT LIMITS, so it is taken wherever it stands: read by place, a string's length given in
	// the number's was lost without a word (#1064).
	ibValueQualifierNumber* qNumber = nullptr;
	ibValueQualifierDate* qDate = nullptr;
	ibValueQualifierString* qString = nullptr;
	for (long i = 1; i < lSizeArray; i++) {
		const ibValue& given = *paParams[i];
		if (given.GetType() == ibValueTypes::TYPE_EMPTY)
			continue;   // left out
		if (!TakeQualifier(given, qNumber) && !TakeQualifier(given, qDate) && !TakeQualifier(given, qString))
			ibBackendRuntimeException::Error(
				_("TypeDescription: argument %d is a qualifier - QualifierNumber, QualifierDate or QualifierString, one of each - and not '%s'"),
				static_cast<int>(i + 1), given.GetClassName());
	}
	const ibTypeDescription::ibTypeData none = Unqualified();
	const ibQualifierNumber number = qNumber != nullptr ? qNumber->m_qNumber : none.GetNumberQualifier();
	const ibQualifierDate date = qDate != nullptr ? qDate->m_qDate : none.GetDateQualifier();
	const ibQualifierString string = qString != nullptr ? qString->m_qString : none.GetStringQualifier();
	const ibTypeDescription::ibTypeData qualifiers(number, date, string);
	m_typeDesc.SetTypeData(qualifiers);

	// The types go through the description's door: Any is taken as nothing there (typeDescription.h).
	if (paParams[0]->GetType() == ibValueTypes::TYPE_STRING) {
		// "Number, String" is several types, not one constructor name. A single name is the
		// one-element case of the same list. A name that is not a type fails the whole description.
		//
		// A name is asked of the application, which answers its own and the value registry's behind
		// them (ibMetaData::IsRegisterCtor). A process with no base has the registry alone.
		const ibMetaData* const metaData = ibApplicationInstance::GetActiveMetaData(ibApplicationInstance::Get(/*required*/ false));
		std::vector<ibClassId> types;
		for (ibString name : ibSplit(paParams[0]->GetString(), ibT(','), ibT('\0'))) {
			name.Trim(true).Trim(false);
			if (name.IsEmpty())
				continue;
			if (metaData != nullptr ? !metaData->IsRegisterCtor(name) : !ibValue::IsRegisterCtor(name))
				return false;
			types.push_back(metaData != nullptr ? metaData->GetIdObjectFromString(name) : ibValue::GetIdObjectFromString(name));
		}
		if (types.empty())
			return false;
		for (const ibClassId clsid : types)
			m_typeDesc.AppendMetaType(clsid, qualifiers);
		return true;
	}

	ibValueArray* valArray = nullptr;
	if (paParams[0]->ConvertToValue(valArray)) {
		for (unsigned int i = 0; i < valArray->Count(); i++) {
			ibValue retValue; valArray->GetAt(i, retValue);
			ibValueType* valType = CastValue<ibValueType>(retValue);
			ibASSERT(valType);
			m_typeDesc.AppendMetaType(valType->GetOwnerTypeClass(), qualifiers);
		}
		/*std::sort(m_listTypeClass.begin(), m_listTypeClass.end(), [](const ibClassId& a, const ibClassId& b) {
			return a < b; }
		);*/
		return true;
	}

	ibValueType* valType = nullptr;
	if (paParams[0]->ConvertToValue(valType)) {
		m_typeDesc.AppendMetaType(valType->GetOwnerTypeClass(), qualifiers);
		return true;
	}

	return false;
}

bool ibValueTypeDescription::AdjustOutValue(const ibValue& varValue, ibValue& out) const
{
	// A DESCRIPTION OF NOTHING NARROWS NOTHING, and the value passes as it came — the same answer the
	// two-argument form above gives for it.
	if (!m_typeDesc.IsOk()) {
		out = varValue;
		return true;
	}

	// ⚠ AND A VALUE THE DESCRIPTION DOES NOT NAME COMES BACK AS THE EMPTY VALUE OF WHAT IT DOES —
	// `false` with a value of the right type in hand, never nothing. The narrowing is what the field
	// then holds, and its TYPE is what a caller asking "what does this narrow to" reads off it, so the
	// question is asked once (Max, 2026-09-24). The place that watches for a value going in and not
	// coming out is ibChoiceLinkResolver::Adjust, which says so in the journal.
	//
	// A value one of the declared types ADMITS came out as it went in, and says so — the same gate
	// AdjustValue passed it by.
	out = AdjustValue(m_typeDesc, varValue);
	const ibClassId clsid = varValue.GetClassType();
	return m_typeDesc.ContainType(clsid)
		|| (clsid != g_valueUndefinedCLSID && AllowValue(m_typeDesc, clsid, activeMetaData));
}

bool ibValueTypeDescription::ContainType(const ibValue& cType) const
{
	ibValueType* valueType = CastValue<ibValueType>(cType);
	ibASSERT(valueType);
	// The range ended at begin(), so the search was over NOTHING: find always answered begin(), and
	// comparing that with end() made the result "yes" for every type whenever the list was not empty.
	return m_typeDesc.ContainType(valueType->GetOwnerTypeClass());
}

ibValue ibValueTypeDescription::AdjustValue() const
{
	return AdjustValue(m_typeDesc);
}

ibValue ibValueTypeDescription::AdjustValue(const ibValue& varValue) const
{
	return AdjustValue(m_typeDesc, varValue);
}

bool ibValueTypeDescription::DoSerialize(ibDataNode& node) const
{
	ibDataValue described;
	if (!ibTypeDescriptionMemory::WriteNode(described, m_typeDesc))
		return false;
	node.AddField(kValueFieldData, described);   // the payload, as every value's is
	return true;
}

bool ibValueTypeDescription::DoDeserialize(const ibDataNode& node)
{
	const auto described = node.FindField(kValueFieldData);
	if (!described)
		return false;
	ibTypeDescription read;
	if (!ibTypeDescriptionMemory::ReadNode(*described, read))
		return false;
	m_typeDesc = read;
	return true;
}

ibValue ibValueTypeDescription::Types() const
{
	ibValueArray* arr = new ibValueArray();
	for (auto clsid : m_typeDesc.GetClsidList())
		arr->Add(new ibValueType(clsid));
	return arr;
}

enum Func {
	enContainsType = 0,
	enAdjustValue,
	enTypes
};

// Bound contributor (push). Build() Clear()s before running this, so no
// ClearHelper() here. Type-invariant — ctx unused.
void ibValueTypeDescription_BindNames(ibValue::ibMemberTable& helper, const ibValue* /*ctx*/)
{
	helper.AppendConstructor(4, ibT("typeDescription(type, qNumber, qDate, qString)"));

	helper.AppendFunc(ibT("ContainType"), 1, ibT("containsType(type : type)"));
	helper.AppendFunc(ibT("AdjustValue"), 1, ibT("AdjustValue(value = undefined : any"));
	helper.AppendFunc(ibT("Types"), ibT("Types()"));
}

// Population lives in ibValueTypeDescription_BindNames above, run lazily by
// ibValue::EnsureBuilt() on first GetPMethods() — a per-instance member table
// built once on first access (thread-safe lazy build). PrepareNames() is gone.

bool ibValueTypeDescription::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enContainsType:
		pvarRetValue = ContainType(*paParams[0]);
		return true;
	case enAdjustValue: {
		// TWO CALLS, TWO MEANINGS: with a value it CONVERTS that value, without one it BUILDS an empty
		// one of this type. The no-argument line used to run unconditionally right after the other, so
		// the converted result was computed and then thrown away — `Type.AdjustValue("45.2")` answered
		// an empty number instead of 45.2, and every caller filling characteristics from raw text got
		// blanks that looked like an unfilled source rather than a lost conversion.
		pvarRetValue = lSizeArray > 0 && paParams != nullptr
			? AdjustValue(*paParams[0])
			: AdjustValue();
		return true;
	}
	case enTypes:
		pvarRetValue = Types();
		return true;
	}

	return false;
}

//**********************************************************************
//*                            Qualifiers                              *
//**********************************************************************

#include "backend/compiler/enumUnit.h"
#include "backend/backend_exception.h"

// The two closed sets a qualifier is written with — so `QualifierDate` has something to be given at all.
class ibValueEnumDateFractions : public ibValueEnumeration<ibDateFractions> {
public:
	ibValueEnumDateFractions() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibDateFractions::ibDateFractions_Date,     ibT("Date"),     ibTRANSLATE("Date"));
		AddEnumeration(ibDateFractions::ibDateFractions_Time,     ibT("Time"),     ibTRANSLATE("Time"));
		AddEnumeration(ibDateFractions::ibDateFractions_DateTime, ibT("DateTime"), ibTRANSLATE("Date and time"));
	}
};

class ibValueEnumAllowedLength : public ibValueEnumeration<ibAllowedLength> {
public:
	ibValueEnumAllowedLength() : ibValueEnumeration() {}
	virtual void CreateEnumeration() override {
		AddEnumeration(ibAllowedLength::ibAllowedLength_Variable, ibT("Variable"), ibTRANSLATE("Variable"));
		AddEnumeration(ibAllowedLength::ibAllowedLength_Fixed,    ibT("Fixed"),    ibTRANSLATE("Fixed"));
	}
};

// 🛑 A QUALIFIER TAKES ITS ARGUMENTS. The three had no Init of their own, so the base answered every
// `New QualifierNumber(15, 2)` by ignoring what was given: the qualifier kept the default ten digits and
// no fraction, and `New TypeDescription("Number", New QualifierNumber(15, 2))` rounded 0.25 to 0 — no
// fraction could be declared from a script at all (measured 2026-09-21). Given nothing, a qualifier
// limits nothing, the same as a description that names none (ibValueTypeDescription::Unqualified).
bool ibValueQualifierNumber::Init()
{
	m_qNumber = ibValueTypeDescription::Unqualified().GetNumberQualifier();
	return true;
}

bool ibValueQualifierNumber::Init(ibValue** paParams, const long lSizeArray)
{
	const long precision = lSizeArray > 0 ? paParams[0]->GetInteger() : 0;
	const long scale     = lSizeArray > 1 ? paParams[1]->GetInteger() : 0;
	if (precision < 0 || precision > ibQualifierNumber::kMaxPrecision)
		ibBackendRuntimeException::Error(_("QualifierNumber: the number of digits is from 0 (no limit) to 38, not %d"), (int)precision);
	if (scale < 0 || (precision > 0 && scale > precision))
		ibBackendRuntimeException::Error(_("QualifierNumber: the digits after the point are from 0 to the number of digits, not %d"), (int)scale);
	m_qNumber = ibQualifierNumber(static_cast<unsigned char>(precision), static_cast<char>(scale),
		lSizeArray > 2 && paParams[2]->GetBoolean());
	return true;
}

bool ibValueQualifierDate::Init()
{
	m_qDate = ibValueTypeDescription::Unqualified().GetDateQualifier();
	return true;
}

bool ibValueQualifierDate::Init(ibValue** paParams, const long lSizeArray)
{
	m_qDate = ibValueTypeDescription::Unqualified().GetDateQualifier();
	if (lSizeArray > 0 && !paParams[0]->IsEmpty())
		m_qDate = ibQualifierDate(paParams[0]->ConvertToEnumValue<ibDateFractions>());
	return true;
}

bool ibValueQualifierString::Init()
{
	m_qString = ibValueTypeDescription::Unqualified().GetStringQualifier();
	return true;
}

bool ibValueQualifierString::Init(ibValue** paParams, const long lSizeArray)
{
	const long length = lSizeArray > 0 ? paParams[0]->GetInteger() : 0;
	if (length < 0 || length > ibQualifierString::kMaxLength)
		ibBackendRuntimeException::Error(_("QualifierString: the length is from 0 (no limit) to 65535, not %d"), (int)length);
	m_qString = ibQualifierString(static_cast<unsigned short>(length),
		lSizeArray > 1 && !paParams[1]->IsEmpty() ? paParams[1]->ConvertToEnumValue<ibAllowedLength>()
		                                          : ibAllowedLength::ibAllowedLength_Variable);
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueType, "Type", g_valueTypeCLSID);
VALUE_TYPE_REGISTER(ibValueTypeDescription, "TypeDescription", value_to_clsid("VL_TYPED"));

VALUE_TYPE_REGISTER(ibValueQualifierNumber, "QualifierNumber", value_to_clsid("VL_QNUM"));
VALUE_TYPE_REGISTER(ibValueQualifierDate, "QualifierDate", value_to_clsid("VL_QDAT"));
VALUE_TYPE_REGISTER(ibValueQualifierString, "QualifierString", value_to_clsid("VL_QSTR"));

ENUM_TYPE_REGISTER(ibValueEnumDateFractions, "DateFractions", enum_to_clsid("EN_DFRAC"));
ENUM_TYPE_REGISTER(ibValueEnumAllowedLength, "AllowedLength", enum_to_clsid("EN_ALLEN"));
