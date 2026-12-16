#include "settingsPrint.h"
#include "settingsComposer.h"                           // ibUserSettingsKey — the session's user, the address's last part
#include "backend/appData.h"                            // GetSettingsStorage
#include "core/crypto/dataHash.h"                       // the name's digest — the address
#include "core/print/printParameters.h"    // ibPrintParametersMemory — what is kept
#include "core/serialize/dataBuilder.h"                 // ibDataNode
#include "core/spreadsheet/spreadsheetObject.h"

#include <algorithm>
#include <array>

namespace {

// THE ROW A NAME IS KEPT IN, for the session's user. The name as written: two names that differ in a letter's case are
// two keys, as two texts are.
ibSettingsKey PrintSettingsKey(const ibString& printParametersKey)
{
	ibDataHash digest(ibDataHash::Function::MD5);
	const std::string text = printParametersKey.ToUtf8();
	digest.Append(text.data(), text.size());
	const ibMemoryBuffer sum = digest.GetSum();

	std::array<unsigned char, 16> bytes{};
	std::copy_n(static_cast<const unsigned char*>(sum.GetData()), std::min(bytes.size(), sum.GetDataLen()), bytes.begin());
	return ibUserSettingsKey(ibSettingsCategory::Print, ibGuid(bytes));
}

} // namespace

bool ibRestorePrintSettings(ibSpreadsheetObject& document)
{
	const ibString& printParametersKey = document.GetPrintParametersKey();
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage();
	if (printParametersKey.IsEmpty() || storage == nullptr)
		return false;

	ibDataNode kept;
	if (!storage->Restore(PrintSettingsKey(printParametersKey), kept))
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
	return kept.has_value() && storage->Save(PrintSettingsKey(printParametersKey), *kept);
}
