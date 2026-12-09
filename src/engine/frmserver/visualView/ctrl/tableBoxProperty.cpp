#include "tableBox.h"
#include "frmserver/visualView/ctrl/form.h"

void ibValueModelTableBox::OnPropertyCreated(ibProperty* property)
{
	//if (m_propertySource == property) {
	//	ibValueModelTableBox::SaveToVariant(m_propertySource->GetValue(), GetMetaData());
	//}
}

bool ibValueModelTableBox::OnPropertyChanging(ibProperty* property, const ibVariant& newValue)
{
	return ibValueWindow::OnPropertyChanging(property, newValue);
}

void ibValueModelTableBox::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	// A NEW SOURCE, A NEW MODEL AND ITS COLUMNS — set in the inspector, by a script (ibValueFrame::SetPropVal) or by a
	// drop in the studio (SetBoundSource).
	if (m_propertySource == property) {
		const ibClassId heldBefore = GetSourceClassType();
		ibValueModelTableBox::RefreshModel(true);
		ibValueModelTableBox::CreateColumnCollection();
		// …and A TREE IS SHOWN AS A TREE, A VALUE LIST AS A LIST: bound to one the first time (it held another kind before),
		// the box takes that view, through the door every value goes through, as a field takes the view its type gives
		// (ibValueField::SetDefaultView). A box bound to another of the same kind keeps the view its author chose.
		const ibClassId held = GetSourceClassType();
		if (held != heldBefore && (held == g_valueTreeCLSID || held == g_valueListCLSID))
			ibPropertyGate::SetValue(this, m_propertyViewMode,
				ibVariant(ibNumber(held == g_valueTreeCLSID ? ibDataViewTree : ibDataViewList)));
	}

	ibValueWindow::OnPropertyChanged(property, oldValue, newValue);
}