#include "backend_type.h"
#include "backend/compiler/enumUnit.h"
#include "backend/system/value/valueTable.h"   // g_valueTableCLSID (the _table default); the primitive value clsids come via value.h
#include "backend/metaData.h"                  // FindAnyObjectByFilter — which ids of a binding still name an object
#include "core/serialize/dataBuilder.h"        // ibDataValue — the node a binding is written into

//***********************************************************************
//*                         Meta description                            *
//***********************************************************************

// ⭐ A BINDING WRITES THE OBJECTS IT NAMES THAT ARE STILL THERE. Deleting an object marks it and leaves
// it standing until the application is saved; nothing took its id out of the bindings that named it,
// so a document went on posting "into" a register that no longer existed — `#<id> (missing)` in its
// register list for good, and the same for an owner, a generation target or a chart. This is the one
// door all six bindings save through, so the rule is said once: an id that names no object, or names
// one marked deleted, is not written. Nothing in memory changes — a deletion taken back before the
// save finds its bindings as they were.
bool ibBackendMetaDescriptionMemory::WriteNode(ibDataValue& value, const ibMetaDescription& metaDesc,
	const ibMetaData* metaData)
{
	if (metaData == nullptr)
		return ibMetaDescriptionMemory::WriteNode(value, metaDesc);

	ibMetaDescription standing;
	for (unsigned int idx = 0; idx < metaDesc.GetTypeCount(); idx++) {
		const ibAppMetaId id = metaDesc.GetByIdx(idx);
		// ⭐⭐ LOOKED FOR THROUGH THE WHOLE TREE, not among the top-level objects alone. Every
		// binding this door had served named something that stands at the top — a register, a
		// chart, a catalog — so a shallow search answered them all and nobody noticed it was
		// shallow. An ACCOUNTING KIND lives inside its chart of accounts: not found, its id was
		// dropped here, and the binding was written as an EMPTY list. Set in the studio, read
		// back, saved, reopened — and gone, with no error anywhere (found with probes over MCP,
		// 2026-09-16). The rule this filter states — "an id that names no object is not written" —
		// is about existence, and existence does not depend on depth. The READING side asks the
		// same way (ibVariantOwner), or a binding that was written is unreadable.
		const ibValueMetaObject* named = metaData->FindAnyObjectByFilter(id, /*use_child_filter*/ true);
		if (named == nullptr || named->IsDeleted())
			continue;
		standing.AppendMetaType(id);
	}
	return ibMetaDescriptionMemory::WriteNode(value, standing);
}

//***********************************************************************
//*                         Type description                            *
//***********************************************************************

bool ibBackendTypeDescriptionMemory::WriteNode(ibDataValue& value, const ibTypeDescription& typeDesc,
	const ibMetaData* metaData)
{
	if (metaData == nullptr)
		return ibTypeDescriptionMemory::WriteNode(value, typeDesc);

	ibTypeDescription standing = typeDesc;
	for (const ibClassId& clsid : typeDesc.GetClsidList()) {
		if (metaData->GetAvailableCtor(clsid) == nullptr)
			standing.ClearMetaType(clsid);
	}
	return ibTypeDescriptionMemory::WriteNode(value, standing);
}

//***********************************************************************
//*                         Type factory                                *
//***********************************************************************


