#include "core/description/typeDescription.h"
#include "core/memory/memoryBuffer.h"
#include "core/serialize/dataBuilder.h"   // ibDataNode / ibDataValue (Child + Array)
#include "core/fnumber.h"                 // …and the values the qualifiers shape (Adjust)
#include "core/fdatetime.h"
#include "core/fstring.h"

#include <algorithm>                      // std::max — the digits a number's qualifier leaves before its point
#include <limits>                         // what a qualifier's field holds

////////////////////////////////////////////////////////////////////////

ibNumber ibQualifierNumber::Adjust(const ibNumber& value) const
{
	ibNumber number = value;
	if (m_precision > 0) {
		number = number.Round(m_scale);
		// (a description written before the scale was kept within the precision is read back as written)
		const int digits = std::max(0, static_cast<int>(m_precision) - static_cast<int>(m_scale));
		// ⭐ Rounded to `scale` digits, a number is past the largest the qualifier holds (10^digits - 10^-scale)
		// exactly when it reaches 10^digits — so that largest one, which takes a long division to build, is built
		// only for a number that has to be cut to it. Built for every number, it was ~50 µs per read of a value
		// table's number cell, which retypes on read (Debug, 2026-11-14: a FIFO walk over 2 766 lots).
		const ibNumber limit = ibNumber(10).Pow(digits);
		if ((number.IsSign() ? -number : number) >= limit) {
			const ibNumber most = limit - ibNumber(1) / ibNumber(10).Pow(static_cast<int>(m_scale));
			number = number.IsSign() ? -most : most;
		}
	}
	if (m_nonNegative && number.IsSign())
		number = ibNumber(0);
	return number;
}

ibDateTime ibQualifierDate::Adjust(const ibDateTime& value) const
{
	switch (m_dateTime) {
	case ibDateFractions::ibDateFractions_Date: return value.GetDayStart();
	case ibDateFractions::ibDateFractions_Time: return ibDateTime(value - value.GetDayStart());
	default:                                    return value;
	}
}

ibString ibQualifierString::Adjust(const ibString& value) const
{
	if (m_length == 0)
		return value;
	ibString text = value.length() > m_length ? value.Left(m_length) : value;
	if (m_allowedLength == ibAllowedLength::ibAllowedLength_Fixed && text.length() < m_length)
		text.Pad(m_length - text.length());
	return text;
}

ibNumber ibTypeDescription::Adjust(const ibNumber& value) const   { return GetNumberQualifier().Adjust(value); }
ibDateTime ibTypeDescription::Adjust(const ibDateTime& value) const { return GetDateQualifier().Adjust(value); }
ibString ibTypeDescription::Adjust(const ibString& value) const   { return GetStringQualifier().Adjust(value); }

