#ifndef __META_TABLE_H__
#define __META_TABLE_H__

#include "backend/metaCollection/metaObjectComposite.h"
#include "backend/query/queryable.h"
#include "backend/query/queryableFactory.h"   // ibQueryableSourceDescriptor (the tabular L4 source descriptor)
#include "backend/query/queryColumn.h"         // ibBackendColumnRawDB — the section's owner reference, as a field

#include <memory>
#include <mutex>   // std::once_flag

class ibValueMetaObjectRecordData;
class ibValueMetaObjectTableData;       // RAM-only tabular section (data tools / reports)
class ibValueMetaObjectTableDataRef;    // DB-backed tabular section (reference owners: catalog / document / charts)

// ibTabularQueryable — the L3 queryable for a DB-backed tabular section (uuid-keyed, line-number
// ordered). Only the Ref variant vends it — the RAM base has no physical table — so it navigates
// over ibValueMetaObjectTableDataRef. The adapter is parent-agnostic (the parent uuid is a query
// filter, supplied via WhereKey at read time), so a transient parent simply never queries it.
class BACKEND_API ibTabularQueryable : public ibBackendQueryable {
public:
	explicit ibTabularQueryable(const ibValueMetaObjectTableDataRef* meta) : m_meta(meta) {}
	virtual std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns() const override;                   // the owner Ref + the section's own attributes
	virtual ibString GetQueryTableName() const override;
	virtual ibString GetQueryName() const override;   // the section's user-facing name (change ledger)
	virtual ibString GetQuerySynonym() const override;   // …under its object's, as its descriptor's GetName
	virtual const ibMetaData* GetMetaData() const override;                  // metadata context for column-based value reads
	virtual const ibUniqueKey& GetQueryTableGuid() const override;    // stated, not derived — see the body (its metaobject is a composite)
	virtual ibQueryId GetQueryTableId() const override;
	// The owner reference, as a field of the section — built on demand, kept because a column is
	// known by its identity: one built anew per call would be another column each time.
	std::shared_ptr<const ibBackendQueryColumn> OwnerRefColumn() const;

private:
	const ibValueMetaObjectTableDataRef*    m_meta;
	mutable std::shared_ptr<const ibBackendColumnRawDB>  m_ownerRef;
	mutable std::once_flag                         m_ownerRefOnce;   // every session of the base asks it
};

// ibTabularSourceDescriptor — the DB-backed tabular section's L4 source descriptor. Like the
// standard ibMetaCommandDescriptor it CONTAINS the queryable and replaces the plain m_queryable
// field; but a tabular section is a SUB-object, so its (namespace, name) is PARENT-QUALIFIED —
// ns = the parent record/document's kind, name = "<Parent>.<Section>" — reached as the
// 3-segment source `Document.Expense.Goods`. Methods are out-of-line (the parent type is
// incomplete here).
class BACKEND_API ibTabularSourceDescriptor : public ibQueryableSourceDescriptor {
public:
	explicit ibTabularSourceDescriptor(ibValueMetaObjectTableDataRef* meta);
	ibString GetNamespace() const override;
	ibString GetName() const override;
	std::shared_ptr<const ibBackendQueryable> GetOwnerQueryable() const override;   // the object's — a section lives in it
	std::shared_ptr<const ibBackendQueryable> CreateQueryable(ibValue** paParams, long lSizeArray,
	                                                          const std::vector<ibQueryPredicatePtr>& conditions,
	                                                          const ibQueryReadColumns& read) override;
	std::shared_ptr<const ibBackendQueryable> GetQueryable() const { return m_queryable; }   // the metaobject's GetQueryable() forwards here
	// WHAT COLUMNS THIS SECTION HAS, asked without reading a row — the query constructor's
	// catalogue and every other reader of a source's shape. A tabular section answers with its own
	// attributes (line number + the columns declared in it); left unanswered, the base filled
	// nothing and a section stood in the tree as a leaf that could be joined and selected from.
	std::vector<std::shared_ptr<const ibBackendQueryColumn>> GetQueryColumns(const std::vector<ibValue>& args) const override;
	// …and the SOURCE's side — the section's real columns, its attributes as themselves, for a list or a report
	// that binds to them.
	void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const override;
private:
	ibValueMetaObjectTableDataRef*      m_meta;
	std::shared_ptr<ibTabularQueryable> m_queryable;
};

