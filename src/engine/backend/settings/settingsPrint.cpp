#include "settingsPrint.h"
#include "settingsComposer.h"                           // ibUserSettingsKey — the session's user, the address's last part
#include "backend/appData.h"                            // GetSettingsStorage
#include "core/print/printParameters.h"    // ibPrintParametersMemory — what is kept
#include "core/serialize/dataBuilder.h"                 // ibDataNode
#include "core/spreadsheet/spreadsheetObject.h"

bool ibRestorePrintSettings(ibSpreadsheetObject& document)
{
	const ibString& printParametersKey = document.GetPrintParametersKey();
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage();
	if (printParametersKey.IsEmpty() || storage == nullptr)
		return false;

	ibDataNode kept;
	if (!storage->Restore(ibUserSettingsKey(ibSettingsCategory::Print, printParametersKey), kept))
		return false;

	// ⚠ FROM THE DEFAULTS, NOT OVER THE DOCUMENT'S: a field the person left at its default is not written, and read over
	// what a script set before the name it would keep the script's.
	ibPrintParameters printParams;
	if (!ibPrintParametersMemory::ReadNode(ibDataValue::Child(std::make_shared<ibDataNode>(kept)), printParams))
		return false;

	document.SetPrintParameters(printParams);
	return true;
}

bool ibSavePrintSettings(const ibSpreadsheetObject& document)
{
	const ibString& printParametersKey = document.GetPrintParametersKey();
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage();
	if (printParametersKey.IsEmpty() || storage == nullptr)
		return false;

	ibDataValue printParams;
	if (!ibPrintParametersMemory::WriteNode(printParams, document.GetPrintParameters()))
		return false;
	const std::optional<ibDataNode> kept = printParams.AsChild();
	return kept.has_value() && storage->Save(ibUserSettingsKey(ibSettingsCategory::Print, printParametersKey), *kept);
}
