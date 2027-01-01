////////////////////////////////////////////////////////////////////////////
//	Description : the VALUE codec (columnCodec.h) — the fields columnLayout.h lays
//	              out, filled from a value and read back into one, with the metadata.
////////////////////////////////////////////////////////////////////////////

#include "backend/query/provider/database/columnCodec.h"
#include "backend/query/provider/database/columnSpread.h"   // ibColumnSpread::DriveSpread — shared role-spread binding (value + wire codecs)

#include "backend/backend_core.h"    // ibDateTime
#include "backend/metaData.h"        // ibMetaData::GetTypeCtor / GetAvailableCtor / CreateObject
#include "backend/objCtor.h"         // ibCtorMetaValueType / ibCtorObjectMetaType / ibCtorAbstractType
#include "backend/valueInfo.h"       // reference_size_t (= sizeof(ibReference)), ibReference
#include "backend/compiler/value.h"  // ibValue accessors + ibValuePtr
#include "backend/system/value/valueGuid.h"                         // ibValueGuid + GuidOf — a raw guid, read and bound
#include "backend/compiler/enumUnit.h"                              // ibValueEnumerationWrapper (enum read)
#include "backend/system/value/valueType.h"                        // ibValueTypeDescription::AdjustValue (typed-empty)
#include "backend/metaCollection/partial/reference/reference.h"    // ibValueReferenceDataObject (reference assembly)
#include "backend/metaCollection/metaObject.h"                     // ibValueMetaObject (reference reconstruction)
#include "backend/metadataSerialization.h"                         // ibSerializeValue / ibDeserializeValue — a value of no type, as its node
#include "core/serialize/dataBuilder.h"                            // ibDataNode
#include "backend/databaseLayer/databaseLayerException.h"          // ibDatabaseLayerException — the "no such field" verdict
#include "backend/databaseLayer/databaseErrorCodes.h"              // DATABASE_LAYER_FIELD_NOT_IN_RESULTSET
// ibFieldTypes (the wire tag) now comes from query/queryColumn.h — the codec no longer depends on
// the attribute header (metaAttributeObject.h), only on the shared L3 column vocabulary.


#include <algorithm>  // std::find_if — the enumeration among a column's classes
#include <optional>   // ibColumnCodec::WriteValue — a blob buffer only for the value that has one
#include <vector>

// THE TAGS ARE STORED — the _TYPE of every composite column of every base holds one, and the codec reads a row back by
// it: a number here is never moved and never given to another kind; a new kind takes the next free one, 11.
static_assert(ibFieldTypes_Empty == 0 && ibFieldTypes_Boolean == 1 && ibFieldTypes_Number == 2 && ibFieldTypes_Date == 3
	&& ibFieldTypes_String == 4 && ibFieldTypes_Null == 5 && ibFieldTypes_Enum == 6 && ibFieldTypes_Reference == 7
	&& ibFieldTypes_Schedule == 8 && ibFieldTypes_TypeDescription == 9 && ibFieldTypes_Value == 10 && ibFieldTypes_Guid == 11,
	"a composite column's _TYPE is a stored number");

// ==========================================================================
// ibColumnCodec — the value <-> physical-fields codec (was ibDbTableProvider::Set/GetValueColumn).
// The field SHAPE is the layout's (DescribeColumnLayout, columnLayout.cpp), the field VALUES are
// this codec's, beside the provider that owns the metadata a value is assembled with.
// ==========================================================================

ibValue ReadSingleTargetReference(const ibMetaData* metaData, const ibClassId& target,
                                  const ibMemoryBuffer& keyBytes)
{
	if (metaData == nullptr || target == 0 || keyBytes.GetDataLen() < sizeof(ibReference))
		return ibValue();

	// The key is all a query column carries; whoever asks the reference what it IS pays for the read.
	ibValuePtr<ibValueReferenceDataObject> reference(
		ibValueReferenceDataObject::Create(metaData, target, const_cast<void*>(keyBytes.GetData()),
			ibReferenceLoad::OnDemand));
	return reference != nullptr ? ibValue(reference) : ibValue();
}

bool ibColumnCodec::HasReference(const ibBackendQueryColumn& col)
{
	// A column of no type is laid out as the widest composite, the pair included (DescribeLayout) — when it spreads at
	// all: a raw field and a computed output are their one field.
	const ibTypeDescription& td = col.GetTypeValueDesc();
	if (td.GetClsidCount() == 0)
		return !col.IsRawColumn() && col.GetColumnKind() != ibBackendQueryColumn::Kind::Computed;
	return td.ContainKind(ibClassKind_Reference);
}

