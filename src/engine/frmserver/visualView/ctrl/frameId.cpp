////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : base control
////////////////////////////////////////////////////////////////////////////

#include "control.h"
#include "form.h"


ibValueFrame* ibValueFrame::DoFindControlByName(const ibString& controlName, ibValueFrame* top) const
{
	for (unsigned int idx = 0; idx < top->GetChildCount(); idx++) {
		ibValueFrame* child = top->GetChild(idx);
		ibASSERT(child);
		ibValueFrame* foundedMeta = DoFindControlByName(controlName, child);
		if (foundedMeta) {
			return foundedMeta;
		}
	}

	if (stringUtils::IsSameAs(controlName, top->GetControlName())) {
		return top;
	}

	return nullptr;
}

ibValueFrame* ibValueFrame::FindControlByName(const ibString& controlName) const
{
	return DoFindControlByName(controlName, GetOwnerForm());
}

ibFormId ibValueFrame::GenerateNewId()
{
	ibASSERT(!m_controlId.IsOk());
	ibValueForm* ownerForm = GetOwnerForm();
	ibASSERT(ownerForm);

	m_controlId = ownerForm->GenerateNewId();
	return m_controlId;
}

// ⭐⭐ ONE NUMBERING, THE FORM'S — its elements' and its attributes': an element that is a source itself is a holder
// beside the attributes, and a path's first hop names one holder only (Max, 2026-12-01). A COUNTER, saved with the form
// (Read/WriteData), the twin of ibMetaData::GenerateNewId: nothing is walked to find where it goes on, and an id freed by
// a removal is never handed out again, so a binding that still names it cannot land on a newcomer.
ibFormId ibValueForm::GenerateNewId()
{
	return ibFormId(0, m_nextId++);
}

ibValueFrame* ibValueFrame::DoFindControlById(const ibFormId& id, ibValueFrame* top) const
{
	for (unsigned int idx = 0; idx < top->GetChildCount(); idx++) {
		ibValueFrame* child = top->GetChild(idx);
		ibASSERT(child);
		ibValueFrame* foundedMeta = DoFindControlById(id, child);
		if (foundedMeta) {
			return foundedMeta;
		}
	}

	if (id == top->GetControlId()) {
		return top;
	}

	return nullptr;
}

ibValueFrame* ibValueFrame::FindControlById(const ibFormId& id) const
{
	return DoFindControlById(id, GetOwnerForm());
}