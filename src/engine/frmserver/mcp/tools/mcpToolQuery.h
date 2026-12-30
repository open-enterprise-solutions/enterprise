#ifndef __MCP_TOOL_QUERY_H__
#define __MCP_TOOL_QUERY_H__

// What a query's text is held to before it runs - query_check's verdict, and a module's own texts as they are written.

#include "backend/query/queryLowering.h"

struct ibMcpQueryRefusal {
	ibString     m_stage;       // "syntax" - it does not parse, "names" - it does, and this application refuses it, "engine"
	ibString     m_complaint;   // empty: it holds
	std::int32_t m_line = 0;    // …where in the text, from 1; 0 - nobody said
	std::int32_t m_column = 0;
};

// Parsed into `package`, and every name of it resolved against the application.
ibMcpQueryRefusal ibMcpCheckQuery(const ibString& text, const class ibMetaData* metaData, ibQueryPackage& package);

#endif
