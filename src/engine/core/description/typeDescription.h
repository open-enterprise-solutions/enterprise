#ifndef __TYPE_DESCRIPTION_H__
#define __TYPE_DESCRIPTION_H__

#include "core/core.h"    // CORE_API, ibNOT_FOUND; ibValueTypes, ibDateFractions — what a type is made of; GetIdByVT

#include <algorithm>
#include <vector>

class ibMemoryBuffer;   // core/memory/memoryBuffer.h — ibTypeDescriptionMemory's byte form
class ibNumber;         // core/fnumber.h — …and the values its qualifiers shape (Adjust)
class ibDateTime;       // core/fdatetime.h
class ibString;         // core/fstring.h

enum ibAllowedLength {
	ibAllowedLength_Variable,
	ibAllowedLength_Fixed
};

struct ibQualifierNumber {
	// The most digits a script's QualifierNumber takes; 0 is no limit. The description itself holds what m_precision
	// holds, and a file is read back as written (ibTypeDescriptionMemory::ReadNode). A field's column takes fewer:
	// MAX_PRECISION_NUMBER (core/core.h), the studio's.
	static constexpr int kMaxPrecision = 38;
	bool m_nonNegative;
	unsigned char m_precision;
	unsigned char m_scale;
	ibQualifierNumber(unsigned char precision = 10, char scale = 0, bool nonNegative = false) :
		m_nonNegative(nonNegative), m_precision(precision), m_scale(ScaleWithin(precision, scale)) {
	}

	// ⭐ A VALUE TO THE QUALIFIER — the one rule each kind of value is shaped by, the server's and the client's
	// (ibValueTypeDescription::AdjustValue, a copy each, had drifted apart). A number: rounded to the scale, kept within
	// the digits - the most they hold, either sign: Number(5, 2) takes 999.99 - and none below zero when non-negative.
	// Precision 0 is no limit on the digits; the sign rule still holds.
	CORE_API ibNumber Adjust(const ibNumber& value) const;

	// THE SCALE NEVER PASSES THE PRECISION — a number keeps no more decimals than it has digits; with no limit on the
	// digits (0) none on the decimals either. The one rule every road takes: the studio's editors, a script's
	// QualifierNumber, the assistant (Max, 2026-11-10: "the scale must not exceed the length")
	static unsigned char ScaleWithin(unsigned char precision, unsigned char scale) {
		return precision > 0 && scale > precision ? precision : scale;
	}
};

struct ibQualifierDate {
	ibDateFractions m_dateTime;
	ibQualifierDate(ibDateFractions dateTime = ibDateFractions::ibDateFractions_DateTime) : m_dateTime(dateTime) {
	}

	// …a date: its day alone (Date), its time of day alone - on the empty date (Time), both (DateTime)
	CORE_API ibDateTime Adjust(const ibDateTime& value) const;
};

struct ibQualifierString {
	// The longest string a type description holds — the most m_length holds; 0 is no limit. A field's column takes
	// fewer: MAX_LENGTH_STRING (core/core.h), the studio's.
	static constexpr int kMaxLength = 65535;
	unsigned short m_length;
	ibAllowedLength m_allowedLength;
	ibQualifierString(unsigned short length = 10, ibAllowedLength allowedLength = ibAllowedLength::ibAllowedLength_Variable) :
		m_length(length), m_allowedLength(allowedLength) {
	}

	// …a string: cut to the length, a fixed one padded to it with spaces, as its column (CHAR) keeps it. ⚠ 0 IS NO
	// LIMIT, NOT "CUT TO NOTHING": `Left(value, 0)` was an EMPTY string, and a value adjusted to such a type was wiped -
	// typed in, saved, blank on the next read
	CORE_API ibString Adjust(const ibString& value) const;
};

struct ibTypeDescription {

	struct ibTypeData {

		ibTypeData() :
			m_number(10, 0), m_date(ibDateFractions::ibDateFractions_Date), m_string(10) {
		} //empty 
		ibTypeData(unsigned char precision, unsigned char scale, bool nonnegative = false) :
			m_number(precision, scale, nonnegative), m_date(ibDateFractions::ibDateFractions_Date), m_string(10) {
		}
		ibTypeData(ibDateFractions dateTime) :
			m_number(10, 0), m_date(dateTime), m_string(10) {
		}
		ibTypeData(unsigned short length, ibAllowedLength allowedLength = ibAllowedLength::ibAllowedLength_Variable) :
			m_number(10, 0), m_date(ibDateFractions::ibDateFractions_Date), m_string(length, allowedLength) {
		}
		ibTypeData(const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, const ibQualifierString& qString) :
			m_number(qNumber), m_date(qDate), m_string(qString) {
		}

