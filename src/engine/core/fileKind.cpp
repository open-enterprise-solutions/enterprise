#include "core/fileKind.h"
#include "core/fileSystem.h"   // ibPathOf — std::filesystem reads the extension

namespace {

// ONE ROW PER KIND, and the row is the whole truth about it. A new kind is a
// row here and nothing else — no second list to keep in step.
struct ibFileKindRow {
	ibFileKind    kind;
	const ibChar* extension;
	// The SOURCE string, marked for extraction and left untranslated here: this
	// table is static data, built before a locale is loaded. Translating at the
	// point of use is what lets the same table answer in whatever language the
	// session is running.
	const char*   description;
};

const ibFileKindRow s_kinds[] = {
	{ ibFileKind::Application, ibT("oap"), ibTRANSLATE("Application files") },
	{ ibFileKind::Tool,        ibT("otl"), ibTRANSLATE("Tool files")        },
	{ ibFileKind::Report,      ibT("orp"), ibTRANSLATE("Report files")      },
	{ ibFileKind::Scenario,    ibT("osc"), ibTRANSLATE("Scenario files")    },
	{ ibFileKind::Table,       ibT("oxl"), ibTRANSLATE("Table files")       },
	{ ibFileKind::Log,         ibT("olg"), ibTRANSLATE("Log files")         },
	{ ibFileKind::Save,        ibT("osv"), ibTRANSLATE("Data files")        },
	{ ibFileKind::Composition, ibT("ocs"), ibTRANSLATE("Report schemas")    },
};

// WHAT A FILE IS TO EVERYONE ELSE, row by row — ibContentTypeOf (fileKind.h). A text says it is UTF-8.
struct ibContentTypeRow {
	const ibChar* extension;
	const char*   type;
};

const ibContentTypeRow s_contentTypes[] = {
	{ ibT("html"),  "text/html; charset=utf-8" },
	{ ibT("htm"),   "text/html; charset=utf-8" },
	{ ibT("js"),    "text/javascript; charset=utf-8" },
	{ ibT("mjs"),   "text/javascript; charset=utf-8" },
	{ ibT("css"),   "text/css; charset=utf-8" },
	{ ibT("txt"),   "text/plain; charset=utf-8" },
	{ ibT("csv"),   "text/csv; charset=utf-8" },
	{ ibT("json"),  "application/json" },
	{ ibT("map"),   "application/json" },
	{ ibT("xml"),   "application/xml" },
	{ ibT("svg"),   "image/svg+xml" },
	{ ibT("png"),   "image/png" },
	{ ibT("jpg"),   "image/jpeg" },
	{ ibT("jpeg"),  "image/jpeg" },
	{ ibT("gif"),   "image/gif" },
	{ ibT("webp"),  "image/webp" },
	{ ibT("ico"),   "image/x-icon" },
	{ ibT("woff"),  "font/woff" },
	{ ibT("woff2"), "font/woff2" },
	{ ibT("ttf"),   "font/ttf" },
	{ ibT("otf"),   "font/otf" },
	{ ibT("wasm"),  "application/wasm" },
	{ ibT("pdf"),   "application/pdf" },
	{ ibT("zip"),   "application/zip" },
	{ ibT("xlsx"),  "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
	{ ibT("docx"),  "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
	{ ibT("xls"),   "application/vnd.ms-excel" },
	{ ibT("doc"),   "application/msword" },
};

const ibFileKindRow* RowFor(ibFileKind kind)
{
	for (const ibFileKindRow& row : s_kinds) {
		if (row.kind == kind)
			return &row;
	}
	return nullptr;   // unreachable while the enum and the table agree
}

} // namespace

ibString ibFileExtension(ibFileKind kind)
{
	const ibFileKindRow* row = RowFor(kind);
	return row != nullptr ? ibString(row->extension) : ibString();
}

ibString ibFileExtension(const ibString& path)
{
	return ibTextOf(ibPathOf(path).extension()).Mid(1).Lower();
}

ibString ibFileName(ibFileKind kind, const ibString& title)
{
	// The same on every system: a file made here is carried to another.
	static const ibString s_forbidden = ibT("\\/:*?\"<>|");
	ibString name;
	const size_t length = title.length();
	for (size_t i = 0; i < length; ++i) {
		if (title[i] >= ibT(' ') && s_forbidden.find(title[i]) == ibString::npos)
			name += title[i];
		else if (i > 0 && i + 1 < length && title[i - 1] != ibT(' ') && title[i + 1] != ibT(' '))
			name += ibT('_');   // between two letters it parts them; beside a space it goes
	}
	return name + ibT('.') + ibFileExtension(kind);
}

ibString ibFileMask(ibFileKind kind)
{
	const ibFileKindRow* row = RowFor(kind);
	return row != nullptr ? ibString::Format(ibT("*.%s"), row->extension) : ibString();
}

ibString ibFileFilter(ibFileKind kind)
{
	const ibFileKindRow* row = RowFor(kind);
	if (row == nullptr)
		return ibString();

	const ibString mask = ibFileMask(kind);
	const ibString description = ibGetTranslation(ibString::FromUTF8(row->description));
	return ibString::Format(ibT("%s (%s)|%s"), description, mask, mask);
}

bool ibFileKindOf(const ibString& path, ibFileKind& kind)
{
	const ibString ext = ibFileExtension(path);
	if (ext.IsEmpty())
		return false;

	for (const ibFileKindRow& row : s_kinds) {
		if (ext == row.extension) {
			kind = row.kind;
			return true;
		}
	}
	return false;
}

std::string ibContentTypeOf(const ibString& path)
{
	const ibString ext = ibFileExtension(path);
	for (const ibContentTypeRow& row : s_contentTypes) {
		if (ext == row.extension)
			return row.type;
	}
	return "application/octet-stream";
}
