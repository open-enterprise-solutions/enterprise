#ifndef __ATTRIBUTE_OBJECT_H__
#define __ATTRIBUTE_OBJECT_H__

#include "backend/metaCollection/metaObject.h"
#include "backend/backend_type.h"
#include "backend/objCtorDefs.h"
#include "backend/srcColumn.h"           // ibBackendSourceColumn (the attribute's own face)
#include "backend/query/queryColumn.h"   // ibBackendQueryColumn (the face it HOLDS)

#include <memory>   // the query face is held, not inherited — see ibMetaAttributeColumn below

#include "metaAttributeObjectEnum.h"
#include "backend/metaCollection/metaObjectEnum.h"   // ibValueEnumSelectMode — the SelectMode property's enum face.
                                                     // Named here rather than arriving through metaObject.h: that
                                                     // header carries the select mode's TYPE (createRequest.h), and
                                                     // the script face is a different subject that lives apart.

class ibQueryResult;         // L2 cursor — GetBinaryData reads through it (dump)
class ibQueryStatement;      // L2 statement — SetBinaryData binds through it (restore); no raw L1 here
class ibStructureBatch;      // per-table DDL/seed batch — ProcessAttribute pours its column DDL into it

// ⭐ AN ID AS A PHYSICAL NAME SPELLS IT, after its prefix — a column's "fld", a table's class, a tabular section's
// "<table>_VT", an index's "<table>_": the metaId, and a package's number after it — "<prefix><metaId>_<package>"; the
// application's own, package 0, has none, so every name a base has today is spelled as it always was (Max, 2026-12-11:
// the number first, then the package — shorter than the 64 bits spelled whole). One spelling for every name made of an
// application's metaId.
// ⚠ A NAME HAS NO MINUS. A negative id is written by its unsigned 32-bit representation — it looks positive, and it is
// only the spelling of the same value (Max, 2026-09-12: "-23456 -> fld + u32").
// ⭐ THE LENGTH FIRST, THEN THE NAME IN ONE PASS: the digits are counted before anything is written, so the name is laid
// down at exactly its length, the digits from the last one back, and handed to the string whole: one allocation,
// nothing appended (Max, 2026-09-12).
inline ibString ibPhysicalName(const ibString& prefix, const ibAppMetaId& id)
{
	const auto digits = [](std::uint32_t v) { size_t n = 1; for (; v >= 10u; v /= 10u) ++n; return n; };
	const auto spell = [](ibChar* end, std::uint32_t v) { do { *--end = static_cast<ibChar>(ibT('0') + v % 10u); v /= 10u; } while (v != 0u); };
	const std::uint32_t metaId = static_cast<std::uint32_t>(id.GetMetaId());
	const std::uint32_t package = static_cast<std::uint32_t>(id.GetPackage());
	const size_t head = prefix.length() + digits(metaId);
	const size_t length = package != 0 ? head + 1 + digits(package) : head;

	constexpr size_t kRoom = 128;   // past every name an engine takes (63) — a longer prefix is spelled apart and joined
	if (length > kRoom)
		return prefix + ibPhysicalName(ibString(), id);
	ibChar text[kRoom];
	const ibChar* const from = prefix.c_str();
	for (size_t at = 0; at < prefix.length(); ++at)
		text[at] = from[at];
	spell(text + head, metaId);
	if (package != 0) {
		text[head] = ibT('_');
		spell(text + length, package);
	}
	return ibString(text, length);
}

// "fld<id>" — the physical name of a metadata column. It is asked for once per CELL of every read (the column codec
// reads each value by its field's name), and a Format parsing "fld%i" there stood in the stack samples of every read of
// a report (MEASURED 2026-09-12) — hence the one pass above.
inline ibString ibPhysicalFieldName(const ibAppMetaId& metaId)
{
	static const ibString s_prefix(ibT("fld"));
	return ibPhysicalName(s_prefix, metaId);
}

