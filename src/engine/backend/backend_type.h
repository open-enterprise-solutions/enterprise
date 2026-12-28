#ifndef __BACKEND_TYPE_H__
#define __BACKEND_TYPE_H__

#include <vector>

#include "core/description/typeDescription.h"
#include "backend/compiler/value.h"        // ibValue — what a type creates and adjusts (CreateValue / AdjustValue)
#include "backend/srcColumn.h"             // ibBackendSourceColumn — what a form attribute is, and what the dot returns
#include "core/description/sourceDescription.h"     // ibSourceDescription — control's bound source path (GetSourceDesc / SetDefaultSourceType)
#include "core/selectorDataType.h"                  // ibSelectorDataType — the shape a type is picked in (GetFilterDataType)

//////////////////////////////////////////////////////////////

// ⭐ A BINDING'S DOOR ON THIS SIDE — the core one writes every id as it is held; this one writes against the
// application the binding belongs to, and asks it which ids still name an object.
class BACKEND_API ibBackendMetaDescriptionMemory : public ibMetaDescriptionMemory {
public:
	static bool WriteNode(ibDataValue& value, const ibMetaDescription& metaDesc, const class ibMetaData* metaData = nullptr);
};

// …and a type's — written against the application it belongs to, the classes it no longer knows dropped.
class BACKEND_API ibBackendTypeDescriptionMemory : public ibTypeDescriptionMemory {
public:
	static bool WriteNode(ibDataValue& value, const ibTypeDescription& typeDesc, const class ibMetaData* metaData = nullptr);
};

//////////////////////////////////////////////////////////////

class BACKEND_API ibBackendTypeFactory {
public:

#pragma region clsid 

	void SetDefaultMetaType(const ibValueTypes& valType = ibValueTypes::TYPE_EMPTY) { GetTypeDesc().SetDefaultMetaType(valType); }

	void SetDefaultMetaType(const ibClassId& clsid) { GetTypeDesc().SetDefaultMetaType(clsid); }
	void SetDefaultMetaType(const ibClassId& clsid, const ibTypeDescription::ibTypeData& descr) { GetTypeDesc().SetDefaultMetaType(clsid, descr); }

	void SetDefaultMetaType(const std::vector<ibClassId>& array) { GetTypeDesc().SetDefaultMetaType(array); }
	void SetDefaultMetaType(const std::vector<ibClassId>& array, const ibTypeDescription::ibTypeData& descr) { GetTypeDesc().SetDefaultMetaType(array, descr); }
	void SetDefaultMetaType(const std::vector<ibClassId>& array, const ibQualifierNumber& qNumber, const ibQualifierDate& qDate, ibQualifierString& qString) { GetTypeDesc().SetDefaultMetaType(array, qNumber, qDate, qString); }

	void SetDefaultMetaType(const ibTypeDescription& typeDesc) { GetTypeDesc().SetDefaultMetaType(typeDesc); }

	void ClearMetaType() { GetTypeDesc().ClearMetaType(); }

	ibClassId GetFirstClsid() const { return GetTypeDesc().GetFirstClsid(); }
	ibClassId GetByIdx(unsigned int idx) const { return GetTypeDesc().GetByIdx(idx); }

	unsigned int GetClsidCount() const { return GetTypeDesc().GetClsidCount(); }

#pragma endregion

	//Create value by selected type — the owner of a new value (born owned)
	virtual ibValue CreateValue() const;

	//Adjust value
	virtual ibValue AdjustValue() const;
	virtual ibValue AdjustValue(const ibValue& varValue) const;
	// Same, kept inside what `limit` admits — the column's own set narrowed by the types handed in.
	virtual ibValue AdjustValue(const ibValue& varValue, const ibTypeDescription& limit) const;

	//get type description
	virtual ibTypeDescription& GetTypeDesc() const = 0;