ibValue ibBackendTypeFactory::CreateValue() const
{
	const ibTypeDescription& typeDesc = GetTypeDesc();
	if (typeDesc.GetClsidCount() == 1) {
		const ibClassId& clsid = typeDesc.GetFirstClsid();
		if (const ibCtorAbstractType* so = ibValue::GetAvailableCtor(clsid)) {
			if (so->GetObjectTypeCtor() == ibCtorObjectType::ibCtorObjectType_object_enum) {
				try {
					// ⚠⚠ THE VALUE BELONGS TO THE ENUMERATION, AND THE ENUMERATION DIES HERE.
					//
					// This read used to hold the enumeration in a std::shared_ptr — a second owner over
					// an object the runtime's own count already owns — and that is what stopped
					// compiling when ibValue became ibBackendRuntimeOwned. Refusing it uncovered a
					// live defect behind it: the variant is the enumeration's MEMBER
					// (ibValuePtr m_value), so `return enumVal->GetEnumVariantValue()` copies the
					// pointer, the enumeration is then destroyed, its member releases the variant to
					// zero — and the caller IncrRef's freed memory (ibValue::operator=(ibValue*)).
					//
					// So the value is given a reference of its OWN before its holder goes — and the
					// answer IS that reference: a return value is built before the locals are
					// destroyed, so the variant is held by the answer while the enumeration still
					// lives, and nothing is left over. (It used to be answered as a raw pointer with
					// one count taken by hand and never given back.) The honest question remains a
					// different one — this enumeration should be reached from the registry that
					// already keeps one, not built and thrown away per read.
					const ibValuePtr<ibValueEnumerationWrapper> enumVal = ibValue::CreateObject(so->GetClassName());
					ibValue* const variant = enumVal != nullptr ? enumVal->GetEnumVariantValue() : nullptr;
					if (variant != nullptr)
						return variant;
				}
				catch (...) {
				}
				return ibEmptyValue;
			}
			try {
				return ibValue::CreateObject(so->GetClassType());
			}
			catch (...) {
				return ibEmptyValue;
			}
		}
	}
	return ibEmptyValue;
}

#include "backend/system/value/valueType.h"

// ⭐⭐ A VALUE IS ADJUSTED TO WHAT MAY BE STORED, NOT TO WHAT WAS DECLARED (GetTypeValueDesc, see the
// header). The two differ for exactly one kind of declaration — a CHARACTERISTIC, which declares "whatever
// this chart admits" as one type and expands to the chart's list on demand. Adjusted to the declaration, a
// counterparty written into a slot declared as the chart's characteristic matched nothing and came out
// EMPTY: every account dimension of every posting was stored as its kind with no value (measured
// 2026-09-15 on a fresh accounting application — the kind landed, the value did not, already in memory).
// For every other declaration the two answers are the same object, so nothing else moves.
ibValue ibBackendTypeFactory::AdjustValue() const
{
	return ibValueTypeDescription::AdjustValue(GetTypeValueDesc());
}

ibValue ibBackendTypeFactory::AdjustValue(const ibValue& varValue) const
{
	return ibValueTypeDescription::AdjustValue(GetTypeValueDesc(), varValue);
}

ibValue ibBackendTypeFactory::AdjustValue(const ibValue& varValue, const ibTypeDescription& limit) const
{
	return ibValueTypeDescription::AdjustValue(limit, varValue);
}

/////////////////////////////////////////////////////////////////////////////////////

#include "backend/metaData.h"
#include "backend/objCtor.h"

ibValue ibBackendTypeApplicationFactory::CreateValue() const
{
	ibMetaData const* metaData = GetMetaData();
	ibASSERT(metaData);
	const ibTypeDescription& typeDesc = GetTypeDesc();
	if (typeDesc.GetClsidCount() == 1) {
		const ibCtorMetaValueType* so = metaData->GetTypeCtor(typeDesc.GetFirstClsid());
		if (so != nullptr) {
			try {
				return metaData->CreateObject(so->GetClassType());
			}
			catch (...) {
				return ibEmptyValue;
			}
		}
	}
	return ibBackendTypeFactory::CreateValue();
}

// …the same rule for an application's declarations, where a characteristic actually occurs.
ibValue ibBackendTypeApplicationFactory::AdjustValue() const
{
	return ibValueTypeDescription::AdjustValue(
		GetTypeValueDesc(),
		GetMetaData()
	);
}

ibValue ibBackendTypeApplicationFactory::AdjustValue(const ibValue& varValue) const
{
	return ibValueTypeDescription::AdjustValue(
		GetTypeValueDesc(),
		varValue,
		GetMetaData()
	);
}

ibValue ibBackendTypeApplicationFactory::AdjustValue(const ibValue& varValue, const ibTypeDescription& limit) const
{
	return ibValueTypeDescription::AdjustValue(
		limit,
		varValue,
		GetMetaData()
	);
}

