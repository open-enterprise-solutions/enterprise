#include "databaseDriver.h"

#include <map>

#include "backend/backend_exception.h"
#include "backend/backend_localization.h"

namespace {

using ibDatabaseDrivers = std::map<ibString, std::unique_ptr<ibDatabaseDriver>>;

// Made at its first use: the drivers register from their own files, in whatever order those come up.
ibDatabaseDrivers& GetDrivers()
{
	static ibDatabaseDrivers s_drivers;
	return s_drivers;
}

} // namespace

const ibDatabaseDriver& ibDatabaseDriver::Get(const ibString& kind)
{
	const auto found = GetDrivers().find(kind);
	if (found == GetDrivers().end()) {
		ibString known;
		for (const ibString& one : GetKinds())
			known += (known.IsEmpty() ? ibString() : ibString(ibT(", "))) + one;
		ibBackendException::Error(_("This build has no driver for a base of the kind '%s'. It has: %s."), kind, known);
	}
	return *found->second;
}

std::vector<ibString> ibDatabaseDriver::GetKinds()
{
	std::vector<ibString> kinds;
	for (const auto& [kind, driver] : GetDrivers())
		kinds.push_back(kind);
	return kinds;
}

bool ibDatabaseDriver::Register(const ibString& kind, std::unique_ptr<ibDatabaseDriver> driver)
{
	return GetDrivers().emplace(kind, std::move(driver)).second;
}
