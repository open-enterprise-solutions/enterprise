#include "tableBox.h"
#include "form.h"

// The view's — what the person did in a cell of this column, handed by the table.
bool ibValueModelTableBoxColumn::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	return m_provider->OnClientEvent(event, args);
}

bool ibValueModelTableBoxColumn::IsSubscribed(ibProtocol::ibEvent::ibKind event) const
{
	return m_provider->IsSubscribed(event) || ibValueControl::IsSubscribed(event);
}

void ibValueModelTableBoxColumn::ChoiceProcessing(ibValue& vSelected)
{
	m_provider->ChoiceProcessing(vSelected);
}

// THE EDIT IS OVER — what the cell editor's FinishEditing did once the editor was gone: the form refreshes.
//
// ⭐⭐ A ROW EDITED OUT OF THE FILTER LEAVES THE LIST, one sorted or grouped by the cell goes to its place - and it is the
// WRITE of the value that says so, to the table (ibValueModelTableBox::OnRowChanged), whoever wrote it: the person here, a
// handler, a script. The rows were read again here after every edit instead, on no condition: a check of the filter alone
// had been wrong, for a grouping and a sort place a row too (Max, 2026-08-29) - and a number typed into an invoice of
// hundreds of lines sent all of them again (2026-12-28).
void ibValueModelTableBoxColumn::OnEditingDone()
{
	if (m_formOwner != nullptr)
		m_formOwner->RefreshForm();
}
