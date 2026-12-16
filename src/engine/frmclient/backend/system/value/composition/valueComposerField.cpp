#include "frmclient/backend/system/value/composition/valueComposerField.h"

#include "core/serialize/dataBuilder.h"
#include "frmclient/backend/backend_localization.h"   // a presentation read in the reader's language

////////////////////////////////////////////////////////////////////////////
// CompositionField
////////////////////////////////////////////////////////////////////////////

ibValueCompositionField::ibValueCompositionField()
	: ibValue(ibValueTypes::TYPE_VALUE, false) {
}

ibValueCompositionField::ibValueCompositionField(const ibString& path, const ibString& presentation)
	: ibValue(ibValueTypes::TYPE_VALUE, false),
	  m_path(path), m_presentation(presentation) {
}

ibString ibValueCompositionField::GetString() const {
	// The presentation as the reader reads it, else the technical path — the engine's.
	return m_presentation.IsEmpty() ? m_path : ibBackendLocalization::GetTranslateGetRawLocText(m_presentation);
}

bool ibValueCompositionField::CompareValueEQ(const ibVariant& cParam) const {
	ibValueCompositionField* rhs = nullptr;
	return cParam.ConvertToValue(rhs) && m_path.IsSameAs(rhs->m_path, false);
}

bool ibValueCompositionField::CompareValueNE(const ibVariant& cParam) const {
	return !CompareValueEQ(cParam);
}

// The engine's packed form — the path, how it reads, the column it resolved to; the type is the source's to say.
bool ibValueCompositionField::DoSerialize(ibDataNode& node) const {
	node.SetValue(ibT("p"), m_path);
	node.SetValue(ibT("n"), m_presentation);
	node.SetValue(ibT("l"), m_leafId);
	return true;
}

bool ibValueCompositionField::DoDeserialize(const ibDataNode& node) {
	m_path = node.GetValue<ibString>(ibT("p"));
	m_presentation = node.GetValue<ibString>(ibT("n"));
	m_leafId = node.GetValue<ibQueryId>(ibT("l"));
	m_typeDescription = ibTypeDescription();
	return true;
}
