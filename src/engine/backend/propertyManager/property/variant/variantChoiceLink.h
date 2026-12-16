#ifndef __CHOICE_LINK_VARIANT_H__
#define __CHOICE_LINK_VARIANT_H__

#include "core/variant.h"
#include "backend/propertyManager/propertyObject.h"
#include "core/description/choiceLinkDescription.h"

#include <atomic>
#include <mutex>

// 🛑⭐⭐ WHAT A CHOICE NAMES IS A COLUMN OF A SOURCE, NEVER A METAOBJECT (Max, 2026-12-15). A field beside this one is
// one the form's source lists, a parameter one the source of what is chosen lists — asked of the holder of the choice's
// fields (choiceHolder.h), not here: these are the three VALUES, and a value asks. #773 declared a parameter here as the
// attribute metaobject, and every caller then included the metadata to ask it its type. A metaobject returned or taken
// by this header means a source does not say something yet: look at how the sources answer (srcDataObject.h,
// GetSourceExplorer) and teach the source, as #877 did for an object's Ref.

// The variant of a link by type — it holds an ibChoiceTypeLinkDescription, as ibVariantCalcSchedule
// holds a schedule and ibVariantAttribute holds a type description.
class BACKEND_API ibVariantChoiceLink : public ibVariant {
public:

	ibVariantChoiceLink(const ibPropertyObject* prop, const ibChoiceTypeLinkDescription& linkDesc = ibChoiceTypeLinkDescription())
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(prop), m_linkDesc(linkDesc) {}
	ibVariantChoiceLink(const ibVariantChoiceLink& src)
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(src.m_ownerProperty), m_linkDesc(src.GetLinkDesc()) {}

	ibChoiceTypeLinkDescription& GetLinkDesc() { RefreshLinkDesc(); return m_linkDesc; }
	const ibChoiceTypeLinkDescription& GetLinkDesc() const { RefreshLinkDesc(); return m_linkDesc; }

	// The fields this one may be linked to — asked of the value by its property, as a type's filter is
	// (ibPropertyType::GetFilterDataType).
	ibPropertyChoiceMode GetValueList(ibPropertyChoiceList& list) const;

	const ibPropertyObject* GetOwnerProperty() const { return m_ownerProperty; }

	virtual bool CompareValueEQ(const ibVariant& data) const override {
		const ibVariantChoiceLink* other = nullptr;
		return data.ConvertToValue(other) && GetLinkDesc() == other->GetLinkDesc();
	}

	// The governing field's name — what the inspector shows on the row. Empty when nothing governs it.
	virtual ibString GetString() const override;

protected:

	// ⭐ A LINK TO A FIELD THAT IS GONE IS DROPPED BY THE VALUE ITSELF — the way a type description drops a
	// type whose object is gone (ibVariantAttribute::GetTypeDesc), and asked on the same counter, so a
	// application that does not change pays once.
	void RefreshLinkDesc() const;

	const ibPropertyObject*              m_ownerProperty;
	mutable ibChoiceTypeLinkDescription  m_linkDesc;
	// One refresh at a time, the version asked again inside the lock — read by every session of the base
	// (ibVariantAttribute, the same counter and the same race).
	mutable std::atomic<unsigned int>    m_object_version { 0 };
	mutable std::mutex                   m_refreshMutex;
};

// The variant of the choice parameters — the table beside the link by type, in the same shape. Kept in
// this file because it is the same subject: what narrows the choice of a field.
class BACKEND_API ibVariantChoiceParameterLinks : public ibVariant {
public:

	ibVariantChoiceParameterLinks(const ibPropertyObject* prop, const ibChoiceParameterLinksDescription& paramsDesc = ibChoiceParameterLinksDescription())
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(prop), m_paramsDesc(paramsDesc) {}
	ibVariantChoiceParameterLinks(const ibVariantChoiceParameterLinks& src)
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(src.m_ownerProperty), m_paramsDesc(src.GetParametersDesc()) {}

	ibChoiceParameterLinksDescription& GetParametersDesc() { RefreshParametersDesc(); return m_paramsDesc; }
	const ibChoiceParameterLinksDescription& GetParametersDesc() const { RefreshParametersDesc(); return m_paramsDesc; }

	const ibPropertyObject* GetOwnerProperty() const { return m_ownerProperty; }

	virtual bool CompareValueEQ(const ibVariant& data) const override {
		const ibVariantChoiceParameterLinks* other = nullptr;
		return data.ConvertToValue(other) && GetParametersDesc() == other->GetParametersDesc();
	}

	virtual ibString GetString() const override;

protected:

	// ⭐ A ROW NAMING A FIELD THAT IS GONE IS DROPPED BY THE VALUE ITSELF, as the link above is (Max,
	// 2026-09-24: "if you delete an attribute that was part of the set, that row is simply dropped").
	void RefreshParametersDesc() const;

	const ibPropertyObject*               m_ownerProperty;
	mutable ibChoiceParameterLinksDescription m_paramsDesc;
	mutable std::atomic<unsigned int>     m_object_version { 0 };   // as the link's above
	mutable std::mutex                    m_refreshMutex;
};

// The variant of the choice parameters — the fixed conditions beside the links (#773), in the same shape: a field of
// what is chosen and the value it is narrowed by.
class BACKEND_API ibVariantChoiceParameters : public ibVariant {
public:

	ibVariantChoiceParameters(const ibPropertyObject* prop, const ibChoiceParametersDescription& paramsDesc = ibChoiceParametersDescription())
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(prop), m_paramsDesc(paramsDesc) {}
	ibVariantChoiceParameters(const ibVariantChoiceParameters& src)
		: ibVariant(ibValueTypes::TYPE_VALUE), m_ownerProperty(src.m_ownerProperty), m_paramsDesc(src.GetParametersDesc()) {}

	ibChoiceParametersDescription& GetParametersDesc() { RefreshParametersDesc(); return m_paramsDesc; }
	const ibChoiceParametersDescription& GetParametersDesc() const { RefreshParametersDesc(); return m_paramsDesc; }

	const ibPropertyObject* GetOwnerProperty() const { return m_ownerProperty; }

	virtual bool CompareValueEQ(const ibVariant& data) const override {
		const ibVariantChoiceParameters* other = nullptr;
		return data.ConvertToValue(other) && GetParametersDesc() == other->GetParametersDesc();
	}

	// Each row its field and its value — `Kind (Goods), Active (True)`, the first three.
	virtual ibString GetString() const override;

protected:

	// ⭐ A ROW IS OF ITS PARAMETER'S TYPE, dropped by the value itself as a link's row is: a field that is gone, a value
	// the application no longer reads or the field no longer holds; what stays is held to the field's qualifiers.
	void RefreshParametersDesc() const;

	const ibPropertyObject*               m_ownerProperty;
	mutable ibChoiceParametersDescription m_paramsDesc;
	mutable std::atomic<unsigned int>     m_object_version { 0 };   // as the link's above
	mutable std::mutex                    m_refreshMutex;
};

#endif
