#ifndef __COMMON_OBJECT_H__
#define __COMMON_OBJECT_H__

#include "reference/reference.h"
#include "backend/uniqueKey.h"
#include "backend/lock/lockHandle.h"
#include "backend/lock/lockTypes.h"
// documentEnum.h carries ibDocumentWriteMode / ibDocumentPostingMode —
// pulled here so ibValueRecordDataObjectRecorderRef::WriteObject can
// take typed enum args. Wrappers (ibValueEnumDocument*) stay private
// to documentEnum.h; only the plain enum values bleed up.
#include "backend/metaCollection/partial/documentEnum.h"
// commonObjectEnum.h carries ibHierarchyType — the shape a hierarchical metaobject declares
// (parent is a FOLDER, as in a catalog, or parent is an ITEM, as in a chart of accounts).
#include "backend/metaCollection/partial/commonObjectEnum.h"
// ibConnectionScope is used by-reference in the Phase A Begin*/Commit*
// scaffold helper signatures on ibValueRecordDataObjectRef +
// ibValueRecordSetObject. Pulling the real header here avoids a
// global forward-decl in this header. ibBackendValueForm is already
// visible transitively via metaFormObject.h below.
#include "backend/databaseLayer/connectionScope.h"

#include "backend/query/queryableFactory.h"   // ibMetaCommandDescriptor (the L4 source descriptor field + its command surface)

#include "backend/metaCollection/metaGroups.h"   // ibMetaTypeCaption — a source's caption names its kind

//special object
#include "backend/metaCollection/metaModuleObject.h"
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metaCollection/metaTemplateObject.h"

//interface
#include "backend/metaCollection/metaSectionObject.h"

//attributes 
#include "backend/metaCollection/attribute/metaAttributeObject.h"
#include "backend/metaCollection/dimension/metaDimensionObject.h"
#include "backend/metaCollection/resource/metaResourceObject.h"

//enumeration 
#include "backend/metaCollection/enumeration/metaEnumObject.h"

//tables 
#include "backend/metaCollection/table/metaTableObject.h"

//spreadsheet guid 
#include "backend/system/value/valueSpreadsheet.h"
#include "backend/system/value/valueGuid.h"

#include "backend/appData.h"
#include "backend/standardCommand.h"
#include "backend/moduleInfo.h"
#include "backend/valueInfo.h"
#include "backend/tabularModel.h"

// the predefined items a hierarchy keeps — the one schema of them (m_predefinedDesc)
#include "core/description/predefinedDescription.h"

// L3 data-navigation interface — ibValueMetaObjectRecordDataRef and
// ibValueMetaObjectRegisterData implement it so the query builder is family-blind.
#include "backend/query/queryable.h"

#include <functional>   // ibBackendColumnSortOrder asks its kind, every time, which columns it lies in
#include <set>

//********************************************************************************************
//*                                     Defines                                              *
//********************************************************************************************

class BACKEND_API ibValueMetaObjectConstant;

class BACKEND_API ibValueMetaObjectGenericData;
class BACKEND_API ibValueMetaObjectRecordData;
class BACKEND_API ibValueMetaObjectRecordDataRef;
class BACKEND_API ibValueMetaObjectRegisterData;

class BACKEND_API ibSourceDataObject;
class BACKEND_API ibBackendSourceColumn;   // srcColumn.h — a source's column

class BACKEND_API ibValueManagerDataObject;

class BACKEND_API ibValueRecordDataObject;
class BACKEND_API ibValueRecordDataObjectExt;
class BACKEND_API ibValueRecordDataObjectRef;
class BACKEND_API ibValueRecordDataObjectHierarchyRef;

class BACKEND_API ibValueRecordKeyObject;
class BACKEND_API ibValueRecordManagerObject;
class BACKEND_API ibValueRecordSetObject;

// ibSourceExplorer is a nested class of ibSourceDataObject (srcDataObject.h, pulled via reference.h);
// the global using-alias makes the bare name resolve, so no forward-decl here.

//special names

//********************************************************************************************
//*                                  Factory & metaData                                      *
//********************************************************************************************

#include "backend/metaCollection/genericData.h"   // ibFormTypeList + ibValueMetaObjectGenericData (extracted so srcDataObject.h gets the covariant GenericData* return)

// The metaobject-coupled SOURCE-DESCRIPTOR templates live WITH the metaobjects that instantiate them, so the L4
// factory header stays metadata-agnostic. The QUERY half is shared with the stored values beside genericData.h
// (metaQueryDescriptor.h); the LIST half below needs the record machinery and stays here.
#include "backend/metaCollection/metaQueryDescriptor.h"

// The full SOURCE descriptor — a LIST source (record / register): the query descriptor PLUS the command + row surface,
// each call FORWARDED to the metaobject (which the descriptor knows by type). The metaobject carries the real
// behaviour, polymorphic down its OWN inheritance. No mixin, no interface — TMeta must have these methods or the
// template won't compile. A pure query source (constant) uses ibMetaQueryDescriptor instead. (m_meta is inherited —
// `this->` reaches the dependent base member.)
template <typename TQueryable, typename TMeta>
class ibMetaCommandDescriptor : public ibMetaQueryDescriptor<TQueryable, TMeta>
{
public:
	explicit ibMetaCommandDescriptor(TMeta* meta) : ibMetaQueryDescriptor<TQueryable, TMeta>(meta) {}

	// ROW DATA / presentation
	ibValue GetSelectValue(const ibRowMetaValues& rowValues) const override { return this->m_meta->GetSelectValue(rowValues); }
	ibUniqueKey GetItemKey(const ibRowMetaValues& rowValues) const override { return this->m_meta->GetItemKey(rowValues); }
	ibPictureId GetRowPicture(const ibRowMetaValues& rowValues) const override { return this->m_meta->GetRowPicture(rowValues); }
	// (FillSourceExplorer is INHERITED from the query descriptor — asking a source what it holds is
	//  a query question, and a source that is not a list has it too.)
	// COMMAND INTERFACE
	void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override { this->m_meta->GetCommandCollection(formType, commands); }
	void CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, ibBackendValueForm* srcForm) const override { this->m_meta->CallAsCommand(id, anchor, key, srcForm); }
	// ENTRY
	void ShowValueByKey(const ibUniqueKey& key, ibBackendValueForm* srcForm) const override { this->m_meta->ShowValueByKey(key, srcForm); }
};

//meta object
class BACKEND_API ibValueMetaObjectRecordData
	: public ibValueMetaObjectGenericData {
	public:

	// EVERY STORED KIND MAY GO INTO A SECTION — catalogs and documents, data tools and
	// reports here, and the register families on their own line (ibValueMetaObjectRegisterData),
	// which does not pass through this one. Given once per line instead of being spelled out as a
	// branch per metatype in the editor.
	virtual bool IsInterfaceAllowed() const override { return true; }

public:

	virtual ibClassId ResolveChild(const ibClassId& clsid) const {
		if (clsid == g_metaAttributeCLSID)
			return clsid;
		// A shared attribute's copy — gated by the object's own answer, not by a list kept
		// elsewhere. Only a declaration under Shared ever creates one.
		if (clsid == g_metaSharedAttributeColumnCLSID && IsCompositionAllowed())
			return clsid;
		// RAM owner (data tool / report): either tabular-section variant maps to MD_TBL.
		if (clsid == g_metaTableCLSID || clsid == g_metaTableRefCLSID)
			return g_metaTableCLSID;
		return ibValueMetaObjectGenericData::ResolveChild(clsid);
	}

	//get data selector 
	virtual ibSelectorDataType GetFilterDataType() const {
		return ibSelectorDataType::ibSelectorDataType_any;
	}

	//meta events
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterCloseMetaObject();

#pragma region __generic_h__
	
	//attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetGenericAttributeArrayObject() const {
		std::vector<ibValueMetaObjectAttributeBase*> array;
		return GetGenericAttributeArrayObject(array);
	}

	virtual std::vector<ibValueMetaObjectAttributeBase*> GetGenericAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectBySharedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}


	//table
	std::vector<ibValueMetaObjectTableData*> GetGenericTableArrayObject() const {
		std::vector<ibValueMetaObjectTableData*> array;
		return GetGenericTableArrayObject(array);
	}

	virtual std::vector<ibValueMetaObjectTableData*> GetGenericTableArrayObject(
		std::vector<ibValueMetaObjectTableData*>& array) const {
		FillArrayObjectByPredefinedTable(array);
		// both RAM (MD_TBL) and DB-backed reference (MD_TBLR) tabular sections — this is the runtime
		// model-build path (records create a tabular data object per entry), so Ref tables must be here.
		FillArrayObjectByFilter<ibValueMetaObjectTableData>(array, { g_metaTableCLSID, g_metaTableRefCLSID });
		return array;
	}

	// True for an attribute that holds the object's own reference (read-only in the
	// value surface). Only reference metaobjects have one; default false lets the
	// shared record data filler stay type-agnostic (ibValueRecordDataObjectRef
	// overrides with the real test).
	virtual bool IsDataReference(const ibAppMetaId& /*id*/) const { return false; }

	// ⭐ THE ONE QUESTION ABOUT WRITABILITY — "may this attribute be assigned?" — and the object's own
	// reference is its FIRST answer, not a separate check beside it. Callers ask this and nothing else;
	// a metatype that has more read-only columns of its own extends the answer.
	//
	// The reason it is one question: a caller that asked only about the reference would let through
	// every OTHER derived column, and each new one would have to be found and added at every call
	// site. Asked here, a metatype declares its own and every site obeys at once.
	//
	// Derived is the general case: a chart of accounts unfolds its analytics kinds into numbered
	// columns for the list and the query, but the fact lives in the SECTION and the copy is refreshed
	// from it on every write. Assigning such a column would create a second author for one fact, and
	// the write would overrule it without a word — a change that seems to work and is gone by the
	// next save.
	virtual bool IsReadOnlyAttribute(const ibAppMetaId& id) const { return IsDataReference(id); }

#pragma endregion

#pragma region __array_h__

	//any attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetAnyAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}

	//attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		// The copies belong here: an object's attributes ARE its own plus the common ones it
		// carries, and this is the list the RUNTIME reads to build a form
		// (ibValueRecordDataObjectCatalog::GetSourceExplorer walks it). Hiding them from the
		// STUDIO TREE is a display decision and belongs where the tree is drawn — taking
		// them out of this list took them out of the form as well.
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID, g_metaSharedAttributeColumnCLSID });
		return array;
	}

	//table — every tabular-section id (g_tabularSectionCLSIDs, metaObject.h): the RAM and DB-backed
	// variants plus each predefined section. An id missing from that list is not a table to this walk.
	std::vector<ibValueMetaObjectTableData*> GetTableArrayObject(
		std::vector<ibValueMetaObjectTableData*> array = std::vector<ibValueMetaObjectTableData*>()) const {
		FillArrayObjectByFilter<ibValueMetaObjectTableData>(array, g_tabularSectionCLSIDs);
		return array;
	}

#pragma endregion
#pragma region __filter_h__

	// ⭐⭐ ANY ATTRIBUTE — ASKED BY TYPE, NOT BY A LIST OF KINDS. An empty filter is the search's own
	// "match on the template argument" (metaObject.h), and EVERY attribute there is derives from
	// ibValueMetaObjectAttributeBase: a plain one, a predefined one, a shared attribute's column, a
	// chart's ACCOUNTING KIND. Named as three clsids instead, the filter was a list nobody is made to
	// extend — the kinds were missing from it, the find answered `nullptr`, and the caller that adjusts
	// a value to its type dereferenced that: `obj.Currency = true` took the whole application down
	// (measured 2026-09-16). By type there is nothing to keep in step; an attribute is one because of
	// what it IS.
	//any attribute
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAnyAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, {});
	}

	//attribute 
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, { g_metaAttributeCLSID });
	}

	//table — the same id list as GetTableArrayObject
	template <typename _T1>
	ibValueMetaObjectTableData* FindTableObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectTableData>(id, g_tabularSectionCLSIDs);
	}

#pragma endregion 

	// create single object — BORN OWNED, like every creator of a data object below: the answer holds the
	// object before InitializeObject runs the module, whose code may take `ThisObject` and let it go again
	// (issue #154). Empty means nothing was created. Keep the answer in a holder, never in a raw pointer:
	// the temporary is the only owner.
	virtual ibValuePtr<ibValueRecordDataObject> CreateRecordDataObjectValue() const = 0;

#pragma region _form_builder_h_
	//support form 
	virtual ibFormPtr<ibBackendValueForm> GetObjectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
#pragma endregion 

protected:

	virtual bool FillArrayObjectByPredefinedTable(
		std::vector<ibValueMetaObjectTableData*>& array) const {
		return false;
	}

	//get default form 
	virtual ibFormPtr<ibBackendValueForm> GetFormByCommandType(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default) const {

		if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_Create) {
			return GetObjectForm();
		}

		return GetObjectForm();
	}
};

enum ibObjectMode {
	OBJECT_ITEM = 1,
	OBJECT_FOLDER
};

// DOES A FIELD DECLARED FOR `itemMode` BELONG TO A RECORD OF `objMode`?
//
// The one sentence that answers it, written once. Every form builder spells this out by hand while
// laying out its fields (catalog, chart of accounts, chart of characteristic types — the same three
// lines each time), and the fill check did not spell it at all: a FOLDER was refused over a field
// its own form never shows it.
inline bool ibItemModeFits(ibItemMode itemMode, ibObjectMode objMode) {
	return objMode == ibObjectMode::OBJECT_FOLDER
		? (itemMode == ibItemMode::ibItemMode_Folder || itemMode == ibItemMode::ibItemMode_Folder_Item)
		: (itemMode == ibItemMode::ibItemMode_Item   || itemMode == ibItemMode::ibItemMode_Folder_Item);
}

//meta object with file
class BACKEND_API ibValueMetaObjectRecordDataExt : public ibValueMetaObjectRecordData {
	public:

	// AN OBJECT AND A MANAGER, and no reference — a data tool or a report is
	// something you OPEN and RUN, not something other data points at. It stores
	// no rows of its own, so there is nothing to reference; the external variants
	// (external data tool / external report) inherit exactly this.
	static constexpr unsigned s_features =
		ibMetaFeature_Object | ibMetaFeature_Manager;

#pragma region access_generic
	virtual bool AccessRight_Show() const { return AccessRight_Use(); }
	virtual bool AccessRight_Modify() const { return true; }
#pragma endregion
#pragma region access
	bool AccessRight_Use() const { return IsFullAccess() || AccessRight(m_roleUse); }
#pragma endregion

	//ctor
	ibValueMetaObjectRecordDataExt();

	//create from file?
	virtual bool IsExternalCreate() const { return false; }

	//module manager is started or exit
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterCloseMetaObject();

	//create associate value
	ibValuePtr<ibValueRecordDataObjectExt> CreateObjectValue() const;
	ibValuePtr<ibValueRecordDataObjectExt> CreateObjectValue(ibValueRecordDataObjectExt* objSrc) const;

	//create single object
	virtual ibValuePtr<ibValueRecordDataObject> CreateRecordDataObjectValue() const;

	//get command section
	virtual ibInterfaceCommandSection GetCommandSection() const { return ibInterfaceCommandSection::ibInterfaceCommandSection_Service; }

protected:

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectExt> CreateObjectExtValue() const = 0;  //create object — born owned, as its creators are

private:
#pragma region role
	ibRole* m_roleUse = ibValueMetaObject::CreateRole(ibT("Use"), ibGETTEXT_IN_CONTEXT("access right", "Use"));
#pragma endregion
};

// ==========================================================================
// ibBackendColumnSortOrder — WHAT THE ROWS OF A REFERENCE KIND ARE ORDERED BY, AS A COLUMN.
//
// Not one field: a document comes by its date and then by the reference standing at it — its MOMENT — a catalog
// by what it is presented by and then by the reference, an enumeration by the order its author declared and then
// by the reference (Max, 2026-09-29: "documents by the date and the guid, catalogs by the description and the
// guid"; "a sort by a reference must be understood by the engine without a tambourine"). So it is a column made
// the way the moment is (ibRecorderQueryable::ibBackendColumnPointInTime): stored nowhere, lying in the columns it
// is made of, one after the other, and sorting by it IS sorting by those fields — through the machinery that sorts
// any column by its layout, on the server and in memory alike.
//
// ⭐ ONE NAME FOR THE WHOLE FAMILY, which is what lets a reference to one of SEVERAL kinds — a register's recorder,
// an analytics slot holding goods and counterparties — be sorted at all: a walk through it finds this column in
// every kind under that name, each kind's own, and the fields of one role meet in one COALESCE.
//
// Which columns — its PARTS — is the KIND's statement (ibRecordQueryable::GetSortParts), asked every time rather than
// kept: what a catalog is presented by is its author's setting, and changes while the application is open.
// ==========================================================================
class BACKEND_API ibBackendColumnSortOrder : public ibBackendQueryColumn {
public:
	using Parts = std::function<std::vector<std::shared_ptr<const ibBackendQueryColumn>>()>;

	ibBackendColumnSortOrder(const ibValueMetaObjectRecordDataRef* owner, Parts parts)
		: m_owner(owner), m_parts(std::move(parts)) {}

	ibString GetName()         const override;
	ibString GetSynonym()      const override;
	ibString GetPhysicalName() const override;
	ibQueryId GetColumnId()     const override;   // nothing declared it — a synthetic id over its kind's own
	ibTypeDescription& GetTypeDesc() const override { return m_typeDesc; }   // none: it holds a row of values

	// WHERE IT LIES: in the fields of its parts, one after the other — without their type tags, as the moment.
	std::vector<ibColumnSlot> DescribeLayout() const override;
	Kind GetColumnKind() const override { return Kind::Synthetic; }

	// …and it READS as its parts' values in that order: an array, which a sort in memory compares element by
	// element — the same order the server gives the fields.
	bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
	               class ibValue& retValue, class ibQueryResult& result, bool createData = false) const override;
	const class ibMetaData* GetMetaData() const override;   // its kind's

private:
	const ibValueMetaObjectRecordDataRef* m_owner;
	Parts                                 m_parts;
	mutable ibTypeDescription             m_typeDesc;
};

// ibRecordQueryable — the L3 queryable for the catalog / document / charts / enums
// family. The metaobject no longer IS a queryable; it VENDS this adapter (a stable
// member), which forwards navigation to the metaobject's own query methods — so the
// concrete leaf (catalog / document / …) behaviour comes through virtual dispatch.
// A record source — a DB-family L3 queryable. It names NO attribute / L1: it returns its
// own COLUMNS (which happen to be metaobject attributes), and the DB provider does the
// physical materialisation by static_cast'ing those columns back to the attribute.
// ⭐ TEMPLATED ON THE METAOBJECT IT READS, for one reason: a subclass that reads a MORE SPECIFIC
// metatype would otherwise keep a second pointer to the same object beside `m_meta`, just to have it
// under the right type. Naming the type here means a specialisation inherits it already typed
// (ibRecorderQueryable, below). Same arrangement as ibComputedRegisterQueryable<TReg>.
//
// Bodies stay in commonObjectMetaQuery.cpp — the specialisations that exist are instantiated
// explicitly at the end of that file, so the header carries declarations only.
// ⭐ WHERE A READING SURFACE IS DECLARED: immediately before the KIND it reads for, not in a block of
// its own. Each kind owns one — an enumeration, a hierarchy, a recorder, a register — and reading it
// beside its metaobject is how the pair stays legible. (The generic ibValueMetaObjectRecordDataRef
// has none: "a reference" is a base to mix into, and it declares GetQueryable pure so a kind cannot
// forget to name its own.)
template <typename TMeta>
class ibRecordQueryable : public ibBackendQueryable {
public:
	explicit ibRecordQueryable(const TMeta* meta)
		: m_meta(meta), m_sortOrder(std::make_shared<ibBackendColumnSortOrder>(meta, [this] { return GetSortParts(); })) {}

	// All generic attributes (predefined + common + plain), each by its QUERY FACE — an attribute is not a query
	// column, it HOLDS one, because the two live under different ownerships (docs/private/ownership-authority.md).
	// Drives SELECT *, and a name (ResolveColumnByName searches this list, then the sort order). ⭐ THE OBJECT'S
	// OWN LIST ANSWERS IT: a clsid list of its own drifted the moment a chart of accounts grew ACCOUNTING KINDS —
	// in the schema, the form and `SELECT *`, and refused by name: "unknown attribute 'Quantitative'" (2026-09-16).
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> cols;
		for (const ibValueMetaObjectAttributeBase* a : m_meta->GetGenericAttributeArrayObject())
			if (a != nullptr) cols.push_back(a->GetQueryColumn());
		return cols;
	}

	virtual ibString GetQueryTableName() const override { return m_meta->GetPhysicalTableName(); }
	virtual ibString GetQueryName()      const override { return m_meta->GetName(); }
	virtual const ibMetaData* GetMetaData() const override { return m_meta->GetMetaData(); }

	// The uniqueness key (UPSERT match + dot-walk self-reference + row identity) — the data-reference
	// attribute (the pure-guid self-reference blob the row stores; type is the _RTRef column). No
	// GetRowKeyColumn / IsReferenceAttribute / GetIdentitySort — all of them derived from this one
	// authority, and the last was retired for pretending to be a second: it answered with a SORT whose
	// tail happened to be the key, so a source sorting by something else first handed a number to
	// everyone who wanted identity. (docs/private/query-language-arc.md §22.1)
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const override {
		const ibValueMetaObjectAttributeBase* refAttr = m_meta->GetDataReference();
		if (refAttr == nullptr)
			return {};
		return { refAttr->GetQueryColumn() };
	}
	// (ResolveReferenceTarget/Targets moved to ibDbTableProvider — the provider owns metadata.)

	// The metaobject knows whether it is hierarchical — its CLASS is the signal. Virtual dispatch down
	// its own inheritance, no cast; null on a flat ref.
	virtual std::shared_ptr<const ibBackendQueryColumn> GetHierarchyColumn() const override { return m_meta->GetHierarchyColumn(); }

	// Same route: the ARRANGEMENT travels whole, and each caller reads off it the distinction it needs
	// instead of being handed one boolean per question.
	virtual ibHierarchyType GetHierarchyType() const override { return m_meta->GetHierarchyType(); }

	// The metaobject behind the source — the front reads its icon / presentation off it (through the
	// dynamic list's GetSourceMetaObject → GetSourceQueryable → here).
	virtual const ibValueMetaObjectGenericData* GetSourceMetaObject() const override { return m_meta; }
	// …its key and its number, read off the same metaobject.
	virtual const ibUniqueKey& GetQueryTableGuid() const override { return m_meta->GetGuid(); }
	virtual ibQueryId GetQueryTableId() const override { return m_meta->GetAppMetaId(); }
	// …and the type of its rows: its reference's (as ibCtorMetaValueTypeReference makes it).
	virtual ibClassId GetClassType() const override { return reference_to_clsid(m_meta->GetAppMetaId(), clsid_metaclass(m_meta->GetClassType())); }

	// …and what its rows are ordered by — the column above (ibBackendColumnSortOrder), which a sort by a
	// reference to this kind sorts by.
	virtual std::shared_ptr<const ibBackendQueryColumn> GetSortColumn() const override { return m_sortOrder; }

	// ⭐ …LYING IN THESE COLUMNS, its parts — each kind's own statement of its order, and the only one. By default
	// what a row is PRESENTED by, then its reference: the kind's template already says it (GenerateDataDesc), so a
	// catalog sorts by its Description and a chart of accounts by its Code with nothing said of their own. A document
	// and an enumeration are ordered otherwise and say so (ibRecorderQueryable, ibEnumQueryable).
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetSortParts() const {
		std::vector<std::shared_ptr<const ibBackendQueryColumn>> parts;
		typename TMeta::ibDataDescParameter presented;
		if (m_meta->GenerateDataDesc(presented) && presented.m_first != nullptr)
			parts.push_back(presented.m_first->GetQueryColumn());
		if (const ibValueMetaObjectAttributeBase* reference = m_meta->GetDataReference())
			parts.push_back(reference->GetQueryColumn());
		return parts;
	}

