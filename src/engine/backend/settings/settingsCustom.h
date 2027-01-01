#ifndef __SETTINGS_CUSTOM_H__
#define __SETTINGS_CUSTOM_H__

/////////////////////////////////////////////////////////////////////////////
// WHAT A SCRIPT KEEPS UNDER A NAME OF ITS OWN (SaveSettings, RestoreSettings) —
// a row of the settings storage's Custom shelf, the session's user's: the value
// as it packs itself, whatever it is — a date, a structure, a report's setting
// (CompositionSettings).
/////////////////////////////////////////////////////////////////////////////

#include "backend/compiler/value.h"

// The value kept under `name`, in place of what stood there; Undefined takes the row away. RAISES for a name that
// says nothing, a value that has no packed form (a form, a selection), and a write that did not land.
BACKEND_API void ibSaveCustomSettings(const ibString& name, const ibValue& value);

// …and what is kept under it, read against the session's application — Undefined where nothing is.
BACKEND_API ibValue ibRestoreCustomSettings(const ibString& name);

#endif // !__SETTINGS_CUSTOM_H__