void ibColumnCodec::WriteValue(const ibBackendQueryColumn& col, const ibMetaData* /*metaData*/,
	const ibValue& cValue, ibQueryStatement* statement, int& position)
{
	// (the codec's variant tags are the global ibFieldTypes_* names — query/queryColumn.h)
	// WRITE needs NO metadata: the reference slot is gated by the clsid KIND (IsReference) and the
	// blob comes off the value itself. metaData stays on the signature only to mirror ReadValue.
	const int tag = ibColumnSpread::TagForValue(cValue);

	// ⭐ A COMPUTED OUTPUT IS ITS ONE FIELD, AND NO TAG BESIDE IT (DescribeLayout) — the twin of its read (ReadTaggedValue):
	// the value as itself, read back by the column's type. Spread as a column of that type, it bound a tag and a value for
	// one field, and a derived surface copied into the base in memory kept the TAG where its figure was — seen once the
	// copy counted what each column bound (2026-11-18, the turnovers by correspondence). What one field reads back is a
	// primitive or a member; anything else is no value there, as for an output that was not computed.
	if (col.GetColumnKind() == ibBackendQueryColumn::Kind::Computed) {
		switch (tag) {
		case ibFieldTypes_Boolean: statement->SetParamBool(position++, cValue.GetBoolean()); return;
		case ibFieldTypes_Number:  statement->SetParamNumber(position++, cValue.GetNumber()); return;
		case ibFieldTypes_Date:    statement->SetParamDate(position++, cValue.GetDate()); return;
		case ibFieldTypes_String:  statement->SetParamString(position++, cValue.GetString()); return;
		case ibFieldTypes_Enum:    statement->SetParamInt(position++, cValue.GetInteger()); return;
		default:                   statement->SetParamNull(position++); return;
		}
	}

	// Schedule payload — serialised once, bound at the _SCH slot. Read off the value itself, like
	// the reference blob below: no metadata, no session. The buffer exists only for a schedule: made for
	// every value, it was a kilobyte allocated and freed per cell written (wxMemoryBuffer's default size).
	std::optional<ibMemoryBuffer> scheduleBlob;
	if (tag == ibFieldTypes_Schedule) {
		scheduleBlob.emplace();
		ibValueSchedule* schedule = nullptr;
		if (cValue.ConvertToValue(schedule) && schedule != nullptr)
			ibJobScheduleDescriptionMemory::WriteBuffer(*scheduleBlob, schedule->GetSchedule());
	}

	// Type-description payload — the same arrangement one line up: serialised once here, bound at
	// the _TD slot below. The value knows its own description; the codec only moves bytes.
	std::optional<ibMemoryBuffer> typeDescBlob;
	if (tag == ibFieldTypes_TypeDescription) {
		typeDescBlob.emplace();
		ibValueTypeDescription* typeValue = nullptr;
		if (cValue.ConvertToValue(typeValue) && typeValue != nullptr)
			ibTypeDescriptionMemory::WriteBuffer(*typeDescBlob, typeValue->m_typeDesc);
	}

	// A moment is its date and its reference, each bound as one.
	ibValuePointInTime* moment = nullptr;
	if (tag == ibFieldTypes_Value)
		cValue.ConvertToValue(moment);

	// Reference payload — resolved once, bound at the _RTRef/_RRRef slots. A non-reference value
	// (or an unconvertible reffer), and a moment of no document, leave it empty: no type and the zero key.
	ibClassId                  refClsid = 0;
	ibReference                refKey{ ibGuidImpl{} };
	if (tag == ibFieldTypes_Reference || moment != nullptr) {   // the tag said it by the class's kind (TagForValue)
		const ibValue& reference = moment != nullptr ? moment->m_reference : cValue;
		ibValueReferenceDataObject* refData = nullptr;
		if (reference.ConvertToValue(refData) && refData != nullptr) {
			refClsid = reference.GetClassType();
			refKey   = refData->GetReferenceData().value_or(refKey);
		}
	}

	ibColumnSpread::DriveSpread(col, tag, statement, position,
		[&](ibColumnRole role, int& p) {   // ACTIVE primitive — the real value off the ibValue
			switch (role) {
			case ibColumnRole::Boolean: statement->SetParamBool(p++, cValue.GetBoolean()); break;
			case ibColumnRole::Number:  statement->SetParamNumber(p++, cValue.GetNumber()); break;
			case ibColumnRole::Date:    statement->SetParamDate(p++, moment != nullptr ? moment->m_date : cValue.GetDate()); break;
			case ibColumnRole::String:  statement->SetParamString(p++, cValue.GetString()); break;
			case ibColumnRole::Enum:    statement->SetParamInt(p++, cValue.GetInteger()); break;
			case ibColumnRole::Guid: {
				const ibReference key{ GuidOf(cValue) };   // as a row's key is kept: the two are compared byte for byte
				statement->SetParamBlob(p++, &key, sizeof(ibReference));
				break;
			}
			case ibColumnRole::Schedule:   // active only under the schedule's tag, which made the buffer
				statement->SetParamBlob(p++, scheduleBlob->GetData(), scheduleBlob->GetDataLen());
				break;
			case ibColumnRole::TypeDescription:
				statement->SetParamBlob(p++, typeDescBlob->GetData(), typeDescBlob->GetDataLen());
				break;
			case ibColumnRole::Value: {   // a file's bytes, or what a column of no type has no field for: as its node's bytes (ReadFieldOf reads them)
				ibDataNode node;
				ibSerializeValue(cValue, node);
				ibMemoryBuffer bytes;
				ibBinaryProvider().Write(node, bytes);
				statement->SetParamBlob(p++, bytes.GetData(), static_cast<long>(bytes.GetDataLen()));
				break;
			}
			default:                                                                        break;
			}
		},
		[&](ibColumnRole role, int& p) {   // reference pair (_RTRef clsid, _RRRef blob)
			if (role == ibColumnRole::ReferenceType)      statement->SetParamNumber(p++, refClsid);
			else                                          statement->SetParamBlob(p++, &refKey, sizeof(ibReference));
		});
}

