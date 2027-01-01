#ifndef __SCENARIO_ROWS_H__
#define __SCENARIO_ROWS_H__

#include "protocol/protocolNode.h"
#include "protocol/protocolTesting.h"

#include <wx/string.h>

#include <vector>

// A row of the server's lists (ibProtocol::ibSchema::ibScenarios), named by its id - the field `id` - or by its name, whatever its case;
// null - there is none.
inline const ibProtocolNode* ibFindScenarioRow(const std::vector<ibProtocolNode>& rows, const char* id, const wxString& named)
{
	for (const ibProtocolNode& row : rows)
		if (wxString(row.GetString(id)).IsSameAs(named, false) || wxString(row.GetString(ibProtocol::ibSchema::ibScenarios::Name)).IsSameAs(named, false))
			return &row;
	return nullptr;
}

#endif