// ⭐⭐ AN ATTRIBUTE IS A DESCRIPTIVE COLUMN AND *HOLDS* A QUERY ONE.
//
// It stays an ibBackendSourceColumn — a name, a synonym, a type, an icon — because that is what the
// form binding walks to (ibBackendTypeSourceFactory::WalkSource returns exactly this) and what the
// composer's own metaobject already models the same way. What it no longer IS is a QUERY column.
//
// The reason is ownership, and it is written down once in docs/private/ownership-authority.md: this object
// lives under the runtime's own reference count (ibValueMetaObject -> ibValue, whose DecrRef does
// `delete this` at zero), while the query tier holds columns by std::shared_ptr, whose count lives
// in a control block outside the object. Neither count can see the other and BOTH delete. Fused by
// inheritance the two do not touch, they overlap — and an overlap has no safe outcome. Held as a
// member they have exactly one point of contact: when the attribute dies, its destructor destroys
// the member, which is one `-1` in the control block. Nobody sweeps and nobody is notified.
class BACKEND_API ibValueMetaObjectAttributeBase :
	public ibValueMetaObject, public ibBackendTypeApplicationFactory, public ibBackendSourceColumn {
	public:

	// ⭐ THE QUERY FACE OF THIS ATTRIBUTE — and nothing else. It IS an ibBackendQueryColumn, so the
	// query tiers meet what they always met; they are not touched by any of this. It STORES no
	// answer of its own: every one is read through the way back, because two objects each holding a
	// name and a type would be two truths about one thing, disagreeing the first time the attribute
	// is renamed.
	//
	// The way back is NON-OWNING and the attribute CLEARS it as it dies. An attribute lives as long
	// as the metadata does, so for every ordinary read this pointer is exactly as good as the
	// attribute's own address; but a query RESULT may outlive the application it was read from,
	// and it holds this facade by shared_ptr. Detached, the facade answers as a column with nothing
	// behind it rather than reading freed memory. It must never keep the attribute alive: that would
	// put the runtime's count under the shared_ptr's, one indirection away from the very mixture
	// this arrangement exists to prevent.
	class BACKEND_API ibMetaAttributeColumn : public ibBackendQueryColumn {
	public:
		explicit ibMetaAttributeColumn(const ibValueMetaObjectAttributeBase* owner) : m_owner(owner) {}

		// Said by the owner, in its destructor — the only one who knows it is going.
		void Detach() { m_owner = nullptr; }
		const ibValueMetaObjectAttributeBase* Owner() const { return m_owner; }

		ibString GetName() const override         { return m_owner != nullptr ? m_owner->GetName() : ibString(); }
		ibString GetSynonym() const override      { return m_owner != nullptr ? m_owner->GetSynonym() : ibString(); }
		ibString GetComment() const override      { return m_owner != nullptr ? m_owner->GetComment() : ibString(); }
		bool     IsAllowed() const override       { return m_owner != nullptr && m_owner->IsAllowed(); }
		bool     IsAvailable() const override     { return m_owner == nullptr || m_owner->IsAvailable(); }
		ibPictureDescription GetColumnPicture() const override { return m_owner != nullptr ? m_owner->GetColumnPicture() : ibPictureDescription(); }
		ibString GetPhysicalName() const override { return m_owner != nullptr ? m_owner->GetPhysicalName() : ibString(); }
		ibQueryId GetColumnId() const override     { return m_owner != nullptr ? m_owner->GetColumnId() : 0; }
		// ⚠ A DETACHED COLUMN HAS NO TYPE, and the interface returns a REFERENCE — so it answers with
		// a shared empty description rather than with a dangling one. Nothing may write through it,
		// which is already true of every type description a column hands out.
		ibTypeDescription& GetTypeDesc() const override;
		ibTypeDescription& GetTypeValueDesc() const override;
		// The type factory's pair, the attribute's own — a fresh value as the attribute makes one (a feature option's
		// initial value), adjusted as it adjusts; a detached column answers from its empty type.
		ibValue  CreateValue() const override                        { return m_owner != nullptr ? m_owner->CreateValue() : ibBackendQueryColumn::CreateValue(); }
		ibValue  AdjustValue() const override                        { return m_owner != nullptr ? m_owner->AdjustValue() : ibBackendQueryColumn::AdjustValue(); }
		ibValue  AdjustValue(const ibValue& varValue) const override { return m_owner != nullptr ? m_owner->AdjustValue(varValue) : ibBackendQueryColumn::AdjustValue(varValue); }
		const ibMetaData* GetMetaData() const override               { return m_owner != nullptr ? m_owner->GetMetaData() : nullptr; }

	private:
		const ibValueMetaObjectAttributeBase* m_owner;   // NON-OWNING; cleared on the owner's death
	};

	// The face to hand to anything that reads, joins or projects — as it is held, so a result that outlives the
	// query keeps what it was given. Never `this` — see above.
	std::shared_ptr<const ibBackendQueryColumn> GetQueryColumn() const { return m_column; }

	~ibValueMetaObjectAttributeBase() override {
		if (m_column) m_column->Detach();   // the whole interaction between the two ownerships
	}

	// A METAOBJECT COLUMN WEARS ITS OWN PICTURE. The column face asks (srcColumn.h), the
	// metaobject answers with its class — the number its icon is registered under — so a dimension, a
	// resource and a plain attribute are told apart by whoever draws them, and neither the drawer nor
	// this class holds a list of kinds: each level's class already wears its own icon in its own tree.
	ibPictureDescription GetColumnPicture() const override { return GetClassType(); }

	// (The whole SQL-field façade — GetSQLFieldName / GetCompositeSQLFieldName / GetExcludeSQLFieldName /
	//  GetSQLFieldCount / GetSQLFieldData, plus the ibFieldTypes / ibSQLField re-exports — is GONE. An
	//  attribute is just an ibBackendQueryColumn; its physical fields come from the column-layout tier
	//  (columnLayout.h: ColumnFieldList / ColumnFieldNames / ColumnComparePredicate; the values,
	//  ibColumnCodec, in query/provider/database/columnCodec.h).
	//  Register lowering uses the ibReg* helpers in registerQueryLowering.h.)

	// (Column DDL — the type-set diff — moved OFF the attribute to the structure tier's free function
	// DiffColumnInto(batch, srcCol, dstCol). An attribute is just a column; it does not own its DDL.)

	// (Value assembly from / binding to a DB row moved to ibDbTableProvider::GetValueAttribute /
	// ::SetValueAttribute — it is a DB provider concern, not the metadata attribute's. See
	// query/provider/database/dbTableProvider.h. The binary dump/restore codec is ibDataMover::BinaryToStatement /
	// ::BinaryFromResult (L3-3) — callers use the tier directly, no attribute forwarder.)

	//contain type
	bool ContainType(const ibValueTypes& valType) const;
	bool ContainType(const ibClassId& clsid) const;

	//equal type 
	bool EqualType(const ibClassId& clsid, const ibTypeDescription& rhs) const;

	//ctor 
	ibValueMetaObjectAttributeBase(const ibString& name = ibEmptyString, const ibString& synonym = ibEmptyString, const ibString& comment = ibEmptyString) :
		ibValueMetaObject(name, synonym, comment)
	{
	}

#pragma region value_factory 

	//get data selector 
	virtual ibSelectorDataType GetFilterDataType() const;

	//Create value by selected type
	virtual ibValue CreateValue() const;

#pragma endregion

	// --- ibBackendQueryColumn: an attribute IS a query column ------------
	// GetTypeDesc() is the column's typed accessor — but it is ALSO declared by the
	// other base (ibBackendTypeFactory). Re-declaring it here as one pure virtual
	// makes a single overrider for BOTH bases and resolves the otherwise-ambiguous
	// name (C2385); each concrete attribute supplies the body, reused as-is.
	// GetName likewise resolves the ambiguity between ibValueMetaObject::GetName and
	// the column's.
	virtual ibTypeDescription& GetTypeDesc() const override = 0;

	// The type factory's answer — a characteristic stands for its chart's types (backend_type.cpp). Declared
	// here only to be the one overrider for both bases, each of which declares the question.
	virtual ibTypeDescription& GetTypeValueDesc() const override;

	// ⭐ WHAT THIS FIELD IS CHOSEN WITHIN — asked of EVERY attribute, answered by the one kind that can
	// carry it. A walk over an object's fields gets back `ibValueMetaObjectAttributeBase*`, and asking
	// each of them what governs it by casting to the kind that holds the properties is the tree telling
	// a caller to go and find out for itself (Max, 2026-09-23: "a pile of dynamic casts").
	//
	// The empty answers below are the honest ones for a predefined field and a shared attribute: they
	// are not chosen within anything.
	virtual const ibChoiceTypeLinkDescription& GetTypeLink() const;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const;
	virtual const ibChoiceParametersDescription& GetChoiceParameters() const;

	// …AND WHO HOLDS IT — a record of what declares it, made empty (metaAttributeObject.cpp): its explorer is the
	// neighbourhood the studio lists, as a control's form is a control's.
	virtual ibChoiceHolder GetChoiceHolder() const override;

	// ⭐ HOW THE FIELD IS SHOWN — its format strings, one per language (docs/private/format-property.md),
	// asked the same way: of every attribute, answered by the kind that carries the property. Empty for
	// a predefined field — its values are shown as its type has them.
	virtual const ibTranslateString& GetFormat() const;
	// …and what can be typed into it — its input mask (docs/private/input-mask.md), asked the same way. Empty for a
	// predefined field: its type gives the mask, as it gives the format.
	virtual ibString GetMask() const;

	// (IsEmptyTypeDesc lives on ibBackendTypeApplicationFactory's base — backend_type.h — because that is
	//  where the type description itself is declared, and therefore the only place that can answer
	//  for every holder of one rather than for attributes alone.)

	virtual ibString GetName() const override         { return ibValueMetaObject::GetName(); }
	// GetSynonym is now ALSO declared by ibBackendSourceColumn (the column base) — same single-
	// overrider trick as GetName: the column synonym IS the metaobject synonym (the UI caption).
	virtual ibString GetSynonym() const override      { return ibValueMetaObject::GetSynonym(); }
	// …and GetComment the same way. It was ambiguous all along (ibValueMetaObject declares one and
	// ibBackendSourceColumn declares another); nothing had called it THROUGH the attribute until
	// the query facade began forwarding to it, and an ambiguity nobody exercises is silent.
	virtual ibString GetComment() const override      { return ibValueMetaObject::GetComment(); }
	// IsAllowed (column base) routes to the metaobject's (IsEnabled && !IsDeleted) — so the source
	// explorer skips deleted / disabled fields without touching the metaobject.
	virtual bool IsAllowed() const override           { return ibValueMetaObject::IsAllowed(); }
	// IsAvailable (column base) routes to the feature options of this base — the field, or the object it
	// stands in, may belong to a part of the system the base does not use (metaAttributeObject.cpp).
	virtual bool IsAvailable() const override;
	// ⚠ NOT `override` ANY MORE, and deliberately still HERE. These two are the query face's
	// questions, but the schema tier asks them of the ATTRIBUTE directly (an index name, a column
	// being renamed) and it is right to: both are derived from the metaId, which is the attribute's
	// own. The facade forwards to them, so there is still exactly one answer.
	virtual ibString GetPhysicalName() const { return ibPhysicalFieldName(GetAppMetaId()); }
	// The column's model/read id — for a DB attribute it IS its application's metaId as a number (RAM tables key
	// their rows by it; the DB path keys its fields off the same id via GetPhysicalName).
	virtual ibQueryId GetColumnId() const     { return GetAppMetaId(); }

	// (No GetValueFields here — the attribute is just a column; its value-field split is the tier free
	//  function ColumnValueFields(col) over DescribeColumnLayout, metadata-free, asked by the provider.)

	//check if attribute is fill
	virtual bool FillCheck() const = 0;

	virtual ibItemMode GetItemMode() const { return ibItemMode::ibItemMode_Item; }
	virtual ibSelectMode GetSelectMode() const { return ibSelectMode::ibSelectMode_Items; }
	// The form a choice of the field's value opens — none: the chosen type's own choice form.
	virtual ibAppMetaId GetChoiceForm() const { return ibAppMetaId(); }
	virtual ibIndexingMode GetIndexingMode() const { return ibIndexingMode::ibIndexingMode_DontIndex; }

	// WHETHER THE BASE'S FULL-TEXT INDEX HOLDS THE FIELD (backend/fullTextSearch/fullTextIndex.h): its own flag, of a
	// string field of a catalog, a document or a chart, or of one of their tabular sections. No field is, by default.
	virtual bool IsFullTextSearch() const { return false; }

	//get metaData
	virtual const ibMetaData* GetMetaData() const { return m_metaData; }
	virtual ibMetaData* GetMetaData() { return m_metaData; }

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnDeleteMetaObject();
	virtual bool OnRenameMetaObject(const ibString& newName) override;

	//for studio 
	virtual bool OnReloadMetaObject();

	//module manager is started or exit 
	// //after and before for studio 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

protected:
	ibValue m_defValue;

private:
	// ⭐ MADE ONCE, HERE, SO EVERY CONSTRUCTOR GETS IT — there are eight of them across this family
	// and none has to remember. Its life is exactly this attribute's, and this attribute's is the
	// metadata's; a result that outlives the query keeps it alive on its own account.
	std::shared_ptr<ibMetaAttributeColumn> m_column = std::make_shared<ibMetaAttributeColumn>(this);
};