protected:
	const TMeta* m_meta;   // …already the type a specialisation needs — no second pointer beside it
	std::shared_ptr<ibBackendColumnSortOrder> m_sortOrder;   // after m_meta: made with it
};

// (NO ALIAS FOR ONE SPECIALISATION. Each KIND names the one it reads through, spelled out where it
//  declares its descriptor — an alias for the "usual" one is a default nobody chose, and it made
//  `friend class ibRecordQueryable` declare a NEW class instead of befriending the template.)

// The source's COMMAND surface lives on the metaobjects below (record / register / constant), as plain virtual
// methods polymorphic down their OWN inheritance. The templated source descriptor (queryableFactory.h) FORWARDS
// each call to its metaobject — no mixin, no separate command interface, nothing on the generic metaobject base.

//meta object with reference
class BACKEND_API ibValueMetaObjectRecordDataRef : public ibValueMetaObjectRecordData, public ibBackendQueryableHolder {
	public:


	// A REFERENCE AND A MANAGER — the least a reference-bearing metatype has.
	// Every one of them registers both (OnBeforeRunMetaObject: registerReference
	// + registerManager), and an ENUMERATION stops exactly here: it has
	// references to its values and a manager to reach them, and no object,
	// because there is nothing to open and edit.
	static constexpr unsigned s_features =
		ibMetaFeature_Reference | ibMetaFeature_Manager;

	// WHAT A VALUE SAYS, AS ITS KIND WRITES IT — the template, declared by the kind the way a virtual table
	// declares its arguments (ibQuerySourceParameter): a catalog says its Description; a document its
	// synonym and Number, then "from" and its Date. See GenerateDataDesc.
	struct ibDataDescParameter {
		ibString                              m_prefix;             // before the first field — a document's synonym
		const ibValueMetaObjectAttributeBase* m_first  = nullptr;   // a catalog's Description, a document's Number
		ibString                              m_separator;          // between the two — a document's "from"
		const ibValueMetaObjectAttributeBase* m_second = nullptr;   // a document's Date
		std::vector<ibGuid>                   m_declared;           // a kind said by no field: the values it says, as written — an enumeration's members
	};

protected:
	//ctor
	ibValueMetaObjectRecordDataRef();
	virtual ~ibValueMetaObjectRecordDataRef();
public:

	// The metaobject VENDS its queryable; it does NOT navigate itself. ibRecordQueryable
	// (a friend) owns the navigation, built from this metaobject's primitives
	// (FindObjectByFilter / GetPhysicalTableName / IsDataReference / guidName). L4 and the door
	// read through GetQueryable().
	// ⭐⭐ PURE HERE — every KIND must name its own. "A reference" has no reading surface of its own,
	// and leaving an inherited implementation in place would let a kind forget to declare one and read
	// through somebody else's without a word. Declared abstract, the compiler asks the question at the
	// only moment it is cheap to answer.
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override = 0;

	// ⚠ THE FRIEND IS THE TEMPLATE, not a class — `friend class ibRecordQueryable` would declare a NEW
	// class of that name beside the template (C2371, and 2800 errors behind it).
	template <typename TMeta> friend class ibRecordQueryable;

	virtual ibValueMetaObjectAttributePredefined* GetDataReference() const { return m_propertyAttributeReference->GetMetaObject(); }


	virtual bool IsDataReference(const ibAppMetaId& id) const override { return id == (*m_propertyAttributeReference)->GetAppMetaId(); }

	// value(...) — a reference record vends its EMPTY reference (member "EmptyRef"); the hierarchy level below adds
	// predefined items. False on an unknown member (the query engine throws). (Body in commonObjectMetaQuery.cpp.)
	virtual bool ResolveQueryConstant(const ibString& member, ibValue& out) const override;

	// ---- Source surface (the descriptor forwards each call here). The reference-record BASE = the ENUM variant:
	// it selects by the reference cell, fills the list showing ONLY the reference visible (an enum's value IS its
	// reference), and lists no commands (an enum shows none — the writeable levels override to add them). The
	// writeable / hierarchy levels OVERRIDE FillSourceExplorer with their own column set. Bodies in commonObjectAction.cpp.
	//
	// ROW DATA / presentation — what a row IS and how it shows:
	virtual ibValue GetSelectValue(const ibRowMetaValues& rowValues) const;                        // the row's REFERENCE cell
	virtual ibUniqueKey GetItemKey(const ibRowMetaValues& rowValues) const;                        // the row's REFERENCE guid
	// The row's state picture — none here: an enumeration's value is declared, it has no state to show. The
	// writeable levels answer by their own cells (commonObjectAction.cpp).
	virtual ibPictureId GetRowPicture(const ibRowMetaValues& /*rowValues*/) const { return 0; }
	virtual void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const;         // enum: reference VISIBLE, rest hidden
	// COMMAND INTERFACE — the command band (the writeable levels override to fill these):
	virtual void GetCommandCollection(const ibFormType& /*formType*/, std::vector<ibCommandItem>& /*commands*/) const {}
	virtual void CallAsCommand(ibActionId /*id*/, const ibUniqueKey& /*anchor*/, const ibUniqueKey& /*key*/, ibBackendValueForm* /*srcForm*/) const {}
	// ENTRY — open a row's value directly (writeable levels override):
	virtual void ShowValueByKey(const ibUniqueKey& /*key*/, ibBackendValueForm* /*srcForm*/) const {}

	// The hierarchy (parent) column — a metadata source's OWN structural signal, reached by the record queryable
	// through VIRTUAL dispatch (no cast: the metaobject's CLASS is the "hierarchical" indicator — a catalog / chart
	// IS hierarchical by being one). Null on a flat reference; a HIERARCHY overrides it with its parent attribute.
	// (Folder column removed — folders are a creation-time sort/filter setting, not a structural column.)
	virtual std::shared_ptr<const ibBackendQueryColumn> GetHierarchyColumn() const { return nullptr; }

	// THE ARRANGEMENT — one value, four states (queryable.h). A metaobject that cannot have a parent
	// answers `eNone`; the hierarchy class overrides with what its property says. The record queryable
	// forwards here, same route as the column above.
	virtual ibHierarchyType GetHierarchyType() const { return ibHierarchyType::eNone; }

	virtual bool HasQuickChoice() const {
		return m_propertyQuickChoice->GetValueAsBoolean();
	}

	//get data selector
	virtual ibSelectorDataType GetFilterDataType() const { return ibSelectorDataType::ibSelectorDataType_reference; }

	//reference owners persist their tabular sections to the DB — they take the MD_TBLR variant
	//(data tools/reports keep the RAM MD_TBL via the base RecordData::ResolveChild).
	virtual ibClassId ResolveChild(const ibClassId& clsid) const {
		if (clsid == g_metaAttributeCLSID)
			return clsid;
		// Same gate as the RAM owner above — the object answers for itself.
		if (clsid == g_metaSharedAttributeColumnCLSID && IsCompositionAllowed())
			return clsid;
		// reference owner (catalog / document): either tabular-section variant maps to MD_TBLR.
		if (clsid == g_metaTableCLSID || clsid == g_metaTableRefCLSID)
			return g_metaTableRefCLSID;
		return ibValueMetaObjectGenericData::ResolveChild(clsid);
	}

	//meta events
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit
	//after and before for studio
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//create single object
	virtual ibValuePtr<ibValueRecordDataObject> CreateRecordDataObjectValue() const {
		ibASSERT_MSG(false, "ibValueMetaObjectRecordDataRef::CreateRecordDataObjectValue");
		return nullptr;
	}

	//process choice
	virtual bool ProcessChoice(ibBackendControlFrame* ownerValue,
		const ibFormRequest& request = ibFormRequest()) const;

#pragma region __generic_h__

	//searched 
	virtual std::vector<ibValueMetaObjectAttributeBase*> GetSearchedAttributeObjectArray(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		FillArrayObjectBySearched(array);
		return array;
	}

#pragma endregion 

	//get attribute code 
	virtual ibValueMetaObjectAttributeBase* GetAttributeForCode() const { return nullptr; }

	//find object value
	virtual class ibValueReferenceDataObject* FindObjectValue(const ibGuid& guid) const; //find by guid and ret reference

#pragma region _form_builder_h_
	//support form 
	virtual ibFormPtr<ibBackendValueForm> GetListForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
	virtual ibFormPtr<ibBackendValueForm> GetSelectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
#pragma endregion 

	// ⭐⭐ HOW A METATYPE'S OWN VALUES ARE READ, AND HOW THEY ARE ORDERED. Two questions of one kind: both
	// are facts about the METATYPE, and both are answered where the metatype lives rather than by whoever
	// happens to be holding one of its values.
	//
	// ⭐⭐ THE FIRST ANSWERS WHETHER THERE IS ONE, SEPARATELY FROM WHAT IT SAYS. `false` means this
	// metatype has nothing to show for that value; `true` with an empty `out` means the presentation IS
	// empty, which is a different fact and a legitimate one.
	//
	// 🛑 Returning a bare string made those two the same answer, and the caller then had to guess — the
	// very shape that cost the whole of 2026-08-29 elsewhere: a comparison that said "equal" when it
	// meant "I don't know", and a filter that dropped a line because its value was falsy. One value
	// carrying two meanings is a defect wherever it appears.
	//
	// Said here by the template below, its fields asked of the value in hand; a kind that says it some
	// other way (an enumeration, off its metadata) overrides.
	virtual bool GenerateDataDesc(const ibValueDataObject* objValue, ibString& out) const;

	// ⭐ …AND THE TEMPLATE IT IS SAID BY — the same rule answering with its STRUCTURE instead of its value
	// (Max, 2026-09-12: "an overload of GenerateDataDesc that returns the structure instead of the value"),
	// and the same two answers: `false` — this kind says it without reading a field (an enumeration, off
	// its metadata), and lists the values it says in `m_declared`: they are what a value of it is found among by
	// text (ibValueReferenceDataObject::FindValue), not its table's rows. A read that only has to SHOW references
	// fetches these fields and says each one by it (ibValueReferenceDataObject::ReadBatch). Pure, so no family can
	// forget to say.
	virtual bool GenerateDataDesc(ibDataDescParameter& out) const = 0;

	// ⚠ PURE, like its neighbour, so no family can forget to say. Each says the field its rows follow — an
	// enumeration the sequence its author wrote down, a document its moment, a catalog what it is presented by —
	// and settles equal values by IDENTITY, which is the only comparison allowed to end at 0.
	//
	// ⚠ ASKED ONLY OF TOLD REFERENCES (Presentation or Full), which hold the fields of the template above — a reference
	// shown is told (GetString), and so is one a query's result made. One still raw the reference orders in a class of
	// its own, before the told ones (CompareValueLS): ordered by the fields when both are in hand and by the guid
	// otherwise, three references could order themselves in a circle, which `std::sort` answers by asserting in Debug
	// and by corrupting its range in Release.
	//
	// 🛑 This used to be asked INSIDE the reference value: a `dynamic_cast` to the enumeration metaobject
	// and a reach for its `Order` attribute, sitting in a class that has no business knowing what an
	// enumeration is — and the next metatype with a sequence of its own would have joined the same chain
	// (Max, 2026-08-29: *"like I did with the presentation — then you have no casts at all"*).
	//
	// ⚠ NEVER A DATABASE READ. A comparison runs per pair in every sort; the reference only asks this
	// once both rows are already in hand, and an override must not go looking for more.
	virtual int CompareDataValues(const ibValueDataObject* lhs, const ibValueDataObject* rhs) const = 0;

	//special functions for DB
	virtual ibString GetPhysicalTableName() const;

	// What the code attribute (GetAttributeForCode) stores for counter `n`: a number as it is, a string as the prefix
	// and the number padded with zeros to the attribute's length. One spelling for every generated code — the
	// write's (ibValueRecordDataObjectRef::GenerateNextIdentifier) and a predefined item's (AppendPredefinedValue).
	// An empty value where the kind has no code.
	ibValue GenerateIdentifier(const ibNumber& counter, const ibString& prefix = ibEmptyString) const;

protected:


	//get default form
	virtual ibFormPtr<ibBackendValueForm> GetFormByCommandType(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default) const {

		if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_Create)
			return GetObjectForm();
		else if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_List)
			return GetListForm();
		else if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_Select)
			return GetSelectForm();

		return GetListForm();
	}

	//searched array 
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const { return true; }

	//load & save metaData from DB 
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

protected:

	ibPropertyCategory* m_categoryData = ibPropertyObject::CreatePropertyCategory(ibT("Data"), _("Data"));
	ibPropertyCategory* m_categoryPresentation = ibPropertyObject::CreatePropertyCategory(ibT("Presentation"), _("Presentation"));
	ibPropertyBoolean* m_propertyQuickChoice = ibPropertyObject::CreateProperty<ibPropertyBoolean>(m_categoryPresentation, ibT("QuickChoice"), _("Quick choice"), _("How an input field of this type is filled. On: typing in the field offers a drop-down of the matching items, and the item is picked there - meant for short lists of a few dozen items. Off (the default): the field opens the list form to choose from."), false);
	ibPropertyPredefined<>* m_propertyAttributeReference = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateSpecialType(ibT("Ref"), _("Ref"), _("The reference to the object - its identity. Every link to it from other objects, tabular sections and registers stores this value; it never changes, whatever is renamed or edited in the object."), ibValue::GetIdByVT(ibValueTypes::TYPE_EMPTY)));

	// ⭐⭐ NO SOURCE DESCRIPTOR HERE — "a reference" is a base to MIX INTO, not a readable source.
	//
	// The four KINDS below own one each, typed to themselves, and each registers its own with the
	// factory: an ENUMERATION, a HIERARCHY, a RECORDER (document), a REGISTER. Declared once up here it
	// had ONE type for everything beneath it — so a kind with its own reading surface could vend a
	// column and watch every query resolve through the other descriptor and never see it. That is what
	// hid the recorder's moment column (2026-08-23).

protected:

	// "Reference" is the predefined column declared at THIS level, so its push must
	// live here. The whole reference subtree routes through
	// ibValueMetaObjectRecordDataRef::FillArrayObjectByPredefinedAttribute —
	// EnumRef overrides it, MutableRef (→ catalog / document / charts) calls it as
	// parent. If only a leaf pushed Reference, MutableRef's parent call would
	// resolve to a base without it and the whole subtree would silently drop
	// "Reference" (the regression this fixes). See the additive-contract note below.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		array.push_back(m_propertyAttributeReference->GetMetaObject());
		return true;
	}
};

class BACKEND_API ibValueMetaObjectRecordDataEnumRef;

// ==========================================================================
// ibEnumQueryable — THE ENUMERATION'S READING SURFACE: the record queryable, ordered as its author declared.
//
// Its members are a SEQUENCE kept as DATA, in the predefined `Order` attribute, and what they are presented by is
// no field at all (GenerateDataDesc says so) — so the family's order, by the presentation, has nothing to go on
// here. It says its own: the order, then the reference. (Body in commonObjectMetaQuery.cpp.)
// ==========================================================================
class BACKEND_API ibEnumQueryable : public ibRecordQueryable<ibValueMetaObjectRecordDataEnumRef> {
public:
	explicit ibEnumQueryable(const ibValueMetaObjectRecordDataEnumRef* meta);
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetSortParts() const override;
};

//meta object with reference - for enumeration
class BACKEND_API ibValueMetaObjectRecordDataEnumRef : public ibValueMetaObjectRecordDataRef {
	public:
protected:

	//ctor
	ibValueMetaObjectRecordDataEnumRef();
	virtual ~ibValueMetaObjectRecordDataEnumRef();

public:

	ibValueMetaObjectAttributePredefined* GetDataOrder() const { return m_propertyAttributeOrder->GetMetaObject(); }
	bool IsDataOrder(const ibAppMetaId& id) const { return id == (*m_propertyAttributeOrder)->GetAppMetaId(); }

	// ⭐ REACHED THROUGH THE FIELDS THAT HOLD IT — a section may list an enumeration, and nothing is lost when none does:
	// its members are picked where a document or a catalog asks for one (the "in no section" audits ask this).
	virtual bool IsInterfaceRequired() const override { return false; }

	// THE ENUMERATION'S PAIR — its own queryable, typed to this kind, registered by this kind
	// (OnAfterRun / OnBeforeClose in the .cpp).
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return m_queryable.GetQueryable(); }

	//descriptions...
	//
	// ⭐⭐ AN ENUMERATION MEMBER IS DECLARED, NOT STORED — it reads as the application writes it in the
	// studio and as the synonym a person put on it at run time.
	virtual bool GenerateDataDesc(const ibValueDataObject* objValue, ibString& out) const override;
	// …so it reads NO field to say it: the member is found by its guid in the metadata, and the members it says are the
	// ones declared, in the order written (body in commonObject.cpp).
	virtual bool GenerateDataDesc(ibDataDescParameter& out) const override;

	// ⭐⭐ …AND IT HAS AN ORDER OF ITS OWN, which is the whole point of this override: the members are a
	// SEQUENCE the author wrote down — "Wholesale, Retail" means something in that order — and the
	// platform keeps it as DATA, in the predefined `Order` attribute this class owns. By the guid the
	// members came out in an order nobody chose; by their text they would follow the alphabet of the
	// presentations, which moves when they are translated.
	virtual int CompareDataValues(const ibValueDataObject* lhs, const ibValueDataObject* rhs) const override;

	// ⭐ `value(Enumeration.<Name>.<Member>)` — A MEMBER IS THE CONSTANT AN ENUMERATION HAS. The
	// reference base vends EmptyRef and nothing else, so a query comparing against a member — the
	// ONE thing an enumeration is written for — was refused with "has no 'Vat20'" while the same
	// member read perfectly well from a script (`Enumerations.VatRates.Vat20`). One name, two
	// answers, because only the manager knew how to resolve it.
	virtual bool ResolveQueryConstant(const ibString& member, ibValue& out) const override;

	//events: 
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

#pragma region __array_h__

	//enum
	std::vector<ibValueMetaObjectEnum*> GetEnumObjectArray(
		std::vector<ibValueMetaObjectEnum*> array = std::vector<ibValueMetaObjectEnum*>()) const {
		FillArrayObjectByFilter<ibValueMetaObjectEnum>(array, { g_metaEnumCLSID });
		return array;
	}

#pragma endregion
#pragma region __filter_h__

	//enum
	template <typename _T1>
	ibValueMetaObjectEnum* FindEnumObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectEnum>(id, { g_metaEnumCLSID });
	}

#pragma endregion 

protected:

	// Predefined-attribute contract — ADDITIVE. Every override must
	// call its parent's FillArrayObjectByPredefinedAttribute first
	// (or push_back base entries explicitly) so the subclass list
	// always carries the inherited predefined columns. Forgetting a
	// base entry used to silently drop the attribute from runtime
	// (DataVersion bug pre-Phase-A) — the additive contract makes
	// that mistake structurally impossible.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		array.push_back(m_propertyAttributeReference->GetMetaObject());
		// ORDER IS AN ATTRIBUTE OF THE OBJECT, so it belongs in the list that MAKES attributes real:
		// this list becomes the columns, the queryable's columns and the object's members. It was
		// declared as a property and left out of here, so the position existed in the metadata and
		// nowhere else - no column to write it into, and nothing for a list to sort by. The values
		// then came back in whatever order the table handed them over, which is not the order the
		// application declares them in and is what a person picking from the list actually reads.
		array.push_back(m_propertyAttributeOrder->GetMetaObject());
		return true;
	}

	//searched array 
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const { return true; }

	// Declare the enum table (uuid key) + its values as SEED rows (diffed by uuid: new -> insert, gone -> delete).
	virtual void ContributeTables(ibSchemaSnapshot& out) const override;

	//load & save metaData from DB
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

private:

	//default attributes 
	ibPropertyPredefined<>* m_propertyAttributeOrder = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateNumber(ibT("Order"), _("Order"), _("The position of the value in its enumeration, as the values are listed in the application. Values compare and sort by it, so a query ordering by an enumeration field orders by the declared order, not by the name."), 6, true));

	// …and this kind's own source descriptor — typed to the ENUMERATION kind, registered by it.
	ibMetaCommandDescriptor<ibEnumQueryable, ibValueMetaObjectRecordDataEnumRef> m_queryable{ this };
};

// Helper macro — emits the Read/Write/Delete role triplet + their
// AccessRight_* helpers. Used by both ibValueMetaObjectRecordDataMutableRef
// and ibValueMetaObjectRegisterData (independent branches of the tree
// share the same RWD policy).
#define IB_DECLARE_RWD_ROLE_TRIPLET() \
private: \
	ibRole* m_roleRead   = ibValueMetaObject::CreateRole(ibT("Read"),   _("Read")); \
	ibRole* m_roleWrite  = ibValueMetaObject::CreateRole(ibT("Write"),  _("Write")); \
	ibRole* m_roleDelete = ibValueMetaObject::CreateRole(ibT("Delete"), ibGETTEXT_IN_CONTEXT("access right", "Delete")); \
public: \
	bool AccessRight_Read()   const { return IsFullAccess() || AccessRight(m_roleRead);   } \
	bool AccessRight_Write()  const { return IsFullAccess() || AccessRight(m_roleWrite);  } \
	bool AccessRight_Delete() const { return IsFullAccess() || AccessRight(m_roleDelete); }