		//get special data number 
		unsigned char GetPrecision() const {
			return m_number.m_precision;
		}

		unsigned char GetScale() const {
			return m_number.m_scale;
		}

		bool IsNonNegative() const {
			return m_number.m_nonNegative;
		}

		//get special data date  
		ibDateFractions GetDateFraction() const {
			return m_date.m_dateTime;
		}

		//get special data string  
		unsigned short GetLength() const {
			return m_string.m_length;
		}

		ibAllowedLength GetAllowedLength() const {
			return m_string.m_allowedLength;
		}

		void SetNumber(unsigned char precision, unsigned char scale, bool nonNegative = false) {
			m_number.m_precision = precision;
			m_number.m_scale = ibQualifierNumber::ScaleWithin(precision, scale);
			m_number.m_nonNegative = nonNegative;
		}

		void SetDate(ibDateFractions dateTime) {
			m_date.m_dateTime = dateTime;
		}

		void SetString(unsigned short length, ibAllowedLength allowedLength = ibAllowedLength::ibAllowedLength_Variable) {
			m_string.m_length = length;
			m_string.m_allowedLength = allowedLength;
		}

		//qualifiers
		const ibQualifierNumber& GetNumberQualifier() const { return m_number; }
		const ibQualifierDate& GetDateQualifier() const { return m_date; }
		const ibQualifierString& GetStringQualifier() const { return m_string; }

	private:

		ibQualifierNumber m_number;
		ibQualifierDate	 m_date;
		ibQualifierString m_string;
	};

	bool IsOk() const { return m_listTypeClass.size() > 0; }

	ibClassId GetFirstClsid() const {
		if (m_listTypeClass.size() == 0)
			return 0;
		auto it = m_listTypeClass.begin();
		std::advance(it, 0);
		return *it;
	}

	// The classes — lent by a description that is held, GIVEN by one about to go. Lent by both, a loop over
	// `f().GetClsidList()` (f answering a description, as ibOpenBarriers does) read a list already destroyed —
	// C++20 extends no temporary behind a member it returns — and ran zero times: every [+] of every field tree
	// was lost to it (2026-11-17).
	const std::vector<ibClassId>& GetClsidList() const & { return m_listTypeClass; }
	std::vector<ibClassId> GetClsidList() const && { return m_listTypeClass; }

	//get special data number 
	unsigned char GetPrecision() const { return m_typeData.GetPrecision(); }
	unsigned char GetScale() const { return m_typeData.GetScale(); }

	bool IsNonNegative() const { return m_typeData.IsNonNegative(); }

	//get special data date  
	ibDateFractions GetDateFraction() const { return m_typeData.GetDateFraction(); }

	//get special data string  
	unsigned short GetLength() const { return m_typeData.GetLength(); }
	ibAllowedLength GetAllowedLength() const { return m_typeData.GetAllowedLength(); }

	////////////////////////////////////////////////////////////////////////////////////////////////

	void SetDefaultMetaType(const ibTypeDescription& typeDesc) {
		ClearMetaType();
		AppendMetaType(typeDesc.m_listTypeClass, typeDesc.m_typeData);
	}

	void SetDefaultMetaType(const ibValueTypes& valType) {
		ClearMetaType();
		AppendMetaType(valType);
	}

	void SetDefaultMetaType(const ibClassId& clsid) {
		ClearMetaType();
		AppendMetaType(clsid);
	}

	void SetDefaultMetaType(const ibClassId& clsid, const ibTypeDescription::ibTypeData& descr) {
		ClearMetaType();
		AppendMetaType(clsid, descr);
	}

	void SetDefaultMetaType(const std::vector<ibClassId>& array) {
		ClearMetaType();
		AppendMetaType(array);
	}

	void SetDefaultMetaType(const std::vector<ibClassId>& array, const ibTypeDescription::ibTypeData& descr) {
		ClearMetaType();
		AppendMetaType(array, descr.GetNumberQualifier(), descr.GetDateQualifier(), descr.GetStringQualifier());
	}

	void SetDefaultMetaType(const std::vector<ibClassId>& array,
		const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, ibQualifierString& qString) {
		ClearMetaType();
		AppendMetaType(array, qNumber, qDate, qString);
	}