#include "backend/metaCollection/partial/chartOfCharacteristicTypes.h"   // a characteristic answers with its chart's list

// WHAT A VALUE HERE MAY BE. Ordinary declarations answer with themselves; a characteristic answers
// with the list its CHART declares — the owner keeps it, the holder borrows it, so a chart that gains
// a type widens every field declared through it at once, with nothing copied or recomputed.
//
// ⭐⭐ HERE, FOR EVERY HOLDER OF SUCH A DECLARATION, and not on the attribute alone. It lived on the
// attribute, and everything else that holds `Characteristic.<chart>` — a control bound to the field, a
// filter cell, a form's own attribute — answered with the one class no value carries: a stored `True`
// read back through the control as nothing, and an empty kind offered no type to choose. The control
// then asked the FIELD through its binding for the answer, a second road to the same rule (Max,
// 2026-09-24: "what is the point of this"). A factory has its application, so it answers itself.
//
// The chart is the factory's own application's, never the active one's. The registry is asked first,
// and answers in one step; an application that is only LOADED has no registry, and there the chart is
// found in the tree, by the id the characteristic's class carries. A chart that cannot be found leaves
// the declaration standing.
//
// 🛑 THE LOADED-ONLY COPY IS NOT A CORNER CASE. It is the APPLIED application an apply compares the
// edited one against (ibMetaDataApplicationStorage::OnSaveDatabase). Answering there with the
// declaration while the edited copy answered with the chart's list would lay one field out two ways
// in a single comparison.
//
// 🛑 AND A LINK BY TYPE DOES NOT ENTER IT. Which ONE of the chart's types a value turns out to be is
// decided by the kind standing beside it, and only a holder of VALUES can read that
// (ibChoiceLinkResolver). Followed statically, the link hands back the governing field's declaration —
// for a kind, "a reference to the chart" — and every value adjusted to that was written empty
// (2026-09-23: characteristics lost on write, a cell that did not react).
ibTypeDescription& ibBackendTypeApplicationFactory::GetTypeValueDesc() const
{
	ibTypeDescription& declared = GetTypeDesc();
	const ibMetaData* metaData = GetMetaData();
	if (metaData == nullptr || declared.GetClsidCount() != 1 || !declared.ContainKind(ibClassKind_Characteristic))
		return declared;

	const ibClassId clsid = declared.GetFirstClsid();
	const ibValueMetaObjectChartOfCharacteristicTypes* chart = nullptr;
	if (const ibCtorMetaValueType* typeCtor = metaData->GetTypeCtor(clsid)) {
		if (typeCtor->GetMetaObject() != nullptr)
			typeCtor->GetMetaObject()->ConvertToValue(chart);
	}
	if (chart == nullptr)
		chart = metaData->FindAnyObjectByFilter<ibValueMetaObjectChartOfCharacteristicTypes>(clsid_appMetaId(clsid));
	if (chart == nullptr)
		return declared;

	// The chart's list, BORROWED: the owner keeps it, the holder only points at it.
	//
	// Non-const on purpose. Reaching it THROUGH THE METADATA is the legal way to get at a live
	// declaration — an application is edited, so its type descriptions are state, not a frozen
	// snapshot. Constifying the borrow here would only force a cast at the first editor that needs it.
	return chart->GetTypesOfCharacteristics();
}

#include "backend/choiceHolder.h"   // ibChoiceHolder — what GetChoiceHolder answers

ibChoiceHolder ibBackendTypeApplicationFactory::GetChoiceHolder() const
{
	return ibChoiceHolder();
}

// The one filter-kind -> default value clsid mapping. Static so both ibVariantAttribute::DoSetDefault-
// MetaType and ibValueControl::AutoBindNewSource resolve the SAME default type for a given filter kind.
ibClassId ibBackendTypeApplicationFactory::GetDefaultTypeByFilter(ibSelectorDataType filterDataType)
{
	switch (filterDataType) {
	case ibSelectorDataType::ibSelectorDataType_boolean:  return g_valueBooleanCLSID;
	case ibSelectorDataType::ibSelectorDataType_resource: return g_valueNumberCLSID;
	case ibSelectorDataType::ibSelectorDataType_table:    return g_valueTableCLSID;
	case ibSelectorDataType::ibSelectorDataType_reference:
	default:                                              return g_valueStringCLSID;
	}
}