void ibColumnCodec::WriteValue(const ibBackendQueryColumn& col, const ibMetaData* metaData, const ibValue& cValue, ibQueryStatement* statement)
{
	int position = 1;
	WriteValue(col, metaData, cValue, statement, position);
}

static bool TagFitsColumn(const ibBackendQueryColumn& col, ibFieldTypes tag);   // below, beside the read it guards

namespace {

// ⭐⭐ ONE CELL'S FIELDS — a base and a role name each of them, and the result finds each one ONCE.
//
// Every read below used to spell `base + suffix` and hand the result that name to look up: a string
// built and hashed per field per cell, three or four of them for a reference, on every row of every
// read — most of what reading a cell cost (MEASURED 2026-09-12, Debug stack samples of the payroll
// sheet). The result now keeps the index each (base, role) resolved to (ibQueryResult::FieldIndex), so
// a cell costs one lookup of its base and the fields are read by number.
//
// ⚠ THE RAW ROLE IS THE BASE ITSELF — `ibFieldSuffix(Raw)` is empty. That is what lets a caller that
// names a field WHOLE (ReadField below: `fld12_D`, or a computed output's bare name) go through the
// same reads as the tag switch, which names a base and the role it wants.
class ibCellFields
{
public:
	ibCellFields(ibQueryResult& result, const ibString& base)
		: m_result(result), m_base(base), m_slots(result.FieldsOf(base)) {}

	int Field(ibColumnRole role) {
		return m_result.FieldIndex(m_slots, m_base, static_cast<unsigned>(role), ibFieldSuffix(role));
	}
	ibQueryResult& Result() const { return m_result; }