	////////////////////////////////////////////////////////////////////////////////////////////////

	void AppendMetaType(const ibValueTypes& valType) {

		if (valType == ibValueTypes::TYPE_NUMBER) m_typeData.SetNumber(10, 0);
		if (valType == ibValueTypes::TYPE_DATE) m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
		if (valType == ibValueTypes::TYPE_STRING) m_typeData.SetString(10);

		const ibClassId clsid = GetIdByVT(valType);
		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
		if (iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
	}

	void AppendMetaType(const ibClassId& clsid) {

		if (clsid == g_valueAnyCLSID) return;
		if (clsid == GetIdByVT(ibValueTypes::TYPE_NUMBER)) m_typeData.SetNumber(10, 0);
		if (clsid == GetIdByVT(ibValueTypes::TYPE_DATE)) m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
		if (clsid == GetIdByVT(ibValueTypes::TYPE_STRING)) m_typeData.SetString(10);

		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
		if (iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
	}

	void AppendMetaType(const ibClassId& clsid, const ibTypeDescription::ibTypeData& descr) {

		if (clsid == g_valueAnyCLSID) return;
		if (clsid == GetIdByVT(ibValueTypes::TYPE_NUMBER)) {
			m_typeData.SetNumber(descr.GetPrecision(), descr.GetScale(), descr.IsNonNegative());
		}

		if (clsid == GetIdByVT(ibValueTypes::TYPE_DATE)) {
			m_typeData.SetDate(descr.GetDateFraction());
		}

		if (clsid == GetIdByVT(ibValueTypes::TYPE_STRING)) {
			m_typeData.SetString(descr.GetLength(), descr.GetAllowedLength());
		}

		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
		if (iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
	}

	void AppendMetaType(const std::vector<ibClassId>& array) {

		auto iterator_number = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_NUMBER));
		if (iterator_number != array.end()) m_typeData.SetNumber(10, 0);
		auto iterator_date = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_DATE));
		if (iterator_date != array.end()) m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
		auto iterator_string = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_STRING));
		if (iterator_string != array.end()) m_typeData.SetString(10);

		for (auto clsid : array) {
			auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
			if (clsid != g_valueAnyCLSID && iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
		}
	}

	void AppendMetaType(const std::vector<ibClassId>& array, const ibTypeDescription::ibTypeData& descr) {

		auto iterator_number = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_NUMBER));
		if (iterator_number != array.end()) m_typeData.SetNumber(descr.GetPrecision(), descr.GetScale(), descr.IsNonNegative());
		auto iterator_date = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_DATE));
		if (iterator_date != array.end()) m_typeData.SetDate(descr.GetDateFraction());
		auto iterator_string = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_STRING));
		if (iterator_string != array.end()) m_typeData.SetString(descr.GetLength(), descr.GetAllowedLength());

		for (auto clsid : array) {
			auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
			if (clsid != g_valueAnyCLSID && iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
		}
	}

	void AppendMetaType(const std::vector<ibClassId>& array,
		const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, const ibQualifierString& qString) {

		auto iterator_number = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_NUMBER));
		if (iterator_number != array.end()) m_typeData.SetNumber(qNumber.m_precision, qNumber.m_scale);
		auto iterator_date = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_DATE));
		if (iterator_date != array.end()) m_typeData.SetDate(qDate.m_dateTime);
		auto iterator_string = std::find(array.begin(), array.end(), GetIdByVT(ibValueTypes::TYPE_STRING));
		if (iterator_string != array.end()) m_typeData.SetString(qString.m_length);

		for (auto clsid : array) {
			auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(), clsid);
			if (clsid != g_valueAnyCLSID && iterator == m_listTypeClass.end()) m_listTypeClass.emplace_back(clsid);
		}
	}

	void AppendMetaType(const ibTypeDescription& typeDesc) {
		AppendMetaType(typeDesc.m_listTypeClass, typeDesc.m_typeData);
	}

	////////////////////////////////////////////////////////////////////////////////////////////////

	void ClearMetaType() {
		m_typeData.SetNumber(10, 0);
		m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
		m_typeData.SetString(10);
		m_listTypeClass.clear();
	}

	////////////////////////////////////////////////////////////////////////////////////////////////

	void ClearMetaType(const ibClassId& clsid) {

		if (clsid == GetIdByVT(ibValueTypes::TYPE_NUMBER)) {
			m_typeData.SetNumber(10, 0);
		}

		if (clsid == GetIdByVT(ibValueTypes::TYPE_DATE)) {
			m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
		}

		if (clsid == GetIdByVT(ibValueTypes::TYPE_STRING)) {
			m_typeData.SetString(10);
		}

		std::erase(m_listTypeClass, clsid);
	}

	void ClearMetaType(const std::vector<ibClassId>& array) {

		for (const auto clsid : array) {

			if (clsid == GetIdByVT(ibValueTypes::TYPE_NUMBER)) {
				m_typeData.SetNumber(10, 0);
			}
			if (clsid == GetIdByVT(ibValueTypes::TYPE_DATE)) {
				m_typeData.SetDate(ibDateFractions::ibDateFractions_DateTime);
			}
			if (clsid == GetIdByVT(ibValueTypes::TYPE_STRING)) {
				m_typeData.SetString(10);
			}

			std::erase(m_listTypeClass, clsid);
		}
	}

	void ClearMetaType(const ibTypeDescription& typeDesc) { ClearMetaType(typeDesc.m_listTypeClass); }

	//////////////////////////////////////////////////
	void SetTypeData(const ibTypeDescription::ibTypeData& typeData) { m_typeData = typeData; }
	const ibTypeDescription::ibTypeData& GetTypeData() const { return m_typeData; }
	//////////////////////////////////////////////////

	void SetNumber(unsigned char precision, unsigned char scale, bool nonNegative = false) {
		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(),
			GetIdByVT(ibValueTypes::TYPE_NUMBER));
		if (iterator == m_listTypeClass.end())
			m_listTypeClass.emplace_back(GetIdByVT(ibValueTypes::TYPE_NUMBER));
		m_typeData.SetNumber(precision, scale, nonNegative);
	}

	void SetDate(ibDateFractions dateTime) {
		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(),
			GetIdByVT(ibValueTypes::TYPE_DATE));
		if (iterator == m_listTypeClass.end())
			m_listTypeClass.emplace_back(GetIdByVT(ibValueTypes::TYPE_DATE));
		m_typeData.SetDate(dateTime);
	}

	void SetString(unsigned short length, ibAllowedLength allowedLength = ibAllowedLength::ibAllowedLength_Variable) {
		auto iterator = std::find(m_listTypeClass.begin(), m_listTypeClass.end(),
			GetIdByVT(ibValueTypes::TYPE_STRING));
		if (iterator == m_listTypeClass.end())
			m_listTypeClass.emplace_back(GetIdByVT(ibValueTypes::TYPE_STRING));
		m_typeData.SetString(length, allowedLength);
	}

	//qualifiers 
	const ibQualifierNumber& GetNumberQualifier() const { return m_typeData.GetNumberQualifier(); }
	const ibQualifierDate& GetDateQualifier() const { return m_typeData.GetDateQualifier(); }
	const ibQualifierString& GetStringQualifier() const { return m_typeData.GetStringQualifier(); }

	// …a value to them: its qualifier's (ibQualifierNumber::Adjust and its siblings), the overload the value picks
	CORE_API ibNumber Adjust(const ibNumber& value) const;
	CORE_API ibDateTime Adjust(const ibDateTime& value) const;
	CORE_API ibString Adjust(const ibString& value) const;

	//////////////////////////////////////////////////

	ibClassId GetByIdx(unsigned int idx) const {
		if (idx > m_listTypeClass.size())
			return ibNOT_FOUND;
		return m_listTypeClass[idx];
	}

	//////////////////////////////////////////////////

	unsigned int GetClsidCount() const { return m_listTypeClass.size(); }

	//////////////////////////////////////////////////

	ibTypeDescription() {}
	// Made of classes alone, a type takes the qualifiers AppendMetaType gives them — a date WITH its time: the default
	// data's date-only cut every moment of a type made so (the journal's Date, a date parameter's output, 2026-11-17).
	ibTypeDescription(const ibClassId& clsid) { AppendMetaType(clsid); }
	ibTypeDescription(const ibClassId& clsid, const ibTypeData& descr) : m_listTypeClass({ clsid }), m_typeData(descr) { std::erase(m_listTypeClass, g_valueAnyCLSID); }
	ibTypeDescription(const ibClassId& clsid, const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, const ibQualifierString& qString) : m_listTypeClass({ clsid }), m_typeData(qNumber, qDate, qString) { std::erase(m_listTypeClass, g_valueAnyCLSID); }
	ibTypeDescription(const std::vector<ibClassId>& array) { AppendMetaType(array); }
	ibTypeDescription(const std::vector<ibClassId>& array, const ibTypeData& descr) : m_listTypeClass(array), m_typeData(descr) { std::erase(m_listTypeClass, g_valueAnyCLSID); }
	ibTypeDescription(const std::vector<ibClassId>& array, const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, const ibQualifierString& qString) : m_listTypeClass(array), m_typeData(qNumber, qDate, qString) { std::erase(m_listTypeClass, g_valueAnyCLSID); }

	bool ContainType(const ibValueTypes& valType) const {
		if (valType == ibValueTypes::TYPE_ENUM) {
			// An enumeration is registered under a clsid of its own kind (ENUM_TYPE_REGISTER), so the kind byte
			// answers for every other class without the registry — which this question used to ask twice for
			// each class of the type, a reference's included, on every value a column writes (the largest share
			// of a register line's write, stack samples 2026-09-14, Debug). The kind byte alone: only the registry
			// makes a clsid of that kind, and the registry is the side's, not the core's.
			return ContainKind(ibClassKind_Enum);
		}
		return ContainType(GetIdByVT(valType));
	}

	// BY POSITION, not by iterator: asked for every value a column takes, and a checked build registers each iterator
	// under one global lock — std::find here was 4.6 % of a posting (Debug, 2026-11-14).
	bool ContainType(const ibClassId& clsid) const {
		for (size_t i = 0; i < m_listTypeClass.size(); ++i)
			if (m_listTypeClass[i] == clsid)
				return true;
		return false;
	}

	// ⭐ …OR A CLASS OF A KIND AMONG THEM — a reference (a family's, `CatalogRef` and `AnyRef`, too), an object, a manager, a
	// primitive. Whether a TYPE holds one is asked here and never by a loop of one's own; of a single class its id
	// answers (IsReference(clsid) and its neighbours, clsid.h).
	bool ContainKind(ibClassKind kind) const {
		for (size_t i = 0; i < m_listTypeClass.size(); ++i)
			if (clsid_kind(m_listTypeClass[i]) == kind)
				return true;
		return false;
	}

	// THE TYPE THAT HOLDS EVERY VALUE OF BOTH — the classes of the two, each qualifier as wide as either asks: what a column
	// answers with whose rows come from either (a CASE's arms, a union's branches). NULL adds no class of its own.
	CORE_API ibTypeDescription Union(const ibTypeDescription& other) const;

	bool EqualType(const ibClassId& clsid, const ibTypeDescription& rhs) const {
				if (clsid == g_valueNumberCLSID) {
			bool result = GetPrecision() == rhs.GetPrecision() &&
				GetScale() == rhs.GetScale() &&
				IsNonNegative() == rhs.IsNonNegative();
			if (!result)
				return false;
		}
		else if (clsid == g_valueDateCLSID) {
			bool result = GetDateFraction() == rhs.GetDateFraction();
			if (!result)
				return false;
		}
		else if (clsid == g_valueStringCLSID) {
			bool result = GetLength() == rhs.GetLength() &&
				GetAllowedLength() == rhs.GetAllowedLength();
			if (!result)
				return false;
		}

		return ContainType(clsid);
	}

	bool operator == (const ibTypeDescription& rhs) const {
		if (m_listTypeClass == rhs.m_listTypeClass) {
			for (auto clsid : m_listTypeClass) {
								if (clsid == g_valueNumberCLSID) {
					bool result = GetPrecision() == rhs.GetPrecision() &&
						GetScale() == rhs.GetScale() &&
						IsNonNegative() == rhs.IsNonNegative();
					if (!result)
						return false;
				}
				else if (clsid == g_valueDateCLSID) {
					bool result = GetDateFraction() == rhs.GetDateFraction();
					if (!result)
						return false;
				}
				else if (clsid == g_valueStringCLSID) {
					bool result = GetLength() == rhs.GetLength() &&
						GetAllowedLength() == rhs.GetAllowedLength();
					if (!result)
						return false;
				}
			}
			return true;
		}

		return false;
	}

	bool LoadMetaType(const ibTypeDescription& rhs) {
		ClearMetaType();
		m_typeData = rhs.m_typeData;
		m_listTypeClass = rhs.m_listTypeClass;
		return true;
	}