#include "backend/metaData.h"                          // the registry the referenceable kinds come from
#include "backend/metaCtor.h"                          // ib_find_meta_any_kind — a metatype's family of a kind
#include "backend/metaCollection/metaEventHandlerObject.h"   // g_eventSourceKinds — what raises events
#include "backend/system/value/valueDynamicList.h"     // g_valueDynamicListCLSID
#include "backend/system/value/valueList.h"            // g_valueListCLSID
#include "backend/system/value/valueDataComposition.h" // g_valueDataCompositionCLSID
#include "backend/system/value/valueSpreadsheet.h"     // g_valueSpreadsheetCLSID
#include "backend/system/value/valueBinaryData.h"      // g_valueBinaryDataCLSID

#include <algorithm>                                    // std::find — a family offered once, whatever its members

// Every metatype's family of one kind — `CatalogRef`, `DocumentRef`… for references — asked of the metatypes
// themselves, so a new metatype brings its own.
static void AppendMetaAnyKinds(ibCtorObjectMetaType kind, std::vector<ibClassId>& out)
{
	for (const ibCtorAbstractType* metaType : ibValue::GetListCtorsByType(ibCtorObjectType::ibCtorObjectType_object_metadata))
		if (const ibCtorMetaAnyKind* family = ib_find_meta_any_kind(metaType->GetClassName(), kind))
			out.push_back(family->GetClassType());
}

