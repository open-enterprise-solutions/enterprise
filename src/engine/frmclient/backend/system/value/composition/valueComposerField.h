#ifndef __VALUE_COMPOSER_FIELD_H__
#define __VALUE_COMPOSER_FIELD_H__

// The FIELD a composer setting points at — the engine's (backend/system/value/composition/valueComposerField.h) as the
// client's settings windows hold one: a path, how it reads, the column it resolved to and its type, held in a value so a
// condition's either side is a value that may or may not be a field. No script names one here, and no application
// builds a declared value into a reference: what is left is the data.

#include "frmclient/backend/compiler/value.h"
#include "core/description/typeDescription.h"

// The field's own class id, named once — the engine's.
constexpr ibClassId g_compositionFieldCLSID = value_to_clsid("VL_CFLD");

class FRMCLIENT_API ibValueCompositionField : public ibValue {
public:

	ibValueCompositionField();
	explicit ibValueCompositionField(const ibString& path,
		const ibString& presentation = ibEmptyString);
	virtual ~ibValueCompositionField() {}

	virtual ibClassId GetClassType() const override { return g_compositionFieldCLSID; }
	virtual bool IsEmpty() const override { return m_path.IsEmpty(); }
	virtual ibString GetString() const override;

	// Two fields are the same field when their paths are — case-insensitively, as the engine's.
	virtual bool CompareValueEQ(const ibVariant& cParam) const override;
	virtual bool CompareValueNE(const ibVariant& cParam) const override;

	const ibString& GetPath() const { return m_path; }
	void SetPath(const ibString& path) { m_path = path; }

	const ibString& GetPresentation() const { return m_presentation; }
	void SetPresentation(const ibString& presentation) { m_presentation = presentation; }

	ibQueryId GetLeafId() const { return m_leafId; }
	const ibTypeDescription& GetTypeDescription() const { return m_typeDescription; }

	void SetTypeInfo(const ibQueryId& leafId, const ibTypeDescription& typeDesc) {
		m_leafId = leafId; m_typeDescription = typeDesc;
	}

protected:

	virtual bool DoSerialize(class ibDataNode& node) const override;
	virtual bool DoDeserialize(const class ibDataNode& node) override;

private:

	ibString          m_path;            // dot-path in the source's technical names
	ibString          m_presentation;    // what a user sees
	ibQueryId          m_leafId = wxNOT_FOUND;   // the queryable column id, against ONE source
	ibTypeDescription m_typeDescription;        // the field's type — for AdjustValue / choice
};

#endif // __VALUE_COMPOSER_FIELD_H__
