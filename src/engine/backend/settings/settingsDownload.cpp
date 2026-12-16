#include "settingsDownload.h"
#include "settingsStorage.h"
#include "backend/appData.h"                // GetSettingsStorage
#include "core/crypto/sessionToken.h"       // ibSessionToken::Generate — the id, as unguessable as a session's token
#include "core/serialize/dataBuilder.h"     // ibDataNode — what a row holds

#include <algorithm>
#include <array>

namespace {

// THE SHELF'S ONE OBJECT, made once ("download" in its first bytes).
const ibGuid kDownloadObject(ibT("646f776e-6c6f-6164-0000-000000000001"));

ibSettingsKey DownloadKey(const ibGuid& id)
{
	return ibSettingsKey(ibSettingsCategory::Download, kDownloadObject, id);
}

} // namespace

bool ibSaveDownload(const ibString& fileName, const ibMemoryBuffer& data, ibGuid& id)
{
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage();
	if (storage == nullptr)
		return false;

	// THE ONES NEVER ASKED FOR go now, a day after they were kept — by the row's own time, no blob read.
	const ibDateTime now = ibDateTime::Now();
	for (const ibSettingsEntry& kept : storage->List(ibSettingsCategory::Download, kDownloadObject, ibNullGuid)) {
		if (kept.m_changed.AddDays(1) <= now)
			storage->Remove(DownloadKey(kept.m_settingKey));
	}

	// THE ID IS THE LINK'S ONLY PASS — random bytes from the generator a session's token comes from, not a guid's
	// version bits and a clock.
	const std::vector<unsigned char> random = ibSessionToken::Generate();
	std::array<unsigned char, 16> bytes{};
	std::copy_n(random.begin(), std::min(bytes.size(), random.size()), bytes.begin());
	id = ibGuid(bytes);

	ibDataNode node;
	node.SetValue(ibT("name"), fileName);
	node.AddField(ibT("data"), ibDataValue::Binary(data));
	node.AddField(ibT("expires"), ibDataValue::Date(now.AddDays(1)));
	return storage->Save(DownloadKey(id), node);
}

bool ibRestoreDownload(const ibGuid& id, ibString& fileName, ibMemoryBuffer& data)
{
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage();
	ibDataNode node;
	if (storage == nullptr || !id.isValid() || !storage->Restore(DownloadKey(id), node))
		return false;

	// ITS DAY IS OVER — refused, and the row goes with the refusal.
	const auto expires = node.FindField(ibT("expires"));
	if (!expires || expires->Kind() != ibDataKind::Date || expires->AsDate() <= ibDateTime::Now()) {
		storage->Remove(DownloadKey(id));
		return false;
	}

	fileName = node.GetValue<ibString>(ibT("name"));
	const auto bytes = node.FindField(ibT("data"));
	data = bytes && bytes->Kind() == ibDataKind::Binary ? bytes->AsBinary() : ibMemoryBuffer();
	return true;
}