	// ⭐ WHAT A VALUE HERE MAY ACTUALLY BE — the same object as the declaration for everyone except one
	// case, which is why it lives on the FACTORY and not on some particular holder: whoever owns a type
	// description (an attribute, a column, a control) answers both questions the same way by default.
	//
	// The exception is a declaration that stands for other types — a characteristic
	// («Characteristic.<chart>») names a class no value ever carries, so what a value may BE is the
	// chart's own list. The holder that can redirect overrides this; nothing changes for the rest.
	//
	//   GetTypeDesc()       what is DECLARED — the author's choice, shown in the inspector, written to
	//                       the file.
	//   GetTypeValueDesc()  what may be STORED, compared, offered and adjusted.
	//
	// Same signature as its twin: they are two answers to one question, so a caller swaps one for the
	// other without the type changing under it — and the redirected answer is handed back as it is
	// held, with no cast anywhere.
	virtual ibTypeDescription& GetTypeValueDesc() const { return GetTypeDesc(); }

	// ⭐⭐ IS THE TYPE FILLED IN — asked HERE, of whoever owns a type description, and never counted
	// at a callsite.
	//
	// It belongs on this factory and nowhere else: the type description is declared here (above), so
	// this is the one place that can answer for every holder of one — an attribute, a control's
	// source, a filter's field. Put on a subclass it would answer for that subclass alone, and the
	// next holder would spell the same question its own way (`GetClsidCount() == 0`,
	// `!GetTypeDesc().IsOk()`, `GetClsidList().empty()`) — three spellings of one fact, drifting.
	//
	// An empty type description is a column no value can ever enter, and every rule that refuses such
	// a state asks exactly this: a register with no recorder, a chart of accounts with no
	// characteristic chart, an analytics slot the chart never typed.
	// NOT virtual: the answer is a function of the type description alone, and GetTypeDesc() — which
	// IS virtual — already supplies whatever each holder keeps. A virtual here would only offer
	// subclasses a chance to disagree about what "empty" means, which is the drift this exists to
	// prevent (and, being inline on a BACKEND_API class, it would demand an out-of-line definition
	// every DLL that sees the header must link against).
	bool IsEmptyTypeDesc() const { return !GetTypeDesc().IsOk(); }
};

//////////////////////////////////////////////////////////////

