#include "settingsCustom.h"
#include "settingsComposer.h"                 // ibUserSettingsKey — the session's user and the name's digest
#include "backend/appData.h"                  // GetSettingsStorage
#include "backend/metadataSerialization.h"    // ibSerializeValue, ibDeserializeValue — read by the application of the session
#include "backend/backend_exception.h"
#include "core/serialize/dataBuilder.h"       // ibDataNode

namespace {

// The storage a named value is kept in — refused where the name says nothing: every script that forgot it would share
// one row.
ibSettingsStorage* CustomStorage(const ibString& name)
{
	if (name.IsEmpty())
		ibBackendRuntimeException::Error(_("Settings are kept under a name: say it"));
	return ibApplicationInstance::GetSettingsStorage();
}

} // namespace

void ibSaveCustomSettings(const ibString& name, const ibValue& value)
{
	ibSettingsStorage* const storage = CustomStorage(name);
	if (storage == nullptr)
		return;   // no base is open — there is nowhere to keep it (the studio's completion)

	const ibSettingsKey key = ibUserSettingsKey(ibSettingsCategory::Custom, name);
	if (value.GetType() == ibValueTypes::TYPE_EMPTY) {
		storage->Remove(key);
		return;
	}

	ibDataNode kept;
	ibSerializeValue(value, kept);
	if (!storage->Save(key, kept))
		ibBackendRuntimeException::Error(_("The settings '%s' were not saved"), name);
}

ibValue ibRestoreCustomSettings(const ibString& name)
{
	const ibSettingsStorage* const storage = CustomStorage(name);
	ibDataNode kept;
	if (storage == nullptr || !storage->Restore(ibUserSettingsKey(ibSettingsCategory::Custom, name), kept))
		return ibValue();
	// ⭐ WHATEVER THE APPLICATION HAS MAY BE KEPT HERE — a reference, a member of an enumeration, a structure of them: their types are
	// the application's, and it is the session's that makes them again, in a structure and an array as well.
	return ibDeserializeValue(kept);
}