class BACKEND_API ibValueMetaObjectAttribute : public ibValueMetaObjectAttributeBase {
	public:

	ibValueMetaObjectAttribute(const ibValueTypes& valType = ibValueTypes::TYPE_STRING) :
		ibValueMetaObjectAttributeBase()
	{
		m_propertyType->SetValue(ibValue::GetIdByVT(valType));
	}

	// A field a form binds to may belong to a feature option (the predefined ones are the object's
	// identity, and do not).
	virtual bool IsFeatureOptionAllowed() const override { return true; }

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//check if attribute is fill
	virtual bool FillCheck() const { return m_propertyFillCheck->GetValueAsBoolean() && GetClsidCount() > 0; }

	virtual ibItemMode GetItemMode() const;
	virtual ibSelectMode GetSelectMode() const;
	virtual ibAppMetaId GetChoiceForm() const override { return m_propertyChoiceForm->GetValueAsMetaId(); }
	virtual ibIndexingMode GetIndexingMode() const;

	// ⭐ DOES THE OBJECT IT REFERS TO LEAD what the attribute is of — a register's records, a data tool, a report (Max, 2026-12-28)? They are
	// ABOUT that object: they stand as a page beside its form, and a register's records are deleted with it. Which attributes are
	// asked, their owner says (GetLeadingAttributeArrayObject).
	bool IsLeading() const { return m_propertyLeading->GetValueAsBoolean(); }
	virtual bool IsFullTextSearch() const override;

