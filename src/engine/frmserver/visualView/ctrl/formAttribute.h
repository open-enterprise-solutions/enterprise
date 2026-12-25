#ifndef __FORM_ATTRIBUTE_H__
#define __FORM_ATTRIBUTE_H__

// -----------------------------------------------------------------------
// ibValueFormAttribute — a FORM-LOCAL, typed source attribute.
//
// A form no longer works with a single hard-wired data object. Instead it
// owns a REGISTRY of attributes; each attribute is a typed slot that a
// source object is assigned into, and that controls bind to. The attribute
// is two things by inheritance:
//
//   * runtime value   — ibValueDynamicMembers (an ibValue): export-bound
//                        into the form module by Name, so script reaches it
//                        through `ThisForm.<Name>`.
//   * property object  — ibPropertyObject: Name + Type properties; lives
//                        ONLY on the front and is serialized together with
//                        the control tree, never in the data metadata.
//
// The source itself is NOT a base — a real ibSourceDataObject "flies into"
// the attribute (m_assignedSource). The MAIN attribute (registry owner) is
// where the source object passed to the form on open lands; from then on
// the value is read off this attribute. A simple-type attribute instead
// holds its own value cell.
//
// The attribute's TYPE drives what kind of source it accepts (object of a
// document / catalog, a list, a dynamic list, or a plain reference → read-
// only). Type-driven dispatch is staged; the first slice gates assignment
// by type and forwards reads to the assigned source.
// -----------------------------------------------------------------------

#include "frmserver/frmserver.h"           // FRMSERVER_API
#include "backend/compiler/value.h"
#include "backend/propertyManager/propertyManager.h"
#include "backend/backend_type.h"       // ibBackendFormAttribute (backend wrapper)
#include "backend/uniqueKey.h"
#include "core/stringUtils.h"         // stringUtils::GenerateSynonym (Synonym fallback, mirrors metaObject)

class BACKEND_API ibSourceDataObject;
class ibDataNode;
class BACKEND_API ibMetaData;
class FRMSERVER_API ibValueForm;
class FRMSERVER_API ibFormAddedColumn;   // formAddedColumn.h — a column the form adds to a tabular section's rows

// ⭐ WHAT A FORM ATTRIBUTE ASKS OF ITS FILLING. Two answers, and the picker offering them is a VIEW
// of this — not the other way round: the property stores a number, and every caller that read that
// number raw would be spelling "1" where it meant "show an error".
enum ibFormAttributeFillCheck {
	ibFormAttributeFillCheck_DontCheck = 0,
	ibFormAttributeFillCheck_ShowError,
};


