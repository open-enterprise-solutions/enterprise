#ifndef __IB_COMPOSE_RUN_SCHEMA_H__
#define __IB_COMPOSE_RUN_SCHEMA_H__

////////////////////////////////////////////////////////////////////////////
//	Description : RUN A COMPOSITION SCHEMA and read back what it answers -
//	              the half that runs where data may be touched, given a
//	              schema rather than the name of one.
////////////////////////////////////////////////////////////////////////////
//
// 🛑 THE STUDIO DOES NOT WORK WITH DATA — a rule about RIGHTS, not about where a runtime lives. A
// studio holds an APPLICATION; a person's rows belong to the running application they started, and
// starting it with the debugger attached is the visible act of consent.
//
// So the split falls where the rights do:
//
//   the studio  — resolves the composer, picks the variant, restores a saved setting. Metadata.
//   the wire      — carries a description, a settings section and the parameters. Nothing to look up.
//   the runtime   — builds a composer out of what arrived and RUNS it, on a Tenant rental: the rows
//                   are the ones that person sees, and their window is not blocked while it reads.

#include "backend/backend.h"
#include "core/serialize/dataBuilder.h"

// THE REQUEST'S FIELDS, declared once because two processes read them. A name that drifts here is a
// field that silently stops arriving - which is not a compile error anywhere.
constexpr const ibChar* kComposeSchema     = ibT("schema");
constexpr const ibChar* kComposeSettings   = ibT("settings");
constexpr const ibChar* kComposeParameters = ibT("parameters");
// …and when a FILE is asked for instead of rows: its name, whose extension decides the format (ibSheetFormatFor), and the
// heading's title when the settings name none (the report's own name, as its form prints it).
constexpr const ibChar* kComposeFile       = ibT("file");
constexpr const ibChar* kComposeTitle      = ibT("title");

class BACKEND_API ibComposeRunSchema {
public:

	// Build a composer out of `request` and run it; write what it answered into `result` - one table
	// per output, each a grouping or a cross-table, every figure carrying its address.
	//
	// ⭐ OR, WITH `kComposeFile`, THE SHEET ITSELF: what the report's form shows - its heading, every output one after
	// another (ibComposeSpreadsheet) - written in the file's format, as `result`'s child `file` {name, data}. No rows
	// come back then: a person is handed the report, and nobody pays for reading it through.
	//
	// ⚠ A refusal is words for whoever asked. This layer knows why a compose produced nothing (a
	// parameter nobody set, a source that is not there); a caller across a socket cannot work it out.
	static bool Run(const ibDataNode& request, ibDataNode& result, ibString& refusal);
};

#endif