// ⭐⭐ WHAT A FIELD OF THIS KIND MAY HOLD — see the header. Built from the registry, so nothing keeps a
// list of metatypes that would have to learn about each new one.
//
// 🛑 THE BODY CAME FROM THE OLD DESKTOP'S TYPE PICKER, where it was a static
// function only that dialog could reach — which is why the MCP door, in this very library, could set a
// type the studio does not offer. The type property now asks this (propertyType.cpp).
void ibBackendTypeApplicationFactory::GetTypesByFilter(ibSelectorDataType filterDataType,
	const ibMetaData* metaData, std::vector<ibClassId>& out)
{
	// ⭐ AN EVENT'S SOURCE is nothing a field holds: an object, a manager, a record set of a metaobject that
	// RAISES an event — its event module declares one. A report's object or a data tool's declares none,
	// and offered, it would be a source with an empty list of events. The FAMILY (`DocumentObject` is every
	// document's object) comes before them, offered through such a member: a metatype's types all raise the
	// events its metaobject declares. So the application is asked, and without one nothing is offered.
	if (filterDataType == ibSelectorDataType::ibSelectorDataType_eventSource) {
		if (metaData == nullptr)
			return;
		std::vector<ibClassId> members;
		for (const ibCtorObjectMetaType kind : g_eventSourceKinds) {
			for (const ibCtorMetaValueType* so : metaData->GetListCtorsByType(kind)) {
				const ibValueMetaObjectModuleBase* const module = so->GetEventModule();
				if (module == nullptr)
					continue;
				ibStandartProcedureList procedures;
				module->GetStandartProcedures(procedures);
				if (procedures.IsEmpty())
					continue;
				members.push_back(so->GetClassType());
				// …and its family, the member's own id with the metaId left ANY — where its metaclass keeps one.
				const ibClassId family = clsid_any_of(so->GetClassType());
				if (ibValue::IsRegisterCtor(family) && std::find(out.begin(), out.end(), family) == out.end())
					out.push_back(family);
			}
		}
		out.insert(out.end(), members.begin(), members.end());
		return;
	}

	const bool anyType = filterDataType == ibSelectorDataType::ibSelectorDataType_any;

	// ANY first — every value passes (typeAny.cpp). Not Undefined: that one admits only itself.
	if (anyType)
		out.push_back(g_valueAnyCLSID);

	// The primitives. A reference shape carries them too: a characteristic may be a number or a
	// string just as well as a reference to something.
	if (anyType || filterDataType == ibSelectorDataType::ibSelectorDataType_reference) {
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_BOOLEAN));
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_NUMBER));
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_DATE));
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_STRING));
		out.push_back(g_valueBinaryDataCLSID);   // a photo, a scan, a file attached
	}
	else if (filterDataType == ibSelectorDataType::ibSelectorDataType_boolean) {
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_BOOLEAN));
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_NUMBER));
	}
	else if (filterDataType == ibSelectorDataType::ibSelectorDataType_resource) {
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_NUMBER));
	}

	if (anyType)
		out.push_back(ibValue::GetIdByVT(ibValueTypes::TYPE_NULL));

	// ⭐ THE CONTAINER KINDS — what a field may BE when it holds ROWS rather than one value: a table, a
	// dynamic list, a data composition. They need no metadata: they are registered value types, not
	// something an application declares.
	if (anyType || filterDataType == ibSelectorDataType::ibSelectorDataType_table) {
		out.push_back(g_valueTableCLSID);
		out.push_back(g_valueTreeCLSID);
		out.push_back(g_valueListCLSID);
		out.push_back(g_valueDynamicListCLSID);
		out.push_back(g_valueDataCompositionCLSID);
		// …and the document a gridbox shows: the control creates the variable, so the variable has to
		// be nameable on its own too.
		out.push_back(g_valueSpreadsheetCLSID);
	}

	// ⭐ AN OBJECT — what a form edits (an object form's attribute is `CatalogObject.Goods`). A slot of any kind takes
	// the objects of every metaclass that keeps their FAMILY (`CatalogObject` — catalogs, documents, the charts, data
	// tools, reports: the desktop's own list in the cell, ibPGTypeProperty::FillByClsid), before the references;
	// the picker and the thin's offer, asked here, had lost them (Max, 2026-10-15: "a form's attributes must be with
	// objects"). Offered as an event's source is — the family first, the picker puts its members under it ("the
	// objects are not grouped"); a value of the family itself is any of them.
	if (anyType && metaData != nullptr) {
		std::vector<ibClassId> members;
		for (auto so : metaData->GetListCtorsByType(ibCtorObjectMetaType::ibCtorObjectMetaType_Object)) {
			const ibClassId family = clsid_any_of(so->GetClassType());
			if (!ibValue::IsRegisterCtor(family))
				continue;
			if (std::find(out.begin(), out.end(), family) == out.end())
				out.push_back(family);
			members.push_back(so->GetClassType());
		}
		out.insert(out.end(), members.begin(), members.end());
	}

	// ⭐ A REGISTER'S RECORD SET — rows a form edits as a table, offered where a table is picked (Max, 2026-12-17): a
	// form's attribute or a table box's own variable is `InformationRegisterRecordSet.Prices` as it is a value table and
	// the box shows its lines as it shows a document's movements. As the objects are: the family first for a slot of any
	// kind, its members under it; a table box takes a member only — its variable is made, and a family names no register.
	if ((anyType || filterDataType == ibSelectorDataType::ibSelectorDataType_table) && metaData != nullptr) {
		std::vector<ibClassId> members;
		for (auto so : metaData->GetListCtorsByType(ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet)) {
			const ibClassId family = clsid_any_of(so->GetClassType());
			if (anyType && ibValue::IsRegisterCtor(family) && std::find(out.begin(), out.end(), family) == out.end())
				out.push_back(family);
			members.push_back(so->GetClassType());
		}
		out.insert(out.end(), members.begin(), members.end());
	}

	// ⭐ THE FAMILIES OF REFERENCES — `CatalogRef`, `DocumentRef`… — a reference to any object of the metatype,
	// the ones added later included. Each comes before its members, which the picker puts under it.
	const bool references = anyType || filterDataType == ibSelectorDataType::ibSelectorDataType_reference;
	if (references)
		AppendMetaAnyKinds(ibCtorObjectMetaType::ibCtorObjectMetaType_Reference, out);

	// EVERYTHING REFERENCEABLE, asked of the registry — and the CHARACTERISTICS beside them, which are
	// the declaration standing for whatever their chart allows. A table shape wants the tabular sources
	// instead: those are its references.
	if (metaData != nullptr && (references || filterDataType == ibSelectorDataType::ibSelectorDataType_table)) {
		for (auto so : metaData->GetListCtorsByType(ibCtorObjectMetaType::ibCtorObjectMetaType_Reference))
			out.push_back(so->GetClassType());
		for (auto so : metaData->GetListCtorsByType(ibCtorObjectMetaType::ibCtorObjectMetaType_Characteristic))
			out.push_back(so->GetClassType());
	}

	// …and `AnyRef` last — a reference to anything at all.
	if (references)
		if (const ibCtorAbstractType* anyRef = ibValue::GetAvailableCtor(ibT("AnyRef")))
			out.push_back(anyRef->GetClassType());
}