// -----------------------------------------------------------------------
// ibFormAttributeValue — the form's per-attribute registry entry AND the runtime VALUE the
// attribute manages. It CREATES its own description (ibValueFormAttribute: the amorphous
// name / type / id) internally — outside the form only holders exist, never a bare description.
// Being a runtime value it is ref-counted; the form keeps these by ibValuePtr.
// -----------------------------------------------------------------------
class FRMSERVER_API ibFormAttributeValue :
	// ibValueDynamicMembers FIRST keeps ibValue at offset 0 (see reference_ibvalue_first_base_pmf).
	public ibValueDynamicMembers,
	public ibBackendSourceHolder,
	public ibPropertyObject {

	friend class ibValueForm;   // the form builds / configures the nested description via the holder

	// ── ibFormAttribute — PRIVATE nested Impl ────────────────────────────────────────────────
	// The amorphous description (Name / Type / FillCheck) — the holder's OWN entity, invisible
	// outside (like ibValueModelColumnInfo). A no-register internal value
	// type: never handed out bare, never serialized by its own clsid; the holder owns and drives it.
	class ibFormAttribute :
		public ibValueDynamicMembers,
		public ibPropertyObject,
		public ibBackendTypeApplicationFactory {
	public:

		ibFormAttribute(ibValueForm* ownerForm = nullptr);
		virtual ~ibFormAttribute();

		virtual ibString GetClassName() const override { return ibValue::GetClassName(); }
		virtual ibString GetObjectTypeName() const override { return GetName(); }
		// A form attribute is only editable when its owner form is (a form opened over a read-only metadata — a DB /
		// file application — is view-only). Out-of-line: ibValueForm is only forward-declared here.
		virtual bool IsEditable() const override;

		// ibBackendTypeApplicationFactory = the Type-application factory the Type property's variant resolves
		// through (internal — the holder's FAÇADE re-exposes name / id / type, never this object):
		virtual ibTypeDescription& GetTypeDesc() const override { return m_propertyType->GetValueAsTypeDesc(); }
		virtual ibSelectorDataType GetFilterDataType() const override { return ibSelectorDataType::ibSelectorDataType_any; }
		virtual const ibMetaData* GetMetaData() const override;

		// the description's OWN name / id / main — the holder's facade forwards to these:
		ibString GetName() const { return m_propertyName->GetValueAsString(); }
		// The inspector field is labelled "Caption", but the abstract-column base returns it as GetSynonym —
		// SAME Name / Synonym / Comment trio as ibValueMetaObject, so a control reads the header uniformly.
		// Caption is a TRANSLATE string (read the RESOLVED current-language text, not the raw loc container);
		// empty -> derive from the Name, exactly as ibValueMetaObject::GetSynonym does.
		ibString GetSynonym() const {
			return !m_propertyCaption->IsEmptyProperty() ?
				m_propertyCaption->GetValueAsTranslateString() : stringUtils::GenerateSynonym(GetName());
		}
		// A form attribute carries NO comment — the abstract-column presentation returns empty (a control's
		// tooltip comes from the field synonym, not a per-attribute comment). Its header IS the Synonym.
		ibString GetComment() const { return ibEmptyString; }
		bool     IsMain() const { return m_isMain; }
		// Added by the form's MODULE while it is open (ibValueForm::AddAttribute(name, typeDesc)) rather than designed:
		// not stored with the form, and the only kind a module may remove.
		bool     IsAddedByModule() const { return m_isAddedByModule; }
		ibFormId GetId() const { return m_attributeId; }

		// Holder-only (NOT on the interface) — reached through friendship from the holder / form:
		ibSourceDataType GetSourceDataType() const; // table (List type) / attribute
		bool IsTypeProperty(const ibProperty* prop) const { return prop == m_propertyType; }
		void SetAttributeName(const ibString& name) { m_propertyName->SetValue(name); }
		void SetMainAttribute(bool main) { m_isMain = main; }
		void SetAddedByModule(bool added) { m_isAddedByModule = added; }
		ibValueForm* GetOwnerForm() const { return m_ownerForm; }
		void SetOwnerForm(ibValueForm* ownerForm) { m_ownerForm = ownerForm; }
		virtual bool ReadProperty(const ibDataNode& node) override;
		virtual bool WriteProperty(ibDataNode& node) const override;
		// The added columns as WriteProperty wrote them — the main reads them from the stored node (ReadAttributes).
		void ReadAddedColumns(const ibDataNode& node);
		void SetAttributeId(const ibFormId& id) { m_attributeId = id; }
		// ⭐ WHAT THIS ATTRIBUTE ASKS OF ITS FILLING — and it comes back as the KIND, not as the
		// index of a row in a picker. The list's two entries and the number they store are one fact
		// with two spellings; a caller that has to know 1 means "show an error" is a caller reading
		// the widget instead of the setting.
		//
		// 🛑 IT WAS ANSWERED BY NOBODY until 2026-08-24: the property serialised both ways and was
		// edited in the studio, and no code anywhere asked. The seam it needed was a form-wide
		// pass — ibValueForm::CheckFilling, which is where it is asked now.
		ibFormAttributeFillCheck GetFillCheck() const {
			return static_cast<ibFormAttributeFillCheck>(m_propertyFillCheck->GetValueAsInteger());
		}

		// The columns this attribute adds to the rows of its object's tabular sections (#785) — declared here, saved with
		// the attribute, handed to the sections by the holder (ApplyAddedColumns).
		std::vector<ibValuePtr<ibFormAddedColumn>> m_addedColumns;

	protected:

		bool FillFillCheck(ibPropertyList* prop);

		ibValueForm* m_ownerForm;
		bool         m_isMain = false;
		bool         m_isAddedByModule = false;
		ibFormId     m_attributeId;

		ibPropertyCategory* m_categoryCommon = ibPropertyObject::CreatePropertyCategory(ibT("Common"), _("General"));
		ibPropertyUString* m_propertyName = ibPropertyObject::CreateProperty<ibPropertyUString>(m_categoryCommon, ibT("Name"), _("Name"), _("The attribute's name: how the form module reads and writes it (by bare name) and how a control's data path names it. Unique on the form."), ibT(""));
		ibPropertyTString* m_propertyCaption = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryCommon, ibT("Caption"), _("Caption"), _("The attribute's caption: the label of a control bound to it and its column header. Empty: made from the name. Can be written per language."), ibT(""));
		ibPropertyType* m_propertyType = ibPropertyObject::CreateProperty<ibPropertyType>(m_categoryCommon, ibT("Type"), _("Type"),
			_("Which values the attribute holds: a primitive, a reference, an object, or a list type such as a dynamic list or a value table. The type decides which controls can be bound to it and what they edit."),
			ibValueTypes::TYPE_STRING);
		ibPropertyList* m_propertyFillCheck = ibPropertyObject::CreateProperty<ibPropertyList>(m_categoryCommon, ibT("FillCheck"), _("Fill check"),
			_("Whether the attribute must be filled. Show error: ThisForm.CheckFilling() reports it when empty and answers False. Checked only when code calls CheckFilling() - the form does not check on its own."),
			&ibFormAttribute::FillFillCheck, 0);
	};