private:

	// The classes it admits. ANY IS NEVER LISTED: a list of nothing admits every value, and that is Any — so Any given
	// to any door above is taken as nothing, and Any is never a second way to say the empty list. Private with its
	// qualifiers, so nothing lists a class past the doors.
	std::vector<ibClassId> m_listTypeClass;
	
	ibTypeData m_typeData;
};

class ibDataValue;   // serialize/dataBuilder.h — node value (Child / Array)

class CORE_API ibTypeDescriptionMemory {
public:
	// node form: a Child (struct) — a "types" Array of { TypeId } + the number / date / string
	// qualifier fields. The ids as they are held, nothing asked of anyone: what an id names is asked
	// of the application by whoever reads it (Max, 2026-10-12: "the schema keeps the ids").
	static bool ReadNode(const ibDataValue& value, ibTypeDescription& typeDesc);
	static bool WriteNode(ibDataValue& value, const ibTypeDescription& typeDesc);

	// THE COLUMN form of the same description — a flat blob, because a type description that lives
	// in a ROW (a characteristic's own Type requisite) is written by the column codec, which binds a
	// blob, not a node tree. Same door, second spelling: the node form stays the metadata format,
	// this is the data one, and both live here so neither can be written twice.
	//
	// Layout: version std::uint8_t, then the clsid list (count std::uint32_t + std::uint64_t each) and the three qualifiers
	// (number precision/scale, date fractions, string length) as fixed integers. VERSIONED because
	// a row outlives a release — a reader older than the blob stops at the fields it knows, and what
	// it did not read keeps its default.
	//
	// The clsid is written RAW here, unlike the node form, which also carries a portable type name:
	// a row belongs to the application it was written in, and the name exists for travel between
	// applications, which a data column never does.
	static void WriteBuffer(ibMemoryBuffer& out, const ibTypeDescription& typeDesc);
	static bool ReadBuffer(const void* data, size_t length, ibTypeDescription& typeDesc);
};