	//get type description
	virtual ibTypeDescription& GetTypeDesc() const { return m_propertyType->GetValueAsTypeDesc(); }
	virtual ibTypeDescription& GetTypeValueDesc() const override;

	/**
	* Property events
	*/
	virtual void OnPropertyCreated(ibProperty* property);
	virtual void OnPropertyRefresh() override;
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

protected:


	// May it lead — an attribute of a data tool or a report, a dimension of an information register: where the property is shown.
	virtual bool CanLead() const;

	// per-type values: FillCheck/ItemMode/Select readable, Type (composite) binary
	// for now → becomes a Child sub-node later. Separate save/load (const on read).
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

public:

	// ⭐ WHAT NARROWS THIS FIELD, ASKED OF THE FIELD ITSELF — the kind of attribute that can carry a
	// link answering the question its base declares. The two are read wherever a choice is about to be
	// offered — the control opening a list, the quick choice, a value adjusted on write — and the
	// reader has the attribute in hand, not its property grid. Held by reference: they are
	// descriptions, and a copy per read on a path that runs once per click is a copy nobody needed.
	virtual const ibChoiceTypeLinkDescription& GetTypeLink() const override { return m_propertyTypeLink->GetValueAsLinkDesc(); }
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks() const override { return m_propertyChoiceParameterLinks->GetValueAsParameterLinksDesc(); }
	virtual const ibChoiceParametersDescription& GetChoiceParameters() const override { return m_propertyChoiceParameters->GetValueAsParametersDesc(); }