class BACKEND_API ibBackendTypeApplicationFactory :
	public ibBackendTypeFactory {
public:

	virtual ibSelectorDataType GetFilterDataType() const {
		return ibSelectorDataType::ibSelectorDataType_reference;
	}

	// The default value type (clsid) for a filter kind: _boolean -> Boolean, _resource -> Number,
	// _table -> value-table, _reference / else -> String. Static, keyed on the kind — the ONE mapping both
	// ibVariantAttribute::DoSetDefaultMetaType and ibValueControl::AutoBindNewSource use, so they cannot drift.
	static ibClassId GetDefaultTypeByFilter(ibSelectorDataType filterDataType);

	// ⭐⭐ AND EVERY TYPE THAT KIND MAY TAKE — the same question as the default above, asked in full.
	// What a field may hold is a fact about the FIELD, so it is answered here, beside the registry that
	// knows which metatypes exist, and not by whichever window happens to be asking.
	//
	// 🛑 IT LIVED IN THE TYPE PICKER, a static function inside a frontend dialog, and so the studio
	// was the only door that knew it. The MCP server, which is in this library and cannot see that
	// function, therefore accepted types the picker would never have offered — `TypeDescription` set on
	// an ordinary attribute, a state the editor cannot produce and the platform does not mean to have
	// (Max, 2026-09-23: "it accepted it because the filter that works for me does not fire for you —
	// the column type throws the wrong types out while the list is still being built").
	//
	// Two doors, one rule, and the rule was on the side that could not be asked from the other.
	static void GetTypesByFilter(ibSelectorDataType filterDataType, const class ibMetaData* metaData,
		std::vector<ibClassId>& out);

	// THE FORMAT A VALUE IS SHOWN WITH: `format` when written, else the one `type` gives
	// (ibFormatString::FromTypeDesc) — for a table's
	// column and an input field alike. A table is painted a column at a time, top to bottom, so the answer is
	// kept per thread and read again only when the column asked is another one.
	static const class ibFormatString& GetFormatFromColumn(const class ibTranslateString& format, const ibTypeDescription& type);
	// …AND A FORMAT AS IT IS WRITTEN, read in the language in force into `scratch` - the text to parse; empty for none.
	static const ibString& GetFormatText(const class ibTranslateString& format, ibString& scratch);
	// …AND THE WIDTH IT IS SHOWN IN, in characters: a simple type's widest value, printed through `format` — a
	// string's length, a number's widest figure, a date's pattern, a boolean's texts; a reference, and any other type
	// that is not a simple one, one width for all; a composite type its widest member; no type, 0. A client turns it
	// into pixels with its own font (docs/private/column-widths-by-type.md).
	static unsigned int GetWidthFromColumn(const class ibFormatString& format, const ibTypeDescription& type);

	// ⭐⭐ A CHARACTERISTIC STANDS FOR ITS CHART'S TYPES — answered here, for EVERY holder of such a
	// declaration: an attribute, a control bound to one, a filter cell, a form's own attribute. Body in
	// backend_type.cpp.
	virtual ibTypeDescription& GetTypeValueDesc() const override;

	//Create value by selected type
	virtual ibValue CreateValue() const;

	//Adjust value
	virtual ibValue AdjustValue() const;
	virtual ibValue AdjustValue(const ibValue& varValue) const;
	virtual ibValue AdjustValue(const ibValue& varValue, const ibTypeDescription& limit) const;

	// ⭐ WHO HOLDS THIS FIELD — the source it stands in, and for a column of a table its row with the source above it:
	// what a link reads its neighbours in, and what the studio lists them from. A control answers by its binding, asked
	// of the source it is bound in (ibSourceDataObject::GetChoiceHolderByPath); an attribute by the record it is declared in,
	// made empty (metaAttributeObject.cpp). One question for both, so nobody asks which of the two a field is.
	//
	// 🛑 AND NOT A PAIR OF VALUE VERBS, which is what stood here first: reading and writing values is
	// the source's job, and putting it on the control dragged it onto the SCHEMA, which must know
	// nothing about runtime values (Max, 2026-09-23).
	//
	// Empty by default (backend_type.cpp): a field bound to nothing — a filter cell, a script's value — holds no
	// neighbours and nothing is chosen within it.
	virtual struct ibChoiceHolder GetChoiceHolder() const;

	//get metadata
	// The universal factory capability is READ-only: every type-factory can hand
	// out a const ibMetaData*, so the container mutators (CreateMetaObject /
	// RemoveMetaObject / RenameMetaObject / RegisterCtor) are a compile error
	// from any base-factory path — runtime included.
	//
	// Mutable access is NOT universal: it is added (as a non-const overload) only
	// by classes that genuinely own a mutable ibMetaData — the metaobjects
	// (metaObject.h, metaAttributeObject.h, ...). Runtime classes such as forms /
	// controls take their metadata from a const source (GetSourceMetaObject() is
	// const) and therefore CANNOT produce a mutable pointer without a const_cast,
	// so they must not be forced to implement a non-const overload here.
	// Studio holds the metaobject non-const and resolves to its mutable overload
	// automatically.
	virtual const class ibMetaData* GetMetaData() const = 0;
};

//////////////////////////////////////////////////////////////

enum ibSourceDataType {
	ibSourceDataType_table,
	ibSourceDataType_tableColumn,
	ibSourceDataType_attribute,
};

//////////////////////////////////////////////////////////////

// ⭐ WHAT A FORM OFFERS TO BIND TO, BOTH KINDS ONE WAY (Max, 2026-12-01) — an ATTRIBUTE of the form (an object, a
// requisite: the value it holds is the source; ibFormAttributeValue) and an ELEMENT of the form that is a source
// itself (a table box: its current row). Everything outside asks of a binding's head is here, so nobody asks which.
// GetSourceList vends THESE: a source picker reads the columns through GetSourceValue()->GetSourceExplorer(), never
// the concrete type.
//
// ⭐ A COLUMN OF A SOURCE, as an attribute of the application is (ibBackendSourceColumn): the form is the source
// it stands in. Name, synonym, comment and Type are answered the column's way, so the dot (WalkSource) returns a
// head bound whole the way it returns a field bound through one. Its id is the path's first hop — the form counts
// its attributes and its elements as one, so the two never share an id; its kind is which controls may bind to it.
class BACKEND_API ibBackendSourceHolder : public ibBackendSourceColumn {
public:
	virtual ~ibBackendSourceHolder() = default;
	virtual ibString GetName() const override = 0;
	virtual ibFormId GetId() const = 0;
	virtual ibSourceDataType GetSourceDataType() const = 0;