// THE METAOBJECTS A BINDING NAMES — an owner, a register, a chart: each by its application's metaId (appMetaId.h), so
// a package's document posting into the application's register names it as (0, id) and not as its own.
struct ibMetaDescription {
	std::vector<ibAppMetaId> m_listMetaClass;
public:
	ibMetaDescription() {}
	ibMetaDescription(const ibAppMetaId& id) : m_listMetaClass({ id }) {}
	ibMetaDescription(const std::vector<ibAppMetaId>& array) : m_listMetaClass(array) {}
public:

	bool IsOk() const { return m_listMetaClass.size() > 0; }

	void SetDefaultMetaType(const ibAppMetaId& id) {
		ClearMetaType();
		AppendMetaType(id);
	}

	void SetDefaultMetaType(const ibMetaDescription& typeDesc) {
		ClearMetaType();
		AppendMetaType(typeDesc.m_listMetaClass);
	}

	void AppendMetaType(const ibAppMetaId& id) { m_listMetaClass.emplace_back(id); }
	void AppendMetaType(const std::vector<ibAppMetaId>& array) { for (auto& id : array) m_listMetaClass.emplace_back(id); }

	void ClearMetaType() { m_listMetaClass.clear(); }
	bool ContainMetaType(const ibAppMetaId& id) const {
		auto iterator = std::find(m_listMetaClass.begin(), m_listMetaClass.end(), id);
		return iterator != m_listMetaClass.end();
	}

	ibAppMetaId GetByIdx(unsigned int idx) const {
		if (idx >= m_listMetaClass.size())
			return ibAppMetaId();
		return m_listMetaClass[idx];
	}

	unsigned int GetTypeCount() const { return m_listMetaClass.size(); }
};

class CORE_API ibMetaDescriptionMemory {
public:
	// node form: an Array of the application's metaIds, written as given. Every property holding an ibMetaDescription
	// (Owner, Generation, Record, the charts, FeatureOptions) saves through the side's
	// ibBackendMetaDescriptionMemory::WriteNode, which drops the ids that no longer name an object, then calls this.
	// metaId, NOT guid (unlike ibSourceDescription / ibTypeDescription): a meta-desc lives
	// INSIDE the metadata tree, so a guid->id resolve at load time hits refs not yet loaded
	// → NOT_FOUND → broken init. metaId is application-local but consistent across a same-application
	// save/load. Copy-awareness here would need a DEFERRED (post-tree) pass, not load-time.
	static bool ReadNode(const ibDataValue& value, ibMetaDescription& metaDesc);
	static bool WriteNode(ibDataValue& value, const ibMetaDescription& metaDesc);
};

#endif