	// HOW THE FIELD IS SHOWN — its own property, which every control bound to it follows unless it
	// has a format of its own.
	virtual const ibTranslateString& GetFormat() const override { return m_propertyFormat->GetValueAsFormatString(); }
	// WHAT CAN BE TYPED INTO IT — its own property, which every control bound to it follows unless it has a mask of
	// its own.
	virtual ibString GetMask() const override { return m_propertyMask->GetValueAsString(); }

private:

	ibPropertyCategory* m_categoryType = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertyType* m_propertyType = ibPropertyObject::CreateProperty<ibPropertyType>(m_categoryType, ibT("Type"), _("Type"), _("What the field may hold: one or several types - primitives (string with a length, number with precision and scale, date, boolean) and references. It decides the database columns: a composite type is stored as a type tag plus one column per kind, so adding a type changes the table."), ibValueTypes::TYPE_STRING);
	ibPropertyCategory* m_categoryAttribute = ibPropertyObject::CreatePropertyCategory(ibT("Attribute"), _("Attribute"));
	ibPropertyBoolean* m_propertyFillCheck = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryAttribute, ibT("FillCheck"), _("Fill check"), _("The field must be filled: a write that leaves it empty is refused with a message naming the field (and the line, in a tabular section or a record set), and the form shows it as required."));
	ibPropertyEnum<ibValueEnumIndexingMode>* m_propertyIndexingMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumIndexingMode>>(m_categoryAttribute, ibT("Indexing"), _("Indexing"), _("Whether the database keeps an index on the field. Index: searches and filters by it stop scanning the table. Index with additional ordering: the index also carries the object's main order, so a list filtered by the field pages without sorting. Don't index (the default): no index - cheaper writes."), ibIndexingMode::ibIndexingMode_DontIndex);
	ibPropertyBoolean* m_propertyLeading = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryAttribute, ibT("Leading"), _("Leading"), _("The object the field refers to leads what the field is of. The register's records, the data tool or the report open as a page beside that object's form, in the same tab, with the object in this field; and a register's records are deleted together with the object. For a dimension of an information register and an attribute of a data tool or a report, of a reference type."), false);
	ibPropertyBoolean* m_propertyFullTextSearch = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryAttribute, ibT("FullTextSearch"), _("Full-text search"), _("The base's full-text search finds records by the words of this field. Offered for a string field of a catalog, a document or a chart, and of their tabular sections. A record's words are indexed when it is written, in the same transaction; records written before the flag was switched on are indexed by Administration - Full-text search index - Update index (or FullTextSearch.UpdateIndex)."));
	ibPropertyCategory* m_categoryPresentation = ibPropertyObject::CreatePropertyCategory(ibT("Presentation"), _("Presentation"));
	ibPropertyEnum<ibValueEnumSelectMode>* m_propertySelectMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumSelectMode>>(m_categoryPresentation, ibT("Select"), _("Select group and items"), _("For a field referring to a hierarchical catalog: what may be chosen into it - items only (the default), folders only, or both."), ibSelectMode::ibSelectMode_Items);
	ibPropertyFormat* m_propertyFormat = ibPropertyObject::CreateProperty<ibPropertyFormat>(m_categoryPresentation, ibT("Format"), _("Format"), _("How the field's value is shown, written per language: digits after the point, separators, a date pattern, the words for True and False. Every input field and table column bound to the field shows it this way unless it has a format of its own. Empty: a number is shown with as many digits after the point as its type keeps, a date as its type has it."), ibT(""));
	ibPropertyString* m_propertyMask = ibPropertyObject::CreateProperty<ibPropertyString>(m_categoryPresentation, ibT("Mask"), _("Mask"), _("What can be typed into the field, a position per character: 0 a digit, 9 a digit or nothing, # a digit or a sign, L a letter, l a letter or nothing, A a letter or a digit, a the same or nothing, C any character, c any or nothing; > upper case from here, < lower case, <> as typed; \\ the next character as written; ! first - a value's shape: !#9999.99 a number, typed as a number is, !dd.MM.yyyy HH:mm:ss a date, which takes no impossible day, month or hour. Any other character stays where it is written and is stepped over. After a ; - 1 (the default) keeps the written characters in the value, 0 leaves them out; after a second ; - the character an empty position shows (a space by default). Every input field and table column bound to the field takes it unless it has a mask of its own. Empty: a number takes as many digits before and after the point as its type keeps, a date its digits; anything else is typed freely."), ibT(""));
	ibPropertyCategory* m_categoryGroup = ibPropertyObject::CreatePropertyCategory(ibT("Group"), _("Group"));
	ibPropertyEnum<ibValueEnumItemMode>* m_propertyItemMode = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumItemMode>>(m_categoryGroup, ibT("ItemMode"), _("Item mode"), _("In a catalog with folders: which nodes carry the attribute - items (the default), folders, or both. A folder's form and its record show only the attributes that folders use; the column is shared, the value is just not asked of the other kind."), ibItemMode::ibItemMode_Item);

	// WHAT NARROWS THE CHOICE OF THIS FIELD. Its own category, because the choice parameters join it here
	// (docs/private/choice-links.md): this one answers WHICH LIST OPENS, they answer what is shown in it.
	ibPropertyCategory* m_categoryChoice = ibPropertyObject::CreatePropertyCategory(ibT("Choice"), _("Choice"));
	ibPropertyChoiceLink* m_propertyTypeLink = ibPropertyObject::CreateProperty<ibPropertyChoiceLink>(m_categoryChoice, ibT("TypeLink"), _("Link by type"), _("The field whose value decides the TYPE of this one: a characteristic gives the type it declares, a field holding a type description gives that, and any other field gives the type of the value standing in it. Every field beside this one that holds anything is offered - what is pulled is that field's own answer. Empty: the field opens the list its own type declares."));
	// …AND WHICH FORM OF IT opens — a form field or a table column with a Choice form of its own overrides it.
	ibPropertyChoiceForm* m_propertyChoiceForm = ibPropertyObject::CreateProperty<ibPropertyChoiceForm>(m_categoryChoice, ibT("ChoiceForm"), _("Choice form"), _("Which form opens when a value is chosen into the field: one of the forms of the type it refers to. Every input field and table column bound to the field opens it unless it has a choice form of its own. Empty: the type's default choice form."));
	ibPropertyChoiceParameterLinks* m_propertyChoiceParameterLinks = ibPropertyObject::CreateProperty<ibPropertyChoiceParameterLinks>(m_categoryChoice, ibT("ChoiceParameterLinks"), _("Choice parameter links"), _("What is shown in the list, by a field beside this one: a row per parameter - which field of the chosen object it filters, which field beside this one gives its value, and what becomes of an already chosen value when that field changes (cleared by default, because the old value belonged to the old one). A catalog with an owner gets its row written here by the studio."));
	// …AND THE FIXED ONES (#773): a field of the chosen object and the value it is narrowed by.
	ibPropertyChoiceParameters* m_propertyChoiceParameters = ibPropertyObject::CreateProperty<ibPropertyChoiceParameters>(m_categoryChoice, ibT("ChoiceParameters"), _("Choice parameters"), _("What is shown in the list, by a fixed value: a row per parameter - which field of the chosen object it filters and the value it must hold (only warehouses of one kind, only what is not marked for deletion). A link of the same parameter wins where its field is filled."));
};