//meta object with reference and deletion mark
class BACKEND_API ibValueMetaObjectRecordDataMutableRef : public ibValueMetaObjectRecordDataRef {
public:


	// …AN OBJECT AND A SELECTION. What separates a catalog or a document from an
	// enumeration: its rows are stored, so they are opened and edited
	// (registerObject) and they can be walked (registerSelection). An enumeration
	// has neither — which is why both bits are added HERE and not on the
	// reference-bearing base it shares with one.
	static constexpr unsigned s_features =
		ibValueMetaObjectRecordDataRef::s_features
		| ibMetaFeature_Object | ibMetaFeature_Selection;

	// SHARED ATTRIBUTES LAND HERE — on the line a catalog and a document share, which is
	// the line that has stored, editable rows to put a column on. Registers and the
	// unstored kinds (data tools, reports) are deliberately left out: for a register it is
	// a decision about data separation that has not been taken, and an unstored object has
	// no table at all.
	virtual bool IsCompositionAllowed() const override { return true; }

	public:
protected:
	//ctor
	ibValueMetaObjectRecordDataMutableRef();
	virtual ~ibValueMetaObjectRecordDataMutableRef();
public:

#pragma region access_generic
	virtual bool AccessRight_Show() const { return AccessRight_Read(); }
	virtual bool AccessRight_Modify() const { return AccessRight_Write(); }
	virtual bool AccessRight_Erase() const { return AccessRight_Delete(); }
#pragma endregion

	IB_DECLARE_RWD_ROLE_TRIPLET()

	ibMetaDescription& GetGenerationDescription() const { return m_propertyGeneration->GetValueAsMetaDesc(); }

	ibValueMetaObjectAttributePredefined* GetDataVersion() const { return m_propertyAttributeDataVersion->GetMetaObject(); }
	bool IsDataVersion(const ibAppMetaId& id) const { return id == (*m_propertyAttributeDataVersion)->GetAppMetaId(); }

	ibValueMetaObjectAttributePredefined* GetDataDeletionMark() const { return m_propertyAttributeDeletionMark->GetMetaObject(); }
	bool IsDataDeletionMark(const ibAppMetaId& id) const { return id == (*m_propertyAttributeDeletionMark)->GetAppMetaId(); }

	// (THE POINT IN TIME MOVED DOWN, to ibValueMetaObjectRecordDataRecorderRef — the layer that has a
	//  DATE. It used to be declared here, and from here a catalogue inherited it: a moment is a date
	//  plus the record standing at it, and a catalogue has no date, so what it inherited could never
	//  be read. Recording movements and being placed in time are the same layer, which is the one
	//  below.)

	// DOCUMENT variant — reference / deletion mark / data version hidden; number / date / posted / attributes
	// visible. Fills its columns directly by its own predicates. Body in commonObjectAction.cpp.
	virtual void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const override;

	virtual bool HasQuickChoice() const { return false; }

	//events: 
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//create associate value
	ibValuePtr<ibValueRecordDataObjectRef> CreateObjectValue() const;
	// The object of that guid: its row, read. With `newObject` it is a NEW object written under that guid - what a load
	// of data that already has an identity asks for; Write() inserts the row, and a guid another row holds is refused
	// by the table's key. A nil guid is a new object with an identity of its own either way.
	ibValuePtr<ibValueRecordDataObjectRef> CreateObjectValue(const ibGuid& guid, bool newObject = false) const;
	ibValuePtr<ibValueRecordDataObjectRef> CreateObjectValue(ibValueRecordDataObjectRef* objSrc, bool generate = false) const;

	//copy associate value
	ibValuePtr<ibValueRecordDataObjectRef> CopyObjectValue(const ibGuid& guid) const;

	// This source's OWN command ids (class-scoped — no global enum, no collision with the action system). eEditValue
	// bakes the front inline-edit flag (standardCommand.h eStartEditingFlag). Ids < 32767 (wxMenuItem), band 1..27.
	// Subclasses inherit these and add their own (Document +Post, hierarchy +AddFolder).
	enum {
		eAddValue = 1,
		eCopyValue,
		eEditValue = 3 | eStartEditingFlag,
		eDeleteValue = 4,
		eMarkAsDeleteValue = 26,
	};

	// source COMMANDS (override of GenericData) — the writeable-ref base command set. GetCommandCollection lists
	// Add/Copy/Edit/Delete/MarkAsDelete (+AddFolder when the source has a folder column); CallAsCommand runs one
	// by id against `key` (create/copy/open/delete/mark) and refreshes `srcForm`; ShowValueByKey opens the row's form.
	// Bodies in objectList.cpp (next to the list models they were lifted from). Document overrides to add Post.
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	// The row's state picture: the record, or the record marked for deletion (commonObjectAction.cpp).
	virtual ibPictureId GetRowPicture(const ibRowMetaValues& rowValues) const override;
	virtual void CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, ibBackendValueForm* srcForm) const override;
	virtual void ShowValueByKey(const ibUniqueKey& key, ibBackendValueForm* srcForm) const override;

	//create single object
	virtual ibValuePtr<ibValueRecordDataObject> CreateRecordDataObjectValue() const;

	//get command section
	virtual ibInterfaceCommandSection GetCommandSection() const { return ibInterfaceCommandSection::ibInterfaceCommandSection_Combined; }

	// (no table-data dump / restore here — the orchestrator moves rows off the application's ContributeTables
	//  snapshot through the L3-3 mover; this object only DECLARES its tables via ContributeTables.)

protected:

	// Predefined-attribute contract is ADDITIVE (see base class doc).
	// MutableRef adds DeletionMark + DataVersion on top of Ref's
	// Reference column. Hierarchy + each leaf extend further; chain
	// of base calls guarantees no slot ever disappears silently.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		ibValueMetaObjectRecordDataRef::FillArrayObjectByPredefinedAttribute(array);
		array.push_back(m_propertyAttributeDeletionMark->GetMetaObject());
		array.push_back(m_propertyAttributeDataVersion->GetMetaObject());
		return true;
	}

	//searched array 
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const { return true; }

	/**
	* Property events
	*/
	virtual void OnPropertyCreated(ibProperty* property);
	virtual void OnPropertyRefresh() override;
	virtual bool OnPropertyChanging(ibProperty* property, const ibVariant& newValue);
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue);

	// Declare the record's main table + its tabular-section tables into the structure snapshot.
	virtual void ContributeTables(ibSchemaSnapshot& out) const override;

	//load & save metaData from DB
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectRef> CreateObjectRefValue(const ibGuid& objGuid = ibNullGuid) const = 0; //create object and read by guid — born owned

protected:

	ibPropertyGeneration* m_propertyGeneration = ibPropertyObject::CreateProperty<ibPropertyGeneration>(m_categoryData, ibT("ListGeneration"), _("List generation"), _("The kinds of objects that can be created on the basis of this one. The Generate command of its form offers exactly these; the new object is filled from this one by its own filling handler. Empty: nothing is created from it."));
	ibPropertyPredefined<>* m_propertyAttributeDataVersion = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateString(ibT("DataVersion"), _("Data version"), _("A stamp the platform changes on every write of the object. A write locks the stored row and compares the stamp with the one read: if somebody else wrote the object in between, the write is refused rather than overwriting their change."), 12, ibItemMode_Folder_Item));
	ibPropertyPredefined<>* m_propertyAttributeDeletionMark = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateBoolean(ibT("DeletionMark"), _("Deletion mark"), _("Set when the object is marked for deletion: it stays in the base with every link to it and is shown crossed out; deleting it is a separate step. A posted document has its posting undone when it is marked."), ibItemMode_Folder_Item));

	// Read/Write/Delete role triplet emitted by IB_DECLARE_RWD_ROLE_TRIPLET
	// above (in the public access region).
};

class BACKEND_API ibValueMetaObjectRecordDataRecorderRef;

// ==========================================================================
// ibRecorderQueryable — THE RECORDER'S READING SURFACE: the record queryable plus the MOMENT.
//
// A metaobject holds what it DECLARES, and everything it declares is physical — attributes with
// fields behind them. A column that is CONSTRUCTED rather than stored belongs where the reading is,
// which is here; the tabular section arranges its owner reference exactly so (ibTabularQueryable).
//
// So this specialises the shared ibRecordQueryable in one respect: it vends one more column beside
// the attributes. Nothing in the shared surface knows moments exist.
// ==========================================================================
class BACKEND_API ibRecorderQueryable : public ibRecordQueryable<ibValueMetaObjectRecordDataRecorderRef> {
public:
	explicit ibRecorderQueryable(const ibValueMetaObjectRecordDataRecorderRef* meta);

	// The attributes, then the moment — a query naming it resolves to the column that knows how to build
	// it. (Bodies in commonObjectMetaQuery.cpp.)
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override;

	// ⭐ …AND ITS RECORDS ARE ORDERED BY THE MOMENT: the date, then the reference standing at it — the moment's own
	// two columns (Max, 2026-09-29: "the reference takes all its sorting from the point in time").
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetSortParts() const override;

	// ⭐⭐ THE MOMENT AS A COLUMN — and it reads ITSELF.
	//
	// There is no such thing as a "synthetic column" in general: this one is the moment and nothing
	// else, which is why it is declared here rather than in the query tiers. Its identity is the
	// moment attribute's (name, id, type); its VALUE is stored nowhere, so the tagged read the codec
	// performs cannot describe it — and rather than teaching the codec about moments, the column
	// overrides the read and assembles the value out of the date and the reference, each of which is
	// read exactly as it is read anywhere else.
	//
	// ⭐ GIVEN ITS THREE ATTRIBUTES — the moment, and the date and the reference it lies in — so the one
	// class serves the document (PointInTime: Date, Reference) and the sequence (PointInTime: Period,
	// Recorder). It was two, the same body twice, and the sequence's read had learned to take an alias
	// (2026-09-18) while the document's had not.
	class BACKEND_API ibBackendColumnPointInTime : public ibBackendQueryColumn {
	public:
		ibBackendColumnPointInTime(const ibValueMetaObjectAttributePredefined* moment,
		                           const ibValueMetaObjectAttributePredefined* date,
		                           const ibValueMetaObjectAttributePredefined* reference)
			: m_moment(moment), m_date(date), m_reference(reference) {}

		ibString GetName()         const override;
		ibString GetSynonym()      const override;
		ibString GetPhysicalName() const override;
		ibQueryId GetColumnId()     const override;
		ibTypeDescription& GetTypeDesc() const override;
		bool     IsAvailable()     const override;   // the moment attribute's too — and so its owner's

		// WHERE IT LIES: nowhere of its own — in the DATE, then in the REFERENCE. Answering with their
		// layouts is what makes the existing mechanisms work on it: a sort emits date, then identifier
		// (a reference already sorts by its own two fields), and a comparison keys on the same ones.
		std::vector<ibColumnSlot> DescribeLayout() const override;

		// …and its KIND says why: synthetic — those fields are the date's and the reference's, and
		// they are the ones that write them.
		Kind GetColumnKind() const override { return Kind::Synthetic; }

		bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
		               class ibValue& retValue, class ibQueryResult& result, bool createData = false) const override;

		// …and it BINDS the same way: into the parts' fields, in the order the layout names them.
		// Nothing STORES a moment — a document stores its date and its reference, and the pair is the
		// moment — but a query WRITES one every time it compares against it (`WHERE Moment <= &Point`
		// decomposes lexicographically over exactly these fields), and that is the value it compares.
		void BindValue(class ibQueryStatement& statement, const class ibMetaData* metaData,
		               const class ibValue& value, int& position) const override;

		// …and its value is the moment attribute's.
		ibValue CreateValue() const override;
		ibValue AdjustValue() const override;
		ibValue AdjustValue(const ibValue& varValue) const override;
		const class ibMetaData* GetMetaData() const override;

	private:
		const ibValueMetaObjectAttributePredefined* m_moment;
		const ibValueMetaObjectAttributePredefined* m_date;
		const ibValueMetaObjectAttributePredefined* m_reference;
	};

private:
	std::shared_ptr<ibBackendColumnPointInTime> m_momentColumn;   // the document's: its PointInTime, in its Date and its Reference
};

// ==========================================================================
// ibValueMetaObjectRecordDataRecorderRef — A REF THAT RECORDS MOVEMENTS, AND THEREFORE SITS IN TIME.
//
// The metaobject twin of ibValueRecordDataObjectRecorderRef (the VALUE, below in this file — "ref
// with movements": posting, the register cascade, un-posting on a deletion mark). The value side has
// had this layer since 2026-05-25; the metaobject side never did, and its absence is what put the
// MOMENT on the shared base, from where a catalogue inherited a field it could not build.
//
// It sits beside the hierarchy layer, not above it: `MutableRef` splits into what RECORDS (this) and
// what is ARRANGED IN A TREE (…HierarchyMutableRef), and a metatype takes the one it is.
//
// Three things live here because they are one fact:
//   * the DATE — when it happened;
//   * the RECORD DESCRIPTION — which registers it writes into;
//   * the MOMENT — the date plus the record standing at it, which is how "everything up to THIS
//     document" is asked. It is not stored: it is CONSTRUCTED from the date and the reference
//     (m_momentColumn), and the codec reads a point in time out of the three fields those two have.
// ==========================================================================
// ⭐⭐ WHICH OF THE TWO A RECORDER WRITES — a TYPE, because it is a question with two answers and not
// a switch with an off position. A document declares two lists and writes two kinds of row, and
// everything that happens to them is one act: a set is created with the document's reference, filled
// by the posting handler, written when the posting ends and cleared with it. So the machinery is ONE
// and the only thing that varies is WHICH — which every caller now says out loud
// (`ibRecorderWrites::Sequences`) instead of a bare `true` that only a comment explained
// (Max, 2026-09-18: "the recorder's enum was not done nicely").
enum class ibRecorderWrites {
	Movements,   // the registers it posts MOVEMENTS to — what the document DID
	Sequences,   // the sequences it REGISTERS IN — that the document STANDS in an order
};

class BACKEND_API ibValueMetaObjectRecordDataRecorderRef : public ibValueMetaObjectRecordDataMutableRef {
public:

	// WHAT THIS DOCUMENT WRITES INTO, by list: the registers it posts movements to, or the sequences
	// it registers in. One door with the question as its argument — the two used to be two getters,
	// and a walk over both read as two `&` in front of two spellings of the same idea.
	ibMetaDescription& GetRecordDescription(ibRecorderWrites of) const {
		return of == ibRecorderWrites::Sequences
			? m_propertySequenceRecord->GetValueAsMetaDesc()
			: m_propertyRegisterRecord->GetValueAsMetaDesc();
	}
	// What becomes of the movements when the document is posted again or its posting undone (WriteObject). A deleted
	// document takes them with it whatever this says.
	ibDocumentRecordsDeletion GetRegisterRecordsDeletion() const { return m_propertyRegisterRecordsDeletion->GetValueAsEnum(); }

	// The NUMBER and the DATE — what a recorded fact is identified and placed by. They come as a pair:
	// a document is looked up by number and ordered by date, and both are indexed for that reason.
	ibValueMetaObjectAttributePredefined* GetDocumentNumber() const { return m_propertyAttributeNumber->GetMetaObject(); }
	ibValueMetaObjectAttributePredefined* GetDocumentDate() const { return m_propertyAttributeDate->GetMetaObject(); }
	// A document says which period its numbers restart in. Anything else that records a fact has one series.
	virtual ibNumberPeriodicity GetNumberPeriodicity() const { return ibNumberPeriodicity::ibNumberPeriodicity_Nonperiodical; }
	bool IsDocumentDate(const ibAppMetaId& id) const { return id == (*m_propertyAttributeDate)->GetAppMetaId(); }

	// ⚠ IT REACHES THE QUERY AND NOTHING ELSE. Deliberately absent from
	// FillArrayObjectByPredefinedAttribute — the list that becomes columns, object members and form
	// fields — so the moment gets no storage, appears on no form, and is not part of what a record is.
	// It is a way to ASK, not a thing to keep: the date and the reference it is built from are already
	// stored, and storing their pair again would be two answers to one question.
	ibValueMetaObjectAttributePredefined* GetPointInTime() const { return m_propertyAttributePointInTime->GetMetaObject(); }
	bool IsPointInTime(const ibAppMetaId& id) const { return id == (*m_propertyAttributePointInTime)->GetAppMetaId(); }

	// (THE MOMENT AS A COLUMN lives in the QUERYABLE — ibRecorderQueryable, below. A metaobject holds
	//  what it DECLARES, which is physical: the attributes and their properties. A column that is
	//  constructed rather than stored belongs where the reading happens, the same way a tabular
	//  section's owner reference belongs to ibTabularQueryable and not to the section metaobject. And so it
	//  is offered where a query is written — the queryable's columns — and in no source: a source lists
	//  the fields that are.)

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags) override;
	virtual bool OnLoadMetaObject(ibMetaData* metaData) override;
	virtual bool OnSaveMetaObject(int flags) override;
	virtual bool OnDeleteMetaObject() override;

	virtual bool OnBeforeRunMetaObject(int flags) override;
	virtual bool OnAfterRunMetaObject(int flags) override;

	virtual bool OnBeforeCloseMetaObject() override;
	virtual bool OnAfterCloseMetaObject() override;

	//descriptions...
	//
	// ⭐ A RECORDED FACT READS AS ITS NUMBER AND ITS MOMENT — which is exactly the pair this class owns,
	// so the sentence belongs here and not in each metatype that records one.
	virtual bool GenerateDataDesc(const ibValueDataObject* objValue, ibString& out) const override;
	// …its synonym and number, "from", and the moment.
	virtual bool GenerateDataDesc(ibDataDescParameter& out) const override {
		out = { GetSynonym() + ibT(" "), GetDocumentNumber(), ibT(" ") + ibString(_("from")) + ibT(" "), GetDocumentDate() };
		return true;
	}

	// …and two records in memory by their moment: the date, then the identity (ibRecorderQueryable::GetSortParts).
	virtual int CompareDataValues(const ibValueDataObject* lhs, const ibValueDataObject* rhs) const override;

protected:

	ibValueMetaObjectRecordDataRecorderRef();
	virtual ~ibValueMetaObjectRecordDataRecorderRef();

	// Additive contract — chains to MutableRef and adds the NUMBER and the DATE. The moment stays out,
	// for the reason on GetPointInTime.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		ibValueMetaObjectRecordDataMutableRef::FillArrayObjectByPredefinedAttribute(array);
		array.push_back(m_propertyAttributeNumber->GetMetaObject());
		array.push_back(m_propertyAttributeDate->GetMetaObject());
		return true;
	}

	// What a search runs over — the two a person actually looks a recorded fact up by.
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		array = { m_propertyAttributeNumber->GetMetaObject(), m_propertyAttributeDate->GetMetaObject() };
		return true;
	}

	// The "code" of a recorded fact is its NUMBER — what the picker shows and what a quick choice
	// matches against.
	virtual ibValueMetaObjectAttributeBase* GetAttributeForCode() const override { return m_propertyAttributeNumber->GetMetaObject(); }

	// Declare the main table (via the base) + the check before the update that its number is not narrowed.
	virtual void ContributeTables(ibSchemaSnapshot& out) const override;

	//load & save metaData from DB
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

protected:

	ibPropertyRecord* m_propertyRegisterRecord = ibPropertyObject::CreateProperty<ibPropertyRecord>(m_categoryData, ibT("ListRegisterRecord"), _("List register record"), _("The registers this document writes its movements to. For each one the document gets a record set (RegisterRecords.<Register>) addressed by its reference, filled by the posting handler and written when posting ends; a register not listed here cannot take this document as its recorder."));
	// ⭐ AND THE SEQUENCES IT REGISTERS IN — a list of its own beside the registers, because they are
	// two acts: a movement is what the document did, a registration is that it stands in an order.
	ibPropertySequenceRecord* m_propertySequenceRecord = ibPropertyObject::CreateProperty<ibPropertySequenceRecord>(m_categoryData, ibT("ListSequenceRecord"), _("List sequence record"), _("The sequences this document registers in. For each one the document gets a set of registrations (Sequences.<Sequence>) addressed by its reference, filled by the posting handler and written when posting ends; the sequence's border then moves by those rows. A sequence not listed here cannot take this document as its recorder."));
	// ⭐ THE MOVEMENTS ARE CLEARED, NOT COMPARED (Max, 2026-09-14): posting again clears what the document wrote and its
	// handler writes it anew — nothing tracks what changed. Whether the platform clears them is this property's to say;
	// an application that has not set it posts as it always has.
	ibPropertyEnum<ibValueEnumDocumentRecordsDeletion>* m_propertyRegisterRecordsDeletion =ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumDocumentRecordsDeletion>>(m_categoryData,
		ibT("RegisterRecordsDeletion"), _("Register records deletion"), _("What the platform does with the document's movements when it is posted again or its posting is undone. Automatically (the default): cleared before the posting handler runs and when the posting is undone. On undo posting: kept when posted again, cleared on undo. Never: the application clears them. A deleted document always takes its movements with it."), ibDocumentRecordsDeletion::ibDocumentRecordsDeletion_Automatically);
	// The number's type and length are the application's - shown and set as its type (ibPropertyPredefinedType).
	ibPropertyPredefinedType* m_propertyAttributeNumber = ibPropertyObject::CreateProperty<ibPropertyPredefinedType>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateString(ibT("Number"), ibGETTEXT_IN_CONTEXT("document attribute", "Number"), _("The document's number - what a person finds it by. Indexed; shown with the date in lists and links. Left empty, it is generated when the document is written; the object module's SetNewNumber handler may give it a prefix or take the numbering over."), 11, true, ibItemMode::ibItemMode_Item, ibSelectMode::ibSelectMode_Items, ibIndexingMode::ibIndexingMode_IndexWithAdditionalOrder));
	ibPropertyPredefined<>* m_propertyAttributeDate = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateDate(ibT("Date"), _("Date"), _("The document's date and time - when the fact happened. Documents are ordered by it, and it is the moment its movements stand at in the registers: a balance as of a moment counts the documents up to it."), ibDateFractions::ibDateFractions_DateTime, true, ibItemMode::ibItemMode_Item, ibSelectMode::ibSelectMode_Items, ibIndexingMode::ibIndexingMode_IndexWithAdditionalOrder));
	// The moment — registered like the date above, typed as the PointInTime value. See GetPointInTime
	// for why it never joins the predefined list.
	ibPropertyPredefined<>* m_propertyAttributePointInTime = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateSpecialType(ibT("PointInTime"), _("Point in time"), _("The document's moment: its date together with the document itself, so two documents of the same second are still ordered. Not stored - built from the date and the reference; passed to a register's virtual table it reads everything up to (or before) this very document."), value_to_clsid(ibT("PointInTime"))));

	// …and this kind's own source descriptor. THIS is the queryable that vends the MOMENT beside the
	// stored attributes — the reason the kinds have their own at all: a synthetic column belongs to a
	// KIND, and only the descriptor of that kind can hand it out.
	ibMetaCommandDescriptor<class ibRecorderQueryable, ibValueMetaObjectRecordDataRecorderRef> m_queryable{ this };

