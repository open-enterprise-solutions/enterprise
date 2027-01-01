#ifndef _FILE_KIND_H__
#define _FILE_KIND_H__

////////////////////////////////////////////////////////////////////////////
//	Description : the file kinds this platform writes — one table
////////////////////////////////////////////////////////////////////////////
//
// WHY THIS EXISTS. Extensions used to be string literals at the point of use:
// "*.mcf" in the studio's template list, "*.edp" again in the enterprise
// one, "Data tool files (*.edp)|*.edp" spelled a third time in the
// metadata tree. Six kinds across eight files, and every one of them a place to
// forget when a name changes — which is exactly what a rename has to touch.
//
// So a kind answers for itself: what it is called and how a file dialog should
// describe it.
//
// NAMING. The names are OURS, not borrowed: `o` marks the family, the two
// letters that follow come from the word WE use for the thing.
//
//   oap   application     the whole application: metadata, modules, forms, rights
//   otl   tool            an external tool (what used to be a "data tool")
//   orp   report          an external report
//   oxl   table           a spreadsheet document
//   olg   log             the platform's own journal
//   osv   save            a data dump — the base written out, restorable elsewhere
//   ocs   composition     a report's schema, as the text a script writes of it (JSONString)
//
// "Application", not "schema": what travels in that file includes MODULE CODE,
// and no reading of the word schema covers code. `schema` also already means
// something precise in this tree — the shape of the database tables — in a few
// hundred places.
//
// NO LEGACY NAMES. The old extensions (.mcf .edp .erp .obk) are not read: the
// platform is pre-release, so there is no installed base to carry, and carrying
// one would mean every dialog offering two names for one thing forever. A file
// made before the rename is opened by renaming it.
//
// The signature lives INSIDE the file (see serialization-io.md): an extension
// is a hint for the operating system and the person browsing a folder, never
// the proof of what a file is. This table is where that pairing will be stated
// once the signatures land.
//
////////////////////////////////////////////////////////////////////////////

#include "core/core.h"

#include <string>


enum class ibFileKind {
	Application,   // .oap
	Tool,          // .otl
	Report,        // .orp
	Scenario,      // .osc
	Table,         // .oxl
	Log,           // .olg
	Save,          // .osv
	Composition,   // .ocs
};

// The extension, without the dot ("oap").
CORE_API ibString ibFileExtension(ibFileKind kind);
// …and a path's, the same way: without the dot, in lower case ("report.ORP" → "orp"), empty when the name has none.
// The EXTENSION, not the tail of the name: "report.orp.bak" is a backup of a report, not a report.
CORE_API ibString ibFileExtension(const ibString& path);

// A title as the name of a file of that kind: what a disk takes in no name is a line below.
CORE_API ibString ibFileName(ibFileKind kind, const ibString& title);

// The mask a template matches a path against: "*.oap".
CORE_API ibString ibFileMask(ibFileKind kind);

// A file-dialog filter for one kind, already worded:
//   "Application files (*.oap)|*.oap"
// The description is translated through the catalogs, so the dialog speaks the
// user's language while the mask stays what it is.
CORE_API ibString ibFileFilter(ibFileKind kind);

// Which kind a path belongs to, by extension. Answers false when nothing
// matches, rather than guessing a kind.
CORE_API bool ibFileKindOf(const ibString& path, ibFileKind& kind);

// WHAT A FILE IS TO EVERYONE ELSE — its media type, by the extension, case aside: a site's page, a mail's attachment, a
// picture or a file an assistant hands a person (MCP) are announced by this one table. A text is UTF-8; an extension
// not in it — bytes (application/octet-stream).
CORE_API std::string ibContentTypeOf(const ibString& path);

#endif // !_FILE_KIND_H__