	// DOES THE STORED TAG NAME A FIELD THIS COLUMN HAS — TagFitsColumn's answer, asked of the column
	// once per tag per result and kept beside the fields (FieldSlots::m_fits): the column's type does
	// not change while a result is read, and every row asked it again.
	bool TagFits(const ibBackendQueryColumn& col, ibFieldTypes tag) {
		const unsigned t = static_cast<unsigned>(tag);
		if (t >= ibQueryResult::kFieldSlots)
			return TagFitsColumn(col, tag);
		if (m_slots.m_fitsFor != &col) {
			for (signed char& fits : m_slots.m_fits)
				fits = 0;
			m_slots.m_fitsFor = &col;
		}
		signed char& known = m_slots.m_fits[t];
		if (known == 0)
			known = TagFitsColumn(col, tag) ? 1 : -1;
		return known > 0;
	}

private:
	ibQueryResult&             m_result;
	const ibString&            m_base;
	ibQueryResult::FieldSlots& m_slots;
};

// Read ONE physical field of a known variant type into the value — the leaf of the read codec. The
// value's field is `valueRole` of the cell (Raw when the caller named the field whole); a reference is
// its type and key, whatever the role says.
bool ReadFieldOf(ibCellFields& cell, ibColumnRole valueRole, int fieldType,
	const ibBackendQueryColumn& col, const ibMetaData* metaData, ibValue& retValue, bool createData)
{
	ibQueryResult& result = cell.Result();
	switch (fieldType)
	{
	case ibFieldTypes_Boolean:
		retValue = result.GetResultBool(cell.Field(valueRole));
		return true;
	case ibFieldTypes_Number:
		retValue = result.GetResultNumber(cell.Field(valueRole));
		return true;
	case ibFieldTypes_Date:
		retValue = result.GetResultDate(cell.Field(valueRole));
		return true;
	case ibFieldTypes_String:
		retValue = result.GetResultString(cell.Field(valueRole));
		return true;
	case ibFieldTypes_Guid:
	{
		ibMemoryBuffer bytes(0);
		result.GetResultBlob(cell.Field(valueRole), bytes);
		retValue = new ibValueGuid(bytes.GetDataLen() < sizeof(ibReference) ? ibGuid()
			: ibGuid(static_cast<const ibReference*>(bytes.GetData())->m_guid));
		return true;
	}
	case ibFieldTypes_Null:
		retValue = ibValue(ibValueTypes::TYPE_NULL);   // fresh NULL — releases any prior reffer/string in the slot (operator=(ibValueTypes) would leak it)
		return true;
	case ibFieldTypes_Schedule:
	{
		// The blob IS the value. An empty or unreadable one yields a DEFAULT schedule rather than
		// an empty value: a row whose cell was never written must still answer "when am I due",
		// and the description's own defaults are that answer (every one of them = "not restricted").
		ibMemoryBuffer bufferData;
		result.GetResultBlob(cell.Field(valueRole), bufferData);

		ibJobScheduleDescription schedule;
		ibJobScheduleDescriptionMemory::ReadBuffer(bufferData.GetData(), bufferData.GetDataLen(), schedule);

		ibValuePtr<ibValueSchedule> created(new ibValueSchedule(schedule));
		retValue = created;
		return true;
	}
	case ibFieldTypes_TypeDescription:
	{
		// The blob IS the value, exactly as above. An empty or unreadable cell yields an EMPTY
		// description rather than the column's own type: a characteristic that names no type is a
		// defect the write refuses, so reading one back must not manufacture a plausible answer —
		// it would look like the narrowing worked while admitting everything.
		ibMemoryBuffer bufferData;
		result.GetResultBlob(cell.Field(valueRole), bufferData);

		ibTypeDescription typeDesc;
		ibTypeDescriptionMemory::ReadBuffer(bufferData.GetData(), bufferData.GetDataLen(), typeDesc);

		ibValuePtr<ibValueTypeDescription> created(new ibValueTypeDescription(typeDesc));
		retValue = created;
		return true;
	}
	case ibFieldTypes_Value: {
		// A file's bytes, or what a column of no type holds with no field of its own: the bytes of the node it was written as
		// (WriteValue binds them, SetParamBlob), read here, where the application a reference inside it belongs to is
		// known — the base kept only the bytes.
		ibMemoryBuffer bytes;
		ibDataNode node;
		if (result.GetResultBlob(cell.Field(valueRole), bytes) != nullptr && bytes.GetDataLen() > 0)
			ibBinaryProvider().Read(bytes, node);
		retValue = ibDeserializeValue(node, metaData);
		return true;
	}
	case ibFieldTypes_Enum:
	{
		ibASSERT(metaData);
		// The enum ctor is keyed by the ENUM clsid — taken from the column's type descriptor: its
		// enumeration, not its first class, which for a column of a number or a string beside it is no
		// enumeration at all. The error fallback yields an empty value (an unreadable enum degrades to empty).
		const std::vector<ibClassId>& classes = col.GetTypeDesc().GetClsidList();
		const auto enumeration = std::find_if(classes.begin(), classes.end(), [](const ibClassId& clsid) { return IsEnum(clsid); });
		const ibClassId enumClsid = enumeration != classes.end() ? *enumeration : 0;
		const ibCtorAbstractType* so = metaData != nullptr ? metaData->GetAvailableCtor(enumClsid) : nullptr;

		if (so != nullptr) {

			ibValue enumVariant(result.GetResultInt(cell.Field(valueRole)));
			ibValue* ppParams[] = { &enumVariant };

			try {
				const ibValuePtr<ibValueEnumerationWrapper> creator(
					metaData->CreateObject(so->GetClassName(), ppParams, 1));
				retValue = creator->GetEnumVariantValue();
			}
			catch (...) {
				retValue = ibValue();
				return false;
			}

			return true;
		}

		retValue = ibValue();
		return false;
	}
	case ibFieldTypes_Reference:
	{
		ibASSERT(metaData);
		if (metaData == nullptr)
			return false;
		const ibClassId refType = static_cast<ibClassId>(result.GetResultLong(cell.Field(ibColumnRole::ReferenceType)));

		// EMPTY, NOT DEFAULT: the driver hands its bytes over by assignment, and a default buffer
		// allocates a kilobyte first only to drop it — once per reference cell of every row read.
		ibMemoryBuffer bufferData(0);
		result.GetResultBlob(cell.Field(ibColumnRole::ReferenceId), bufferData);
		if (refType > 0 && !bufferData.IsEmpty()) {   // a key of no type is nobody's: a moment of no document

			// Reading the row is what `createData` asks for here — it never meant "settle it", which is
			// why the reference stays unlatched and a later use may read it again. This used to be an
			// if/else over two differently NAMED creation functions, and neither name said anything
			// about reading; the branch is the argument now.
			ibValuePtr<ibValueReferenceDataObject> created_reference(
				ibValueReferenceDataObject::Create(metaData, refType, bufferData.GetData(),
					createData ? ibReferenceLoad::Unlatched : ibReferenceLoad::OnDemand));

			retValue = created_reference;
			return created_reference != nullptr;
		}
		else if (refType > 0) {

			const ibCtorMetaValueType* typeCtor = metaData->GetTypeCtor(refType);
			if (typeCtor != nullptr) {

				const ibValueMetaObject* metaObject = typeCtor->GetMetaObject();
				ibASSERT(metaObject);

				ibValuePtr<ibValueReferenceDataObject> created_reference(
					ibValueReferenceDataObject::Create(metaData, metaObject->GetAppMetaId()));

				retValue = created_reference;
				return created_reference != nullptr;
			}

			return false;
		}

		// Empty _RRRef and no refType — the reference is empty / its dot-walk join did not match: the
		// column's TYPED EMPTY value, not UNDEFINED.
		retValue = ibValueTypeDescription::AdjustValue(col.GetTypeDesc(), metaData);
		return true;
	}
	}

	return false;
}

} // namespace