public:
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return m_queryable.GetQueryable(); }
};

//meta object with reference and deletion mark and group/object type and predefined values
class BACKEND_API ibValueMetaObjectRecordDataHierarchyMutableRef :
	public ibValueMetaObjectRecordDataMutableRef {
	public:

	ibValueMetaObjectAttributePredefined* GetDataPredefinedName() const { return m_propertyAttributePredefined->GetMetaObject(); }
	virtual bool IsDataPredefinedName(const ibAppMetaId& id) const { return id == (*m_propertyAttributePredefined)->GetAppMetaId(); }

	ibValueMetaObjectAttributePredefined* GetDataCode() const { return m_propertyAttributeCode->GetMetaObject(); }
	virtual bool IsDataCode(const ibAppMetaId& id) const { return id == (*m_propertyAttributeCode)->GetAppMetaId(); }

	ibValueMetaObjectAttributePredefined* GetDataDescription() const { return m_propertyAttributeDescription->GetMetaObject(); }
	virtual bool IsDataDescription(const ibAppMetaId& id) const { return id == (*m_propertyAttributeDescription)->GetAppMetaId(); }

	ibValueMetaObjectAttributePredefined* GetDataParent() const { return m_propertyAttributeParent->GetMetaObject(); }
	virtual bool IsDataParent(const ibAppMetaId& id) const { return id == (*m_propertyAttributeParent)->GetAppMetaId(); }

	ibValueMetaObjectAttributePredefined* GetDataIsFolder() const { return m_propertyAttributeIsFolder->GetMetaObject(); }
	virtual bool IsDataFolder(const ibAppMetaId& id) const { return id == (*m_propertyAttributeIsFolder)->GetAppMetaId(); }

	// THE ITEMS' OWNER — the attribute a list owner is kept in; a catalog has it (switched off while it declares no
	// owner), the charts have none.
	virtual ibValueMetaObjectAttributePredefined* GetDataOwner() const { return nullptr; }

	// What a parent may be here — THE declaration, and the one the query tier reads through the
	// queryable (it overrides the base's `eNone`). Asked wherever a parent is CHOSEN or IMPLIED — the
	// select mode of the Parent field, the "create inside this node" rule, the list a folder picker
	// shows, and whether a list walks levels at all.
	virtual ibHierarchyType GetHierarchyType() const override { return m_propertyHierarchyType->GetValueAsEnum(); }

	// A hierarchy of ITEMS — a chart of accounts — has no separate container kind: every node is the same
	// thing, and any node may hold children. Asking this instead of comparing the enum keeps the question
	// readable at the call sites that only care which of the two it is.
	bool IsItemHierarchy() const { return GetHierarchyType() == ibHierarchyType::eItems; }

	// Does the ENGINE navigate a tree here — level fetch, drill, hierarchy folding? Only the two real
	// hierarchies: items, and folders (the same tree with a folder kind). A parent recorded without a
	// hierarchy (ParentOnly, no longer offered) answers NO: nothing is built on it unless someone asks
	// for it in a query or a grouping.
	bool IsHierarchical() const {
		const ibHierarchyType type = GetHierarchyType();
		return type == ibHierarchyType::eItems || type == ibHierarchyType::eFolders;
	}

	// Is there a PARENT FIELD at all? True for the three arrangements that record one; only `None`
	// has no parent to speak of. Separate from IsHierarchical on purpose — storing a parent and
	// navigating one are different claims.
	bool HasParentLink() const { return GetHierarchyType() != ibHierarchyType::eNone; }

	// Are there FOLDERS — a second kind of node whose whole purpose is to contain? Only the
	// folders-and-items arrangement has them.
	bool HasFolders() const { return GetHierarchyType() == ibHierarchyType::eFolders; }

	// TURN THE DECLARATION INTO THE TWO PREDEFINED ATTRIBUTES IT GOVERNS.
	//
	// Parent's SELECT MODE is where every consumer already looks — choosing a parent, drawing the
	// picker and greying the field all read GetSelectMode(), so none of them has to learn about
	// hierarchy types.
	//
	// And PRESENCE, which is the part a boolean-plus-enum could not express: an attribute that this
	// arrangement has no use for is not present in this application, which is exactly what
	// metaDisableFlag says (the same flag a catalog with no owner puts on Owner, and an independent
	// register on Recorder). The flag alone does not reach the schema — the list that becomes columns
	// asks the same two questions itself (FillArrayObjectByPredefinedAttribute), so a flat catalog
	// stops carrying a parent it can never fill.
	void ApplyHierarchyType() {
		(*m_propertyAttributeParent)->SetSelectMode(HasFolders()
			? ibSelectMode::ibSelectMode_Folders
			: ibSelectMode::ibSelectMode_Items);

		auto present = [](ibValueMetaObjectAttributePredefined* attribute, bool exists) {
			if (attribute == nullptr) return;
			if (exists) attribute->ClearFlag(metaDisableFlag);
			else        attribute->SetFlag(metaDisableFlag);
		};
		present(GetDataParent(),   HasParentLink());   // nothing to point at only in a flat list
		present(GetDataIsFolder(), HasFolders());      // no folders unless folders ARE the arrangement
	}

	// Declared by the OWNER of the hierarchy, so a subclass whose nodes are all of one kind (a chart
	// of accounts) states it once at construction instead of leaving it to the user to discover.
	void SetHierarchyType(ibHierarchyType type) {
		m_propertyHierarchyType->SetValue(type);
		ApplyHierarchyType();
	}

	// How a reference to an item reads - by its Description or by its Code (ibDataPresentation). Read by
	// the presentation template below, which every road that shows a reference is built from.
	ibDataPresentation GetReferencePresentation() const { return m_propertyDataPresentation->GetValueAsEnum(); }
	// …stated by a kind that is named by its code (a chart of accounts) at construction; a loaded
	// application's own choice replaces it.
	void SetReferencePresentation(ibDataPresentation presentation) { m_propertyDataPresentation->SetValue(presentation); }
	// …and the attribute that IS the presentation: what a reference reads as, and what a list of the
	// items is ordered by (ibCreateHierarchyList's presentation column) - one declaration, both roads.
	ibValueMetaObjectAttributePredefined* GetDataPresentationAttribute() const {
		return GetReferencePresentation() == ibDataPresentation_Code ? GetDataCode() : GetDataDescription();
	}

	// A catalog / chart IS hierarchical by its class — it returns its parent attribute (the record queryable forwards
	// here, no cast). Body in commonObjectMetaQuery.cpp (attribute→column upcast complete there).
	virtual std::shared_ptr<const ibBackendQueryColumn> GetHierarchyColumn() const override;

	// CATALOG variant — reference / deletion mark / data version / predefined name / parent / is-folder hidden;
	// code / description / attributes visible. Fills its columns directly. Body in commonObjectAction.cpp.
	virtual void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const override;

	virtual bool HasQuickChoice() const { return m_propertyQuickChoice->GetValueAsBoolean(); }

	ibValueMetaObjectRecordDataHierarchyMutableRef();
	virtual ~ibValueMetaObjectRecordDataHierarchyMutableRef();

	enum { eAddFolder = 27 };   // this source's OWN folder command (adds to the inherited writeable set)

	// source COMMANDS — the base writeable set PLUS AddFolder (gated by the source having a folder column, so a
	// flat catalog reaching here shows no folder command). CallAsCommand handles eAddFolder (new folder) and
	// delegates the rest to the base. Bodies in objectList.cpp.
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	// The row's state picture: a group is the folder, the rest the base's record — each marked for deletion or not.
	// An arrangement without groups has no folder cell, and its rows are records (commonObjectAction.cpp).
	virtual ibPictureId GetRowPicture(const ibRowMetaValues& rowValues) const override;
	virtual void CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, ibBackendValueForm* srcForm) const override;

	//process choice
	virtual bool ProcessChoice(ibBackendControlFrame* ownerValue,
		const ibFormRequest& request = ibFormRequest()) const;

	// ResolveChild — inherited from ibValueMetaObjectRecordDataRef unchanged (it was copied here verbatim,
	// comments included, and neither intermediate class re-declares it).

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterRunMetaObject(int flags);

	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

	//descriptions...
	//
	// ⭐⭐ HOW A ROW OF ANY OF THEM READS — ONE implementation, here, because it was one sentence copied
	// three times. A catalog, a chart of accounts and a chart of characteristic types all say the same
	// thing: in the studio the DECLARED form (the empty reference, or a predefined value written as
	// `CatalogRef.Goods.Chair`), and at run time the row's own `Description` — the very attribute this
	// class owns. Three copies meant three places to fix and three chances to drift; the families that
	// genuinely read differently (a document by number and date, an enumeration by its member) say so on
	// THEIR base, which is what a base is for (Max, 2026-08-29: *"it is duplicated in all of them except
	// the base classes — it can be left in the base"*, and *"we require it of the base metadata — base
	// enumeration, base hierarchy, base document — and each overrides it at its own level"*).
	virtual bool GenerateDataDesc(const ibValueDataObject* objValue, ibString& out) const override;
	// …its Description, or its Code where the kind is named by it (DataPresentation) - and nothing around it.
	virtual bool GenerateDataDesc(ibDataDescParameter& out) const override {
		out = { ibEmptyString, GetDataPresentationAttribute() };
		return true;
	}

	// …and two rows in memory by what they are presented by, then the identity (ibRecordQueryable::GetSortParts,
	// from the template above).
	virtual int CompareDataValues(const ibValueDataObject* lhs, const ibValueDataObject* rhs) const override;

	//is predefined value?
	bool HasPredefinedValue(const ibGuid& valueGuid) const { return FindPredefinedValue(valueGuid) != nullptr; }
	bool HasPredefinedValue(const ibString& strPredefinedName) const { return FindPredefinedValue(strPredefinedName) != nullptr; }

	// value(...) — the hierarchy level adds PREDEFINED items on top of the record base's EmptyRef: member ==
	// "EmptyRef" → the empty reference; else FindPredefinedValue(member) → a reference to that predefined item;
	// false on an unknown member (the query engine throws). (Body in commonObjectMetaQuery.cpp.)
	virtual bool ResolveQueryConstant(const ibString& member, ibValue& out) const override;

	//create associate value
	ibValuePtr<ibValueRecordDataObjectHierarchyRef> CreateObjectValue(ibObjectMode mode) const;
	// `newObject` as in the record base's CreateObjectValue(guid, newObject): an item or a folder written under that guid.
	ibValuePtr<ibValueRecordDataObjectHierarchyRef> CreateObjectValue(ibObjectMode mode, const ibGuid& guid, bool newObject = false) const;
	ibValuePtr<ibValueRecordDataObjectHierarchyRef> CreateObjectValue(ibObjectMode mode, ibValueRecordDataObjectRef* objSrc, bool generate = false) const;

	//copy associate value
	ibValuePtr<ibValueRecordDataObjectHierarchyRef> CopyObjectValue(ibObjectMode mode, const ibGuid& guid) const;

#pragma region _form_builder_h_
	//support form 
	virtual ibFormPtr<ibBackendValueForm> GetFolderForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
	virtual ibFormPtr<ibBackendValueForm> GetFolderSelectForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
#pragma endregion 

	// ⭐ THE DOOR AN ITEM IS DECLARED THROUGH — given in the node form of the one schema (the window's, MCP's): its fields
	// and the whole of what it declares beyond them (no cell, nothing declared; no section, its rows the data's), checked
	// against the columns its kind offers (GetPredefinedDesc) and against where its hierarchy lets it stand BEFORE anything
	// changes: refused, it raises naming the item, and every item is as it was. Append makes one more item and says which:
	// its guid; it declares its kind's default where it must declare and was given nothing, and with no code it takes the
	// one after the greatest declared. Set changes the item of that guid whole, or makes one more of it (the studio's Copy).
	ibGuid AppendPredefinedValue(const ibPredefinedItemDescription& item);
	void SetPredefinedValue(const ibPredefinedItemDescription& item);
	void DeletePredefinedValue(const ibGuid& predefinedGuid);

	// The item of that guid, or of that name, as the application keeps it — null when none.
	const ibPredefinedItemDescription* FindPredefinedValue(const ibGuid& predefinedGuid) const { return m_predefinedDesc.FindItem(predefinedGuid); }
	const ibPredefinedItemDescription* FindPredefinedValue(const ibString& predefinedName) const { return m_predefinedDesc.FindItem(predefinedName); }

	//predefined values
	const std::vector<ibPredefinedItemDescription>& GetPredefinedValueArray() const { return m_predefinedDesc.m_items; }

	// ⭐⭐ THE ONE SCHEMA OF THE PREDEFINED ITEMS, AS ASKED NOW — the description kept (m_predefinedDesc), its form written
	// into it first, read off the tables this object declares at this moment: a parent where the items stand under one
	// another, folders where they are told apart, the next code, every attribute of its row and every section, and the
	// types a type is chosen among. Asked by everything that declares or shows an item: the door, the studio's window,
	// MCP. What it answered may be behind by the next question; the apply's check judges the facts (ContributeTables).
	const ibPredefinedDescription& GetPredefinedDesc();

protected:

	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;

	// Declare the main table (via the base) + the predefined items as its SEED rows, read straight off the description
	// kept (m_predefinedDesc: cells keyed by column id; the builder diffs by uuid + cells), and the rows of the sections
	// they declare.
	virtual void ContributeTables(ibSchemaSnapshot& out) const override;

	//load & save metaData from DB
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	//create empty object
	virtual ibValuePtr<ibValueRecordDataObjectHierarchyRef> CreateObjectRefValue(ibObjectMode mode, const ibGuid& objGuid = ibNullGuid) const = 0; //create object and read by guid — born owned
	virtual ibValuePtr<ibValueRecordDataObjectRef> CreateObjectRefValue(const ibGuid& objGuid = ibNullGuid) const final;

protected:

	// Additive predefined-attribute contract (see base). Hierarchy
	// adds Predefined / Code / Description / Parent / IsFolder on top
	// of MutableRef's Reference + DeletionMark + DataVersion.
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const override {
		ibValueMetaObjectRecordDataMutableRef::FillArrayObjectByPredefinedAttribute(array);
		array.push_back(m_propertyAttributePredefined->GetMetaObject());
		array.push_back(m_propertyAttributeCode->GetMetaObject());
		array.push_back(m_propertyAttributeDescription->GetMetaObject());
		// PARENT ONLY WHERE THERE IS A PARENT LINK — the same question IsFolder below answers, one step up. A
		// flat catalog points at nothing, yet it offered Parent in its field tree and kept a column nobody
		// could fill. The readers ask the same HasParentLink() (the Add command, the delete that re-parents the
		// children); the object forms' explorers drop it by the flag (ApplyHierarchyType, AppendColumn).
		if (HasParentLink())
			array.push_back(m_propertyAttributeParent->GetMetaObject());
		// ⭐ ISFOLDER ONLY WHERE THERE ARE FOLDERS — the way every register's list says what it is made of
		// (an accumulation register lists RecordType only for balances, a catalog its Owner only when it has
		// one). Listed always, a chart of accounts offered `IsFolder` in every field tree while a query's find
		// by name refused it, and a filter on it answered "unknown attribute 'IsFolder'" (2026-09-29).
		//
		// The readers ask the same question: a record without folders is always an item (ReadData, the
		// object's own values, the Add command's anchor), and the schema stops declaring the column — the
		// differ drops it, like any attribute that leaves.
		if (HasFolders())
			array.push_back(m_propertyAttributeIsFolder->GetMetaObject());
		return true;
	}

	//searched array 
	virtual bool FillArrayObjectBySearched(std::vector<ibValueMetaObjectAttributeBase*>& array) const {

		array = {
			m_propertyAttributeCode->GetMetaObject(),
			m_propertyAttributeDescription->GetMetaObject(),
		};

		return true;
	}

	// THE SHAPE OF THE HIERARCHY — what a parent is allowed to be.
	//
	// A catalog nests items inside FOLDERS; a chart of accounts subordinates an account to another
	// ACCOUNT. Both are the same storage (a Parent column and an IsFolder flag), and the display
	// layer already copes with either — a node is a container when it is a folder OR when it has
	// children. What differs is only what a Parent field ACCEPTS, so this is a declaration rather
	// than a second mechanism, and switching it is not a restructuring.
	//
	// Default is Folders, which is what every existing metaobject already behaves like.
	//
	// A CATEGORY OF ITS OWN: under Common this read as one more field beside Name / Synonym / Comment,
	// while it is the single declaration that decides whether the object has a tree at all, what a
	// parent may be, and whether Parent and IsFolder exist as columns. It governs an area, so it is
	// shown as one — and the settings that belong to the same subject have a place to land next to it.
	ibPropertyCategory* m_categoryHierarchy = ibPropertyObject::CreatePropertyCategory(ibT("Hierarchy"), _("Hierarchy"));
	ibPropertyEnum<ibValueEnumHierarchyType>* m_propertyHierarchyType = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumHierarchyType>>(m_categoryHierarchy, ibT("HierarchyType"), _("Hierarchy type"), _("How the values are arranged. Folders (the default): folders hold items and other folders, and the list walks them as a tree. Items: every value is an item, and any item may stand under another (a chart of accounts) - the same tree without folders. No hierarchy: no parent at all. It decides what Parent may point to and whether IsFolder exists."), ibHierarchyType::eFolders);

	// HOW AN ITEM READS wherever a reference to it is shown - see ibDataPresentation.
	ibPropertyEnum<ibValueEnumDataPresentation>* m_propertyDataPresentation = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumDataPresentation>>(m_categoryPresentation, ibT("DataPresentation"), _("Data presentation"), _("How a reference to an item reads wherever it is shown - in a field, a list, a report: by its Description (the default for a catalog) or by its Code (the default for a chart of accounts, whose accounts are named by their numbers)."), ibDataPresentation_Description);

	//create default attributes
	ibPropertyPredefined<>* m_propertyAttributePredefined = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateString(ibT("PredefinedName"), _("Predefined name"), _("The name of an item the application itself declares (a predefined item) - what code refers to it by, as Catalogs.<Name>.<PredefinedName>. Empty for items created by users; a predefined item cannot be deleted."), 150, ibItemMode::ibItemMode_Folder_Item));
	// The code's and the description's type and length are the application's - shown and set as their type
	// (ibPropertyPredefinedType); the description is a string alone.
	ibPropertyPredefinedType* m_propertyAttributeCode = ibPropertyObject::CreateProperty<ibPropertyPredefinedType>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateString(ibT("Code"), _("Code"), _("The item's code - a short identifier a person types or searches by. Indexed. Left empty, it is generated when the item is written; the object module's SetNewCode handler may give it a prefix or take the numbering over."), 8, true, ibItemMode::ibItemMode_Folder_Item, ibSelectMode::ibSelectMode_Items, ibIndexingMode::ibIndexingMode_IndexWithAdditionalOrder));
	ibPropertyPredefinedType* m_propertyAttributeDescription = ibPropertyObject::CreateProperty<ibPropertyPredefinedType>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateString(ibT("Description"), ibGETTEXT_IN_CONTEXT("item name", "Description"), _("The item's name - what it is shown as wherever a reference to it appears: in fields, lists, reports and printed forms. Indexed, and searched by in quick choice."), 150, true, ibItemMode::ibItemMode_Folder_Item, ibSelectMode::ibSelectMode_Items, ibIndexingMode::ibIndexingMode_IndexWithAdditionalOrder), { g_valueStringCLSID });
	ibPropertyPredefined<>* m_propertyAttributeParent = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateEmptyType(ibT("Parent"), _("Parent"), _("The folder or item this one sits under. What it may point to follows the hierarchy type: a folder in a folders-and-items hierarchy, any item in an items hierarchy. Empty: the item is at the top level."), ibItemMode::ibItemMode_Folder_Item, ibSelectMode::ibSelectMode_Folders, ibIndexingMode::ibIndexingMode_Index));
	ibPropertyPredefined<>* m_propertyAttributeIsFolder = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateBoolean(ibT("IsFolder"), _("Is folder"), _("Set on a folder of a folders-and-items hierarchy: a folder only holds other items and folders, and carries only the attributes whose use says folders. Decided when the object is created and not changed afterwards."), ibItemMode::ibItemMode_Folder_Item));

	// ⭐⭐ THE PREDEFINED ITEMS — ONE DESCRIPTION, the application's: read and written with it (ReadData / WriteData),
	// the seed built of it (ContributeTables), shown and checked through GetPredefinedDesc. Its items are what a
	// declaration owns beyond the name — a characteristic's Type, an account's side, flags and analytics, a calculation
	// type's related types: set as data they do not travel with the application (#278). A reference is held as what it
	// is in an application, a DECLARATION (ibValuePredefined), packed as every value travels, so loading a
	// application never builds runtime; the seed makes it live (ibMaterializePredefinedValue). Kept whole and written
	// whole, the application's and the wire's alike: the items, and the form they are declared with as it was last
	// asked (GetPredefinedDesc writes it); what they must declare is each kind's check before the update (ContributeTables).
	ibPredefinedDescription m_predefinedDesc;

	// …and this kind's own source descriptor — typed to the HIERARCHY kind, registered by it
	// (a catalogue, a chart of accounts, a chart of characteristic types, a job all read through it).
	ibMetaCommandDescriptor<ibRecordQueryable<ibValueMetaObjectRecordDataHierarchyMutableRef>, ibValueMetaObjectRecordDataHierarchyMutableRef> m_queryable{ this };

public:
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return m_queryable.GetQueryable(); }
};

// ibRegisterDataQueryable — the L3 queryable for the register family (its main
// "records" relation). The register no longer IS a queryable; it VENDS this adapter,
// which forwards navigation to the register's own query methods. (Slices are separate
// transient queryables; this is the persistent main one.)
class BACKEND_API ibRegisterDataQueryable : public ibBackendQueryable {
public:
	explicit ibRegisterDataQueryable(const ibValueMetaObjectRegisterData* meta) : m_meta(meta) {}
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override;   // identity (recorder+line / period) ++ dims ++ generic attrs
	virtual ibString GetQueryTableName() const override;
	virtual ibString GetQueryName() const override;   // the metaobject's user-facing name (change ledger)
	virtual const ibMetaData* GetMetaData() const override;                      // metadata context for column-based value reads
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetPrimaryKeyColumns() const override;   // recorder+line+period / period+dims
	virtual const ibValueMetaObjectGenericData* GetSourceMetaObject() const override;   // = m_meta (body in .cpp — the metaobject type is complete there)
	virtual const ibUniqueKey& GetQueryTableGuid() const override;   // …its key and number, off the same m_meta
	virtual ibQueryId GetQueryTableId() const override;
	virtual ibClassId GetClassType() const override;                   // its record key's
	virtual bool CanRead() const override;                           // its register's Read — what its readings are read under
private:
	const ibValueMetaObjectRegisterData* m_meta;
};