// ibValueMetaObjectTableData — the SHARED BASE for tabular sections (the generic "a tabular
// section" type used by collectors / data objects / queryable). Carries attributes + line number
// + use mode + the RAM-default behaviour (no queryable, plain value-ctor). It is NOT registered
// with the factory itself — the two thin leaves are: ibValueMetaObjectTableDataRam (RAM, MD_TBL)
// and ibValueMetaObjectTableDataRef (DB-backed, MD_TBLR). Naming is provisional (may be revised).
class BACKEND_API ibValueMetaObjectTableData : public ibValueMetaObjectCompositeData, public ibBackendQueryableHolder {
		public:

public:

	// base default vends NO queryable (no physical table); the DB leaf overrides this.
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return nullptr; }

	// A tabular section a form binds a table to may belong to a feature option, and its fields with it.
	virtual bool IsFeatureOptionAllowed() const override { return true; }

	// As a query names it: its owner's and its own - `Document.Sale.Goods`, no kind between them.
	virtual ibString GetFullName() const override;

	ibItemMode GetTableUse() const { return m_propertyUse->GetValueAsEnum(); }

	ibValueMetaObjectAttributePredefined* GetLineNumber() const { return m_propertyLineNumber->GetMetaObject(); }
	bool IsLineNumber(const ibAppMetaId& id) const { return id == (*m_propertyLineNumber)->GetAppMetaId(); }

	//get table class
	ibTypeDescription GetTypeDesc() const;

	// …and ITSELF on its object's level, into the object's explorer: its table, made and filled here — its columns, then
	// each column of numbers' total, a FIELD in it, not a column of its rows (Max, 2026-12-01). The one fill for every
	// object that has sections (nine builders wrote it each). The explorer knows no metaobject.
	void FillSourceExplorer(ibSourceDataObject::ibSourceExplorer& explorer) const;

	virtual ibClassId ResolveChild(const ibClassId& clsid) const {
		if (clsid == g_metaAttributeCLSID)
			return clsid;
		return 0;
	}

	//ctor
	ibValueMetaObjectTableData();
	virtual ~ibValueMetaObjectTableData();

	//support icons
	virtual ibPicture GetIcon() const;
	static ibPicture GetIconGroup();

	//events:
	virtual bool OnCreateMetaObject(ibMetaData* metaData, int flags);
	virtual bool OnLoadMetaObject(ibMetaData* metaData);
	virtual bool OnSaveMetaObject(int flags);
	virtual bool OnDeleteMetaObject();
	virtual bool OnRenameMetaObject(const ibString& newName) override;

	//for studio
	virtual bool OnReloadMetaObject();

	//module manager is started or exit
	//after and before for studio
	//ABSTRACT: a tabular section MUST be either RAM (Ram) or DB-backed (Ref). Each leaf overrides
	//this to register its own value-ctor, then chains to this base body (number line + framework).
	//Pure-virtual-with-body: the base supplies the common body but cannot be instantiated itself.
	virtual bool OnBeforeRunMetaObject(int flags) = 0;
	virtual bool OnAfterRunMetaObject(int flags);

	//after and before for studio
	virtual bool OnBeforeCloseMetaObject();
	virtual bool OnAfterCloseMetaObject();

#pragma region __generic_h__

	//attribute
	// No default argument: it was `= std::vector<...>()`, i.e. a NON-CONST reference bound to a
	// temporary — an MSVC extension GCC rejects. The base (ibValueMetaObjectCompositeData) already
	// provides the no-argument form as a separate overload that owns a local vector and forwards
	// here, so the default bought nothing. `using` re-exposes that overload, which this override
	// would otherwise hide.
	using ibValueMetaObjectCompositeData::GetGenericAttributeArrayObject;

	virtual std::vector<ibValueMetaObjectAttributeBase*> GetGenericAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		// No shared attributes here: a tabular section is not part of any composition
		// (ResolveChild does not accept the copy, so one could be neither created nor saved
		// in it). Calling the fill anyway would have looked like support and been a dead end.
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}

#pragma endregion
#pragma region __array_h__

	//any
	std::vector<ibValueMetaObjectAttributeBase*> GetAnyAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		// No shared attributes here: a tabular section is not part of any composition
		// (ResolveChild does not accept the copy, so one could be neither created nor saved
		// in it). Calling the fill anyway would have looked like support and been a dead end.
		FillArrayObjectByPredefinedAttribute(array);
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}

	//attribute
	std::vector<ibValueMetaObjectAttributeBase*> GetAttributeArrayObject(
		std::vector<ibValueMetaObjectAttributeBase*> array = std::vector<ibValueMetaObjectAttributeBase*>()) const {
		FillArrayObjectByFilter<ibValueMetaObjectAttributeBase>(array, { g_metaAttributeCLSID });
		return array;
	}

