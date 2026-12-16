#include "backend/system/value/composition/valueComposerField.h"
#include "core/serialize/dataBuilder.h"
#include "backend/compiler/typeCtor.h"
#include "backend/metaData.h"                                        // the application a declaration is built against
#include "backend/metaCollection/partial/reference/reference.h"      // …and what it is built INTO, at execution
#include "backend/backend_localization.h"                            // a presentation read in the reader's language
#include "backend/system/value/valueType.h"                          // ibValueTypeDescription — a value across the field takes its type

// ===========================================================================
//  ibValueCompositionField — see valueComposerField.h
// ===========================================================================
ibValueCompositionField::ibValueCompositionField()
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, false) {
	m_members.Bind(this, &ibValueCompositionField::FillMembers);
}

ibValueCompositionField::ibValueCompositionField(const ibString& path, const ibString& presentation)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, false),
	  m_path(path), m_presentation(presentation) {
	m_members.Bind(this, &ibValueCompositionField::FillMembers);
}

// …and the presentation in the READER's language. It is kept in every language it was written in — a field's
// title is — and a filter line printed it that way, `en = 'Period'; ru = …; uk = …;`, in the settings window.
ibString ibValueCompositionField::GetString() const {
	return m_presentation.IsEmpty() ? m_path : ibBackendLocalization::GetTranslateGetRawLocText(m_presentation);
}

void ibValueCompositionField::FillMembers(ibMemberTable& helper) const {
	helper.AppendConstructor(2, ibT("CompositionField(path : string, presentation? : string)"));

	helper.AppendProp(ibT("Path"));
	helper.AppendProp(ibT("Presentation"));
}

bool ibValueCompositionField::Init(ibValue** paParams, const long lSizeArray) {
	// New CompositionField(path [, presentation])
	if (lSizeArray >= 1 && paParams[0] != nullptr)
		m_path = paParams[0]->GetString();
	if (lSizeArray >= 2 && paParams[1] != nullptr)
		m_presentation = paParams[1]->GetString();
	return true;
}

bool ibValueCompositionField::GetPropVal(const long lPropNum, ibValue& pvarPropVal) {
	switch (lPropNum) {
	case enPath:         pvarPropVal = m_path; return true;
	case enPresentation: pvarPropVal = GetString(); return true;
	}
	return false;
}

bool ibValueCompositionField::SetPropVal(const long lPropNum, const ibValue& varPropVal) {
	switch (lPropNum) {
	case enPath:
		// The TYPE does not follow the path. A path set from script points at
		// whatever the source has there; binding it to a column is the source's
		// job (SetTypeInfo), and pretending otherwise would leave a field
		// carrying the previous field's type.
		m_path = varPropVal.GetString();
		m_leafId = ibNOT_FOUND;
		m_typeDescription = ibTypeDescription();
		return true;
	case enPresentation:
		m_presentation = varPropVal.GetString();
		return true;
	}
	return false;
}

bool ibValueCompositionField::CompareValueEQ(const ibVariant& cParam) const {
	// A field is never equal to a string that happens to spell the same path: a
	// filter holding `"Amount"` as text is a different (and wrong) thing from one
	// holding the field, and saying so is what makes that visible. Comparing
	// against anything else must ANSWER false, not raise — `field = 100` is a
	// legitimate comparison to make.
	ibValueCompositionField* rhs = nullptr;
	return cParam.ConvertToValue(rhs) && m_path.IsSameAs(rhs->m_path, false);
}

bool ibValueCompositionField::CompareValueNE(const ibVariant& cParam) const {
	return !CompareValueEQ(cParam);
}

// As the settings window narrows a condition's right-hand side (settingsFilterEditor.cpp, SetSideValue): a field stays
// a field, anything else takes the field's type — admitted, or that type's empty value.
bool ibValueCompositionField::AdjustOutValue(const ibValue& varValue, ibValue& out) const {
	ibValueCompositionField* across = nullptr;
	if (varValue.ConvertToValue(across) || !m_typeDescription.IsOk()) {
		out = varValue;
		return true;
	}
	out = ibValueTypeDescription::AdjustValue(m_typeDescription, varValue);
	return ibValueTypeDescription::AllowValue(m_typeDescription, varValue.GetClassType());
}

bool ibValueCompositionField::DoSerialize(ibDataNode& node) const {
	node.SetValue(ibT("p"), m_path);
	node.SetValue(ibT("n"), m_presentation);
	node.SetValue(ibT("l"), m_leafId);
	// The TYPE is deliberately NOT packed. It is derived from the source the
	// field is bound to, and a saved setting outlives the schema it was saved
	// against — restoring a stale type would be worse than re-deriving the
	// current one when the field is bound again.
	return true;
}

bool ibValueCompositionField::DoDeserialize(const ibDataNode& node) {
	m_path = node.GetValue<ibString>(ibT("p"));
	m_presentation = node.GetValue<ibString>(ibT("n"));
	m_leafId = node.GetValue<ibQueryId>(ibT("l"));
	m_typeDescription = ibTypeDescription();
	return true;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

VALUE_TYPE_REGISTER(ibValueCompositionField, "CompositionField", g_compositionFieldCLSID);