// (The totals-table identity holder moved to registerQueryLowering.h, beside the rest of what the
// three registers share — it is register machinery, not part of the object family.)

//meta object with key
class BACKEND_API ibValueMetaObjectRegisterData :
	public ibValueMetaObjectGenericData, public ibBackendQueryableHolder {
	public:

	// A MANAGER, RECORD SETS AND A SELECTION, and no reference at all — a register
	// has no identity of its own to point at: its rows belong to whatever recorded
	// them. That is exactly why `InformationRegisterRef` must not exist, and why
	// the family registration skips it without anybody listing the exceptions.
	static constexpr unsigned s_features =
		ibMetaFeature_Manager | ibMetaFeature_RecordSet | ibMetaFeature_Selection;

	// …AND IT GOES INTO A SECTION LIKE ANY STORED KIND. The record-data line below said so for "all
	// three register families" and a register is not record data, so none of them could: the payroll
	// demo's benefit applications were reachable only through All operations (2026-09-11). A click on
	// the section's button runs the generic Execute every data metaobject has — it opens the list.
	virtual bool IsInterfaceAllowed() const override { return true; }

protected:
	ibValueMetaObjectRegisterData();
	virtual ~ibValueMetaObjectRegisterData();
public:

	// The metaobject VENDS its main queryable; it does NOT navigate itself.
	// ibRegisterDataQueryable (a friend) owns the navigation, from this register's
	// primitives (FindAnyAttributeObjectByFilter / GetPhysicalTableName / HasRecorder /
	// HasPeriod / GetRegister* / GetGenericDimensionArrayObject). Slices are separate.
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return m_queryable.GetQueryable(); }
	friend class ibRegisterDataQueryable;

	// L4 query-source registration — the register IS a queryable holder; it passes `this`.
	virtual bool OnAfterRunMetaObject(int flags) override;
	virtual bool OnBeforeCloseMetaObject() override;

#pragma region access_generic
	virtual bool AccessRight_Show() const { return AccessRight_Read(); }
	virtual bool AccessRight_Modify() const { return AccessRight_Write(); }
	virtual bool AccessRight_Erase() const { return AccessRight_Delete(); }
	// A register is a SET, addressed by its recorder — the exception to the row-controlled default:
	// its rights control the TABLE, so an empty set stays a normal state and no row count is ever
	// read as a verdict on rights. The row filter still applies: an RLS handler that refuses a
	// movement fails the INSERT, and the posting that produced it fails with it.
	virtual bool IsAccessPerRecord() const override { return false; }
#pragma endregion

	IB_DECLARE_RWD_ROLE_TRIPLET()

	ibValueMetaObjectAttributePredefined* GetRegisterActive() const { return m_propertyAttributeLineActive->GetMetaObject(); }
	bool IsRegisterActive(const ibAppMetaId& id) const { return id == (*m_propertyAttributeLineActive)->GetAppMetaId(); }
	ibValueMetaObjectAttributePredefined* GetRegisterPeriod() const { return m_propertyAttributePeriod->GetMetaObject(); }
	bool IsRegisterPeriod(const ibAppMetaId& id) const { return id == (*m_propertyAttributePeriod)->GetAppMetaId(); }
	ibValueMetaObjectAttributePredefined* GetRegisterRecorder() const { return m_propertyAttributeRecorder->GetMetaObject(); }
	bool IsRegisterRecorder(const ibAppMetaId& id) const { return id == (*m_propertyAttributeRecorder)->GetAppMetaId(); }
	ibValueMetaObjectAttributePredefined* GetRegisterLineNumber() const { return m_propertyAttributeLineNumber->GetMetaObject(); }
	bool IsRegisterLineNumber(const ibAppMetaId& id) const { return id == (*m_propertyAttributeLineNumber)->GetAppMetaId(); }

	// (The register's uniqueness key — recorder+line+period / period+dimensions — is vended by
	// its queryable, ibRegisterDataQueryable::GetPrimaryKeyColumns, not a per-attribute flag.)

	// ⭐⭐ WHICH ATTRIBUTE IS THIS COLUMN? — `FindAnyAttributeObjectByFilter(id)`, further down this
	// class. It exists, it is the ECONOMICAL form (one walk over the children, the id compared as it
	// goes, a clsid filter deciding what counts — no array built, nothing allocated), over the same
	// children the register's list is made of (GetGenericAttributeArrayObject).
	//
	// Said here because both registers grew a hand-written list to answer it instead — period,
	// dimensions, resources — and both lists were short: one did not know the recorder or the line
	// number, the other did not know the analytics slots. An id nobody recognised was then published as
	// a plain synthetic column, which carries no picture and does not say it holds a REFERENCE, so the
	// same field unfolded on the register one node up and refused to unfold here.

	///////////////////////////////////////////////////////////////////

#pragma region __generic_h__

	using ibValueMetaObjectCompositeData::GetGenericAttributeArrayObject;
	//attribute
	virtual std::vector<ibValueMetaObjectAttributeBase*> GetGenericAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectBySharedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaDimensionCLSID, g_metaResourceCLSID, g_metaAttributeCLSID });
		return array;
	}

	//Dimension
	virtual std::vector<ibValueMetaObjectAttributeBase*> GetGenericDimensionArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		FillArrayObjectByDimension(array);
		return array;
	}


#pragma endregion
#pragma region __array_h__

	//any attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetAnyAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectBySharedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaDimensionCLSID, g_metaResourceCLSID, g_metaAttributeCLSID });
		return array;
	}

	//dimension
	std::vector<ibValueMetaObjectDimension*> GetDimensionArrayObject(
		std::vector<ibValueMetaObjectDimension*> array = std::vector<ibValueMetaObjectDimension*>()) const {
		FillArrayObjectByFilter<ibValueMetaObjectDimension>(array, { g_metaDimensionCLSID });
		return array;
	}

	//resource
	std::vector<ibValueMetaObjectResource*> GetResourceArrayObject(
		std::vector<ibValueMetaObjectResource*> array = std::vector<ibValueMetaObjectResource*>()) const {
		FillArrayObjectByFilter<ibValueMetaObjectResource>(array, { g_metaResourceCLSID });
		return array;
	}

	//attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		// The copies come along: the studio tree lists what an object HAS, and a shared
		// attribute it carries is one of those — visible where it lives, and edited only
		// where it was declared.
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}

	// Build a composite-key Pair seeded with this register's dimension
	// list.  ibUniqueKeyPair itself is metadata-agnostic (just carries
	// the metaId → ibValue map); these helpers are the canonical "make
	// me a Pair from this register" entry points.
	ibUniqueKeyPair CreateUniqueKeyPair() const {
		ibRowMetaValues values;
		for (const auto* attr : GetGenericDimensionArrayObject())
			values.insert_or_assign(attr->GetColumnId(), attr->CreateValue());
		return ibUniqueKeyPair(values);
	}

	// Same, but the caller already has dimension values to copy in
	// (filtered to dimensions actually owned by this register).
	ibUniqueKeyPair CreateUniqueKeyPair(const ibRowMetaValues& keyValues) const {
		ibRowMetaValues values;
		for (const auto* attr : GetGenericDimensionArrayObject()) {
			const auto it = keyValues.find(attr->GetColumnId());
			if (it != keyValues.end())
				values.insert_or_assign(attr->GetColumnId(), it->second);
		}
		return ibUniqueKeyPair(values);
	}

#pragma endregion
#pragma region __filter_h__

	//any attribute 
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAnyAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, { g_metaDimensionCLSID, g_metaResourceCLSID, g_metaAttributeCLSID, g_metaPredefinedAttributeCLSID, g_metaSharedAttributeColumnCLSID });
	}

	//dimension
	template <typename _T1>
	ibValueMetaObjectDimension* FindDimensionObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectDimension>(id, { g_metaDimensionCLSID });
	}

	//resource
	template <typename _T1>
	ibValueMetaObjectResource* FindResourceObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectResource>(id, { g_metaResourceCLSID });
	}

	// ⚠ THE TEMPLATE ARGUMENT AND THE FILTER MUST NAME THE SAME THING — they said Resource and
	// Attribute. Copied from the resource finder directly above with only the clsid edited, and nothing
	// can catch that: inside FindObjectByFilter the child is handed over by an unchecked
	// `static_cast<_T1*>`, guarded ONLY by this hand-written clsid list. It survived because
	// Resource : Attribute : AttributeBase is a single chain with ibValueMetaObject first, so the
	// adjustment happened to be zero — ABI luck, not a guarantee, and the same shape once made a
	// constant stop being a column (an attribute inherits ibBackendQueryColumn as a LATER base, where
	// the offset is not zero).
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, { g_metaAttributeCLSID });
	}

#pragma endregion 

	//has record manager 
	virtual bool HasRecordManager() const { return false; }

	//has recorder and period
	virtual bool HasPeriod() const { return false; }
	virtual bool HasRecorder() const { return true; }

	// The unit a record's period is kept to — as written, to the second, unless the register says otherwise.
	virtual ibTotalsPeriod GetPeriodicityUnit() const { return ibTotalsPeriod::Second; }

	// Born owned, like the record data objects above (CreateRecordDataObjectValue says why).
	ibValuePtr<ibValueRecordKeyObject> CreateRecordKeyObjectValue() const;
	// Build a record key POPULATED from a set of dimension values (a register-list row → its key).
	ibValuePtr<ibValueRecordKeyObject> CreateRecordKeyObjectValue(const ibRowMetaValues& keyValues) const;
	// …or from the key a SCRIPT says, by name: `CreateRecordKey(New Structure("Item", item))` — a Structure, or
	// nothing for the empty key. A name that is not one of the register's dimensions is refused with it.
	ibValuePtr<ibValueRecordKeyObject> CreateRecordKeyObjectValue(const ibValue& key) const;

	ibValuePtr<ibValueRecordSetObject> CreateRecordSetObjectValue(bool needInitialize = true) const;
	ibValuePtr<ibValueRecordSetObject> CreateRecordSetObjectValue(const ibUniqueKeyPair& uniqueKey, bool needInitialize = true) const;
	ibValuePtr<ibValueRecordSetObject> CreateRecordSetObjectValue(ibValueRecordSetObject* source, bool needInitialize = true) const;

	ibValuePtr<ibValueRecordSetObject> CopyRecordSetObjectValue(const ibUniqueKeyPair& uniqueKey);

	ibValuePtr<ibValueRecordManagerObject> CreateRecordManagerObjectValue() const;
	ibValuePtr<ibValueRecordManagerObject> CreateRecordManagerObjectValue(const ibUniqueKeyPair& uniqueKey) const;
	ibValuePtr<ibValueRecordManagerObject> CreateRecordManagerObjectValue(ibValueRecordManagerObject* source) const;

	ibValuePtr<ibValueRecordManagerObject> CopyRecordManagerObjectValue(const ibUniqueKeyPair& uniqueKey) const;

	// This register's OWN command ids (class-scoped). eEditValue bakes the front inline-edit flag.
	enum {
		eAddValue = 1,
		eCopyValue,
		eEditValue = 3 | eStartEditingFlag,
		eDeleteValue = 4,
	};

	// ---- Source COMMAND surface (the descriptor forwards each call here). A register is its OWN family (no shared
	// record base), so these are FRESH virtuals. GetCommandCollection lists Add/Copy/Edit/Delete only for a register
	// WITHOUT a recorder (an independent record-manager register); a recorder-based register (document movements)
	// shows none. Execute / open run through the record manager (by the row's key). Bodies in objectList.cpp.
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const;
	virtual void CallAsCommand(ibActionId id, const ibUniqueKey& anchor, const ibUniqueKey& key, ibBackendValueForm* srcForm) const;
	virtual void ShowValueByKey(const ibUniqueKey& key, ibBackendValueForm* srcForm) const;
	// SELECT value — a register has no single reference; its picker value IS the composite RECORD KEY built from
	// the row's dimension cells (the whole value map). Body in objectList.cpp.
	virtual ibValue GetSelectValue(const ibRowMetaValues& rowValues) const;
	// ITEM KEY — a register has SEVERAL key columns; its identity is the COMPOSITE record key built from the row's
	// dimension cells (CreateUniqueKeyPair). commonObjectAction.cpp.
	virtual ibUniqueKey GetItemKey(const ibRowMetaValues& rowValues) const;
	// The row's state picture: the record, or the same shaded when it is not active. commonObjectAction.cpp.
	virtual ibPictureId GetRowPicture(const ibRowMetaValues& rowValues) const;
	// REGISTER variant — all columns (dimensions / resources / period …) visible by default. commonObjectAction.cpp.
	virtual void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const;

	virtual ibClassId ResolveChild(const ibClassId& clsid) const {
		if (clsid == g_metaDimensionCLSID ||
			clsid == g_metaResourceCLSID ||
			clsid == g_metaAttributeCLSID)
			return clsid;
		return ibValueMetaObjectGenericData::ResolveChild(clsid);
	}

	//meta events
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();

	//module manager is started or exit 
	virtual bool OnBeforeRunMetaObject(int flags);
	virtual bool OnAfterCloseMetaObject();

#pragma region _form_builder_h_
	//support form 
	virtual ibFormPtr<ibBackendValueForm> GetListForm(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) const = 0;
#pragma endregion 

	//special functions for DB
	virtual ibString GetPhysicalTableName() const;

	// (no table-data dump / restore here — the orchestrator moves rows off the application's ContributeTables
	//  snapshot through the L3-3 mover; this object only DECLARES its table via ContributeTables.)

protected:

	//get default form
	virtual ibFormPtr<ibBackendValueForm> GetFormByCommandType(ibInterfaceCommandType cmdType = ibInterfaceCommandType::ibInterfaceCommandType_Default) const {

		//if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_Create)
		//	return GetObjectRecord();
		//else if (cmdType == ibInterfaceCommandType::ibInterfaceCommandType_List)
		//	return GetListForm();

		return GetListForm();
	}

	///////////////////////////////////////////////////////////////////

	//get default attributes
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		return false;
	}

	//get dimension keys
	virtual bool FillArrayObjectByDimension(
		std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaDimensionCLSID });
		return true;
	}

	///////////////////////////////////////////////////////////////////

	// born owned, as their creators are
	virtual ibValuePtr<ibValueRecordSetObject> CreateRecordSetObjectRegValue(const ibUniqueKeyPair& uniqueKey = ibNullUniqueKeyPair) const = 0;
	virtual ibValuePtr<ibValueRecordManagerObject> CreateRecordManagerObjectRegValue(const ibUniqueKeyPair& uniqueKey = ibNullUniqueKeyPair) const { return nullptr; }

	// Declare the register table (dimension / resource columns + the lookup index).
	virtual void ContributeTables(ibSchemaSnapshot& out) const override;

	//load & save metaData from DB
	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

protected:

	//create default attributes
	ibPropertyPredefined<>* m_propertyAttributeLineActive = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateBoolean(ibT("Active"), _("Active"), _("Whether the register record counts. An inactive record stays in the register but is left out of every total, balance, slice and reading, as if it were not there."), false, true));
	ibPropertyPredefined<>* m_propertyAttributePeriod = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateDate(ibT("Period"), _("Period"), _("The moment the record belongs to: the date of its recorder for a register written by documents, the date of the value for a periodic information register. Totals, balances and slices are read as of it."), ibDateFractions::ibDateFractions_DateTime, true));
	ibPropertyPredefined<>* m_propertyAttributeRecorder = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateEmptyType(ibT("Recorder"), _("Recorder"), _("The document the record was written by. A register subordinate to recorders is written and cleared by recorder: the document's record set holds exactly its own records, and posting it again replaces them.")));
	ibPropertyPredefined<>* m_propertyAttributeLineNumber = ibPropertyObject::CreateProperty<ibPropertyPredefined<>>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateNumber(ibT("LineNumber"), _("No."), _("The record's number inside its recorder's record set, from 1, in the order the lines were added. With the recorder it identifies a record."), 15, 0));

	// the BASE L4 source descriptor — CONTAINS the register's main (records) queryable and is
	// registered with the factory on run / close; GetQueryable() forwards to it. The register
	// ADDITIONALLY owns CUSTOM virtual-table descriptors (balances / turnovers / balances-and-
	// turnovers / slices) registered alongside it on load — pending the companion queryables
	// (docs §22.4, the totals-table arc).
	ibMetaCommandDescriptor<ibRegisterDataQueryable, ibValueMetaObjectRegisterData> m_queryable{ this };

	// Read/Write/Delete role triplet emitted by IB_DECLARE_RWD_ROLE_TRIPLET
	// above (in the public access region).
};

//********************************************************************************************
//*                                      Base data                                           *
//********************************************************************************************

#include "backend/srcDataObject.h"

// ⭐ DataExchange — THE EXCHANGE FLAG OF ONE OBJECT OR RECORD SET (#352): `Load`, writable, False until something sets
// it, never stored. A loader sets it before the write (`Object.DataExchange.Load = True`), and the write then stores
// the data as it is given — no check of its own refuses it, no code or number is taken, a document keeps the posted
// mark it came with and nothing of its posting runs (its movements are loaded after it, set by set); the module's
// handlers read it too (`If DataExchange.Load Then Return`). One value on both sides: the object holds it and binds it as its module's export variable, as a
// record set binds Filter. A reference object and a record set hold one each (m_dataExchange).
class BACKEND_API ibValueDataExchange : public ibValueDynamicMembers {
public:

	ibValueDataExchange();

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	bool IsLoad() const { return m_load; }

	void FillMembers(ibMemberTable& helper) const;   // bound in ctor

private:
	bool m_load = false;
};

//********************************************************************************************
//*                                      Object                                              *
//********************************************************************************************

// The legacy `ibTransactionGuard` template lived here; replaced by
// ibConnectionScope's merged Safe{Begin,Commit,RollBack}Transaction
// methods (databaseLayer/connectionScope.h). Mutation entry points
// (Write/Delete on every object type, plus register RecordSet /
// Manager writes) were migrated wholesale; the struct had no remaining
// call sites and was removed to keep the transaction API surface on
// one path.

//manager with meta object
#pragma region managers

class BACKEND_API ibValueManagerObject : public ibValueDynamicMembers {
	public:

	ibValueManagerObject() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true) {}
	virtual ~ibValueManagerObject() {}

	// NOT transferable across sessions — declared once here, so every manager
	// (catalog, document, information / accumulation / accounting register)
	// inherits it.
	//
	// A manager looks like a stateless door onto a metaobject, and that is the
	// trap: it is bound to the SESSION's runtime. Its methods run in the manager
	// module compiled for that session (CompileRoot builds one per session), and
	// what it reads it reads through that session's connection and its RLS policy.
	// Handed to a job, it would either run one session's bytecode on another's
	// interpreter or read under rights that are not the job's.
	//
	// The job resolves its own manager by name on its own side — that costs
	// nothing and gets the right runtime, the right connection and the right
	// rights in one step.
	virtual bool IsTransferable() const override { return false; }

	virtual const ibValueMetaObject* GetMetaObject() const = 0;
};

class BACKEND_API ibValueManagerDataObject : public ibValueManagerObject {
	public:

	// Helper + NVI DoGetPMethods come from ibValueDynamicMembers. The base fills its own — the
	// manager module's methods (FillMembers) — and each subclass binds its own verbs. The order is the
	// base's: it binds first, and a subclass switches on the rows its own binder appended (GetMethodData with its
	// filler).
	ibValueManagerDataObject() : ibValueManagerObject() { m_members.Bind(this, &ibValueManagerDataObject::FillMembers); }
	virtual ~ibValueManagerDataObject() {}

	virtual const ibValueMetaObjectSharedModule* GetManagerModule() const = 0;
	virtual const ibValueMetaObjectGenericData*  GetMetaObject()    const = 0;

	virtual bool CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray);//method call
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);//method call
	virtual bool GetParamDefValue(const long lMethodNum, const long lParamNum, ibValue& pvarParamDefValue) const override;

	// Scoped — a non-public method of the manager module: asked of the module, as a call is.
	virtual bool IsMethodScoped(const long lMethodNum) const override;

	//Get ref class
	virtual ibClassId GetClassType() const;

	virtual ibString GetClassName() const;
	virtual ibString GetString() const;

	void FillMembers(ibMemberTable& helper) const;
};

class BACKEND_API ibValueManagerDataObjectPredefined : public ibValueManagerDataObject {
	public:

	ibValueManagerDataObjectPredefined() { m_members.Bind(this, &ibValueManagerDataObjectPredefined::FillPredefined); }

	virtual const ibValueMetaObjectRecordDataHierarchyMutableRef* GetMetaObject() const = 0;

	// THE FIRST ITEM WITH THIS CODE / DESCRIPTION, as a reference — empty when none has it. A description may
	// be asked for not exactly (`exact` False): then it is the first item whose description BEGINS with it.
	// `exact` arrives as the script's VALUE and is read once, in the body — not given (Undefined) is exact.
	// Here once, for every manager whose items have both (catalog, the three charts, the parameterized
	// job): each of them carried its own copy, and every copy handed back freed memory (see the body).
	// A VALUE, not a pointer — the reference found is held by the value that carries it out.
	ibValue FindByCode(const ibValue& code) const;
	ibValue FindByDescription(const ibValue& description, const ibValue& exact) const;
	// …and by ANY of its attributes, named: the first item whose `name` holds `value`, exactly — under `parent` and of
	// `owner`, each when given (refused where the items have none). A name the items do not have, or a string of no
	// length, is refused.
	ibValue FindByAttribute(const ibValue& name, const ibValue& value, const ibValue& parent, const ibValue& owner) const;

	void FillPredefined(ibMemberTable& helper) const;    // predefined-value props (composes onto FillMembers)

	// `const ibValue&`, matching the base. Declared as a plain `ibValue&` this did not
	// override ibValue::SetPropVal at all — it HID it, so a virtual call through the base
	// (value.cpp: m_pRef->SetPropVal) never reached this class. It stayed harmless only
	// because predefined properties register as read-only (AppendProp(..., true, false)),
	// so nothing ever tried to write one. `override` is what keeps the two in step.
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;   //setting attribute
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;        //attribute value
};