// NULL is a type of its own (`NULL AS X`) and adds none: `NULL AS CorrAccount` is how a branch says it has no such field. A
// number keeps the most whole digits and the most decimals of the two, and no limit on either side is no limit; a string the
// longer length, no limit winning, fixed only when both are; a date its time when either has it. Taking one side's qualifiers
// instead narrows the other's values to them: `ISNULL(Quantity, 0)` took the literal's Number(10, 0) and read 3.4 as 3 (#833).
//
// ⭐ ONE ANSWER FOR EVERY PLACE THAT PUTS TWO TOGETHER: the spread of a CASE and the twin of a union took the first one's
// qualifiers of their own accord, and 8137.5 beside a whole number was read a level down as 8138 (2026-12-31).
ibTypeDescription ibTypeDescription::Union(const ibTypeDescription& other) const
{
	const auto isNull = [](const ibTypeDescription& type) { return type.GetClsidCount() == 1 && type.ContainType(g_valueNullCLSID); };
	if (isNull(*this) && other.GetClsidCount() > 0)
		return other;
	if (isNull(other) && GetClsidCount() > 0)
		return *this;
	std::vector<ibClassId> classes = GetClsidList();
	for (const ibClassId& clsid : other.GetClsidList())
		if (!ContainType(clsid))
			classes.push_back(clsid);
	// A class only one of them has keeps that one's qualifiers.
	const auto of = [](ibValueTypes type, const ibTypeDescription& one, const ibTypeDescription& another) -> const ibTypeDescription& {
		return one.ContainType(type) || !another.ContainType(type) ? one : another;
	};

	const ibQualifierNumber& numberHere  = of(ibValueTypes::TYPE_NUMBER, *this, other).GetNumberQualifier();
	const ibQualifierNumber& numberThere = of(ibValueTypes::TYPE_NUMBER, other, *this).GetNumberQualifier();
	ibQualifierNumber number(0, 0, numberHere.m_nonNegative && numberThere.m_nonNegative);
	if (numberHere.m_precision > 0 && numberThere.m_precision > 0) {
		const int scale = std::max(numberHere.m_scale, numberThere.m_scale);
		const int whole = std::max(numberHere.m_precision - numberHere.m_scale, numberThere.m_precision - numberThere.m_scale);
		const int precision = std::min(whole + scale, static_cast<int>(ibQualifierNumber::kMaxPrecision));
		number = ibQualifierNumber(static_cast<unsigned char>(precision), static_cast<char>(scale), number.m_nonNegative);
	}

	const ibQualifierString& stringHere  = of(ibValueTypes::TYPE_STRING, *this, other).GetStringQualifier();
	const ibQualifierString& stringThere = of(ibValueTypes::TYPE_STRING, other, *this).GetStringQualifier();
	const ibQualifierString string(
		stringHere.m_length == 0 || stringThere.m_length == 0 ? 0 : std::max(stringHere.m_length, stringThere.m_length),
		stringHere.m_allowedLength == ibAllowedLength::ibAllowedLength_Fixed && stringThere.m_allowedLength == ibAllowedLength::ibAllowedLength_Fixed
			? ibAllowedLength::ibAllowedLength_Fixed : ibAllowedLength::ibAllowedLength_Variable);

	const ibDateFractions dateHere  = of(ibValueTypes::TYPE_DATE, *this, other).GetDateQualifier().m_dateTime;
	const ibDateFractions dateThere = of(ibValueTypes::TYPE_DATE, other, *this).GetDateQualifier().m_dateTime;
	const ibQualifierDate date(dateHere == dateThere ? dateHere : ibDateFractions::ibDateFractions_DateTime);

	return ibTypeDescription(classes, number, date, string);
}

////////////////////////////////////////////////////////////////////////

namespace {

ibDataValue ReadTypeList(const ibDataNode& root)
{
	// 🛑 EITHER AREA, BECAUSE THE TEXT CANNOT SAY WHICH ONE IT CAME FROM. A node built by the
	// storage layer puts this list in the PROPERTY area — SetProperty, a dozen lines below — while a
	// node PARSED FROM JSON puts every non-object value in the FIELD area, arrays included: the
	// reader decides by the value's kind because "which area a key came from is not in the text"
	// (jsonProvider.cpp, which says so itself).
	//
	// So the two halves of one format disagreed the moment a description made the round trip
	// through text. metadata_set_type's `description` argument exists for exactly that trip - read
	// a type, add a second one to it, send it back - and the list arrived invisible: the types were
	// silently dropped, and a composite type came back as whatever the attribute already held
	// (measured over this server, 2026-09-05, on the first attempt to build one).
	//
	// ⚠ NOT FIXED IN THE JSON READER, though that is where the guess lives: arrays land in fields
	// deliberately and every other tool reads them there (`cells`, `ids`). What is wrong is a READER
	// of a node that may have come from either side insisting on one - so the reader accepts both,
	// and the writer keeps saying it the one way storage expects.
	ibDataValue typesVal = root.GetProperty(ibT("Types"));

	if (typesVal.Kind() != ibDataKind::Array) {
		if (auto fromField = root.FindField(ibT("Types")))
			typesVal = *fromField;
	}
	return typesVal;
}

ibClassId ReadTypeId(const ibDataNode& entry)
{
	// EITHER SPELLING OF THE ID. It is written as text now, so that it survives a trip
	// through JSON (see WriteNode); an application written before that holds a number, and
	// both mean the same thing.
	auto tid = entry.FindField(ibT("TypeId"));
	if (!tid)
		return 0;

	if (tid->Kind() == ibDataKind::String) {
		unsigned long long parsed = 0;
		if (tid->AsString().ToULongLong(&parsed))
			return (ibClassId)parsed;
		return 0;
	}
	return (ibClassId)tid->AsInt();
}

}