	virtual bool IsMain() const = 0;

	virtual const class ibSourceDataObject* GetSourceValue() const = 0;
};

//////////////////////////////////////////////////////////////

class BACKEND_API ibBackendTypeSourceFactory :
	public ibBackendTypeApplicationFactory {
public:

	virtual ibSourceDataType GetFilterSourceDataType() const {
		return ibSourceDataType::ibSourceDataType_attribute;
	}

	//Get source object
	virtual class ibSourceDataObject* GetSourceObject() const = 0;

	// This control's OWN bound source path (head attribute id + deeper hops). A column reads its PARENT
	// table's path through this to compose its own (parent path + column id). Pure MUTABLE ref — the getter
	// AND (via the SetDefaultSourceType / ClearSourceType helpers below) the setter, exactly like GetTypeDesc.
	virtual ibSourceDescription& GetSourceDesc() const = 0;

	// Source-path setter family — the twin of ibBackendTypeFactory's SetDefaultMetaType / ClearMetaType over
	// GetTypeDesc: bind THROUGH the mutable getter. Overloads for one hop or a ready DESCRIPTION (the wrapper
	// carries the whole path). Non-virtual — shared via each control's GetSourceDesc.
	void SetDefaultSourceType(const ibSourceId& id) { GetSourceDesc() = ibSourceDescription(id); }
	void SetDefaultSourceType(const ibSourceDescription& desc) { GetSourceDesc() = desc; }

	void ClearSourceType() { GetSourceDesc() = ibSourceDescription(); }

	// Available source HOLDERS of the owning context (default: none — filled via the out-param): its attributes and
	// its elements that are sources, so the picker reads columns through GetSourceValue()->GetSourceExplorer()
	// without the concrete type. By an `id` - the one of them that has it alone, no other asked anything: a control asks for
	// its own several times a frame, and a form's controls together asked all of them the square of times.
	virtual bool GetSourceList(std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id = ibNOT_FOUND) const { return false; }

	// The "dot": feed a source DESCRIPTION (the binding path wrapper), get back the leaf COLUMN. Its head
	// (path[0]) gates to one of THIS context's source holders (GetSourceList); deeper hops resolve as its
	// fields. The result is the neutral ibBackendSourceColumn (a metaobject attribute, a view's column — or, for
	// a whole-attribute binding (length 1), the form's attribute itself), so the caller never sees the concrete
	// class. Null = a BROKEN path (a hop no longer resolves) or none. `valid`/`outText` (optional) report
	// resolvability and the dotted display "Attr.Field.Sub". Takes the wrapper (not a bare vector) — resolution
	// is source-explorer-driven.
	const ibBackendSourceColumn* WalkSource(const ibSourceDescription& desc,
		bool* valid = nullptr, ibString* outText = nullptr) const;

	// ⭐ …AND THE PATH IN WORDS, walked the same way into the hops a binding stores — the one walk a script
	// (`Control.Source = "List.Price"`) and an assistant (MCP form_bind) both go through. The head is one of THIS
	// context's source attributes, by name; a path that does not open with one starts at the MAIN attribute. The rest
	// is the source's own walk (ibSourceDataObject::WalkColumns). RAISES, saying why, when a segment names nothing
	// there (and what that level offers), or the path names nothing at all.
	ibSourceDescription WalkSource(const ibString& path) const;

	// The source HOLDER whose id matches — the ONE lookup shared by the dot-walk and the
	// path / type resolvers (instead of re-scanning GetSourceList at every site). Null = no such
	// holder in this context.
	ibBackendSourceHolder* FindSourceHolder(const ibSourceId& id) const;
	// …and the one a written path opens with, by name (case-insensitively, as a module meets it).
	ibBackendSourceHolder* FindSourceHolder(const ibString& name) const;
};

#endif