// THE MANAGER OF A RECORDER — a document's: what every manager of the family answers alike, as the one above is the
// hierarchy's. Its items have no parent and no owner, so its search by an attribute is by the attribute alone.
class BACKEND_API ibValueManagerDataObjectRecorder : public ibValueManagerDataObject {
	public:

	virtual const ibValueMetaObjectRecordDataRecorderRef* GetMetaObject() const = 0;

	// THE FIRST DOCUMENT WHOSE ATTRIBUTE `name` HOLDS `value`, exactly — the empty reference when none does. A name the
	// documents do not have, or a string of no length, is refused.
	ibValue FindByAttribute(const ibValue& name, const ibValue& value) const;
};

#pragma endregion

//object with metaobject 
#pragma region objects 
class BACKEND_API ibValueRecordDataObject : public ibValueModuleDataObject<ibValueDataObject>, public ibStandardCommandSource,
	public ibSourceDataObject {
	public:
protected:
	enum helperProp {
		eThisObject
	};
	enum helperFunc {
		eGetFormObject,
		enGetTemplate,
		eGetMetadata
	};
protected:
	//override copy constructor
	ibValueRecordDataObject(const ibGuid& objGuid, bool newObject);
	ibValueRecordDataObject(const ibValueRecordDataObject& source);

	// Helper lives in ibValueDynamicMembers (by-value m_members); the NVI
	// DoGetPMethods/GetPMethods + lazy Build() come from the base. The name
	// surface is supplied by ReflectMembers, bound per-instance in the ctor.
public:
	virtual ~ibValueRecordDataObject();

	// NOT transferable across sessions. A loaded object (a document, a catalog
	// item) is MUTABLE state owned by the session that read it: its attributes and
	// tabular sections are being edited, and it carries a record lock and an
	// unfinished write. A second session holding the same instance would edit the
	// first one's buffer with nothing coordinating the two.
	//
	// A REFERENCE to the same row travels perfectly well — guid plus type, which
	// the target session resolves through its own metadata. That is the value to
	// pass a job: it re-reads the object on its own side, under its own rights.
	virtual bool IsTransferable() const override { return false; }

	//support actionData
	virtual ibStandardCommandSet GetStandardCommands(const ibFormType& formType) override { return ibStandardCommandSet(); }
	virtual void CallAsAction(const ibActionId& lNumAction, ibBackendValueForm* srcForm) override {}

	// Feed the record's data-object module into ibRuntimeModuleDataObject's
	// lazy compile-module creation. Every record-data subclass has
	// its own GetMetaObject() (virtual in ibValueDataObject)
	// returning concrete metadata; GetObjectModule() then
	// extracts the compile-target.
	virtual const class ibValueMetaObjectModuleBase* GetMetaForCompile() const override {
		if (auto* m = GetMetaObject())
			return m->GetObjectModule();
		return nullptr;
	}

	// born owned — see ibValueMetaObjectRecordData::CreateRecordDataObjectValue. One return type for every
	// override: a holder is a class, so it cannot narrow the way a pointer did (CopyObject narrows it).
	virtual ibValuePtr<ibValueRecordDataObject> CopyObjectValue() = 0;

	// Composed name surface (replaces the old monolithic PrepareNames). The surface
	// is split so the common part lives once on the base and each leaf adds only its
	// own methods (methods and props are separate helper vectors, so bind order
	// across them never shifts a method's dispatch index):
	//  - FillDataAttributes — the metaobject's attributes, after the module's names (ibValueModuleDataObject binds
	//    first); FillDataTables — its tabular sections. A row's filler IS its kind: an attribute is written, a
	//    tabular section is filled and never assigned over. Bound by the base ctor, shared by every leaf.
	//    Attribute writability follows IsDataReference.
	//  - FillBaseMethods — the three fixed methods (GetFormObject/GetTemplate/
	//    GetMetadata) for leaves with no API of their own (DataTool, Report);
	//    they bind this. Leaves with their own method set (Catalog, Document, …)
	//    bind their own FillMethods instead.
	void FillDataAttributes(ibMemberTable& helper) const;
	void FillDataTables(ibMemberTable& helper) const;
	void FillBaseMethods(ibMemberTable& helper) const;

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	//check is empty
	virtual bool IsEmpty() const override { return ibValue::IsEmpty(); }

	//get metaData from object
	virtual const ibValueMetaObjectGenericData* GetSourceGenericObject() const final { return GetMetaObject(); }
	// Metadata via THIS source's metaobject (it has one here).
	virtual const ibMetaData* GetSourceMetaData() const override { const auto* mo = GetMetaObject(); return mo != nullptr ? mo->GetMetaData() : nullptr; }

	//Get ref class 
	virtual ibClassId GetSourceClassType() const final { return GetClassType(); }

	//Get presentation 
	virtual ibString GetSourceCaption() const override {
		return GetMetaObject() ? ibMetaTypeCaption(GetMetaObject()->GetClassType()) + ibT(": ") + GetMetaObject()->GetSynonym() : GetString();
	}

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	//support source set/get data — id primitive
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal) override;
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const override;

	// ibSourceDataObject hop gate — resolve the id, then honour the pinned TYPE (CoerceHopType): a composite
	// reference FIELD of this object seeds UNDEFINED, so the shared helper hands back an empty typed twin.
	virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) override { return SetValueByMetaId(hop.m_id, value); }
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;   // out-of-line (commonObject.cpp): filters the pin by the field's live declared type

	// What a field of this object says about its value — its attribute's own answer (ibSourceDataObject).
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const override;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const override;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const override;
	virtual ibString GetMask(const ibSourceId& id) const override;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const override;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const override;
	virtual ibValue AdjustValue(const ibSourceId& id, const ibValue& value) const override;
	virtual std::vector<ibSourceId> GetLinked(const ibSourceId& edited) const override;   // one walk over its attributes

	ibValue GetValueByMetaId(const ibAppMetaId& id) const {
		ibValue retValue;
		if (GetValueByMetaId(id, retValue))
			return retValue;
		return ibValue();
	}

	//support tabular section
	virtual ibValueModel* GetTableByMetaId(const ibAppMetaId& id) const;

	//counter
	virtual void SourceIncrRef() override { ibValue::IncrRef(); }
	virtual void SourceDecrRef() override { ibValue::DecrRef(); }

	//get metaData from object
	virtual const ibValueMetaObjectRecordData* GetMetaObject() const override = 0;

	// A record's model is the record — its key as the object holds it (ibValueDataObject::GetGuid).
	virtual const ibUniqueKey& GetSourceGuid() const override { return GetGuid(); }

	//get frame
	virtual ibBackendValueForm* GetForm() const;

#pragma region _form_builder_h_
	// Universal form-open trampolines. Hoisted from per-leaf code that
	// followed the same shape across HierarchyRef, RecorderRef (Document)
	// and Ext (DataTool / Report). Variation per leaf collapses to
	// two hooks: GetCurrentObjectFormId (form-id enum value) and
	// OnFormCreated (post-creation tweak — e.g. CloseOnOwnerClose(false)
	// on ref-flavour leaves, no-op on Ext). valueForm->Modify uses the
	// virtual IsModified() — Ref leaves return m_objModified, Ext keeps
	// the default `false` from ibSourceDataObject.
	virtual void ShowFormValue(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr);
	virtual ibFormPtr<ibBackendValueForm> GetFormValue(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr);

protected:
	// Leaf-specific form-id enum value for the current object state.
	// Hierarchy returns eFormObject / eFormFolder by m_objMode;
	// Document / DataTool / Report return a single fixed id.
	virtual ibFormType GetCurrentObjectFormId() const = 0;
public:

#pragma endregion

	//default showing
	virtual void ShowValue() override { ShowFormValue(); }

	//save modify
	virtual bool SaveModify() override { return true; }

	//Get ref class
	virtual ibClassId GetClassType() const override;

	virtual ibString GetClassName() const override;
	virtual ibString GetString() const override;

	//Working with iterators — walks named properties via GetPropVal
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override {
		class State : public ibValueIteratorState {
		public:
			State(ibValue* host, unsigned int n) : m_host(host), m_n(n) {}
			bool MoveNext(ibValue& current) override {
				if (m_started) ++m_pos; else m_started = true;
				if (m_pos >= m_n) return false;
				current = ibValue();
				m_host->GetPropVal(static_cast<long>(m_pos), current);
				return true;
			}
			void Reset() override { m_pos = 0; m_started = false; }
		private:
			ibValue* m_host;
			unsigned int m_n;
			unsigned int m_pos = 0;
			bool m_started = false;
		};
		// GetPMethods() lazily builds the surface (the iterator may be the first
		// access), then reports the property count.
		const unsigned int n = GetPMethods()->GetNProps();
		return std::make_shared<State>(this, n);
	}

protected:
	virtual void PrepareEmptyObject();
protected:
	friend class ibMetaData;
	friend class ibValueMetaObjectRecordData;
};

//Object with file
// Mix-in for external DataTool/Report value objects: HOLDS the external metadata container the object works in, as every
// metadata is held (ibMetaData::MakeShared) — at runtime the object's life keeps the container, and its last holder
// closes it. Mixed into ibValueRecordDataObjectExternal* alongside the regular DataTool/Report value class; embedded /
// application value objects don't inherit it. A copy holds it too.
class BACKEND_API ibExternalOwnerHelper {
public:
	ibExternalOwnerHelper(std::shared_ptr<ibMetaData> externalMetadata = nullptr) : m_externalMetadata(std::move(externalMetadata)) {}
protected:
	std::shared_ptr<ibMetaData> m_externalMetadata;
};

class BACKEND_API ibValueRecordDataObjectExt : public ibValueRecordDataObject {
	public:
protected:
	//override copy constructor
	ibValueRecordDataObjectExt(const ibValueMetaObjectRecordDataExt* metaObject);
	ibValueRecordDataObjectExt(const ibValueRecordDataObjectExt& source);
public:
	virtual ~ibValueRecordDataObjectExt();

	bool InitializeObject();
	bool InitializeObject(ibValueRecordDataObjectExt* source);

	//check is empty
	virtual bool IsEmpty() const { return false; }

	//copy new object
	virtual ibValuePtr<ibValueRecordDataObject> CopyObjectValue();

	//get metaData from object
	virtual const ibValueMetaObjectRecordDataExt* GetMetaObject() const { return m_metaObject; }

protected:
	const ibValueMetaObjectRecordDataExt* m_metaObject;
};

//Object with reference type 
class BACKEND_API ibValueRecordDataObjectRef : public ibValueRecordDataObject {
public:

	// Which series the next number comes from, and — when the series is a period — the date
	// column and the half-open range the bootstrap scan must stay inside. The default is the
	// one series a catalog uses, and a document that is not periodic.
	//
	// (Public types, protected question: the series is answered by the kind, read by the allocator's helper.)
	//
	// ⭐ ONE KEY, N TABLES (#622). A document that numbers from a NUMERATOR shares the numerator's counter
	// row and every table of the documents that name it: the key names the row (m_seriesPath) and the
	// tables (m_members), and the bootstrap scan and the "already taken" check read all of them. Left
	// empty, both are this kind alone — its own path, its own table, the date field above — which is
	// bit for bit the key every counter row was written under before numerators existed.
	struct ibNumberSeriesMember {
		ibString m_table;         // the physical table the series' numbers stand in
		ibString m_numberField;   // its counter column — the number's String or Number slot (CounterField)
		ibString m_dateField;     // its date column, for a periodic series; empty otherwise
	};
	struct ibNumberSeriesKey {
		int      m_interval = ibNumberSeriesNonperiodical;
		ibString m_dateField;
		long long m_from = 0;
		long long m_to = 0;
		ibString m_seriesPath;                        // sys_sequence.meta_guid; empty: this kind's own path
		std::vector<ibNumberSeriesMember> m_members;  // empty: this kind's table alone
	};

	// The physical column a counter is read from — the attribute's Number or String slot, asked of the layout by
	// its ROLE — and the one a date is (its Date slot). Empty for an attribute that has no such slot.
	static ibString CounterField(const ibValueMetaObjectAttributeBase* attribute);
	static ibString DateField(const ibValueMetaObjectAttributeBase* attribute);

protected:
	virtual ibNumberSeriesKey NumberSeriesKey() const { return {}; }

	// THE SERIES ROW, HELD — what a number given by hand is checked under, as a generated one is under the
	// increment that produced it: every writer of one series and period then waits for the one before it. A row
	// not there yet is made from the tables, as the first allocation makes it.
	void LockNumberSeries(const ibNumberSeriesKey& series);

	// Code generator. Allocates the next per-(meta_guid, prefix) sequence
	// number from sys_sequence and formats it per the attribute's type.
	// Instance method (not static) so the call site is guaranteed to run
	// inside an active session — sequence allocation routes through the
	// session's connection (ibSession::Current()->EnsureConnection()), so the
	// increment and the outer document save share one TX. Cross-machine
	// atomic via UPDATE...RETURNING; FB+PG only.
	// See memory/reference_generate_next_identifier.
	ibValue GenerateNextIdentifier(
		ibValueMetaObjectAttributeBase* attribute, const ibString& strPrefix);

	ibValueRecordDataObjectRef(const ibValueMetaObjectRecordDataMutableRef* metaObject, const ibGuid& objGuid);
	ibValueRecordDataObjectRef(const ibValueRecordDataObjectRef& src);
public:

	virtual ~ibValueRecordDataObjectRef();

	virtual bool InitializeObject(const ibGuid& copyGuid = ibNullGuid);
	virtual bool InitializeObject(ibValueRecordDataObjectRef* source, bool generate = false);

	virtual bool WriteObject() = 0;
	virtual bool DeleteObject() = 0;

	//Get ref class 
	virtual ibClassId GetClassType() const;

	virtual ibString GetClassName() const;
	virtual ibString GetString() const;

	//is new object?
	virtual bool IsNewObject() const { return m_newObject; }

	virtual bool IsDataExchange() const override { return m_dataExchange->IsLoad(); }

	//check is empty
	virtual bool IsEmpty() const {
		return !m_objGuid.isValid();
	}


	//is modified 
	virtual bool IsModified() const { return m_objModified; }

	//set modify 
	virtual void Modify(bool mod);

	//Get presentation 
	virtual ibString GetSourceCaption() const {
		return m_metaObject->GetSynonym() + ibT(": ") + (IsNewObject() ? ibString(_("Creating")) : GetString());
	}

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const;
	virtual class ibValueReferenceDataObject* GetSourceReference() const override;

	//get metaData from object
	virtual const ibValueMetaObjectRecordDataMutableRef* GetMetaObject() const { return m_metaObject; }

	//check is changes data in db
	virtual bool ModifiesData() { return true; }

	//default methods
	virtual bool Generate();

	//filling object
	virtual bool Filling(ibValue cValue = ibValue()) const;

	// Script-exposed FillObject + CopyObject — all 4 ref leaves
	// (Catalog / Document / ChartOfAccounts /
	// ChartOfCharacteristicTypes) had byte-identical inline copies of
	// these. Hoisted here so the convenience layer lives in one place.
	// Filling / CopyObjectValue / ShowFormValue are virtual — leaves
	// don't need to override unless they want different defaults.
	virtual bool FillObject(ibValue& vFillObject) const {
		return Filling(vFillObject);
	}
	virtual ibValuePtr<ibValueRecordDataObjectRef> CopyObject(bool showValue = false) {
		const ibValuePtr<ibValueRecordDataObjectRef> objectRef = CopyObjectValue();
		if (objectRef != nullptr && showValue)
			objectRef->ShowFormValue();
		return objectRef;
	}

	//support source set/get data
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const;

	ibValue GetValueByMetaId(const ibAppMetaId& id) const {
		ibValue retValue;
		if (GetValueByMetaId(id, retValue))
			return retValue;
		return ibValue();
	}

	//copy new object
	virtual ibValuePtr<ibValueRecordDataObject> CopyObjectValue();

public:
	virtual void SetDeletionMark(bool deletionMark = true);
protected:

	virtual bool ReadData();
	virtual bool ReadData(const ibGuid& srcGuid);
	virtual bool SaveData();
	virtual bool DeleteData();

	// WHICH SHAPE THIS RECORD IS. A plain reference object has only one, so it answers ITEM and
	// every field applies to it; a hierarchical one answers what it actually is. A FACT about the
	// object, not a question about attributes — what follows from it (which fields belong) is
	// ibItemModeFits, written once above.
	virtual ibObjectMode GetObjectMode() const { return ibObjectMode::OBJECT_ITEM; }

	// Optimistic-concurrency Write protection.
	//
	// Two-layer defence (see docs/private/record-locks.md):
	//   Layer 1 — issues `SELECT DataVersion FROM <tbl> WHERE uuid = ?
	//             <FOR UPDATE>` inside the current TX (m_lockForUpdate; the dialect renders the
	//             clause from m_rowLockSuffix). The driver-side
	//             row-lock pins the row until the surrounding scope
	//             Commit/Rollback fires; concurrent writers block (or
	//             fail-fast under NOWAIT TX options).
	//   Layer 2 — compares the freshly-read DataVersion against the
	//             value captured at ReadData time (m_loadedDataVersion).
	//             A mismatch means somebody else committed between our
	//             Read and now → throws ibBackendLockException::
	//             VersionChanged.
	//   Bump   — when `bump = true` (the default; pass false on Delete
	//             where the row is going away), allocates a fresh
	//             ibDataVersion::NewStamp() and writes it into
	//             m_listObjectValue[DataVersion.MetaId] so the next
	//             SaveData() picks it up in its UPSERT.
	//
	// New objects (m_newObject == true) skip both layers — there's
	// nothing to compare against and nothing to lock.
	//
	// Must be called inside an active TX (the SafeBeginTransaction
	// scope on the WriteObject / DeleteObject hot path).
	bool LockAndCheckDataVersion(bool bump = true);

	// Phase A Write/Delete scaffold helpers — extract the pre/post
	// boilerplate (designer/eval skip, scope/access checks, TX begin,
	// lock + version check; commit + notify + clear-modified) so
	// subclass methods reduce to just the per-type middle (BeforeWrite
	// hook, codegen, SaveData, OnWrite hook).
	//
	// Usage pattern (caller side):
	//
	//   bool ibValueRecordDataObjectCatalog::WriteObject() {
	//     ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	//     if (!BeginWriteScope(scope)) return true;          // studio / eval
	//     ibWriteScope objectScope(*this);                   // put back if never durable
	//
	//     ibBackendValueForm* const valueForm = GetForm();
	//     const bool newObject = IsNewObject();
	//
	//     /* === middle: BeforeWrite + codegen + SaveData + OnWrite === */
	//
	//     CommitWriteScope(scope, objectScope, valueForm, newObject);
	//     return true;
	//   }
	//
	// Begin*Scope returns true to proceed, false to skip silently
	// (studio / eval mode). Throws ibBackendAccessException on
	// access denial; ibBackendLockException on lock conflict /
	// version mismatch; ibBackendRuntimeException on DB-not-open.
	//
	// Commit*Scope assumes the middle completed without throwing. If
	// the middle threw, scope's RAII rollback fires automatically and
	// Commit*Scope never runs.
	//
	// Document's (writeMode, postingMode) scaffold + register-cascade state
	// machine were PROMOTED onto ibValueRecordDataObjectRecorderRef, built on
	// these same Begin/Commit helpers (bodies in commonObject.cpp).
	// Constants stay inline (single use, single file).
	// ⭐⭐ WHAT A WRITE CHANGES ON THE OBJECT BEFORE IT IS DURABLE, PUT BACK IF IT NEVER BECOMES SO.
	//
	// The database rolls a refused write back; the OBJECT did not. SaveData marks it written (m_newObject =
	// false) straight after the INSERT - it has to, the posting and OnWrite handlers read its reference
	// through that flag - and a refusal after that (a posting that failed, an OnWrite cancel, a refused
	// commit) left it believing it was in the database. The next Write took the UPDATE road for a row
	// that did not exist: "'Payroll': the row to rewrite was not found by its key" (2026-09-21). A number
	// generated for the attempt stayed in the object too, while its sequence step was rolled back.
	//
	// The OBJECT's half of the write scope, beside the connection's (ibConnectionScope): opened right after
	// BeginWriteScope, committed by CommitWriteScope the moment the transaction commits, and on any other
	// way out - every refusal leaves by an exception - its destructor puts both back, as the connection
	// scope rolls the transaction back. The same arrangement the version marker already has
	// (CaptureLoadedDataVersion).
	class ibWriteScope {
	public:
		// What it will put back is asked of the object as the write opens: was it new, did it have a number.
		explicit ibWriteScope(ibValueRecordDataObjectRef& object)
			: m_object(object), m_wasNew(object.m_newObject), m_hadNumber(object.IsSetUniqueIdentifier()) {}
		~ibWriteScope();
		ibWriteScope(const ibWriteScope&) = delete;
		ibWriteScope& operator=(const ibWriteScope&) = delete;

		void Commit() { m_committed = true; }   // durable: the object stays as written
	protected:
		bool IsCommitted() const { return m_committed; }   // a recorder's scope puts its own stamp back on the same answer
	private:
		ibValueRecordDataObjectRef& m_object;
		const bool m_wasNew;
		const bool m_hadNumber;
		bool       m_committed = false;
	};

	bool BeginWriteScope (ibConnectionScope& scope);
	bool BeginDeleteScope(ibConnectionScope& scope);
	void CommitWriteScope (ibConnectionScope& scope, ibWriteScope& objectScope,
	                        ibBackendValueForm* valueForm, bool newObject);
	void CommitDeleteScope(ibConnectionScope& scope,
	                        ibBackendValueForm* valueForm);

	//code/number generator
	virtual bool IsSetUniqueIdentifier() const;

	virtual bool GenerateUniqueIdentifier(const ibString& strPrefix);
	virtual bool ResetUniqueIdentifier();

protected:
	virtual void PrepareEmptyObject();
	virtual void PrepareEmptyObject(const ibValueRecordDataObjectRef* source);

	// Mirror the row's DataVersion (held in the DataVersion attribute slot)
	// into m_loadedDataVersion. Called at the ONLY two points where the
	// in-memory marker legitimately equals the committed DB row: after a
	// successful ReadData, and after CommitWriteScope's durable commit. The
	// bump in LockAndCheckDataVersion deliberately does NOT advance the
	// marker — a rolled-back Write (RLS deny, SaveData failure, BeforeWrite/
	// OnWrite cancel) must leave it matching the unchanged row so the next
	// Save retries instead of raising a false "changed by another user".
	void CaptureLoadedDataVersion();
protected:

