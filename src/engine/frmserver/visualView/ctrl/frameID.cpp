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

ibFormID ibValueFrame::GenerateNewID()
{
	ibASSERT(m_controlId == 0);
	ibValueForm* ownerForm = GetOwnerForm();
	ibASSERT(ownerForm);

	m_controlId = ownerForm->GenerateNewID();
	return m_controlId;
}

// ⭐⭐ ONE NUMBERING, THE FORM'S — its elements' and its attributes': an element that is a source itself is a holder
// beside the attributes, and a path's first hop names one holder only (Max, 2026-12-01). A COUNTER, saved with the form
// (Read/WriteData), the twin of ibMetaData::GenerateNewID: nothing is walked to find where it goes on, and an id freed by
// a removal is never handed out again, so a binding that still names it cannot land on a newcomer.
ibFormID ibValueForm::GenerateNewID()
{
	// A form saved before one numbering carries no NextId, and its elements and attributes were counted apart: the
	// counter starts low, under ids they already hold. Stepped over, never handed out twice — and still only upwards.
	while (FindAttributeById(m_nextId) != nullptr || FindControlByID(m_nextId) != nullptr)
		++m_nextId;
	return m_nextId++;
}

ibValueFrame* ibValueFrame::DoFindControlByID(const ibFormID& id, ibValueFrame* top) const
{
	for (unsigned int idx = 0; idx < top->GetChildCount(); idx++) {
		ibValueFrame* child = top->GetChild(idx);
		ibASSERT(child);
		ibValueFrame* foundedMeta = DoFindControlByID(id, child);
		if (foundedMeta) {
			return foundedMeta;
		}
	}

	if (id == top->GetControlID()) {
		return top;
	}

	return nullptr;
}

ibValueFrame* ibValueFrame::FindControlByID(const ibFormID& id) const
{
	return DoFindControlByID(id, GetOwnerForm());
}