class BACKEND_API ibValueMetaObjectAttributePredefined : public ibValueMetaObjectAttributeBase {
	public:

	// (NOT SHOWN under its owner, and it needs no flag saying so: no owner ACCEPTS this
	// clsid as a child — ResolveChild lists attribute, tabular section, form, template,
	// command — so FilterChild already answers no. A predefined attribute is part of the
	// metatype's definition, not of the application.)
private:

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(ibValueTypes::TYPE_BOOLEAN);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment, const ibQualifierNumber& qNumber, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(ibValueTypes::TYPE_NUMBER);
		m_typeDesc.SetNumber(qNumber.m_precision, qNumber.m_scale);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment, const ibQualifierDate& qDate, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(ibValueTypes::TYPE_DATE);
		m_typeDesc.SetDate(qDate.m_dateTime);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment, const ibQualifierString& qString, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(ibValueTypes::TYPE_STRING);
		m_typeDesc.SetString(qString.m_length);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment,
		const ibClassId& clsid, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(clsid);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment,
		const ibClassId& clsid, const ibTypeDescription::ibTypeData& descr, bool fillCheck, const ibValue& defValue, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.SetDefaultMetaType(clsid, descr);
		m_fillCheck = fillCheck; m_indexingMode = indexingMode; m_defValue = defValue;
	}

	ibValueMetaObjectAttributePredefined(const ibString& name, const ibString& synonym, const ibString& comment, bool fillCheck, ibItemMode itemMode, ibSelectMode selectMode, ibIndexingMode indexingMode = ibIndexingMode::ibIndexingMode_DontIndex)
		: ibValueMetaObjectAttributeBase(name, ibT(""), comment), m_itemMode(itemMode), m_selectMode(selectMode), m_strSynonym(synonym)
	{
		m_typeDesc.ClearMetaType();
		m_fillCheck = fillCheck; m_indexingMode = indexingMode;
	}