/////////////////////////////////////////////////////////////////////////////////////

#include "core/formatString.h"   // ibFormatString — what the type description gives

// 🛑 A FORMAT IS WRITTEN AS A TRANSLATED TEXT IS — `DF='MMMM yyyy'` beside `uk = 'MMMM yyyy'` — and was taken for one: its
// code for a language, what stood in the quotes for the text, and a month's heading was printed as the type prints a date
// (2026-12-25). A format says `CODE=value` and no value holds a `=` (ibFormatString::IsWritable), so a text with none is
// no format: the codes were read as languages, and the whole record is what was written.
const ibString& ibBackendTypeApplicationFactory::GetFormatText(const ibTranslateString& format, ibString& scratch)
{
	const ibString& text = format.GetString(scratch);
	if (text.IsEmpty() || text.find(ibT('=')) != ibString::npos)
		return text;
	return scratch = format.GetRawText();
}

const ibFormatString& ibBackendTypeApplicationFactory::GetFormatFromColumn(const ibTranslateString& format, const ibTypeDescription& type)
{
	// Compared by what they say, not by whose they are: an attribute edited in the studio keeps its
	// address, and a column's type in a value table is changed in place.
	//
	// ONE KEPT: a table is painted a column at a time, top to bottom, so the cells of a column ask one question
	// in a row and the first cell of the next column asks a new one. The answer handed back is good until the
	// next ask on this thread — read it at once.
	struct ibKeptFormat {
		ibString m_text;
		ibTypeDescription m_type;
		ibFormatString m_formatString;
	};
	static thread_local ibKeptFormat s_kept;

	// The text in the language in force, through a scratch: compared with the one kept without allocating
	// (comparing the translations themselves copied every language of both, every cell).
	thread_local ibString s_text;
	const ibString& text = GetFormatText(format, s_text);
	if (s_kept.m_text == text && s_kept.m_type == type)
		return s_kept.m_formatString;

	s_kept.m_formatString = ibFormatString();
	if (text.IsEmpty() || !ibFormatString::Parse(text, s_kept.m_formatString))
		ibFormatString::FromTypeDesc(type, s_kept.m_formatString);
	s_kept.m_text = text;
	s_kept.m_type = type;
	return s_kept.m_formatString;
}