// node form (mirrors LoadData/SaveData over ibDataValue): Child{ types: [ { TypeId } … ],
// qualifier fields }. Each entry pairs a clsid with only the qualifier that applies
// (number -> precision/scale, date -> fraction, string -> length); a reference type
// has none. One source of truth — ibPropertyType and predefined attributes both call.
bool ibTypeDescriptionMemory::ReadNode(const ibDataValue& value, ibTypeDescription& typeDesc)
{
	const auto root = value.AsChild(); // throws on wrong kind; null when absent
	if (!root)
		return false;

	// A node with no list of types says nothing of the type, and the one standing stays: every written one has the list,
	// an empty one too (WriteNode); an attribute saved before its type could be chosen has none.
	const ibDataValue typesVal = ReadTypeList(*root);
	if (typesVal.Kind() != ibDataKind::Array)
		return true;

	// 🛑 A QUALIFIER ITS FIELD CANNOT HOLD IS REFUSED, NOT CUT (#646). A length of 70000 was read as 4464 and
	// 300 digits as 44 — a declaration nobody made, which the apply then built a column for. Asked before
	// anything is touched, so a refused shape leaves the description as it was. The bound is the field's own and
	// no more: an application loads through here, and its file reads as it was written — 44 digits saved before
	// stay 44, for the apply's DDL to refuse; refused here, the attribute would keep its default type without a
	// word. What a qualifier may say is its door's (QualifierNumber, the studio, metadata_set_type).
	const std::int32_t precision = root->GetValue<std::int32_t>(ibT("Precision"));
	const std::int32_t scale = root->GetValue<std::int32_t>(ibT("Scale"));
	const std::int32_t length = root->GetValue<std::int32_t>(ibT("Length"));
	if (precision < 0 || precision > std::numeric_limits<decltype(ibQualifierNumber::m_precision)>::max())
		return false;
	if (scale < 0 || scale > std::numeric_limits<decltype(ibQualifierNumber::m_scale)>::max())
		return false;
	if (length < 0 || length > std::numeric_limits<decltype(ibQualifierString::m_length)>::max())
		return false;

	typeDesc.ClearMetaType();

	for (const ibDataValue& item : typesVal.AsArray()) {
		const auto entry = item.AsChild();
		if (!entry)
			continue;
		const ibClassId clsid = ReadTypeId(*entry);
		if (clsid != 0)
			typeDesc.AppendMetaType(clsid);
	}

	// restore the shared qualifier block (overwrites the per-type defaults set above)
	ibTypeDescription::ibTypeData data;
	data.SetNumber(static_cast<unsigned char>(precision), static_cast<unsigned char>(scale),
		root->GetValue<bool>(ibT("NonNegative")));
	data.SetDate((ibDateFractions)root->GetValue<std::int32_t>(ibT("DateFraction")));
	data.SetString(static_cast<unsigned short>(length),
		(ibAllowedLength)root->GetValue<std::int32_t>(ibT("AllowedLength")));
	typeDesc.SetTypeData(data);
	return true;
}