// The leaf, for a caller that names the field WHOLE (a primitive's `fld12_D`) or, for a reference, the
// base its type and key hang off — the Raw role is the name as given.
bool ibColumnCodec::ReadField(const ibString& fieldName, int fieldType,
	const ibBackendQueryColumn& col, const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData)
{
	ibCellFields cell(result, fieldName);
	return ReadFieldOf(cell, ibColumnRole::Raw, fieldType, col, metaData, retValue, createData);
}

// ⭐⭐ DOES THE STORED TAG NAME A FIELD THIS COLUMN ACTUALLY HAS?
//
// The _TYPE tag decides which sub-field the read then asks the driver for BY NAME, and the sub-fields
// that exist are decided by the column's TYPE — two facts that must agree and, once a row is written,
// no longer can be made to. A row carrying a tag the column cannot spread to (the Reference tag on an
// enum column, written by the shape bug in TagForValue) sent the read after `fld<n>_RTRef`, the driver
// raised "field not found in the resultset", and the LIST FETCH that swallows it showed an empty page:
// one bad row, and nothing at all is displayed.
//
// So the tag is checked against the layout before it is believed. A tag that does not fit reads as the
// column's TYPED EMPTY value — the same answer an untagged cell gets — which keeps rows already in the
// database readable instead of requiring them to be rewritten. Asked through the same ContainType /
// HasReference gates DescribeColumnLayout builds the slots from, so the two cannot drift apart — and a column
// of no type has the fields the widest composite has: every primitive, a reference, _V.
static bool TagFitsColumn(const ibBackendQueryColumn& col, ibFieldTypes tag)
{
	const ibTypeDescription& td = col.GetTypeValueDesc();
	const bool any = td.GetClsidCount() == 0;
	switch (tag) {
	case ibFieldTypes_Boolean:         return any || td.ContainType(ibValueTypes::TYPE_BOOLEAN);
	case ibFieldTypes_Number:          return any || td.ContainType(ibValueTypes::TYPE_NUMBER);
	case ibFieldTypes_Date:            return any || td.ContainType(ibValueTypes::TYPE_DATE);
	case ibFieldTypes_String:          return any || td.ContainType(ibValueTypes::TYPE_STRING);
	case ibFieldTypes_Enum:            return td.ContainType(ibValueTypes::TYPE_ENUM);
	case ibFieldTypes_Guid:            return td.ContainType(g_valueGuidCLSID);
	case ibFieldTypes_Schedule:        return td.ContainType(g_valueScheduleCLSID);
	case ibFieldTypes_TypeDescription: return td.ContainType(g_valueTypeDescriptionCLSID);
	case ibFieldTypes_Reference:       return ibColumnCodec::HasReference(col);
	case ibFieldTypes_Value:           return any || td.ContainType(g_valueBinaryDataCLSID) || td.ContainType(g_valuePointInTimeCLSID);
	default:                           return true;   // Empty / Null read no sub-field at all
	}
}

// ⭐⭐ A BAD CELL IS EMPTY, A MISSING COLUMN IS A REFUSAL — two faults, told apart before the read.
//
// A cell whose tag its column cannot hold is ONE cell's fault: TagFitsColumn above answers it from the column's own
// type, the typed empty is read, and the other cells and rows are read as they are. A field the column does have and
// the result does not carry is the STATEMENT's fault, the same on every row, so it travels, with the column named.
//
// It was the typed empty as well (2026-08-15, when one such cell took a whole list page with it), and a wrong
// statement read as a right answer: an expanded balance as zero on every row (2026-12-26), a report's computed field
// as empty 496 times (2026-08-24). In the journals of three days' work nothing but such a statement ever came here.
bool ibColumnCodec::ReadValue(const ibString& fieldName,
	const ibBackendQueryColumn& col, const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData)
{
	try {
		return ReadTaggedValue(fieldName, col, metaData, retValue, result, createData);
	}
	catch (const ibDatabaseLayerException& err) {
		if (err.GetDriverErrorCode() != DATABASE_LAYER_FIELD_NOT_IN_RESULTSET)
			throw;
		ibDatabaseLayerException::Throw(err.GetKind(), err.GetDriverErrorCode(), err.GetSqlState(),
			ibString::Format(_("The database's answer has no column '%s'. %s"), col.GetName(), err.GetErrorDescription()));
	}
}

