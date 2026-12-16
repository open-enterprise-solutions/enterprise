#ifndef __PROPERTY_CHOICE_LINK_H__
#define __PROPERTY_CHOICE_LINK_H__

#include "backend/propertyManager/propertyObject.h"
#include "core/description/choiceLinkDescription.h"

// Forward, not included: this header is pulled in by propertyManager.h, which the metadata headers
// themselves include - asking for them back from here is the circle the property family is arranged to
// avoid. The definitions arrive in the .cpp, which is where they are used.
class ibValueMetaObjectAttributeBase;
class ibMetaData;

// ⭐ WHAT GOVERNS THE TYPE OF THIS FIELD — one property holding an ibChoiceTypeLinkDescription, the way
// the type property holds an ibTypeDescription. It answers WHICH LIST OPENS; what is shown inside it is
// the choice parameters' answer, and the two are separate properties because they produce different
// things (docs/private/choice-links.md § 1).
//
// ⭐ WHICH FIELDS MAY GOVERN IS ANSWERED HERE, and nowhere else — the inspector's drop-down and any tool
// that writes this link both ask. Every field beside this one that holds ANYTHING is offered, because a
// link by type is the choice of the COLUMN the type is pulled from (Max, 2026-09-23: "I just point at
// the column I pull it from"), and what is pulled is that column's own `GetTypeValueDesc`.
//
// 🛑 TWO NARROWER RULES WERE TRIED AND BOTH FAILED THE SAME WAY — first "only a characteristic", then
// "only a field whose two type answers differ". Each made the mechanism be ABOUT characteristics, so
// beside a field that had none the list came up empty and the link could not be set at all. A refusal
// nobody can satisfy is not a safeguard. The one thing with nothing to give is an empty declaration
// (ibChoiceLinkResolver::CanGovern).
class BACKEND_API ibPropertyChoiceLink : public ibProperty {
	static ibVariant CreateVariantData(ibPropertyObject* property, const ibChoiceTypeLinkDescription& linkDesc = ibChoiceTypeLinkDescription());
public:

	ibChoiceTypeLinkDescription& GetValueAsLinkDesc() const;
	void SetValue(const ibChoiceTypeLinkDescription& val);

	// The fields that may govern this one, as the drop-down offers them.
	virtual ibPropertyChoiceMode GetValueList(ibPropertyChoiceList& list) override;

	ibPropertyChoiceLink(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString)
		: ibProperty(cat, name, label, helpString, CreateVariantData(cat->GetPropertyObject())) {}

	// NOTHING GOVERNS IT — the field opens the list its own type declares.
	virtual bool IsEmptyProperty() const override { return !GetValueAsLinkDesc().IsOk(); }

	// set/get property data
	virtual bool SetDataValue(const ibValue& varPropVal) override;
	virtual bool GetDataValue(ibValue& pvarPropVal) const override;

protected:

	// The family rule — a value arrives in whichever wrapper the caller was handed. See propertyRecord.h.
	virtual void DoSetValue(const ibVariant& val) override;

public:

	// readable node value
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

	// …and what its window asks of the application, as the old desktop's link-by-type window did when it opened
	// (now frmclient/win/dlgs/choiceLink): Targets — the reference types of the field (ibFieldReferenceTypes), each its Id,
	// Title, Type (the class its reference is registered under) and Picture; Sources — the fields that may govern it,
	// each its Id (the row's), Title, Picture and Path (the hops the link stores).
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader) override;
};

// ⭐ WHAT IS SHOWN IN THE LIST — the table beside the link above, holding an
// ibChoiceParameterLinksDescription. Its rows are edited in a dialog rather than on the inspector's row,
// so this class answers the two questions that dialog's drop-downs ask, and nothing else decides them:
// which parameters a row may fill, and which fields may supply a value.
//
// ⭐ THE OWNER IS A ROW OF THIS TABLE (choiceLinkDescription.h): a catalog declaring `ListOwner` gets
// one written for it, which is why there is no property for the owner anywhere.
class BACKEND_API ibPropertyChoiceParameterLinks : public ibProperty {
	static ibVariant CreateVariantData(ibPropertyObject* property, const ibChoiceParameterLinksDescription& paramsDesc = ibChoiceParameterLinksDescription());
public:

	ibChoiceParameterLinksDescription& GetValueAsParameterLinksDesc() const;
	void SetValue(const ibChoiceParameterLinksDescription& val);