public:

	ibValueMetaObjectAttributePredefined()
		: ibValueMetaObjectAttributeBase(), m_itemMode(ibItemMode::ibItemMode_Item), m_selectMode(ibSelectMode::ibSelectMode_Items) {
		m_typeDesc.SetDefaultMetaType(ibValueTypes::TYPE_STRING);
	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

	// synonym translate
	virtual ibString GetSynonym() const { return m_strSynonym; }
	virtual void SetSynonym(const ibString& strSynonym) {}

	//check if attribute is fill
	virtual bool FillCheck() const { return m_fillCheck && m_typeDesc.GetClsidCount() > 0; }
	virtual ibItemMode GetItemMode() const { return m_itemMode; }
	virtual ibSelectMode GetSelectMode() const { return m_selectMode; }
	virtual ibIndexingMode GetIndexingMode() const { return m_indexingMode; }
	virtual bool IsFullTextSearch() const override { return m_fullTextSearch && m_typeDesc.ContainType(ibValueTypes::TYPE_STRING); }

	//get type description
	virtual ibTypeDescription& GetTypeDesc() const { return m_typeDesc; }

	// A THIRD EXCEPTION: whether the full-text index holds a code or a description is the configuration's choice, set
	// on the owner beside the field's type (ibPropertyPredefinedType writes it into the attribute's node).
	void SetFullTextSearch(bool fullTextSearch) { m_fullTextSearch = fullTextSearch; }
	bool GetFullTextSearch() const { return m_fullTextSearch; }


	// A predefined attribute is part of the metatype's definition, so its shape is fixed by the
	// constructor — with ONE exception. What a Parent field accepts follows the hierarchy the
	// OWNER declares (folders, or items subordinated to items), and that is a property the user
	// sets. The owner restates it whenever the declaration changes; nobody else may.
	void SetSelectMode(ibSelectMode selectMode) { m_selectMode = selectMode; }

	// The SECOND such exception, and for the same reason. A predefined attribute whose meaning
	// depends on a setting of its owner — an accounting register's debit account, which is `Account`
	// in a one-sided register and `AccountDr` beside `AccountCr` in a correspondence one — must
	// carry the caption that goes with the name it currently answers to, or the two say different
	// things about the same field. The owner restates both when the setting changes; SetSynonym
	// stays inert, so the object inspector still cannot edit what the metatype declares.
	void SetOwnerSynonym(const ibString& strSynonym) { m_strSynonym = strSynonym; }

	// …and the picture, for the same reason: a predefined attribute that STANDS FOR a field of its owner — a
	// side of an accounting register's dimension or resource kept per side (`CurrencyDr`, `QuantityCr`) — is
	// drawn as that field in a field list, a dimension as a dimension and a figure as a figure, not as one
	// more plain attribute. Restated by the owner with the name and the caption; unset, the class's own.
	void SetOwnerPicture(const ibPictureDescription& picture) { m_ownerPicture = picture; }
	ibPictureDescription GetColumnPicture() const override {
		return !m_ownerPicture.IsEmptyPicture() ? m_ownerPicture : ibValueMetaObjectAttributeBase::GetColumnPicture();
	}

	friend class ibValue;

protected:


	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	mutable ibTypeDescription m_typeDesc;

	bool m_fillCheck;
	ibItemMode m_itemMode;
	ibSelectMode m_selectMode;
	ibIndexingMode m_indexingMode = ibIndexingMode::ibIndexingMode_DontIndex;
	bool m_fullTextSearch = false;

	ibString m_strSynonym;
	ibPictureDescription m_ownerPicture;   // see SetOwnerPicture
};

#endif