bool ibTypeDescriptionMemory::WriteNode(ibDataValue& value, const ibTypeDescription& typeDesc)
{
	auto root = std::make_shared<ibDataNode>();

	// the type list — one entry per clsid, in the description's order, the id alone: what it names is
	// asked of the application by whoever reads it.
	std::vector<ibDataValue> types;
	for (ibClassId clsid : typeDesc.GetClsidList()) {
		auto entry = std::make_shared<ibDataNode>();
		// 🛑 AS TEXT, BECAUSE A CLASS ID IS 64 BITS AND A JSON NUMBER IS A DOUBLE. String's id is
		// 125750747597698322 and comes back from JSON as 125750747597698320 — near enough to look
		// right, different enough to name nothing. A description that went out of this platform and
		// came back therefore lost every type the reader had to fall back on the id for: sent three
		// types, two arrived, and the primitive vanished without a word (measured 2026-09-05).
		//
		// ⚠ AND THE ID STAYS THE IDENTITY — resolving by NAME instead was tried and is wrong: a
		// reference type's name has the OBJECT'S name inside it (`CatalogRef.Goods`), so a rename
		// silently breaks every description that trusted it, while the id does not move (Max,
		// 2026-09-05: *"if you go looking by knowledge alone, your references will stop working"*).
		// No name is written beside it: the id alone is what the schema keeps (Max, 2026-10-12).
		//
		// Read back as either — see ReadNode. An application written before this holds a number.
		entry->AddField(ibT("TypeId"),
			ibDataValue::String(ibString::Format(ibT("%llu"), (unsigned long long)clsid)));
		types.push_back(ibDataValue::Child(entry));
	}
	root->SetProperty(ibT("Types"), ibDataValue::Array(types));

	// the qualifier — ONE shared block (ibTypeData holds all three), no per-type branching
	const ibTypeDescription::ibTypeData& data = typeDesc.GetTypeData();
	root->SetValue(ibT("Precision"),    (std::int32_t)data.GetPrecision());
	root->SetValue(ibT("Scale"),        (std::int32_t)data.GetScale());
	root->SetValue(ibT("NonNegative"),  data.IsNonNegative());
	root->SetValue(ibT("DateFraction"), (std::int32_t)data.GetDateFraction());
	root->SetValue(ibT("Length"),       (std::int32_t)data.GetLength());
	root->SetValue(ibT("AllowedLength"),(std::int32_t)data.GetAllowedLength());

	value = ibDataValue::Child(root);
	return true;
}

////////////////////////////////////////////////////////////////////////

// node form: Array[ metaId… ]. One source of truth for the meta-description list.
bool ibMetaDescriptionMemory::ReadNode(const ibDataValue& value, ibMetaDescription& metaDesc)
{
	metaDesc.ClearMetaType();
	for (const ibDataValue& item : value.AsArray()) // empty when absent; throws on wrong kind
		metaDesc.AppendMetaType(item.AsInt());
	return true;
}

// Every id as it is held. Which of them still name an object is the application's question, asked on the
// side's way out (ibBackendMetaDescriptionMemory::WriteNode), not here.
bool ibMetaDescriptionMemory::WriteNode(ibDataValue& value, const ibMetaDescription& metaDesc)
{
	std::vector<ibDataValue> ids;
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++)
		ids.push_back(ibDataValue::Int(metaDesc.GetByIdx(idx)));
	value = ibDataValue::Array(ids);
	return true;
}

//**********************************************************************************************
//*   THE COLUMN FORM — a type description that lives in a ROW, written by the column codec     *
//**********************************************************************************************

// WHAT A DESCRIPTION'S QUALIFIERS SAY IS STORED BY NUMBER — in a column's blob below and in every application's tree: a
// number here never moves; a new one takes the next free.
static_assert(ibDateFractions_Date == 0 && ibDateFractions_DateTime == 1 && ibDateFractions_Time == 2,
	"a date qualifier's fractions are a stored number");
static_assert(ibAllowedLength_Variable == 0 && ibAllowedLength_Fixed == 1, "a string qualifier's length is a stored number");

namespace {

constexpr unsigned char kTypeDescBufferVersion = 1;

void PutU32(ibMemoryBuffer& out, std::uint32_t v)
{
	out.AppendByte(static_cast<char>( v        & 0xFF));
	out.AppendByte(static_cast<char>((v >>  8) & 0xFF));
	out.AppendByte(static_cast<char>((v >> 16) & 0xFF));
	out.AppendByte(static_cast<char>((v >> 24) & 0xFF));
}

void PutU64(ibMemoryBuffer& out, std::uint64_t v)
{
	PutU32(out, static_cast<std::uint32_t>(v & 0xFFFFFFFFu));
	PutU32(out, static_cast<std::uint32_t>(v >> 32));
}

struct ibTypeDescReader {
	const unsigned char* m_data = nullptr;
	size_t               m_size = 0;
	size_t               m_pos  = 0;