unsigned int ibBackendTypeApplicationFactory::GetWidthFromColumn(const ibFormatString& format, const ibTypeDescription& type)
{
	// The bounds a type leaves open: a string's; a text whose length the type does not say — a string of no length, and
	// the default of every type that is not a simple one (a reference, an enumeration: not measured, one width for
	// all); a number nobody bounded.
	constexpr unsigned int stringLeast = 3, stringMost = 40, unboundedText = 30, numberUnbounded = 12;

	unsigned int widest = 0;
	for (const ibClassId& clsid : type.GetClsidList()) {
		unsigned int width = unboundedText;   // …the default, unless a simple type below measures itself
		if (clsid == g_valueStringCLSID) {
			// …and one more: a character is counted by a digit, and a letter is wider - a number with a prefix lost its end.
			const unsigned int length = type.GetLength();
			width = length == 0 ? unboundedText : std::clamp(length + 1, stringLeast, stringMost);
		}
		else if (clsid == g_valueNumberCLSID) {
			// Its widest figure, all nines, the sign unless it holds none — printed, so the format's separators count.
			const unsigned int precision = type.GetPrecision(), scale = type.GetScale();
			if (precision == 0)
				width = numberUnbounded;
			else {
				ibString nines = type.IsNonNegative() ? ibString() : ibString(ibT("-"));
				nines.append(precision > scale ? precision - scale : 1, ibT('9'));
				if (scale > 0)
					nines.append(ibT(".")).append(scale, ibT('9'));
				width = static_cast<unsigned int>(format.Apply(ibNumber(nines)).length());
			}
		}
		else if (clsid == g_valueDateCLSID) {
			// A Wednesday in September: the longest English names, should the pattern spell the day or the month.
			width = static_cast<unsigned int>(format.Apply(ibDateTime(2000, 9, 27, 23, 59, 59)).length());
		}
		else if (clsid == g_valueBooleanCLSID) {
			// Its texts, or a tick box.
			const size_t texts = std::max(format.m_boolean.m_true.value_or(ibString()).length(),
				format.m_boolean.m_false.value_or(ibString()).length());
			width = texts > 0 ? static_cast<unsigned int>(texts) : stringLeast;
		}
		widest = std::max(widest, width);
	}
	return widest;
}

/////////////////////////////////////////////////////////////////////////////////////

const ibBackendSourceColumn* ibBackendTypeSourceFactory::WalkSource(
	const ibSourceDescription& desc, bool* valid, ibString* outText) const
{
	if (valid != nullptr) *valid = false;
	const std::vector<ibSourceHop>& path = desc.GetPath();
	if (path.empty()) return nullptr;

	// Gate 1: path[0] must be one of THIS context's source holders (form-local).
	ibBackendSourceHolder* headHolder = FindSourceHolder(desc.GetFirst());
	if (headHolder == nullptr) return nullptr;
	if (outText != nullptr) *outText = headHolder->GetName();
	// A whole-holder binding (length 1): the holder IS the column it is bound to — a table only to a table, as the string
	// road below refuses it: a field bound to a table box whole is a broken binding, not a field showing a table.
	if (path.size() == 1) {
		const bool whole = headHolder->GetSourceDataType() != ibSourceDataType::ibSourceDataType_table
			|| GetFilterSourceDataType() == ibSourceDataType::ibSourceDataType_table;
		if (valid != nullptr) *valid = whole;
		return whole ? headHolder : nullptr;
	}

	// Deeper hops delegate to THE shared structure-resolve hop — it walks each source's EXPLORER (the same
	// self-describing structure the runtime value-hop steps), descending into each reference's OWN columns.
	// No metaId -> name -> FindAnyObjectByFilter fallback: the reference-as-source explorer already holds the
	// target's columns, so a miss is a genuinely broken binding. ONE resolve path, the design-time twin of
	// ResolvePath (which the tablebox renderer + GetValueByPath fetch values through).
	const ibSourceDataObject* source = headHolder->GetSourceValue();
	const ibBackendSourceColumn* leaf = nullptr;
	bool resolved = (source != nullptr) && source->WalkColumns(path, 1, leaf, outText);
	// …and what has fields of its own — a table box's current row, a section — only opens for a control that is no table:
	// it takes one of the fields, never the whole, as the picker offers it (propertySource.cpp, AppendExplorerColumns —
	// Max, 2026-12-02). Asked of the NODE the path ends on, in the level above it: a reference holds no fields there, the
	// level past it is its target's.
	if (resolved && GetFilterSourceDataType() != ibSourceDataType::ibSourceDataType_table) {
		std::vector<ibValue> held;
		const std::vector<ibSourceHop> above(path.begin(), path.end() - 1);
		const ibSourceDataObject::ibSourceExplorer* const level = source->WalkColumns(above, 1, held);
		const ibSourceDataObject::ibSourceExplorer* const node = level != nullptr ? level->FindById(path.back().m_id) : nullptr;
		resolved = node == nullptr || node->GetHelperCount() == 0;
	}
	if (valid != nullptr) *valid = resolved;
	return resolved ? leaf : nullptr;
}

