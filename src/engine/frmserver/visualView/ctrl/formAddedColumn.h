#ifndef __FORM_ADDED_COLUMN_H__
#define __FORM_ADDED_COLUMN_H__

// -----------------------------------------------------------------------
// ibFormAddedColumn — a column a form adds to the rows of a tabular section it shows (#785).
//
// Declared on the form's attribute that holds the object (ibFormAttributeValue's description keeps the list and saves
// it with the attribute), and handed to the section of that object, whose rows then hold a cell of it while the form is
// open (ibValueTabularSectionDataObjectBase::SetAddedColumns). Nothing of it is stored with the object: the form's own
// handlers fill it — when the form opens, when a row changes.
//
// It is a column as every model's column is (ibValueModelColumnInfo, so ibBackendSourceColumn too): the section's
// collection and explorer list it beside the section's attributes, and a table box binds to it as to them. And it is
// the property object the studio's inspector edits after Add column: Name, Caption, Type — as a value table's column.
// -----------------------------------------------------------------------

#include "frmserver/frmserver.h"
#include "backend/tabularModel.h"                       // ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo
#include "backend/propertyManager/propertyManager.h"
#include "backend/srcDataObject.h"                      // SyntheticId — its id on a path
#include "core/formId.h"
#include "core/stringUtils.h"

class FRMSERVER_API ibFormAddedColumn :
	public ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo,
	public ibPropertyObject,
	public ibBackendTypeApplicationFactory {
public:

	ibFormAddedColumn(const ibMetaData* metaData = nullptr, const ibAppMetaId& section = ibAppMetaId(),
		const ibFormId& id = ibFormId(), const ibString& name = ibEmptyString);
	virtual ~ibFormAddedColumn();

	// --- the column: its id on a path is the form's number of it made a synthetic one, so it meets none of the
	// section's attributes; its name, caption and type are its properties' own. ----------------------------------------
	virtual ibModelId GetColumnId() const override { return SyntheticId(ibSyntheticKind::Added, m_id.GetValue()); }
	virtual ibString GetColumnName() const override { return m_propertyName->GetValueAsString(); }
	virtual void SetColumnName(const ibString& name) override { m_propertyName->SetValue(name); }
	virtual ibString GetColumnCaption() const override { return GetSynonym(); }
	virtual const ibTypeDescription GetColumnType() const override { return m_propertyType->GetValueAsTypeDesc(); }
	virtual void SetColumnType(const ibTypeDescription& typeDescription) override { m_propertyType->SetValue(typeDescription); }

	// --- ibBackendSourceColumn — the header a table box shows (its Caption, else made of the Name) and the type. -------
	virtual ibString GetName() const override { return m_propertyName->GetValueAsString(); }
	virtual ibString GetSynonym() const override {
		return !m_propertyCaption->IsEmptyProperty() ? m_propertyCaption->GetValueAsTranslateString() : stringUtils::GenerateSynonym(GetName());
	}

	// --- ibBackendTypeApplicationFactory — the Type property resolves through it: the form's application. -------------
	virtual ibTypeDescription& GetTypeDesc() const override { return m_propertyType->GetValueAsTypeDesc(); }
	virtual ibSelectorDataType GetFilterDataType() const override { return ibSelectorDataType::ibSelectorDataType_reference; }
	virtual const ibMetaData* GetMetaData() const override { return m_metaData; }

	// --- ibPropertyObject — the inspector's. ----------------------------------------------------------------------------
	virtual ibString GetClassName() const override { return ibValue::GetClassName(); }
	virtual ibString GetObjectTypeName() const override { return GetColumnName(); }
	virtual bool IsEditable() const override { return true; }

	// The Name, Caption and Type, the section and the id — one node per column, written by the attribute.
	virtual bool WriteProperty(ibDataNode& node) const override;
	virtual bool ReadProperty(const ibDataNode& node) override;

	// The tabular section its rows are, and the form's number of it.
	const ibAppMetaId& GetSection() const { return m_section; }
	const ibFormId& GetFormId() const { return m_id; }

private:

	const ibMetaData* m_metaData;
	ibAppMetaId m_section;
	ibFormId m_id;

	ibPropertyCategory* m_categoryCommon = ibPropertyObject::CreatePropertyCategory(ibT("Common"), _("General"));
	ibPropertyUString* m_propertyName = ibPropertyObject::CreateProperty<ibPropertyUString>(m_categoryCommon, ibT("Name"), _("Name"),
		_("The column's name: how a row reads and writes it in the form's module (Row.<Name>). Unique among the section's columns."), ibT(""));
	ibPropertyTString* m_propertyCaption = ibPropertyObject::CreateProperty<ibPropertyTString>(m_categoryCommon, ibT("Caption"), _("Caption"),
		_("The header of a table column bound to it. Empty: made from the name. Can be written per language."), ibT(""));
	ibPropertyType* m_propertyType = ibPropertyObject::CreateProperty<ibPropertyType>(m_categoryCommon, ibT("Type"), _("Type"),
		_("Which values the column holds; a value of another type is converted to it when written. The form fills it - it is kept with the rows while the form is open and is not stored with the object."),
		ibValueTypes::TYPE_STRING);
};

#endif