	friend class ibValueTabularSectionDataObjectRef;
	// The metaobject says an object of a given guid is NEW (CreateObjectValue(guid, newObject)) before it is initialised.
	friend class ibValueMetaObjectRecordDataMutableRef;
	friend class ibValueMetaObjectRecordDataHierarchyMutableRef;

	bool m_objModified;
	const ibValueMetaObjectRecordDataMutableRef* m_metaObject;
	std::unique_ptr<ibReference> m_reference_impl;

	// Captured at successful ReadData; compared against the row's
	// current DataVersion at Write/Delete time. Empty for new objects.
	// See LockAndCheckDataVersion + docs/private/record-locks.md.
	ibString m_loadedDataVersion;

	// DataExchange — made with the object, a copy's its own; bound in InitializeObject as the module's export variable,
	// so the object and its module hold one value.
	ibValuePtr<ibValueDataExchange> m_dataExchange;
	// AdditionalProperties — a Structure of whatever the code around a write hangs on the object: a mark put on before
	// Write lives through every handler of that write. The cell holds it; made with the object, a copy's its own, bound
	// in InitializeObject as the module's export variable, never stored.
	ibValue m_additionalProperties;

public:
	// Override ibSourceDataObject::TryLock — keys the lock
	// by this object's ref guid in the "<Kind>.<Name>" namespace.
	// No-op for new (unsaved) objects — nothing to identify yet.
	// Throws ibBackendLockException::LockConflict on conflict; the
	// caller decides whether to propagate or degrade.
	bool TryLock(ibLockMode mode = ibLockMode::Exclusive) override;
};

//Object with reference type and group/object type
class BACKEND_API ibValueRecordDataObjectHierarchyRef : public ibValueRecordDataObjectRef {
	public:
protected:
	ibValueRecordDataObjectHierarchyRef(const ibValueMetaObjectRecordDataHierarchyMutableRef* metaObject, const ibGuid& objGuid, ibObjectMode objMode = ibObjectMode::OBJECT_ITEM);
	ibValueRecordDataObjectHierarchyRef(const ibValueRecordDataObjectHierarchyRef& src);
public:
	virtual ~ibValueRecordDataObjectHierarchyRef();

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const;

	//Get presentation
	virtual ibString GetSourceCaption() const {
		return m_metaObject->GetSynonym() + ibT(": ") + (IsNewObject() ? ibString(_("Creating")) : GetString());
	}

	//get metaData from object
	virtual const ibValueMetaObjectRecordDataHierarchyMutableRef* GetMetaObject() const {
		return static_cast<const ibValueMetaObjectRecordDataHierarchyMutableRef*>(m_metaObject);
	}

	virtual ibObjectMode GetObjectMode() const override { return m_objMode; }

	//copy new object
	virtual ibValuePtr<ibValueRecordDataObject> CopyObjectValue();

	//support source set/get data
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const;

	ibValue GetValueByMetaId(const ibAppMetaId& id) const {
		ibValue retValue;
		if (GetValueByMetaId(id, retValue))
			return retValue;
		return ibValue();
	}

	// Phase B template-method scaffolds. The 3 hierarchy-mutable-ref
	// leaves (Catalog / ChartOfAccounts / ChartOfCharacteristicTypes)
	// share byte-identical Write/Delete pipelines — BeforeWrite cancel
	// + SetNewCode codegen + SaveData + OnWrite cancel for Write;
	// predefined-guard + BeforeDelete + DeleteData + OnDelete for
	// Delete. Both are implemented here once and inherited verbatim by
	// the leaves (zero per-subclass override). All variation points
	// resolve through virtual dispatch — GenerateUniqueIdentifier /
	// ResetUniqueIdentifier / SaveData / DeleteData / metaobject's
	// FindPredefinedValue / IsNewObject.
	//
	// Document's (writeMode, postingMode) scaffold + posting state machine +
	// register cascade now live on ibValueRecordDataObjectRecorderRef, as a
	// hook-based extension of this one — the promotion is done, not pending.
	virtual bool WriteObject()  override;
	virtual bool DeleteObject() override;

	// SaveModify route for the form's auto-save path. 3 hierarchy
	// leaves use it as a thin trampoline — Catalog / ChartOfAccounts /
	// ChartOfCharacteristicTypes each used to declare an identical
	// inline copy; consolidated here. Document overrides because its
	// Write takes (writeMode, postingMode).
	virtual bool SaveModify() override { return WriteObject(); }

	// ShowFormValue / GetFormValue + GetCurrentObjectFormId hook live
	// on ibValueRecordDataObject (universal). Each leaf overrides
	// GetCurrentObjectFormId with its m_objMode-aware pair (Hierarchy)
	// or single id (Document / Ext).

protected:
	virtual bool ReadData();
	virtual bool ReadData(const ibGuid& srcGuid);
protected:
	virtual void PrepareEmptyObject();
	virtual void PrepareEmptyObject(const ibValueRecordDataObjectRef* source);
protected:
	//folder or object catalog
	ibObjectMode m_objMode;
};

// Intermediate base for ref-objects that carry register movements.
// Mirrors ibValueRecordDataObjectHierarchyRef on the other axis —
// Hierarchy adds folder/item mode + predefined-value policy; this
// adds posting state + register cascade. Today there's exactly one
// descendant (ibValueRecordDataObjectDocument), but the class is a
// structural placeholder + actual scaffold owner so that:
//   • a second postable type (business process, task object, custom
//     a header-and-lines document) can slot in without touching the leaf
//     hierarchy;
//   • cross-cutting concerns scoped to "ref with movements" land in
//     one place instead of being scattered across N leaf cpps.
//
// The posting-state-machine + register cascade live here. Document-
// specific bits (DeletionMark posting guard, DocumentPosted attribute
// mutation, default DocDate fill) are hooks the concrete leaf overrides.
//
// ⭐ THE RECORDER'S TWO FIELDS IN ITS SOURCE — RegisterRecords and Sequences, each its holder, as Box.CurrentRow is the
// box (g_tableBoxCurrentRowId): a field, and under it a table per register, so a form lays a register's movements out
// as it lays a tabular section (Max, 2026-12-16).
constexpr ibSourceId g_recorderRegisterRecordsId = -40;
constexpr ibSourceId g_recorderSequencesId       = -48;

class BACKEND_API ibValueRecordDataObjectRecorderRef : public ibValueRecordDataObjectRef {
	public:
	// Per-recorder register holder. Iterates the leaf metaobject's
	// RecordDescription, creates one ibValueRecordSetObject per
	// declared register seeded with this recorder's reference, and
	// fans Write/Delete across all of them.
	//
	// OWNED by its recorder (valueInfo.h, #645): holding RegisterRecords holds the document, which keeps the
	// holder through an ibValueHoldPtr that does not count the document.
	//
	// A SOURCE as well: the field Object.RegisterRecords of a form is this holder, as it is in a script, and the dot
	// after it names a register — its set (GetValueBySourceHop).
	class BACKEND_API ibRecorderRegister : public ibValueHoldingOwner<ibValueDynamicMembers>, public ibSourceDataObject {
	public:
		// …made for a recorder written for the first time (`newRecorder`), its sets know nothing is stored under it
		// (ibValueRecordSetObject::ibSelection::NothingStored): a posting of a new document asks the base nothing about its movements.
		void CreateRecordSet(bool newRecorder = false);
		bool WriteRecordSet();
		// …every set's stored movements.
		bool DeleteRecordSet();
		void ClearRecordSet();
		void RefreshRecordSet();

		ibRecorderRegister(ibValueRecordDataObjectRecorderRef* recorder = nullptr,
		                   ibRecorderWrites of = ibRecorderWrites::Movements);
		virtual ~ibRecorderRegister();

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
		// …a table per set under `node`, named as its register, its columns as the register lists them.
		void FillSourceExplorer(ibSourceExplorer& node) const;
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);

		virtual bool IsEmpty() const { return false; }

		virtual const ibSourceExplorer* GetSourceExplorer() const override;
		virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;
		// The rest is its recorder's: the holder is a part of it, held through its count (ibValueHoldingOwner).
		virtual const ibUniqueKey& GetSourceGuid() const override;
		virtual const ibMetaData* GetSourceMetaData() const override;
		virtual ibClassId GetSourceClassType() const override { return GetClassType(); }
		virtual ibString GetSourceCaption() const override;
		virtual void SourceIncrRef() override { IncrRef(); }
		virtual void SourceDecrRef() override { DecrRef(); }

	private:
		// Not counted here: the holder's own count is the recorder's too (ibValueHoldingOwner).
		ibValueRecordDataObjectRecorderRef* m_recorder;
		// WHICH OF THE RECORDER'S LISTS this holder is made of. One holder class, two instances —
		// see ibRecorderWrites above for why that is a type.
		ibRecorderWrites m_writes = ibRecorderWrites::Movements;
		std::map<ibAppMetaId, ibValuePtr<ibValueRecordSetObject>> m_records;

		friend class ibValueRecordDataObjectRecorderRef;   // what its write does with each set is the recorder's (PrepareRecordSet)
	};

protected:
	ibValueRecordDataObjectRecorderRef(const ibValueMetaObjectRecordDataRecorderRef* metaObject, const ibGuid& objGuid);
	ibValueRecordDataObjectRecorderRef(const ibValueRecordDataObjectRecorderRef& src);

	// Late-bind of the register-cascade holder. The leaf ctor must
	// call this from its OWN body (not init list) so the most-derived
	// vtable is in place — ibRecorderRegister::CreateRecordSet
	// dispatches the virtual GetRecordDescription() back to the leaf;
	// doing the new in RecorderRef's init list would resolve it to
	// the pure-virtual in RecorderRef and trip __purecall during
	// construction. See documentObject.cpp Document ctors.
	void InitRegisterRecords();

public:
	virtual ~ibValueRecordDataObjectRecorderRef();

	//get metaData from object
	virtual const ibValueMetaObjectRecordDataRecorderRef* GetMetaObject() const {
		return static_cast<const ibValueMetaObjectRecordDataRecorderRef*>(m_metaObject);
	}

	// Recorder init — binds RegisterRecords (exported) before the base compiles,
	// then delegates to the base (ThisObject bind + compile). Shared by all
	// recorder / document-like objects; both creation paths need the bind.
	virtual bool InitializeObject(const ibGuid& copyGuid = ibNullGuid) override;
	virtual bool InitializeObject(ibValueRecordDataObjectRef* source, bool generate = false) override;

	// Public helpers for register access from form scripts / Document
	// subclass override paths.
	// ⭐ BOTH HOLDERS, one act: this is what makes `RegisterRecords.<Name>` — and `Sequences.<Name>`
	// beside it — resolve in the module after the document's lists are edited. Driving only the
	// first left the second answering "not found" in the studio's syntax check until the whole
	// application was reloaded.
	void ClearRecordSet()  { ibASSERT(m_registerRecords && m_sequenceRecords); m_registerRecords->ClearRecordSet(); m_sequenceRecords->ClearRecordSet(); }
	void UpdateRecordSet() { ClearRecordSet(); m_registerRecords->CreateRecordSet(); m_sequenceRecords->CreateRecordSet(); }

	// Write/Delete scaffold. The 2-arg WriteObject is the canonical
	// entry; the no-arg trampoline picks (Write/UndoPosting | Posting
	// based on IsPosted, Regular postingMode) — matches how the
	// auto-save / SaveModify path used to call it from Document.
	virtual bool WriteObject() override {
		return WriteObject(
			IsPosted() ? ibDocumentWriteMode::ibDocumentWriteMode_Posting
			           : ibDocumentWriteMode::ibDocumentWriteMode_Write,
			ibDocumentPostingMode::ibDocumentPostingMode_Regular);
	}
	virtual bool WriteObject(ibDocumentWriteMode writeMode, ibDocumentPostingMode postingMode);
	virtual bool DeleteObject() override;
	virtual bool SaveModify() override { return WriteObject(); }

	// Marking a recorder for deletion is the same algorithm as for
	// catalogs / charts (set DeletionMark + SaveModify) plus an
	// up-front un-post — setting DeletionMark on a posted recorder
	// implies undoing its movements before the row is marked.
	// UndoPosting is a no-op when IsPosted() returns false, so a
	// future recorder-flavour without movements still works.
	virtual void SetDeletionMark(bool deletionMark = true) override;

	// Hooks for leaf-specific Document state. Defaults are no-op so a
	// future plain "recorder" type without these Document concepts
	// (e.g. a bare business-process recorder) doesn't need to override.
	virtual bool IsPosted() const           { return false; }
	virtual void SetPosted(bool /*posted*/) {}   // the write's own stamp: into the slot, past Modify

	// A NUMBER ANOTHER RECORD OF THE SERIES ALREADY HAS — asked by WriteObject once the number is settled and before
	// the row is stored; a refusal raises naming the record that has it. `generated` says the number was just
	// allocated, so the series row is already held. The default checks nothing: a recorder kind with no numerator.
	virtual void RefuseTakenNumber(bool /*generated*/) {}

protected:
	// THE RECORDER'S HALF ON TOP OF THE OBJECT'S. A posting marks the recorder posted before its
	// movements are written (SetPosted in WriteObject), and a posting refused after that left it
	// marked: the next plain Write stored "posted" over no movements at all (2026-09-21). Declared
	// under the same name, so WriteObject opens this one exactly as a catalog opens the object's.
	class ibWriteScope : public ibValueRecordDataObjectRef::ibWriteScope {
	public:
		explicit ibWriteScope(ibValueRecordDataObjectRecorderRef& recorder)
			: ibValueRecordDataObjectRef::ibWriteScope(recorder), m_recorder(recorder), m_wasPosted(recorder.IsPosted()) {
			recorder.m_writtenRecords.clear();
		}
		~ibWriteScope();
		void BeginPosting() { m_posting = true; }   // the sets go to the handler: refused past this, they are taken back
	private:
		ibValueRecordDataObjectRecorderRef& m_recorder;
		const bool m_wasPosted;
		bool       m_posting = false;
	};

public:

	// WHAT THIS RECORDER WRITES INTO, by list (ibRecorderWrites): the registers it posts movements to,
	// or the sequences it registers in. Returns null for a kind that declares nothing of that list —
	// the cascade then simply no-ops for it, which is how a recorder with no sequences behaves.
	// Document forwards to its metaobject, so ibRecorderRegister::CreateRecordSet stays
	// Document-agnostic and one implementation serves both lists.
	virtual const ibMetaDescription* GetRecordDescription(ibRecorderWrites of) const = 0;

protected:
	// Register holder owned by the recorder. Created in ctor, lives
	// for the lifetime of the recorder value. An owner's hold: a plain ibValuePtr would count the recorder
	// on itself, and it would never end.
	ibValueHoldPtr<ibRecorderRegister> m_registerRecords;
	// …and the same holder over the other list: the sets of registrations.
	ibValueHoldPtr<ibRecorderRegister> m_sequenceRecords;

private:
	// ⭐ WHAT A WRITE OF THE RECORDER DOES WITH ITS SETS IS THE RECORDER'S, and nothing of it is in them (Max, 2026-12-23): a
	// set is read, written, cleared and deleted, under a document or with none, and knows no write mode and no refusal.
	//
	// Before the Posting handler: a set nobody has read or changed is emptied for it, and what is stored under it goes, as
	// RegisterRecordsDeletion says.
	bool PrepareRecordSet(ibRecorderRegister* records, bool newObject);
	// The changed sets written, and which they were.
	bool WriteRecordSet(ibRecorderRegister* records);
	// The write refused: a set it had written is changed again, and one the handler was given empty (`posting`) is empty.
	void RestoreRecordSet(ibRecorderRegister* records, bool posting);

	std::set<ibAppMetaId> m_postedRecords;    // the registers whose lines are the last posting's: the next gives them empty again
	std::set<ibAppMetaId> m_writtenRecords;   // …and whose sets the write in progress has written
};

#pragma endregion

//object with register type
#pragma region registers
class BACKEND_API ibValueRecordKeyObject : public ibValueDynamicMembers {
	public:
	ibValueRecordKeyObject(const ibValueMetaObjectRegisterData* metaObject);
	// Built directly FROM a set of dimension / key values (a register-list row → its record key).
	ibValueRecordKeyObject(const ibValueMetaObjectRegisterData* metaObject, const ibRowMetaValues& keyValues);
	virtual ~ibValueRecordKeyObject();

	// Helper + NVI DoGetPMethods come from ibValueDynamicMembers; FillMembers
	// (bound in the ctor) supplies the surface.
	void FillMembers(ibMemberTable& helper) const;
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	//check is empty
	virtual bool IsEmpty() const override;

	//Get unique key
	ibUniqueKeyPair GetUniqueKey() { return m_metaObject->CreateUniqueKeyPair(m_keyValues); }

	//get metaData from object
	virtual const ibValueMetaObjectRegisterData* GetMetaObject() const { return m_metaObject; };

	//Get ref class
	virtual ibClassId GetClassType() const override;

	virtual ibString GetClassName() const override;
	virtual ibString GetString() const override;

	//Working with iterators — walks named properties via GetPropVal
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override {
		class State : public ibValueIteratorState {
		public:
			State(ibValue* host, unsigned int n) : m_host(host), m_n(n) {}
			bool MoveNext(ibValue& current) override {
				if (m_started) ++m_pos; else m_started = true;
				if (m_pos >= m_n) return false;
				current = ibValue();
				m_host->GetPropVal(static_cast<long>(m_pos), current);
				return true;
			}
			void Reset() override { m_pos = 0; m_started = false; }
		private:
			ibValue* m_host;
			unsigned int m_n;
			unsigned int m_pos = 0;
			bool m_started = false;
		};
		const unsigned int n = GetPMethods()->GetNProps();
		return std::make_shared<State>(this, n);
	}

protected:
	const ibValueMetaObjectRegisterData* m_metaObject;
	ibRowMetaValues m_keyValues;
};

class BACKEND_API ibValueRecordSetObject : public ibValueModuleDataObject<ibValueModelStorage> {
	public:

	// NOT transferable across sessions. Not because it is a table — a value table
	// is one too and travels fine — but because it is the register's records:
	// keyed by m_keyValues, written back by Write(), and edited right up to that
	// moment. A second session holding this instance would be appending to a
	// buffer the first is about to write, and the later write would silently
	// decide the register's movements.
	//
	// A job that needs these takes the KEY — the recorder reference, the dimension
	// values — and reads the set on its own side.
	virtual bool IsTransferable() const override { return false; }

	// The set's own members (FillRecordSetMembers) — every other name is the module's.
	virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal) override;
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;
	// The verbs every register's set answers alike — Total, UnloadColumn, FindRows, the RAM base's work. A
	// register's leaf answers its own first and hands the rest down here.
	virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray) override;

	virtual ibValueModelColumnCollection* GetColumnCollection() const override { return m_recordColumnCollection; }
	virtual ibValueModelReturnLine* GetRowAt(const ibDataViewItem& line) override {
		if (!line.IsOk())
			return nullptr;
		return new ibValueRecordSetObjectRegisterReturnLine(this, line);
	}
	// Every attribute a line of this register has — the settings may turn some off.
	virtual void DescribeReturnLine(ibMemberTable& helper) const override;
	// A new line's columns — the set's attributes, each empty as its type makes it (NewRow copies the line made once).
	virtual void DescribeNewRow(ibNewRowColumns& columns) const override;

	// ⭐⭐ THE FILTER IS PART OF THE SET'S SURFACE, NOT A PRIVILEGE OF ITS OWN MODULE — and it is ONE
	// declaration, the EXPORT VARIABLE bound in InitializeObject. `Filter.Warehouse` must work inside
	// the set's own module and from outside alike, and addressing a set is done from OUTSIDE far more
	// often: a script that rewrites one warehouse's records says which warehouse before anything else.
	//
	// The filter is what makes a write mean "replace THESE records" rather than "replace the table":
	// a set read or built without one and then written IS the whole table, which is exactly how it
	// should read — but only a caller who can SAY the filter gets to choose between the two.
	//
	// 🛑 IT WAS ONCE DECLARED A SECOND TIME, as a member-table property with a tag of its own, because
	// back then a bound name reached the list but not its VALUE (Max, 2026-09-08: *"this is probably
	// left over from when IntelliSense did not work"*). That is a symptom hidden, not a road built:
	// the same gap silently affected every other bound name on a set. The tag is gone and the set now
	// answers bound names the way a document already did — one road, ibValueModuleDataObject's GetPropVal,
	// and the list stopped saying `Filter` twice as a side effect rather than as a fix.

	class ibValueRecordSetObjectRegisterColumnCollection : public ibValueModel::ibValueModelColumnCollection {
	public:

		class ibValueRecordSetRegisterColumnInfo : public ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo {
	public:

			ibValueRecordSetRegisterColumnInfo();
			ibValueRecordSetRegisterColumnInfo(ibValueMetaObjectAttributeBase* attribute);
			virtual ~ibValueRecordSetRegisterColumnInfo();

			virtual ibModelId GetColumnId() const { return m_metaAttribute->GetColumnId(); }
			virtual ibString GetColumnName() const { return m_metaAttribute->GetName(); }
			virtual ibString GetColumnCaption() const { return m_metaAttribute->GetSynonym(); }
			virtual const ibTypeDescription GetColumnType() const { return m_metaAttribute->GetTypeDesc(); }
			// The attribute tells the declaration from what a value may be (a characteristic answers with
			// its chart's list) — ask it rather than deciding here.
			virtual const ibTypeDescription GetColumnTypeValue() const { return m_metaAttribute->GetTypeValueDesc(); }
			virtual const ibFormatString& GetColumnFormat() const {
				return ibBackendTypeApplicationFactory::GetFormatFromColumn(m_metaAttribute->GetFormat(), m_metaAttribute->GetTypeDesc());
			}
			virtual ibString GetColumnMask() const override { return m_metaAttribute->GetMask(); }
			virtual bool IsColumnAvailable() const override { return m_metaAttribute->IsAvailable(); }

			// The column's answers (ibBackendSourceColumn) — the attribute's own.
			virtual ibString GetName() const override { return m_metaAttribute->GetName(); }
			virtual ibString GetSynonym() const override { return m_metaAttribute->GetSynonym(); }
			virtual ibString GetComment() const override { return m_metaAttribute->GetComment(); }
			virtual ibTypeDescription& GetTypeDesc() const override { return m_metaAttribute->GetTypeDesc(); }
			virtual ibTypeDescription& GetTypeValueDesc() const override { return m_metaAttribute->GetTypeValueDesc(); }
			virtual bool IsAllowed() const override { return m_metaAttribute->IsAllowed(); }
			virtual bool IsAvailable() const override { return m_metaAttribute->IsAvailable(); }
			virtual ibPictureDescription GetColumnPicture() const override { return m_metaAttribute->GetColumnPicture(); }

			// The attribute the column is.
			const ibValueMetaObjectAttributeBase* GetAttribute() const { return m_metaAttribute; }

			friend ibValueRecordSetObjectRegisterColumnCollection;

		private:
			ibValueMetaObjectAttributeBase* m_metaAttribute;
		};

	public:

		ibValueRecordSetObjectRegisterColumnCollection();
		ibValueRecordSetObjectRegisterColumnCollection(ibValueRecordSetObject* ownerTable);
		virtual ~ibValueRecordSetObjectRegisterColumnCollection();

		virtual ibValueModelColumnInfo* GetColumnInfo(unsigned int idx) const override {
			if (idx >= m_listColumnInfo.size())   // `size() < idx` let idx == size() through onto end()
				return nullptr;
			auto it = m_listColumnInfo.begin();
			std::advance(it, idx);
			return it->second;
		}

		// The collection IS the count: the ctor inserts every generic attribute, keyed by its (unique)
		// metaId, with no filter. Asking the metaobject again rebuilt a vector on every call - and
		// GetColumnById calls this once per iteration, so an id lookup allocated once per column visited.
		virtual unsigned int GetColumnCount() const override { return m_listColumnInfo.size(); }

		//array support
		virtual bool SetAt(const ibValue& varKeyValue, const ibValue& varValue) override;
		virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

		// The attribute a column of the set is, by its id — out of this map; the metaobject is not walked for it.
		const ibValueMetaObjectAttributeBase* GetAttributeById(const ibModelId& id) const {
			const auto found = m_listColumnInfo.find(id);
			return found != m_listColumnInfo.end() ? found->second->GetAttribute() : nullptr;
		}

		friend class ibValueRecordSetObject;

	protected:
		ibValueRecordSetObject* m_ownerTable;
		std::map<ibModelId, ibValuePtr<ibValueRecordSetRegisterColumnInfo>> m_listColumnInfo;
	};

	class ibValueRecordSetObjectRegisterReturnLine : public ibValueModelReturnLine {
	public:

		ibValueRecordSetObjectRegisterReturnLine(ibValueRecordSetObject* ownerTable = nullptr,
			const ibDataViewItem& line = ibDataViewItem());
		virtual ~ibValueRecordSetObjectRegisterReturnLine();

		virtual ibValueModel* GetOwnerModel() const { return m_ownerTable; }

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal); //setting attribute
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal); //attribute value

		//Get ref class
		virtual ibClassId GetClassType() const;

		virtual ibString GetClassName() const;
		virtual ibString GetString() const;

		friend class ibValueRecordSetObject;
	private:
		ibValueRecordSetObject* m_ownerTable;
	};

	class ibValueRecordSetObjectRegisterKeyValue : public ibValueDynamicMembers {
	public:
		class ibValueRecordSetObjectRegisterKeyDescriptionValue : public ibValueDynamicMembers {
	public:

			ibValueRecordSetObjectRegisterKeyDescriptionValue(ibValueRecordSetObject* recordSet = nullptr, const ibAppMetaId& id = ibAppMetaId());
			virtual ~ibValueRecordSetObjectRegisterKeyDescriptionValue();

			virtual bool IsEmpty() const { return false; }

			//****************************************************************************
			//*                              Support methods                             *
			//****************************************************************************

			void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
			virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);       // method call

			virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);//setting attribute
			virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);//attribute value

		protected:
			ibAppMetaId m_metaId;
			ibValueRecordSetObject* m_recordSet;
		};
	public:

		ibValueRecordSetObjectRegisterKeyValue(ibValueRecordSetObject* recordSet = nullptr);
		virtual ~ibValueRecordSetObjectRegisterKeyValue();

		virtual bool IsEmpty() const { return false; }

		//****************************************************************************
		//*                              Support methods                             *
		//****************************************************************************

		void FillMembers(ibMemberTable& helper) const;   // bound in ctor (was PrepareNames)
		virtual bool CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray);       // method call

		virtual bool SetPropVal(const long lPropNum, const ibValue& varPropVal);//setting attribute
		virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal);//attribute value

	protected:
		ibValueRecordSetObject* m_recordSet;
	};