#pragma endregion
#pragma region __filter_h__

	//any
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAnyAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, { g_metaAttributeCLSID, g_metaPredefinedAttributeCLSID });
	}

	//attribute
	template <typename _T1>
	ibValueMetaObjectAttributeBase* FindAttributeObjectByFilter(const _T1& id) const {
		return FindObjectByFilter<ibValueMetaObjectAttributeBase>(id, { g_metaAttributeCLSID });
	}

#pragma endregion

	/**
	* Property events
	*/
	virtual void OnPropertyRefresh() override;

	//attributes
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

protected:

	//get default attributes
	virtual bool FillArrayObjectByPredefinedAttribute(std::vector<ibValueMetaObjectAttributeBase*>& array) const {
		array = { m_propertyLineNumber->GetMetaObject() };
		return true;
	}


	virtual bool ReadData(const ibDataNode& node) override;
	virtual bool WriteData(ibDataNode& node) const override;

	void FillFieldMembers(ibMemberTable& helper) const;   // Attributes; bound in ctor

private:

	ibPropertyCategory* m_categoryGroup = ibPropertyObject::CreatePropertyCategory(ibT("Group"), _("Group"));
	ibPropertyEnum<ibValueEnumItemMode>* m_propertyUse = ibPropertyObject::CreateProperty<ibPropertyEnum<ibValueEnumItemMode>>(m_categoryGroup, ibT("ItemMode"), _("Item mode"),
		_("In a catalog with folders: which nodes have this tabular section - items (the default), folders, or both. The other kind's form and record simply do not offer it."),
		ibItemMode::ibItemMode_Item);
	// The line number's length is the application's - shown and set as its type, a number alone (ibPropertyPredefinedType).
	// ⭐ ONE NAME, ONE PRESENTATION: `LineNumber`, shown as "No." - as a register record's (commonObject.h). Short
	// because a column of line numbers is narrow, and "No." because that is how English writes the numero sign (a bare
	// "N" reads as a count); the name in full because code must not guess: it was `NumberLine` here and an author wrote
	// the register's spelling (2026-11-19, Max: "so that we do not guess").
	ibPropertyPredefinedType* m_propertyLineNumber = ibPropertyObject::CreateProperty<ibPropertyPredefinedType>(m_categoryPredefined, ibValueMetaObjectCompositeData::CreateNumber(ibT("LineNumber"), _("No."),
		_("The line's number in the tabular section, from 1, kept by the platform: renumbered when lines are added, deleted or moved, and written with the object. Read-only for code."), 6, 0), { g_valueNumberCLSID });
};

// ibValueMetaObjectTableDataRam — RAM-only tabular section (data tools / reports). A thin
// leaf over the shared base: it adds nothing but its factory identity (MD_TBL) — no queryable,
// no physical table, the plain tabular value-ctor (inherited base behaviour).
class BACKEND_API ibValueMetaObjectTableDataRam : public ibValueMetaObjectTableData {
	public:
	ibValueMetaObjectTableDataRam();
	virtual ~ibValueMetaObjectTableDataRam();

	//registers the plain tabular value-ctor in its own run event.
	virtual bool OnBeforeRunMetaObject(int flags) override;
};

// ibValueMetaObjectTableDataRef — DB-backed tabular section. Adds the L4 source descriptor (the
// vended queryable + physical table) and registers itself as an L4 source on run / close. The
// reference owners (catalog / document / charts) hold these; their rows persist to the
// "<Parent><id>_VT<id>" table and are read/written through the L3 door.
class BACKEND_API ibValueMetaObjectTableDataRef : public ibValueMetaObjectTableData {
	public:

	ibValueMetaObjectTableDataRef();
	virtual ~ibValueMetaObjectTableDataRef();

	// the metaobject VENDS its queryable (via the L4 source descriptor it owns) — the common interface.
	virtual std::shared_ptr<const ibBackendQueryable> GetQueryable() const override { return m_queryable.GetQueryable(); }

	//physical DB table — only the DB variant has one.
	virtual ibString GetPhysicalTableName() const {
		ibValueMetaObject* parentMeta = GetParent();
		ibASSERT(parentMeta);
		return ibPhysicalName(ibPhysicalName(parentMeta->GetClassName(), parentMeta->GetAppMetaId()) + ibT("_VT"), GetAppMetaId());
	}

	//events — register the reference value-ctor in its own run event; (un)register the L4 source.
	virtual bool OnBeforeRunMetaObject(int flags) override;
	virtual bool OnAfterRunMetaObject(int flags) override;
	virtual bool OnBeforeCloseMetaObject() override;

private:

	// the L4 source descriptor — CONTAINS the vended queryable (stable for this tabular section's
	// life) and is registered with the factory on run / close; GetQueryable() forwards to it.
	ibTabularSourceDescriptor m_queryable{ this };
};

#endif