bool ibColumnCodec::ReadTaggedValue(const ibString& fieldName,
	const ibBackendQueryColumn& col, const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData)
{
	// ⭐ A COMPUTED OUTPUT HAS ONE FIELD AND NO TAG BESIDE IT.
	//
	// `15 AS x`, `a * b AS y` — the expression is projected under its alias and nothing declares a
	// `_TYPE` next to it (DescribeLayout emits the single slot, queryColumn.cpp). So the tag cannot be
	// READ here; it comes from what the output IS — the type the lowering gave the schema when it
	// resolved the expression.
	//
	// Without this the read asked for a discriminator that was never projected, the driver answered
	// "field not found", and ReadValue below turned that into an empty cell — silently, 496 times in
	// one report (Max, 2026-08-24: a computed field is a legitimate grouping key).
	//
	// Gated on the type being KNOWN: an output the lowering could not type yet keeps the old road
	// rather than being read as a type nobody vouched for.
	ibCellFields cell(result, fieldName);   // every field below is this cell's — see ibCellFields
	if (col.GetColumnKind() == ibBackendQueryColumn::Kind::Computed && col.GetTypeDesc().GetClsidCount() == 1) {
		// ⭐ …AND A COMPUTED OUTPUT THAT CAME BACK NULL IS NULL — the rule the tagged read below states for
		// a composite cell, and the answer the RAM road gives for the same expression (RamNullValue). Read
		// through its declared type it came back as that type's empty, so an accounting figure the account
		// keeps no accounting for — a CASE with no ELSE on the server — read as 0 on this road and as empty
		// on the other (measured 2026-09-16: a quantity on a supplier account).
		if (result.IsResultNull(cell.Field(ibColumnRole::Raw))) {
			retValue = ibValue(ibValueTypes::TYPE_NULL);
			return true;
		}
		const ibFieldTypes tag = ibColumnSpread::TagForValueType(ibValue::GetVTById(col.GetTypeDesc().GetByIdx(0)));
		return ReadFieldOf(cell, ibColumnRole::Raw, tag, col, metaData, retValue, createData);
	}
	// …AND ONE NOTHING TYPED, OR TYPED SEVERAL WAYS, IS READ AS THE FIELD HOLDS IT — by the type the base gives the field
	// (ibQueryResult::GetValue). It has one field and no tag either; asked for a tag, it came back empty.
	if (col.GetColumnKind() == ibBackendQueryColumn::Kind::Computed) {
		const int field = cell.Field(ibColumnRole::Raw);
		retValue = result.IsResultNull(field) ? ibValue(ibValueTypes::TYPE_NULL) : result.GetValue(field);
		return true;
	}

	// ⭐⭐ NOTHING THERE AT ALL IS *NULL* — and it is a different fact from an untagged value.
	//
	// The tag field answers `0` for both: a row whose column was never written (a fresh row, a
	// dot-walk through an empty reference) stores a real zero, while a row that DID NOT MATCH an
	// outer join has no row on that side at all and the whole spread comes back as SQL NULL.
	// `GetResultInt` flattens the two into 0, and the `default` arm below then yields the column's
	// TYPED EMPTY — which is right for the first and wrong for the second.
	//
	// 🛑 Wrong VISIBLY: `B.Period` of an unmatched LEFT JOIN read as **01.01.0001**, a date that looks
	// like data (measured 2026-09-06, the hour a self-join began folding on the server). And wrong
	// where it counts: an empty value answers FALSE to `IS NULL`, so `ISNULL(B.Period, &Till)` — the
	// guard every outer join obliges — could not fire. The RAM stitch was taught this the day before
	// (RamNullValue); this is the same answer on the other road, told apart by the one question a
	// typed read cannot express.
	const int tagField = cell.Field(ibColumnRole::Discriminator);
	if (result.IsResultNull(tagField)) {
		retValue = ibValue(ibValueTypes::TYPE_NULL);
		return true;
	}
	ibFieldTypes fieldType = static_cast<ibFieldTypes>(result.GetResultInt(tagField));

	if (!cell.TagFits(col, fieldType)) {
		retValue = ibValueTypeDescription::AdjustValue(col.GetTypeDesc(), metaData);
		return true;
	}

	switch (fieldType)
	{
	case ibFieldTypes_Boolean:
		return ReadFieldOf(cell, ibColumnRole::Boolean, ibFieldTypes_Boolean, col, metaData, retValue, createData);
	case ibFieldTypes_Number:
		return ReadFieldOf(cell, ibColumnRole::Number, ibFieldTypes_Number, col, metaData, retValue, createData);
	case ibFieldTypes_Date:
		return ReadFieldOf(cell, ibColumnRole::Date, ibFieldTypes_Date, col, metaData, retValue, createData);
	case ibFieldTypes_String:
		return ReadFieldOf(cell, ibColumnRole::String, ibFieldTypes_String, col, metaData, retValue, createData);
	case ibFieldTypes_Null:
		retValue = ibValue(ibValueTypes::TYPE_NULL);   // fresh NULL — releases any prior reffer/string in the slot (operator=(ibValueTypes) would leak it)
		return true;
	case ibFieldTypes_Schedule:
		return ReadFieldOf(cell, ibColumnRole::Schedule, ibFieldTypes_Schedule, col, metaData, retValue, createData);
	case ibFieldTypes_TypeDescription:
		return ReadFieldOf(cell, ibColumnRole::TypeDescription, ibFieldTypes_TypeDescription, col, metaData, retValue, createData);
	case ibFieldTypes_Enum:
		return ReadFieldOf(cell, ibColumnRole::Enum, ibFieldTypes_Enum, col, metaData, retValue, createData);
	case ibFieldTypes_Guid:
		return ReadFieldOf(cell, ibColumnRole::Guid, ibFieldTypes_Guid, col, metaData, retValue, createData);
	case ibFieldTypes_Reference:
		return ReadFieldOf(cell, ibColumnRole::Raw, ibFieldTypes_Reference, col, metaData, retValue, createData);
	case ibFieldTypes_Value:
		if (col.GetTypeValueDesc().ContainType(g_valuePointInTimeCLSID)) {
			ibValue date, reference;
			ReadFieldOf(cell, ibColumnRole::Date, ibFieldTypes_Date, col, metaData, date, createData);
			ReadFieldOf(cell, ibColumnRole::Raw, ibFieldTypes_Reference, col, metaData, reference, createData);
			retValue = new ibValuePointInTime(date.GetDate(), reference);
			return true;
		}
		return ReadFieldOf(cell, ibColumnRole::Value, ibFieldTypes_Value, col, metaData, retValue, createData);
	default:
		// The stored TYPE tag is NULL / untagged (0): no value in this cell — a fresh row, or a dot-walk
		// through an empty / broken reference whose LEFT JOIN did not match. Yield the COLUMN'S TYPED EMPTY
		// empty value, never UNDEFINED, and NEVER read a sub-field the column lacks (a number column has no
		// _RRRef). A real reference value tags _TYPE = Reference and takes the case above.
		// (docs/private/query-language-arc.md §22.4b — typed-empty dot-walk)
		retValue = ibValueTypeDescription::AdjustValue(col.GetTypeDesc(), metaData);
		return true;
	}
	// (No tail return: the `default` above answers every tag there is, so one here is unreachable —
	//  and an unreachable `return false` reads as a failure mode this function does not have.)
}