#include "backend/srcDataObject.h"         // ibSourceDataObject::WalkColumns — the walk the words go through
#include "backend/backend_exception.h"     // a path that names nothing raises

ibSourceDescription ibBackendTypeSourceFactory::WalkSource(const ibString& path) const
{
	// THE HEAD — a holder the path opens with, by name as a module meets it; else the MAIN one, which is the
	// form holding its object, so the path's first segment is already a field of it.
	const ibString first = path.BeforeFirst(ibT('.'));
	ibBackendSourceHolder* head = FindSourceHolder(first);
	const bool named = head != nullptr;
	std::vector<ibBackendSourceHolder*> holders;
	if (head == nullptr) {
		GetSourceList(holders);
		for (ibBackendSourceHolder* holder : holders) {
			if (holder != nullptr && holder->IsMain()) {
				head = holder;
				break;
			}
		}
	}
	// 🛑 "THE FORM HAS NO MAIN ATTRIBUTE" WAS SAID OF A FORM THAT HAD ONE: the main heads a path only for a control of its
	// kind — a field does not open one at a list — so what is said is where THIS control can open one (2026-12-02).
	if (head == nullptr) {
		ibString heads;
		for (const ibBackendSourceHolder* holder : holders)
			if (holder != nullptr)
				heads << (heads.IsEmpty() ? ibT("") : ibT(", ")) << holder->GetName();
		if (heads.IsEmpty())
			ibBackendRuntimeException::Error(_("'%s' is not where this control can start a path, and it has nowhere to start "
				"one"), first);
		ibBackendRuntimeException::Error(_("'%s' is not where this control can start a path - it starts at: %s"), first, heads);
	}

	ibSourceDescription walk(head->GetId());
	const ibString rest = named ? path.AfterFirst(ibT('.')) : path;
	if (const ibSourceDataObject* source = head->GetSourceValue()) {
		std::vector<ibValue> held;
		source->WalkColumns(rest, named ? head->GetName() : ibString(), walk, held);
	}
	else if (!rest.IsEmpty())
		ibBackendRuntimeException::Error(_("'%s' holds a value - nothing unfolds from it, so '%s' cannot follow"),
			head->GetName(), rest.BeforeFirst(ibT('.')));

	// The MAIN head alone is not a binding — it is the form holding the object.
	if (walk.GetHopCount() < 2 && !named)
		ibBackendRuntimeException::Error(_("Nothing to bind to - the path names no field and no attribute"));

	// ⭐ …AND WHAT ONLY OPENS IS NOT TAKEN WHOLE — a table by a control that is no table, what has fields of its own by
	// one that takes a field: asked of the binding's own gate (WalkSource above), the one the picker and a stored binding
	// answer to. Taken whole, an input field held a table, then a current row (Max, 2026-12-02).
	bool whole = false;
	WalkSource(walk, &whole);
	if (!whole)
		ibBackendRuntimeException::Error(_("'%s' is not taken whole by this control - its path goes on through it to one of "
			"its fields"), path);

	return walk;
}

ibBackendSourceHolder* ibBackendTypeSourceFactory::FindSourceHolder(const ibSourceId& id) const
{
	std::vector<ibBackendSourceHolder*> holders;
	GetSourceList(holders, id);
	for (ibBackendSourceHolder* holder : holders)
		if (holder != nullptr && id == holder->GetId())
			return holder;
	return nullptr;
}

#include "core/stringUtils.h"

ibBackendSourceHolder* ibBackendTypeSourceFactory::FindSourceHolder(const ibString& name) const
{
	std::vector<ibBackendSourceHolder*> holders;
	GetSourceList(holders);
	for (ibBackendSourceHolder* holder : holders)
		if (holder != nullptr && stringUtils::IsSameAs(holder->GetName(), name))
			return holder;
	return nullptr;
}