protected:
	ibValueRecordSetObject(const ibValueMetaObjectRegisterData* metaObject, const ibUniqueKeyPair& uniqueKey);
	ibValueRecordSetObject(const ibValueRecordSetObject& source);
public:
	virtual ~ibValueRecordSetObject();

	void CreateEmptyKey();
	bool InitializeObject(const ibValueRecordSetObject* source = nullptr, bool newRecord = false);
	// The set's own members, a level of their own under the module's names and above a register's verbs:
	// LockForUpdate, and the row verbs every register answers alike (Total, UnloadColumn, FindRows - the RAM
	// base's, as a value table and a tabular section answer them). (Filter, DataExchange and AdditionalProperties are the module's —
	// export variables, InitializeObject.)
	void FillRecordSetMembers(ibMemberTable& helper) const;

	bool FindKeyValue(const ibAppMetaId& id) const { return m_keyValues.find(id) != m_keyValues.end(); }
	template <typename value>
	void SetKeyValue(const ibAppMetaId& id, value&& cValue) {
		// Not found is a key its register has switched off — kept as given, no assertion (FindObjectByFilter).
		const ibValueMetaObjectAttributeBase* attribute = m_metaObject->FindAnyAttributeObjectByFilter(id);
		m_keyValues.insert_or_assign(
			id, attribute != nullptr ? attribute->AdjustValue(cValue) : cValue
		);
	}

	const ibValue& GetKeyValue(const ibAppMetaId& id) const { return m_keyValues.at(id); }
	void EraseKeyValue(const ibAppMetaId& id) { m_keyValues.erase(id); }

	//copy new object — born owned (ibValueMetaObjectRecordData::CreateRecordDataObjectValue says why)
	virtual ibValuePtr<ibValueRecordSetObject> CopyRegisterValue();

	bool Selected() const { return m_selected == ibSelection::Selected; }
	// The script's Read: in a transaction it holds the set's key first — shared, exclusive with LockForUpdate — and
	// reads under it (docs/private/record-locks.md, stage 12).
	void Read();

	// Helper + NVI DoGetPMethods come from ibValueDynamicMembers (via the table
	// chain root). The module-export surface autobinds in the descriptor ctor.

	//counter
	virtual void SourceIncrRef() { ibValue::IncrRef(); }
	virtual void SourceDecrRef() { ibValue::DecrRef(); }

	// A set is an object, never an empty value — whatever its rows and whether it was read (#712): ValueIsFilled said
	// False of a set holding rows added in code, and True once it was cleared. Whether anything is stored under its
	// key is Selected().
	virtual bool IsEmpty() const override { return false; }

	//set modify
	virtual void Modify(bool mod) { m_objModified = mod; }

	//is modified
	virtual bool IsModified() const { return m_objModified; }

	//check is changes data in db
	virtual bool ModifiesData() { return true; }

	//get metaData from object
	virtual const ibValueMetaObjectRegisterData* GetMetaObject() const { return m_metaObject; }

#pragma region _tabular_data_
	//get metaData from object
	virtual const ibValueMetaObjectGenericData* GetSourceGenericObject() const override { return GetMetaObject(); }

	//get metaData: the record set's own application via its meta object; no object -> the active application, so reference-
	//typed columns still resolve their targets. Mirrors ibValueModelTable / the object list.
	virtual const ibMetaData* GetSourceMetaData() const override {
		const ibValueMetaObjectCompositeData* mo = GetSourceMetaObject();
		return mo != nullptr ? mo->GetMetaData() : nullptr;
	}

	//Get ref class
	virtual ibClassId GetSourceClassType() const { return GetClassType(); }

	// The source: its columns, each its attribute's own descriptor (the column info is one).
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	// A set is no record of its own — it is the register's records under its key (m_keyValues); its guid is minted
	// once per set, so two sets never share one. Its kind is its register's (ibTabularDataObject::GetTypeGuid).
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_guid; }

	// What a column says about its value — its attribute's own answer (ibSourceDataObject).
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const override;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const override;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const override;
	virtual ibString GetMask(const ibSourceId& id) const override;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const override;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const override;
	virtual ibValue AdjustValue(const ibSourceId& id, const ibValue& value) const override;
	virtual std::vector<ibSourceId> GetLinked(const ibSourceId& edited) const override;   // one walk over its column map
#pragma endregion

	virtual bool AutoCreateColumn() const { return false; }
	// A line's cell is typed in where the set stands on a form - a document's movements put right by hand - but for the
	// two its write fills: the recorder and the line's number.
	virtual bool EditableLine(const ibDataViewItem& item, ibModelId col) const {
		return ibValueModel::EditableLine(item, col) && !m_metaObject->IsRegisterRecorder(col) && !m_metaObject->IsRegisterLineNumber(col);
	}

	// Command store (ibStandardCommandTabular): the value table's Add / Copy / Edit / Delete, on the selected line.
	enum { eAddValue = 1, eCopyValue, eEditValue = 3 | eStartEditingFlag, eDeleteValue = 4 };   // Edit's id carries the front-edit flag
	virtual void GetCommandCollection(const ibFormType& formType, std::vector<ibCommandItem>& commands) const override;
	virtual void CallAsCommand(const ibActionId& lNumAction, const ibDataViewCommandContext& ctx, ibBackendValueForm* srcForm) override;

	// implementation of base class virtuals to define model
	virtual void GetValueByRow(ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) const override;
	virtual bool SetValueByRow(const ibVariant& variant,
		const ibDataViewItem& row, ibModelId col) override;

	//support def. methods (in runtime)
	virtual long AppendRow(unsigned int before = 0);

	// The line taken out — the form's Delete and the script's (#710), as a value table's and a tabular section's. Taking
	// one out is a change, as Clear is.
	void DeleteValue(const ibDataViewItem& row);

	virtual bool LoadDataFromTable(ibValueModel* srcTable);
	virtual ibValuePtr<ibValueModel> SaveDataToTable() const;

	// Phase B template-method scaffolds. The 3 register-set leaves
	// (Accumulation / Accounting / Information) have byte-identical
	// Write/Delete pipelines mod class-name qualification on
	// SaveData / DeleteData — the base owns the scaffold here, the
	// leaves inherit it verbatim (zero per-subclass override).
	// SaveData(replace, clearTable) / DeleteData() resolve through
	// virtual dispatch into the leaf's type-specific UPSERT SQL.
	//
	// `clearTable` — whether the set gives up its lines once they are stored. A set that REPLACED what its filter holds
	// is what is stored, and keeps them: more added and written again replaces with all of it. One that ADDED
	// (`replace` false) hands them over, or its next write would add them twice.
	virtual bool WriteRecordSet(bool replace, bool clearTable);
	virtual bool DeleteRecordSet();

	//array
	virtual bool GetAt(const ibValue& varKeyValue, ibValue& pvarValue) override;

	//Get ref class
	virtual ibClassId GetClassType() const override;

	virtual ibString GetClassName() const override;
	virtual ibString GetString() const override;

	// Iterator runtime path lives on ibValueModel (the paged Get*Fetch cursor over RunComposerPage).
	// GetEmptyRow yields the typed skeleton that the iterator state surfaces as IntelliSense type hint.
	virtual ibValue GetEmptyRow() override {
		return new ibValueRecordSetObjectRegisterReturnLine(this, ibDataViewItem());
	}

protected:

	virtual bool ExistData();
	virtual bool ExistData(ibNumber& lastNum); //for records
	virtual bool ReadData();
	virtual bool ReadData(const ibUniqueKeyPair& key);
	virtual bool SaveData(bool replace = true, bool clearTable = true);
	virtual bool DeleteData();

	// Layer-1 DB row-lock for register record-set writes. Locks the
	// matching rows on this register's own table by the full key set
	// (m_keyValues) — uniform across all register shapes:
	//   • recorder-keyed (Accumulation / Accounting / IR-Subordinate)
	//     → m_keyValues holds Recorder field → lock all rows for that
	//       recorder
	//   • dimension-keyed (Information Register without recorder)
	//     → m_keyValues holds dimensions + optional period → lock the
	//       matching row(s)
	//
	// Concurrent Document.Write / direct RecordSet.Write that produce
	// the same key set serialize through the driver's FOR UPDATE /
	// WITH LOCK. The cascade case (Document.Write fires register
	// writes for its own ref inside the same TX) is re-entrant — the
	// rows are already locked by this TX, so the second acquire is a
	// no-op at the DB level.
	//
	// No DataVersion check (registers don't carry one; Document.Write
	// does the version-check on the Document row itself).
	//
	// Skipped silently when m_keyValues is empty or m_metaObject has
	// no resolvable key attributes (defensive — should not happen on a
	// well-formed register but doesn't crash on a partially-initialized
	// record set).
	//
	// Must be called inside an active TX (the SafeBeginTransaction
	// scope on the WriteRecordSet / DeleteRecordSet hot path).
	// See docs/private/record-locks.md "Registers — keyed by recorder Document".
	bool LockByKeys();

	// Phase A scaffold helpers — register-side counterparts of the
	// ibValueRecordDataObjectRef Begin*/Commit* pair. Subclasses
	// (Accumulation / Accounting / Information) reduce to per-type
	// middle (BeforeWrite + SaveData + OnWrite cancel handling).
	//
	// Usage:
	//   bool ibValueRecordSetObjectXxx::WriteRecordSet(bool r, bool c) {
	//     ibConnectionScope scope = ibSession::Current()->OpenConnectionScope();
	//     if (!BeginRecordSetWriteScope(scope)) return true;
	//     /* === middle: BeforeWrite + SaveData(r, c) + OnWrite === */
	//     CommitRecordSetScope(scope);
	//     return true;
	//   }
	//
	// Begin runs designer/eval skip + scope/access check + TX begin +
	// LockByKeys; Commit runs SafeCommitTransaction + clears
	// m_objModified. No Notify on register-side (they're owned by a
	// recorder Document, the Document's Write fires the form notify).
	bool BeginRecordSetWriteScope (ibConnectionScope& scope);
	bool BeginRecordSetDeleteScope(ibConnectionScope& scope);
	void CommitRecordSetScope     (ibConnectionScope& scope);

	////////////////////////////////////////


protected:

	//set meta/get meta
	virtual bool SetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, const ibValue& varMetaVal) override;
	virtual bool GetValueByMetaId(const ibDataViewItem& item, const ibAppMetaId& id, ibValue& pvarMetaVal) const override;

protected:

	friend class ibValueRecordManagerObject;
	friend class ibValueRecordDataObjectRecorderRef;                       // …and NotSelected for a set its write gave back
	friend class ibValueRecordDataObjectRecorderRef::ibRecorderRegister;   // says NothingStored for a new recorder

	// WHAT THE BASE HOLDS UNDER THE KEY, as far as the set knows. NotSelected — a fresh set, or one deleted: its write
	// locks the key and clears it. Selected — read, or written. ⭐ NothingStored — the set of a recorder written for the
	// first time (ibRecorderRegister::CreateRecordSet): nothing is stored under the key, and the recorder's own row lock
	// stands for its lines, so its write neither locks them (LockByKeys) nor deletes them; written, it knows Selected or
	// NotSelected like any set.
	enum class ibSelection { NotSelected, NothingStored, Selected };

	bool m_objModified;
	ibSelection m_selected;
	bool m_lockForUpdate = false;   // LockForUpdate: Read holds the key exclusive

	ibRowMetaValues m_keyValues;
	ibUniqueKey m_guid = ibNewUniqueGuid;

	const ibValueMetaObjectRegisterData* m_metaObject;

	ibValuePtr<ibValueRecordSetObjectRegisterColumnCollection> m_recordColumnCollection;
	ibValuePtr<ibValueRecordSetObjectRegisterKeyValue> m_recordSetKeyValue;
	ibValuePtr<ibValueDataExchange> m_dataExchange;   // DataExchange — as an object's
	ibValue m_additionalProperties;   // AdditionalProperties — as an object's

};

class BACKEND_API ibValueRecordManagerObject : public ibValueDynamicMembers,
	public ibSourceDataObject, public ibStandardCommandSource {
	public:
protected:
	ibValueRecordManagerObject(const ibValueMetaObjectRegisterData* metaObject, const ibUniqueKeyPair& uniqueKey);
	ibValueRecordManagerObject(const ibValueRecordManagerObject& source);
public:

	ibValueRecordSetObject* GetRecordSet() const { return m_recordSet; }

	// NOT transferable across sessions. A record manager is not a door either — it
	// OWNS a record set (m_recordSet above) that is being edited, and it holds the
	// key that set is keyed by. Passing it would hand another session a live,
	// half-written buffer; the fact that it also carries the session's runtime and
	// rights, like every other manager, is the second reason rather than the first.
	virtual bool IsTransferable() const override { return false; }

	virtual ~ibValueRecordManagerObject();

	virtual void CreateEmptyKey();

	bool InitializeObject(const ibValueRecordManagerObject* source = nullptr, bool newRecord = false);
	bool InitializeObject(const ibUniqueKeyPair& key);

	virtual bool IsNewObject() const override { return !m_recordSet->Selected(); }

	//get metaData from object
	virtual const ibValueMetaObjectGenericData* GetSourceGenericObject() const final { return GetMetaObject(); }
	// Metadata via THIS source's metaobject (it has one here).
	virtual const ibMetaData* GetSourceMetaData() const override { const auto* mo = GetMetaObject(); return mo != nullptr ? mo->GetMetaData() : nullptr; }

	//Get ref class
	virtual ibClassId GetSourceClassType() const final { return GetClassType(); }

	//Get presentation
	virtual ibString GetSourceCaption() const override {
		// A record has no presentation of its own (GetString is its class), so a written one is its register's synonym
		// alone — it read "X: X" with the synonym said twice.
		return IsNewObject() ? m_metaObject->GetSynonym() + ibT(": ") + ibString(_("Creating")) : m_metaObject->GetSynonym();
	}

	//copy new object — born owned
	virtual ibValuePtr<ibValueRecordManagerObject> CopyRegisterValue();

	// Helper + NVI DoGetPMethods come from ibValueDynamicMembers; leaves bind their
	// own fillers. (PrepareNames is gone.)

	//counter
	virtual void SourceIncrRef() override { ibValue::IncrRef(); }
	virtual void SourceDecrRef() override { ibValue::DecrRef(); }

	//get unique identifier
	virtual const ibUniqueKey& GetSourceGuid() const override { return m_objGuid; }

	//save modify
	virtual bool SaveModify() override { return WriteRegister(); }

	//check is changes data in db
	virtual bool ModifiesData() override { return true; }

	//default methods
	virtual bool WriteRegister(bool replace = true) = 0;
	virtual bool DeleteRegister() = 0;

	//check is empty
	virtual bool IsEmpty() const override;

	//set modify
	virtual void Modify(bool mod) override;

	//is modified
	virtual bool IsModified() const override;

	//support source set/get data — id primitive
	virtual bool SetValueByMetaId(const ibAppMetaId& id, const ibValue& varMetaVal);
	virtual bool GetValueByMetaId(const ibAppMetaId& id, ibValue& pvarMetaVal) const;
	
	// ibSourceDataObject hop gate — resolve the id, then honour the pinned TYPE (CoerceHopType): a composite
	// reference FIELD of this object seeds UNDEFINED, so the shared helper hands back an empty typed twin.
	virtual bool SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value) override { return SetValueByMetaId(hop.m_id, value); }
	virtual bool GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const override;   // out-of-line (commonObject.cpp): filters the pin by the field's live declared type

	// What a field of this object says about its value — its attribute's own answer (ibSourceDataObject).
	virtual const ibChoiceTypeLinkDescription& GetTypeLink(const ibSourceId& id) const override;
	virtual const ibChoiceParameterLinksDescription& GetChoiceParameterLinks(const ibSourceId& id) const override;
	virtual const ibChoiceParametersDescription& GetChoiceParameters(const ibSourceId& id) const override;
	virtual const ibTranslateString& GetFormat(const ibSourceId& id) const override;
	virtual ibString GetMask(const ibSourceId& id) const override;
	virtual ibSelectMode GetSelectMode(const ibSourceId& id) const override;
	virtual ibAppMetaId GetChoiceForm(const ibSourceId& id) const override;
	virtual ibValue AdjustValue(const ibSourceId& id, const ibValue& value) const override;

	ibValue GetValueByMetaId(const ibAppMetaId& id) const {
		ibValue retValue;
		if (GetValueByMetaId(id, retValue))
			return retValue;
		return ibValue();
	}

	//support source data
	virtual const ibSourceExplorer* GetSourceExplorer() const override;

	//get metaData from object
	virtual const ibValueMetaObjectRegisterData* GetMetaObject() const {
		return m_metaObject;
	};

	//get frame
	virtual ibBackendValueForm* GetForm() const;

#pragma region _form_builder_h_
	//support show 
	virtual void ShowFormValue(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) = 0;
	virtual ibFormPtr<ibBackendValueForm> GetFormValue(const ibFormRequest& request = ibFormRequest(), ibBackendControlFrame* ownerControl = nullptr) = 0;
#pragma endregion 

	//default showing
	virtual void ShowValue() override { ShowFormValue(); }

	//Get ref class
	virtual ibClassId GetClassType() const override;

	virtual ibString GetClassName() const override;
	virtual ibString GetString() const override;

	//Working with iterators — walks named properties via GetPropVal
	virtual std::shared_ptr<ibValueIteratorState> CreateIterator() override {
		class State : public ibValueIteratorState {
		public:
			State(ibValue* host, unsigned int n) : m_host(host), m_n(n) {}
			bool MoveNext(ibValue& current) override {
				if (m_started) ++m_pos; else m_started = true;
				if (m_pos >= m_n) return false;
				current = ibValue();
				m_host->GetPropVal(static_cast<long>(m_pos), current);
				return true;
			}
			void Reset() override { m_pos = 0; m_started = false; }
		private:
			ibValue* m_host;
			unsigned int m_n;
			unsigned int m_pos = 0;
			bool m_started = false;
		};
		const unsigned int n = GetPMethods()->GetNProps();
		return std::make_shared<State>(this, n);
	}

protected:

	virtual void PrepareEmptyObject(const ibValueRecordManagerObject* source);

protected:

	virtual bool ExistData();
	virtual bool ReadData(const ibUniqueKeyPair& key);
	virtual bool SaveData(bool replace = true);
	virtual bool DeleteData();

protected:

	ibUniqueKeyPair m_objGuid;

	const ibValueMetaObjectRegisterData* m_metaObject;

	ibValuePtr<ibValueRecordSetObject> m_recordSet;
	ibValuePtr<ibValueModel::ibValueModelReturnLine> m_recordLine;
};
#pragma endregion


#endif
