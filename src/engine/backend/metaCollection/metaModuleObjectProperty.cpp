#include "metaModuleObject.h"

void ibValueMetaObjectModuleBase::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	// ⭐ THE CELL SetModuleText WRITES, WRITTEN THROUGH THE DOOR — and a form's cell holds its controls too. The studio
	// kept the form it had built from the old one: `metadata_set FormData` stored the new layout, and every form verb went
	// on reading — and would have saved back — the old one (2026-12-02).
	if (property == GetModuleProperty())
		InvalidateBuiltFromText();

	ibValueMetaObject::OnPropertyChanged(property, oldValue, newValue);
}

bool ibValueMetaObjectSharedModule::OnPropertyChanging(ibProperty* property, const ibVariant& newValue)
{
	// Privileged switched on switches global off (OnPropertyChanged), and the module is compiled by global:
	// it closes for that as for global itself.
	if (m_propertyGlobalModule == property ||
		(m_propertyPrivilegedModule == property && newValue.GetBoolean() && IsGlobalModule())) {
		return ibValueMetaObjectSharedModule::OnBeforeCloseMetaObject() &&
			ibValueMetaObjectSharedModule::OnAfterCloseMetaObject();
	}

	return ibValueMetaObjectModuleBase::OnPropertyChanging(property, newValue);
}

void ibValueMetaObjectSharedModule::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	// Global or privileged, never both: the one switched on switches the other off.
	bool globalChanged = m_propertyGlobalModule == property;
	if (globalChanged && IsGlobalModule())
		m_propertyPrivilegedModule->SetValue(false);
	if (m_propertyPrivilegedModule == property && newValue.GetBoolean() && IsGlobalModule()) {
		m_propertyGlobalModule->SetValue(false);
		globalChanged = true;
	}

	if (globalChanged) {
		ibValueMetaObjectSharedModule::OnBeforeRunMetaObject(newObjectFlag);
		ibValueMetaObjectSharedModule::OnAfterRunMetaObject(newObjectFlag);
	}

	ibValueMetaObjectModuleBase::OnPropertyChanged(property, oldValue, newValue);
}
