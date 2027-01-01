#ifndef __SCENARIO_INFO_H__
#define __SCENARIO_INFO_H__

/////////////////////////////////////////////////////////////////////////////
// ibScenarioInfo — a scenario attached to this base: the list the studio's Administration → Testing shows and the testing
// application runs. Kept beside the users and as they are (userInfo.h), a row of sys_scenario each: no part of the application,
// so an application is updated without them and they are handed on without it.
/////////////////////////////////////////////////////////////////////////////

#include "backend/backend_core.h"
#include "core/fdatetime.h"
#include "core/memory/memoryBuffer.h"

#include <vector>

struct BACKEND_API ibScenarioInfo {

	bool IsOk() const { return !m_strScenarioGuid.IsEmpty(); }

	ibString       m_strScenarioGuid;
	ibString       m_strName;
	ibMemoryBuffer m_data;   // its file, as a disk would hold it (ibMetaDataScenario)

	// A row as the list shows it — the file is not read.
	struct Brief {
		ibString   m_strScenarioGuid;
		ibString   m_strName;
		ibDateTime m_changed;
	};

	// Read — by the guid or by the name, whatever its case; none there: one that is not IsOk. Save — by the guid, in place of what stood there; refused without a name or
	// under another scenario's. Every one of them raises what the base refused.
	static ibScenarioInfo Read(const class ibGuid& scenarioGuid);
	static ibScenarioInfo Read(const ibString& scenarioName);
	static void Save(const ibScenarioInfo& info);
	static void Delete(const class ibGuid& scenarioGuid);

	static std::vector<Brief> ListAll();

	// All of them together, a part of the base's own archive (ibApplicationInstance::SaveDatabase); read back, in place of the list
	// that stands.
	static void SaveToBuffer(ibMemoryBuffer& buffer);
	static void LoadFromBuffer(const ibMemoryBuffer& buffer);
};

#endif