bool ibColumnCodec::ReadValue(const ibBackendQueryColumn& col, const ibMetaData* metaData, ibValue& retValue, ibQueryResult& result, bool createData)
{
	return ReadValue(col.GetPhysicalName(), col, metaData, retValue, result, createData);
}

// (The binary-wire codec — BinaryToStatement / BinaryFromResult — moved to the L3-3 data mover
//  (query/provider/database/structure/dataMover.{h,cpp}): it is the dump / restore PRIMITIVE, and its only consumers are the
//  mover and the constant's single-cell dump. It still drives ibColumnSpread::DriveSpread + this
//  codec's HasReference, so the value codec and the wire codec stay byte-identical.)

//***************************************************************************
//*      a column, read and bound — the bodies queryColumn.h declares       *
//***************************************************************************

// The column's two virtuals (queryColumn.h) answer with THIS codec by default, and a raw column with a
// switch of its own. Both read a database result and bind a database statement, so they are the database
// provider's and live beside the codec, not in the face's file.

// ⭐ THE DEFAULT READ. It is the value codec, unchanged: the `_TYPE` tag says which field carries the
// value, and the field is read accordingly. What moved is WHO IS ASKED — callers ask the column, and
// this is the answer nearly all of them give.
bool ibBackendQueryColumn::ReadValue(const ibString& fieldName, const ibMetaData* metaData,
                                     ibValue& retValue, ibQueryResult& result, bool createData) const
{
	return ibColumnCodec::ReadValue(fieldName, *this, metaData, retValue, result, createData);
}

// …and its inverse: the codec's decomposition, spread across exactly the fields the read above takes
// the value back out of.
//
// ⚠ THE CODEC DIRECTLY, not through BindWriteValue — that door asks the COLUMN, so routing back
// through it would be this function calling itself.
void ibBackendQueryColumn::BindValue(ibQueryStatement& statement, const ibMetaData* metaData,
                                     const ibValue& value, int& position) const
{
	ibColumnCodec::WriteValue(*this, metaData, value, &statement, position);
}

//***************************************************************************
//*                    a RAW column — one field, its own type               *
//***************************************************************************