	ibPropertyChoiceParameterLinks(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString)
		: ibProperty(cat, name, label, helpString, CreateVariantData(cat->GetPropertyObject())) {}

	// NO ROWS — the list shows everything the field's type holds.
	virtual bool IsEmptyProperty() const override { return !GetValueAsParameterLinksDesc().IsOk(); }

	// set/get property data
	virtual bool SetDataValue(const ibValue& varPropVal) override;
	virtual bool GetDataValue(ibValue& pvarPropVal) const override;

protected:

	virtual void DoSetValue(const ibVariant& val) override;

public:

	// readable node value
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

	// …and what its window asks of the application, as the old desktop's choice-parameters window did when it opened
	// (now frmclient/win/dlgs/choiceParameters): Targets as the link's, each its children the fields a row may fill
	// (ibChoiceParameterList, choiceHolder.h); Sources — the fields beside it that may supply a value (ibChoiceHolderFields), Title the holder
	// they stand in, each its Id (the row's), Title, Picture, Path (the hops a row stores), its children (Id) the
	// parameters it could fill, the likeliest first, and Default the obvious one.
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader) override;
};

// ⭐ THE CHOICE PARAMETERS — the fixed conditions beside the links (#773), holding an ibChoiceParametersDescription: a
// field of what is chosen and the value it is narrowed by (Max, 2026-12-15: "these are the choice parameters"). Its rows
// are edited in a dialog, as the links' are; the field's own type decides what a value is.
class BACKEND_API ibPropertyChoiceParameters : public ibProperty {
public:

	ibPropertyChoiceParameters(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString)
		: ibProperty(cat, name, label, helpString, CreateVariantData(cat->GetPropertyObject())) {}

	// NO ROWS — the list is narrowed by nothing fixed.
	virtual bool IsEmptyProperty() const override { return !GetValueAsParametersDesc().IsOk(); }

	// set/get property data
	virtual bool SetDataValue(const ibValue& varPropVal) override;
	virtual bool GetDataValue(ibValue& pvarPropVal) const override;

	// readable node value
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

	// …and what its window asks of the application: Targets as the links', each field with the Type a value of it is held
	// in and the Values that type lists, named (a reference holds a value its application declares — an enumeration's
	// member, a predefined item; a field of a type no fixed value is held for has no Type — ibIsChoiceParameterType).
	virtual bool GetProtocolValue(ibDataNode& row, ibReader reader) override;

	ibChoiceParametersDescription& GetValueAsParametersDesc() const;
	void SetValue(const ibChoiceParametersDescription& val);

protected:

	virtual void DoSetValue(const ibVariant& val) override;

private:

	static ibVariant CreateVariantData(ibPropertyObject* property, const ibChoiceParametersDescription& paramsDesc = ibChoiceParametersDescription());
};

// ⭐ THE CHOICE FORM — which form a choice of the field opens, beside the links and the parameters, and found as they
// are: the forms of the one thing the field refers to, through the path its owner stands on (ibFieldReferenceTypes),
// so an attribute, a form's field and a table column ask nothing of their own. Held by the form's application metaId;
// none for a field of several types or of none.
class BACKEND_API ibPropertyChoiceForm : public ibProperty {
public:

	ibPropertyChoiceForm(ibPropertyCategory* cat, const ibString& name, const ibString& label, const ibString& helpString)
		: ibProperty(cat, name, label, helpString, ibVariant(ibAppMetaId())) {}

	// NONE CHOSEN — or one that is no form of what the field refers to now.
	virtual bool IsEmptyProperty() const override { return !GetValueAsMetaId().IsOk(); }

	// The forms offered — those of the one thing the field refers to.
	virtual ibPropertyChoiceMode GetValueList(ibPropertyChoiceList& list) override;

	// set/get property data — a script reads and writes the form by its name
	virtual bool SetDataValue(const ibValue& varPropVal) override;
	virtual bool GetDataValue(ibValue& pvarPropVal) const override;

	// readable node value
	virtual bool ReadNodeValue(const ibDataValue& value) override;
	virtual bool WriteNodeValue(ibDataValue& value) const override;

	// The form chosen, where it is still one of those offered; none where it is not (the type moved on under it).
	ibAppMetaId GetValueAsMetaId() const;
};

#endif