	bool Take(std::uint32_t& value) {
		if (m_pos + 4 > m_size) return false;
		value = static_cast<std::uint32_t>(m_data[m_pos])
		      | (static_cast<std::uint32_t>(m_data[m_pos + 1]) <<  8)
		      | (static_cast<std::uint32_t>(m_data[m_pos + 2]) << 16)
		      | (static_cast<std::uint32_t>(m_data[m_pos + 3]) << 24);
		m_pos += 4;
		return true;
	}

	bool Take(std::uint64_t& value) {
		std::uint32_t low = 0, high = 0;
		if (!Take(low) || !Take(high)) return false;
		value = (static_cast<std::uint64_t>(high) << 32) | low;
		return true;
	}
};

} // namespace

void ibTypeDescriptionMemory::WriteBuffer(ibMemoryBuffer& out, const ibTypeDescription& typeDesc)
{
	out.SetDataLen(0);
	out.AppendByte(static_cast<char>(kTypeDescBufferVersion));

	const std::vector<ibClassId>& list = typeDesc.GetClsidList();
	PutU32(out, static_cast<std::uint32_t>(list.size()));
	for (const ibClassId& clsid : list)
		PutU64(out, static_cast<std::uint64_t>(clsid));

	// The three qualifiers, in declaration order. Fixed width each, so a reader that knows this
	// version can skip forward without parsing what it does not need.
	PutU32(out, static_cast<std::uint32_t>(typeDesc.GetPrecision()));
	PutU32(out, static_cast<std::uint32_t>(typeDesc.GetScale()));
	PutU32(out, typeDesc.IsNonNegative() ? 1u : 0u);
	PutU32(out, static_cast<std::uint32_t>(typeDesc.GetDateFraction()));
	PutU32(out, static_cast<std::uint32_t>(typeDesc.GetLength()));
	PutU32(out, static_cast<std::uint32_t>(typeDesc.GetAllowedLength()));
}

bool ibTypeDescriptionMemory::ReadBuffer(const void* data, size_t length, ibTypeDescription& typeDesc)
{
	// NO BYTES IS NO OPINION — refuse without touching the caller's value. An empty cell (a row
	// written before the requisite existed, a NULL column) must not silently replace a description
	// already in hand with one that admits nothing; what "empty" MEANS belongs to the caller.
	if (data == nullptr || length == 0)
		return false;

	ibTypeDescReader reader{ static_cast<const unsigned char*>(data), length, 0 };
	if (reader.m_size < 1)
		return false;

	const unsigned char version = reader.m_data[reader.m_pos++];
	if (version == 0 || version > kTypeDescBufferVersion)
		return false;   // written by something newer — refuse rather than misread

	std::uint32_t count = 0;
	if (!reader.Take(count))
		return false;

	std::vector<ibClassId> list;
	list.reserve(count);
	for (std::uint32_t idx = 0; idx < count; idx++) {
		std::uint64_t clsid = 0;
		if (!reader.Take(clsid))
			return false;
		list.push_back(static_cast<ibClassId>(clsid));
	}

	std::uint32_t precision = 0, scale = 0, nonNegative = 0, dateFractions = 0, strLength = 0, allowedLength = 0;
	if (!reader.Take(precision) || !reader.Take(scale) || !reader.Take(nonNegative) ||
		!reader.Take(dateFractions) || !reader.Take(strLength) || !reader.Take(allowedLength))
		return false;

	const ibTypeDescription::ibTypeData typeData(ibQualifierNumber(static_cast<unsigned char>(precision),
		static_cast<char>(scale), nonNegative != 0),
		ibQualifierDate(static_cast<ibDateFractions>(dateFractions)),
		ibQualifierString(static_cast<unsigned short>(strLength), static_cast<ibAllowedLength>(allowedLength)));

	typeDesc.SetDefaultMetaType(list);
	typeDesc.SetTypeData(typeData);
	return true;
}