// ⭐ A RAW COLUMN READS ITSELF — one field, chosen by its declared RawType, with no TYPE discriminator
// to consult. This is the switch that used to sit inside every reader that projects a raw column,
// written once, where the column is.
bool ibBackendColumnRawDB::ReadValue(const ibString& fieldName, const ibMetaData* metaData,
                                     ibValue& retValue, ibQueryResult& result, bool /*createData*/) const
{
	// ⭐ WHAT A STATEMENT PROJECTED AND CAME BACK NULL IS NULL, as every computed output is (ibColumnCodec::ReadValue). Read as its
	// type's empty, a second figure over one field took what is not there for a zero: `TOTALS SUM(x), COUNT(x)` counted the rows with
	// no x, and the least of them was 0 (2027-01-01).
	if (IsSyntheticId(GetColumnId()) && result.IsResultNull(fieldName)) {
		retValue = ibValue(ibValueTypes::TYPE_NULL);
		return true;
	}
	switch (GetRawType()) {
	case ibBackendColumnRawDB::RawType::String:  retValue = ibValue(result.GetResultString(fieldName)); return true;
	case ibBackendColumnRawDB::RawType::Number:  retValue = ibValue(result.GetResultNumber(fieldName)); return true;
	case ibBackendColumnRawDB::RawType::Date:    retValue = ibValue(result.GetResultDate(fieldName));   return true;
	case ibBackendColumnRawDB::RawType::Boolean: retValue = ibValue(result.GetResultBool(fieldName));   return true;
	case ibBackendColumnRawDB::RawType::Guid: {
		// ⭐⭐ THE WRITE SIDE'S TWIN — sixteen bytes back into A GUID, and handed on AS ONE. The text
		// spelling is a PROJECTION: handing it out meant every caller that wanted the identity parsed
		// it back, and nobody downstream could tell a key from any other string.
		ibMemoryBuffer bytes;
		result.GetResultBlob(fieldName, bytes);
		if (bytes.GetDataLen() < sizeof(ibReference))
			return false;
		const ibReference* key = static_cast<const ibReference*>(bytes.GetData());
		retValue = ibValuePtr<ibValueGuid>(new ibValueGuid(ibGuid(key->m_guid)));
		return true;
	}
	case ibBackendColumnRawDB::RawType::Reference: {
		// ⭐⭐ THE BYTES ARE AN IDENTITY; THE TYPE IS METADATA. A single-target reference column stores
		// only the row key — which KIND of row it points at is a property of the table, not of the row
		// (a tabular section's owner reference is the case). The column knows its target and hands
		// both to the assembly.
		ibMemoryBuffer bytes;
		result.GetResultBlob(fieldName, bytes);
		retValue = ReadSingleTargetReference(metaData, GetRawTarget(), bytes);
		return true;
	}
	// Blob — still unreachable, and blocked on ibValue having no binary tag.
	case ibBackendColumnRawDB::RawType::Blob:    retValue = ibValue(result.GetResultString(fieldName)); return true;
	}
	return false;
}

// ⭐ …AND BINDS ITSELF, the twin of the read: the declared RawType picks the setter, and no TYPE
// discriminator is written beside the value.
void ibBackendColumnRawDB::BindValue(ibQueryStatement& stmt, const ibMetaData* /*metaData*/,
                                     const ibValue& v, int& pos) const
{
	switch (GetRawType()) {
	case ibBackendColumnRawDB::RawType::String:  stmt.SetParamString(pos++, v.GetString());  break;
	case ibBackendColumnRawDB::RawType::Guid: {
		// The guid's STORAGE form, which is the reference key's form — one representation, so a row
		// key and a reference to that row are byte-comparable. The text spelling is a rendering for
		// humans and never reaches the column.
		const ibReference key{ GuidOf(v) };
		stmt.SetParamBlob(pos++, &key, sizeof(ibReference));
		break;
	}
	case ibBackendColumnRawDB::RawType::Number:  stmt.SetParamNumber(pos++, v.GetNumber());  break;
	case ibBackendColumnRawDB::RawType::Date:    stmt.SetParamDate  (pos++, v.GetDate());    break;
	case ibBackendColumnRawDB::RawType::Boolean: stmt.SetParamBool  (pos++, v.GetBoolean()); break;
	// ⭐ A SINGLE-TARGET REFERENCE BINDS ITS KEY, as the pair's `_RRRef` does (ibColumnCodec::WriteValue) — the read's
	// twin above: a section's `Ref` copied into a base in memory (a nested query read there, `IN (SELECT L.Ref …)`).
	// It bound the reference's PRESENTATION as text, and the copy held a key that matched nothing (2026-12-21).
	case ibBackendColumnRawDB::RawType::Reference: {
		ibValueReferenceDataObject* reference = nullptr;
		std::optional<ibReference> key;
		if (v.ConvertToValue(reference) && reference != nullptr)
			key = reference->GetReferenceData();
		if (key)
			stmt.SetParamBlob(pos++, &*key, sizeof(ibReference));
		else
			stmt.SetParamNull(pos++);
		break;
	}
	// Blob: UNREACHABLE today. The only RawType::Blob producer (the register's rowData scaffold) was dropped
	// 2026-08-02. Beyond that, ibValue has no binary tag, so a "real" blob bind has nowhere to take the bytes from —
	// giving it a proper path means giving ibValue a binary kind FIRST. String is the honest degenerate binding until
	// then.
	case ibBackendColumnRawDB::RawType::Blob:      stmt.SetParamString(pos++, v.GetString()); break;
	}
}