public:

	// Expose the internal description type so it can be REGISTERED in the class factory. A runtime property
	// object (one the inspector may show / GetClassName) must be registered, or GetClassType returns 0 and
	// GetClassName throws "Class not registered". It is a SYSTEM type: no ctor, never created by the factory
	// (CreateObject → null) — the holder builds it programmatically. (Public alias to the private nested type
	// so the file-scope SYSTEM_TYPE_REGISTER can name it.)
	using ibFormAttributeImpl = ibFormAttribute;

	// The holder IS the inspector's property-object — a pure ACCUMULATOR. It owns no properties
	// of its own; it attaches the attribute (its standard Name/Type/FillCheck) and, if the held
	// value supports properties (a dynamic list → Source/Settings), that value too — both show
	// as a single whole. The attribute stays amorphous; the value lives here. The description is
	// BUILT internally from the owner form (no external attribute object is ever passed in).
	explicit ibFormAttributeValue(ibValueForm* ownerForm = nullptr);
	ibFormAttributeValue(const ibFormAttributeValue&) = delete;
	ibFormAttributeValue& operator=(const ibFormAttributeValue&) = delete;
	~ibFormAttributeValue();   // source is not held separately (lives in m_value) — trivial

	// --- ibPropertyObject (accumulator: attaches attribute + value) ---------
	virtual ibString GetClassName() const override { return ibValue::GetClassName(); }   // registered value type
	virtual ibString GetObjectTypeName() const override { return m_attribute->GetObjectTypeName(); }
	virtual bool IsEditable() const override { return m_attribute->IsEditable(); }   // → attribute → owner form
	// Metadata flows THROUGH the form. The holder is the attach-owner a held dynamic list reaches from its
	// GetSourceMetaData(); forward to the attribute, which reads m_ownerForm->GetMetaData() (active-application
	// fallback). Without this the base returns null, so the held list's Source picker resolves the WRONG
	// (empty global) factory and lists nothing — even in the studio on the original application.
	virtual const ibMetaData* GetMetaData() const override { return m_attribute->GetMetaData(); }
	// Single interception point (the holder is what the inspector selects): forward the change
	// to the property's REAL owner (attribute / value — each reacts to its own), and on the
	// attribute's Type change re-materialise the value + re-accumulate.
	virtual void OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue) override;
	// A nested value (a value-table column-info) changed — the holder is the frontend end of the attach
	// chain, so it re-renders the bound control live.
	virtual void OnChildChanged() override;
	// Serialization: the attribute's own set, then the held value's own (its clsid's Source /
	// Settings). The attribute is read FIRST so its Type is known before the value materialises.
	virtual bool ReadProperty(const ibDataNode& node) override;
	virtual bool WriteProperty(ibDataNode& node) const override;

	// --- ibValue: the attribute's STRUCTURE as a script reads it (`ThisForm.Attributes`) — the properties of what it
	// accumulates (its description, and its value's when that has any), read-only. Its VALUE is read by its name.
	virtual bool GetPropVal(const long lPropNum, ibValue& pvarPropVal) override;

	// Re-accumulate: detach all, attach the attribute, then the held value (if it is a
	// property-object). Called on construction and whenever the value / Type changes.
	void Refresh();
	// …and the members are what it accumulates: one per property of each attached object (bound in ctor).
	void FillMembers(ibMemberTable& helper) const;

	// ibBackendSourceHolder FAÇADE — outside code reads name / id / type through the HOLDER;
	// the concrete description (ibFormAttribute) is never exposed. The holder forwards internally.
	ibString GetName() const override { return m_attribute->GetName(); }
	ibString GetSynonym() const override { return m_attribute->GetSynonym(); }
	ibString GetComment() const override { return m_attribute->GetComment(); }
	ibFormId GetId() const override { return m_attribute->GetId(); }
	ibSourceDataType GetSourceDataType() const override { return m_attribute->GetSourceDataType(); }
	bool     IsMain() const override { return m_attribute->IsMain(); }
	ibTypeDescription& GetTypeDesc() const override { return m_attribute->GetTypeDesc(); }

	// …and, past the interface: whether the module added it (ibValueForm::AddAttribute(name, typeDesc)), and what it
	// asks of its filling — read by the form's own pass (ibValueForm::CheckFilling).
	bool     IsAddedByModule() const { return m_attribute->IsAddedByModule(); }
	ibFormAttributeFillCheck GetFillCheck() const { return m_attribute->GetFillCheck(); }

	// The value this entry manages — kept in sync with the attribute's Type on every get/set
	// via AdjustValue (it carries the metadata): a value whose type still matches is kept; a
	// stale one (Type changed) comes back EMPTY of the new type. The attribute is amorphous —
	// the value lives HERE, not on it.
	bool GetValue(ibValue& value) const { m_value = m_attribute->AdjustValue(m_value); value = m_value; return true; }
	// PLAIN set — the source must seat as-is (AddMainAttribute seats it BEFORE the Type is set;
	// adjusting against the still-empty Type would drop it). The sync to the Type happens in
	// Refresh (after the Type is known / on a Type change).
	bool SetHeldValue(const ibValue& value) { m_value = value; return true; }   // not SetValue: ibValue::SetValue clashes

	// True when the attribute holds a MATERIALISED value of its own (a value-table WITH its designed
	// columns — even at zero rows, an object, a seated source) vs an unset slot. Set-main's source
	// shuffle must NOT overwrite such a value; only an unset slot inherits / drops a source (Refresh/
	// AdjustValue is the sole type-sync). Gate on the value TYPE, NOT IsEmpty(): a value-table's
	// IsEmpty() means "no rows", so a columns-only table would wrongly read as empty and get wiped.
	bool HasHeldValue() const { return m_value.GetType() != ibValueTypes::TYPE_EMPTY; }

	// Backing cell for the form-module local bind (the script variable's value) — the
	// LIVE slot address (BindLocalVariable stores the pointer; must stay valid).
	ibValue* GetBindValue() { return &m_value; }

	// The held value CONVERTED to a property-object / source — NOT stored separately; the value
	// (m_value) IS the source, kept alive by its own refcount. Both sync to the attribute's Type
	// first (AdjustValue). Null when the value is not that kind.
	ibPropertyObject*   GetValueAsProperty() const;   // → Source / Settings (a dynamic list)
	ibSourceDataObject* GetValueAsSource()   const;   // → the form's data source

	// ibBackendSourceHolder — the source is just the value as a source (not a stored field), its sections carrying the
	// columns this attribute adds to them (EnsureAddedColumns).
	const ibSourceDataObject* GetSourceValue() const override { EnsureAddedColumns(); return GetValueAsSource(); }
	void SetSourceValue(ibSourceDataObject* source);

	// True when the declared TYPE is a REFERENCE — everything read THROUGH it is read-only (only an OBJECT
	// source is written; a reference is re-pointed, never written into). Type, not the currently held value.
	bool IsReferenceType() const;

	// Read down a binding tail (relative to this entry): empty → the value itself;
	// deeper → step into the value (as a source object) and walk. Encapsulates the
	// source cross-cast so the form just delegates.
	bool GetValueByPath(const std::vector<ibSourceHop>& tail, ibValue& result) const;
	bool SetValueByPath(const std::vector<ibSourceHop>& tail, const ibValue& value);

	// ⭐ COLUMNS ADDED TO THE ROWS OF A TABULAR SECTION of the object this attribute holds (#785) — values a row holds
	// while the form is open and the form fills, never stored with the object. Declared and saved here, with the
	// attribute; the section of the held object is given them each time the object is seated or they change. A new one
	// is a String named uniquely among the section's columns (Column, Column1, …), its id the form's next; a section
	// the object has not is refused (null). Removed by its column id (GetColumnId) — false: none of that id.
	ibFormAddedColumn* AddColumnToSection(const ibAppMetaId& section, const ibString& name = ibEmptyString);
	bool RemoveAddedColumn(ibModelId columnId);
	ibFormAddedColumn* FindAddedColumn(ibModelId columnId) const;
	const std::vector<ibValuePtr<ibFormAddedColumn>>& GetAddedColumns() const { return m_attribute->m_addedColumns; }
	// …given to the sections of the held object — each section it names its columns, and `cleared` none (the section
	// whose last one went).
	void ApplyAddedColumns(const ibAppMetaId& cleared = ibAppMetaId()) const;
	// …and given again when a section of the held object has not got them: an object prepares itself anew
	// (PrepareEmptyObject) and makes new sections, and a module assigns another object into the slot. Asked each time the
	// object is read through the attribute — a walk, a binding, a table's rows — so no road reaches a section without them.
	void EnsureAddedColumns() const;

private:
	ibValuePtr<ibFormAttribute> m_attribute;   // the nested description (private Impl), created in the ctor
	mutable bool m_ensuring = false;           // EnsureAddedColumns under way: what it reads does not ask again
	mutable ibValue m_value;                         // the value the holder manages — IS the source/property; synced to Type via AdjustValue
};

#endif
