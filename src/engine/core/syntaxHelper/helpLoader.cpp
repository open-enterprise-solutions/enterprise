/////////////////////////////////////////////////////////////////////////////
// LoadHelpCorpus — non-throwing JSON → ibHelpCorpus factory.
//
// See helpLoader.h for the contract and design v5 §3.3 for the binding
// spec. The loader does NOT throw — bad JSON is a data condition, not a
// runtime exception path.
/////////////////////////////////////////////////////////////////////////////

#include "core/syntaxHelper/helpLoader.h"

#include "core/syntaxHelper/helpCorpus.h"
#include "core/syntaxHelper/helpEntry.h"
#include "core/fileSystem.h"
#include "core/zip/zip.h"      // ibZipReader — a locale's help packed in one file
#include "core/localization/locale.h"   // ibLanguageOf — the locale's language, the corpus's folder
#include "core/stringUtils.h"

#include <nlohmann/json.hpp>

#include <algorithm>   // std::find — a bucket the locale has, or one read in English
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <utility>
#include <vector>

using nlohmann::json;

namespace {

// Map a serialised kind string to ibHelpKind. ANSWERS WHETHER IT KNEW THE WORD — the entry still
// loads as kKeyword either way (the prose is right even when its classification is not), but the
// caller writes a kWarning, which is the half the comment here used to promise and nothing did.
// That silence is what let four words the corpus writes every day — property, method, procedure,
// system_procedure — read as "keyword" for as long as they existed.
bool TryParseKind(const std::string& s, ibHelpKind& kind) {
	kind = ibHelpKind::kKeyword;
	if (s == "keyword")           return true;
	if (s == "system_function")   { kind = ibHelpKind::kSystemFunction;      return true; }
	if (s == "system_constant")   { kind = ibHelpKind::kSystemConstant;      return true; }
	if (s == "system_enum")       { kind = ibHelpKind::kSystemEnum;          return true; }
	if (s == "metaobject_type")   { kind = ibHelpKind::kMetaObjectType;      return true; }
	if (s == "metaobject_attribute") { kind = ibHelpKind::kMetaObjectAttribute; return true; }
	if (s == "metaobject_method") { kind = ibHelpKind::kMetaObjectMethod;    return true; }
	if (s == "primitive_type")    { kind = ibHelpKind::kPrimitiveType;       return true; }
	if (s == "collection")        { kind = ibHelpKind::kCollection;          return true; }
	if (s == "event")             { kind = ibHelpKind::kEvent;               return true; }
	if (s == "operator")          { kind = ibHelpKind::kOperator;            return true; }
	if (s == "property")          { kind = ibHelpKind::kProperty;            return true; }
	if (s == "method")            { kind = ibHelpKind::kMethod;              return true; }
	if (s == "procedure")         { kind = ibHelpKind::kProcedure;           return true; }
	if (s == "system_procedure")  { kind = ibHelpKind::kSystemProcedure;     return true; }
	if (s == "enum_type")         { kind = ibHelpKind::kEnumType;            return true; }
	return false;
}

ibString Utf8(const std::string& s) {
	return ibString::FromUTF8(s.c_str(), s.size());
}

// Safe field reader — returns default when the key is missing OR present
// with a non-string type. nlohmann::json's `value(k, def)` throws on
// type mismatch; we want to skip-and-continue instead.
std::string SafeStr(const json& obj, const char* key,
                    const std::string& def = std::string()) {
	auto it = obj.find(key);
	if (it == obj.end() || !it->is_string()) return def;
	return it->get<std::string>();
}

bool SafeBool(const json& obj, const char* key, bool def) {
	auto it = obj.find(key);
	if (it == obj.end() || !it->is_boolean()) return def;
	return it->get<bool>();
}

std::vector<ibString> SafeStrArray(const json& obj, const char* key) {
	std::vector<ibString> out;
	auto it = obj.find(key);
	if (it == obj.end() || !it->is_array()) return out;
	for (const auto& v : *it) {
		if (v.is_string()) out.push_back(Utf8(v.get<std::string>()));
	}
	return out;
}

// The path of `name` inside `folder` — what wxFileName(folder, name).GetFullPath() gave.
ibString PathIn(const ibString& folder, const ibString& name) {
	return ibTextOf(ibPathOf(folder) / ibPathOf(name));
}

// Read an entire file into a string. Returns empty + sets *ok = false on
// any I/O error. The stream opens the std::filesystem path (ibPathOf), so a
// non-ASCII name on Windows opens as it is. A size that cannot be read is an
// I/O failure, not "empty file"; a read shorter than the size is one too.
std::string ReadFile(const ibString& path, bool* ok) {
	*ok = false;
	std::ifstream f(ibPathOf(path), std::ios::binary);
	if (!f) return {};

	std::error_code error;
	const std::uintmax_t len = std::filesystem::file_size(ibPathOf(path), error);
	if (error)    return {};   // I/O error
	if (len == 0) { *ok = true; return {}; }

	std::string buf(static_cast<size_t>(len), '\0');
	if (!f.read(&buf[0], static_cast<std::streamsize>(len))) return {};   // short read / hard error
	// Strip UTF-8 BOM if present (§2.3 — loader tolerates it).
	if (buf.size() >= 3 &&
	    static_cast<unsigned char>(buf[0]) == 0xEF &&
	    static_cast<unsigned char>(buf[1]) == 0xBB &&
	    static_cast<unsigned char>(buf[2]) == 0xBF) {
		buf.erase(0, 3);
	}
	*ok = true;
	return buf;
}

}   // namespace (close anonymous so CanonicaliseLocale gets external linkage)

// Canonicalise platform-locale strings to the corpus's directory naming
// convention: the locale's language, as ICU reads the name (ibLanguageOf)
// - "ru" for "ru_RU" and "ru-RU", "fil" for "fil_PH", whose first two
// letters were Finnish's.
//
// Open-set: we do NOT whitelist languages here. If the corpus ships
// content for "fr", drop the files in syntaxHelper/fr/ and it
// loads — no C++ change needed. Missing language directory surfaces
// as a kFatal load error inside the corresponding LoadSource call;
// the corpus stays non-null (empty fallback) so the read path keeps
// its branch-free invariant.
//
// A name that names no language → "en", the engine's own words untranslated
// (early-boot edge cases where the locale isn't set yet).
ibString CanonicaliseLocale(const ibString& raw) {
	const ibString language = ibLanguageOf(raw);
	return language.IsEmpty() ? ibString(ibT("en")) : language;
}

namespace {

// Parse one bucket file. Per-entry try/catch is the load-bearing
// non-throwing contract (§3.3): nlohmann::json::value() handles only
// missing keys, type-mismatched present keys still throw. The outer
// try/catch around the json::parse() call covers top-level malformed
// JSON. std::exception in the outer catch covers std::bad_alloc and
// similar — never let the loader unwind across cpp-httplib handlers.
//
// Content-based signature (raw bytes already loaded) so the same
// parser drives FileSystemSource and ZipSource — only the storage
// layer knows how to fetch the bytes; the parser is medium-agnostic.
// `bucketPath` is the display string used in error records (file
// path for FS sources, "<zip>!<entry>" for zip sources).
// The CATEGORY DICTIONARY — `_categories.json`, key → display name for the
// locale. It is a meta file, deliberately outside ListBucketNames (which skips
// the leading '_'), so it is asked for by name instead.
//
// ⚠ IT SHIPPED IN EVERY .hlk AND NOTHING PARSED IT. ibHelpCategory::displayName
// was declared, documented as "looked up from _categories.json at load", and
// never assigned by anybody — the tree view's fallback (`displayName.IsEmpty()
// ? key`) then showed "global_functions" where its title ("Global functions") was
// translated and waiting, in all three locales.
//
// Missing or malformed is a WARNING and never a failure: the tree falls back to
// keys, which looks untranslated rather than broken.
std::map<ibString, ibString> ParseCategories(const std::string&            raw,
                                             const ibString&               bucketPath,
                                             std::vector<ibHelpLoadError>& errors) {
	std::map<ibString, ibString> out;

	json doc;
	try {
		doc = json::parse(raw);
	} catch (const std::exception& ex) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kWarning;
		e.message    = ibString::Format(
		    ibT("Malformed category dictionary, section names fall back to keys: %s"),
		    Utf8(ex.what()));
		errors.push_back(std::move(e));
		return out;
	}

	const auto categories = doc.find("categories");
	if (categories == doc.end() || !categories->is_object())
		return out;

	for (auto it = categories->begin(); it != categories->end(); ++it) {
		if (it.value().is_string())
			out[Utf8(it.key())] = Utf8(it.value().get<std::string>());
	}
	return out;
}

void ParseBucket(const std::string&            raw,
                 const ibString&               bucketPath,
                 const ibHelpClassName&        className,
                 std::vector<ibHelpEntry>&     out,
                 std::vector<ibHelpLoadError>& errors) {
	json doc;
	try {
		doc = json::parse(raw);
	} catch (const json::exception& ex) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibString::Format(
		    ibT("Malformed JSON: %s"), Utf8(ex.what()));
		errors.push_back(std::move(e));
		return;
	} catch (const std::exception& ex) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibString::Format(
		    ibT("I/O / allocation failure: %s"), Utf8(ex.what()));
		errors.push_back(std::move(e));
		return;
	}

	// Format identifier gate — aligns with OES-JSON-1.0 / OES-XML-2.0
	// metadata-export convention. Missing or wrong format is fatal for
	// the bucket.
	const std::string fmt = SafeStr(doc, "format");
	const ibString    expectedFmt = IB_HELP_FORMAT_NAME;
	if (fmt.empty() || Utf8(fmt) != expectedFmt) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibString::Format(
		    ibT("Unexpected or missing format identifier (expected '%s', got '%s')."),
		    expectedFmt, Utf8(fmt));
		errors.push_back(std::move(e));
		return;
	}

	// Schema version gate.
	int schemaVersion = doc.value("schema_version", 0);
	if (schemaVersion <= 0) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibT("Missing or invalid schema_version.");
		errors.push_back(std::move(e));
		return;
	}
	if (schemaVersion > kIbHelpSchemaVersion) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibString::Format(
		    ibT("Schema version %d is newer than loader (%d)."),
		    schemaVersion, kIbHelpSchemaVersion);
		errors.push_back(std::move(e));
		return;
	}

	auto entriesIt = doc.find("entries");
	if (entriesIt == doc.end() || !entriesIt->is_array()) {
		ibHelpLoadError e;
		e.bucketPath = bucketPath;
		e.severity   = ibHelpLoadSeverity::kFatal;
		e.message    = ibT("Missing or invalid 'entries' array.");
		errors.push_back(std::move(e));
		return;
	}

	for (const auto& obj : *entriesIt) {
		try {
			if (!obj.is_object()) continue;

			ibHelpEntry e;
			e.id          = Utf8(SafeStr(obj, "id"));
			if (e.id.empty()) {
				ibHelpLoadError err;
				err.bucketPath = bucketPath;
				err.severity   = ibHelpLoadSeverity::kEntrySkipped;
				err.message    = ibT("Entry without id.");
				errors.push_back(std::move(err));
				continue;
			}

			e.nameLocal      = Utf8(SafeStr(obj, "name_local"));
			e.nameEn         = Utf8(SafeStr(obj, "name_en"));
			e.signature      = Utf8(SafeStr(obj, "signature"));
			e.description    = Utf8(SafeStr(obj, "description"));
			e.syntaxBlock    = Utf8(SafeStr(obj, "syntax_block"));
			e.syntaxBlockVes = Utf8(SafeStr(obj, "syntax_block_ves"));
			e.parameters     = Utf8(SafeStr(obj, "parameters"));
			e.returnDescr    = Utf8(SafeStr(obj, "return_descr"));
			e.example        = Utf8(SafeStr(obj, "example"));
			e.exampleVes     = Utf8(SafeStr(obj, "example_ves"));
			e.availability   = Utf8(SafeStr(obj, "availability"));
			// A MISSING kind is the documented default and says nothing; a kind that is PRESENT and
			// unknown to this build is a warning, because from here on it reads as something else.
			const std::string kindWord = SafeStr(obj, "kind", "keyword");
			if (!TryParseKind(kindWord, e.kind)) {
				ibHelpLoadError warn;
				warn.bucketPath = bucketPath;
				warn.severity   = ibHelpLoadSeverity::kWarning;
				warn.message    = ibString::Format(
					ibT("%s: kind '%s' is not a word this build knows, so the article is read as 'keyword'."),
					e.id, Utf8(kindWord));
				errors.push_back(std::move(warn));
			}
			e.categoryKeys   = SafeStrArray(obj, "category_keys");
			e.seeAlso        = SafeStrArray(obj, "see_also");
			e.ownerId        = Utf8(SafeStr(obj, "owner_id"));
			e.reviewed       = SafeBool(obj, "reviewed", false);

			// The hidden class id (helpEntry.h), checked against the side's registry HERE (className): an
			// article whose class was renamed or removed says so at load instead of pointing at nothing.
			// The entry still loads - the prose is right even when the join key is not. No registry - the
			// id as written.
			const auto classIt = obj.find("class_id");
			if (classIt != obj.end()) {
				ibHelpLoadError warn;
				warn.bucketPath = bucketPath;
				warn.severity   = ibHelpLoadSeverity::kWarning;
				const ibClassId asked = classIt->is_number_unsigned() ? classIt->get<ibClassId>() : 0;
				const ibString registered = asked != 0 && className ? className(asked) : ibString();
				if (asked == 0 || (className && registered.IsEmpty())) {
					warn.message = ibString::Format(
						ibT("%s: class_id %s names no registered class."), e.id, Utf8(classIt->dump()));
					errors.push_back(std::move(warn));
				}
				else {
					e.classId = asked;
					if (className && !stringUtils::IsSameAs(registered, e.nameEn)) {
						warn.message = ibString::Format(
							ibT("%s: class_id %s is registered as '%s', but the article is about '%s'."),
							e.id, Utf8(classIt->dump()), registered, e.nameEn);
						errors.push_back(std::move(warn));
					}
				}
			}

			// modes: array of "ves" / "ces"; missing or empty = both.
			const auto modeArr = SafeStrArray(obj, "modes");
			if (!modeArr.empty()) {
				unsigned mask = 0u;
				for (const ibString& m : modeArr) {
					const ibString low = m.Lower();
					if      (low == ibT("ves"))
						mask |= ibHelpEntry::kModeVes;
					else if (low == ibT("ces"))
						mask |= ibHelpEntry::kModeCes;
				}
				if (mask != 0u) e.modes = mask;
			}

			out.push_back(std::move(e));
		} catch (const json::exception& ex) {
			ibHelpLoadError err;
			err.bucketPath = bucketPath;
			err.severity   = ibHelpLoadSeverity::kEntrySkipped;
			err.message    = ibString::Format(
			    ibT("Entry parse error: %s"), Utf8(ex.what()));
			errors.push_back(std::move(err));
		} catch (const std::exception& ex) {
			ibHelpLoadError err;
			err.bucketPath = bucketPath;
			err.severity   = ibHelpLoadSeverity::kEntrySkipped;
			err.message    = ibString::Format(
			    ibT("Entry construction error: %s"), Utf8(ex.what()));
			errors.push_back(std::move(err));
		}
	}
}

// ---------------------------------------------------------------------------
// HelpBucketSource — storage abstraction.
//
// Two real implementations: FileSystemSource (loose directory) and
// ZipSource (.hlk = zip archive, used in production). LoadSource is
// medium-agnostic — it iterates bucket names from the source, asks
// for content per name, and feeds bytes to ParseBucket. Adding a
// third source (HTTPS / DB) is one more subclass, no LoadSource
// changes.
//
// `BucketName` is the leaf file name ("global_functions.json"),
// NOT the full path. `DisplayPath` is a human-readable label used
// in error records ("<dir>/<name>" for FS, "<zip>!<name>" for zip).
// ---------------------------------------------------------------------------

class HelpBucketSource {
public:
	virtual ~HelpBucketSource() = default;

	// True iff the source exists (directory present, zip openable).
	virtual bool Exists() const = 0;

	// Human-readable label for error records (path to dir / zip).
	virtual ibString DisplayRoot() const = 0;

	// All *.json bucket names except those starting with '_'
	// (the leading-underscore prefix is reserved for category
	// dictionary and other meta files).
	virtual std::vector<ibString> ListBucketNames() const = 0;

	// Read a bucket's full content as a UTF-8 byte string. Returns
	// empty + *ok = false on I/O failure.
	virtual std::string ReadBucket(const ibString& bucketName,
	                                bool* ok) const = 0;

	// Display string for one bucket — passed into error records.
	virtual ibString BucketDisplayPath(const ibString& bucketName) const = 0;
};

class FileSystemSource final : public HelpBucketSource {
public:
	explicit FileSystemSource(const ibString& localeDir)
	    : m_dir(localeDir) {}

	bool Exists() const override { return ibDirExists(m_dir); }
	ibString DisplayRoot() const override { return m_dir; }

	std::vector<ibString> ListBucketNames() const override {
		std::vector<ibString> out;
		std::error_code error;
		for (std::filesystem::directory_iterator it(ibPathOf(m_dir), error), end; !error && it != end; it.increment(error)) {
			if (!it->is_regular_file(error) || it->path().extension() != ".json") continue;
			const ibString name = ibTextOf(it->path().filename());
			if (!name.StartsWith(ibT("_"))) out.push_back(name);
		}
		return out;
	}

	std::string ReadBucket(const ibString& bucketName, bool* ok) const override {
		return ReadFile(BucketDisplayPath(bucketName), ok);
	}

	ibString BucketDisplayPath(const ibString& bucketName) const override {
		return PathIn(m_dir, bucketName);
	}

private:
	ibString m_dir;
};

// Zip source — reads `<root>/<locale>.hlk` (DEFLATE zip). Loads all
// entries into memory at ctor; corpus is small (<1 MB compressed)
// and an open zip stream is not random-access, so a one-shot load
// is simpler than re-scanning per ReadBucket call.
class ZipSource final : public HelpBucketSource {
public:
	explicit ZipSource(const ibString& zipPath) : m_path(zipPath) {
		std::ifstream file(ibPathOf(zipPath), std::ios::binary);
		if (!file.is_open()) return;
		// Entry names are read as UTF-8 (ibZipReader) — Windows tar.exe
		// (bsdtar) writes them so, with the General Purpose flag bit 11
		// unset for ASCII-only paths.
		ibZipReader zip(file);
		for (ibString name; zip.GetNextEntry(name); ) {
			if (name.EndsWith(ibT("/"))) continue;   // a folder
			// Strip "./" prefix that `tar -C dir .` adds — otherwise
			// "./_categories.json" would not match the leading-_ filter
			// in ListBucketNames and would be loaded as a normal bucket.
			if (name.StartsWith(ibT("./")) || name.StartsWith(ibT(".\\")))
				name = name.Mid(2);
			// Skip zero-length names (e.g. the bare "./" dir marker after strip).
			if (name.IsEmpty()) continue;
			ibMemoryBuffer bytes;
			if (!zip.ReadEntry(bytes)) continue;
			m_entries.emplace(name, std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen()));
		}
		m_ok = true;
	}

	bool Exists() const override { return m_ok && !m_entries.empty(); }
	ibString DisplayRoot() const override { return m_path; }

	std::vector<ibString> ListBucketNames() const override {
		std::vector<ibString> out;
		for (const auto& kv : m_entries) {
			if (kv.first.StartsWith(ibT("_"))) continue;
			if (!kv.first.EndsWith(ibT(".json"))) continue;
			out.push_back(kv.first);
		}
		return out;
	}

	std::string ReadBucket(const ibString& bucketName, bool* ok) const override {
		auto it = m_entries.find(bucketName);
		if (it == m_entries.end()) { *ok = false; return {}; }
		*ok = true;
		return it->second;
	}

	ibString BucketDisplayPath(const ibString& bucketName) const override {
		return m_path + ibT("!") + bucketName;
	}

private:
	ibString m_path;
	std::map<ibString, std::string> m_entries;
	bool m_ok = false;
};

// Resolve which source to use for `<root>/<locale>`. Priority:
//   1. <root>/<locale>.hlk → ZipSource (prod layout)
//   2. <root>/<locale>/    → FileSystemSource (dev / unpacked)
// Returns nullptr when neither exists; caller surfaces kFatal.
std::unique_ptr<HelpBucketSource>
ResolveSource(const ibString& sourceRoot, const ibString& localeCode) {
	const ibString hbkPath =
	    PathIn(sourceRoot, localeCode + ibT(".hlk"));
	if (ibFileExists(hbkPath)) {
		auto zip = std::make_unique<ZipSource>(hbkPath);
		if (zip->Exists()) return zip;
	}
	const ibString dirPath = PathIn(sourceRoot, localeCode);
	if (ibDirExists(dirPath)) {
		return std::make_unique<FileSystemSource>(dirPath);
	}
	return nullptr;
}

// Build a single-source corpus from any HelpBucketSource. The loader
// collects entries + errors locally, then constructs the corpus once
// with everything in hand — no partial corpus exists at any point.
//
// May throw std::bad_alloc out of make_shared / index construction;
// LoadHelpCorpus catches that and returns an empty fallback so the
// non-throwing contract holds end-to-end.
std::shared_ptr<const ibHelpCorpus>
LoadSource(const ibString&               localeCode,
           const ibString&               sourceRoot,
           ibHelpCorpus::Source          sourceTag,
           const ibHelpClassName&        className,
           std::vector<ibHelpLoadError>& errorsOut) {
	std::unique_ptr<HelpBucketSource> source =
	    ResolveSource(sourceRoot, localeCode);

	// Surface missing-locale-source as a kFatal so operators see
	// "we shipped without the corpus" rather than the silent
	// empty-corpus state. The error MUST land inside the constructed
	// corpus (corpus->LoadErrors()) — the help service reads errors
	// only from the corpus snapshot, into the journal; the `errorsOut`
	// parameter is legacy plumbing that LoadHelpCorpus no longer consults.
	if (!source || !source->Exists()) {
		ibHelpLoadError err;
		err.bucketPath = PathIn(sourceRoot, localeCode);
		err.severity   = ibHelpLoadSeverity::kFatal;
		err.message    = ibString::Format(
		    ibT("Help corpus not found for locale '%s' under: %s"),
		    localeCode, sourceRoot);
		std::vector<ibHelpLoadError> errs;
		errs.push_back(std::move(err));
		return std::make_shared<ibHelpCorpus>(
		    localeCode, sourceTag, std::vector<ibHelpEntry>{},
		    std::move(errs));
	}

	std::vector<ibHelpEntry>     entries;
	std::vector<ibHelpLoadError> localErrors;
	const auto readBucket = [&](const HelpBucketSource& from, const ibString& name) {
		bool readOk = false;
		std::string raw = from.ReadBucket(name, &readOk);
		const ibString displayPath = from.BucketDisplayPath(name);
		if (!readOk) {
			ibHelpLoadError e;
			e.bucketPath = displayPath;
			e.severity   = ibHelpLoadSeverity::kFatal;
			e.message    = ibT("Cannot read bucket.");
			localErrors.push_back(std::move(e));
			return;
		}
		ParseBucket(raw, displayPath, className, entries, localErrors);
	};
	const auto bucketNames = source->ListBucketNames();
	for (const ibString& name : bucketNames)
		readBucket(*source, name);

	// ⭐ …AND A BUCKET THE LOCALE HAS NOT TRANSLATED IS READ IN ENGLISH, the corpus's own language: a whole locale falls
	// back (LoadHelpCorpus), and a FILE missing from one did not — uk and ru shipped without form_controls.json and
	// application_runtime.json, and a Ukrainian studio said nothing of a form's elements at all, CurrentRow among them
	// (2026-12-02). Said once per file, as the whole locale's fallback is.
	if (localeCode != ibT("en")) {
		const std::unique_ptr<HelpBucketSource> english = ResolveSource(sourceRoot, ibT("en"));
		if (english && english->Exists()) {
			for (const ibString& name : english->ListBucketNames()) {
				if (std::find(bucketNames.begin(), bucketNames.end(), name) != bucketNames.end())
					continue;
				ibHelpLoadError warn;
				warn.bucketPath = source->BucketDisplayPath(name);
				warn.severity   = ibHelpLoadSeverity::kWarning;
				warn.message    = ibString::Format(
				    ibT("Help bucket '%s' is not translated to '%s'; read in 'en'."), name, localeCode);
				localErrors.push_back(std::move(warn));
				readBucket(*english, name);
			}
		}
	}
	if (bucketNames.empty()) {
		ibHelpLoadError err;
		err.bucketPath = source->DisplayRoot();
		err.severity   = ibHelpLoadSeverity::kFatal;
		err.message    = ibString::Format(
		    ibT("Help corpus source has no bucket files: %s"),
		    source->DisplayRoot());
		localErrors.push_back(std::move(err));
	}

	// Duplicate-id check within the source. Per §3.6 step 1, duplicates
	// within a single source are fatal for that entry pair; we drop the
	// second occurrence and record the error (with the SECOND occurrence's
	// bucket path so operators can locate the offending file).
	std::vector<ibHelpEntry> deduped;
	deduped.reserve(entries.size());
	std::unordered_map<ibString, size_t> seenAt;
	for (auto& e : entries) {
		auto it = seenAt.find(e.id);
		if (it != seenAt.end()) {
			ibHelpLoadError err;
			err.bucketPath = source->DisplayRoot();
			err.severity   = ibHelpLoadSeverity::kFatal;
			err.message    = ibString::Format(
			    ibT("Duplicate id '%s' within source corpus - second occurrence dropped."),
			    e.id);
			localErrors.push_back(std::move(err));
			continue;
		}
		seenAt[e.id] = deduped.size();
		deduped.push_back(std::move(e));
	}

	// Errors live INSIDE the corpus snapshot — there is no parallel
	// errors-on-result vector. Callers see one canonical source via
	// `corpus->LoadErrors()`. The errorsOut parameter is still in the
	// signature for backwards compatibility with the outer loader's
	// catch path but is not used here.
	(void)errorsOut;

	// The category dictionary, asked for by name because the bucket listing
	// skips meta files. A source without one is normal (a per-application
	// corpus need not restate the platform's section names).
	std::map<ibString, ibString> categoryNames;
	{
		bool readOk = false;
		const std::string raw = source->ReadBucket(ibT("_categories.json"), &readOk);
		if (readOk)
			categoryNames = ParseCategories(
			    raw, source->BucketDisplayPath(ibT("_categories.json")), localErrors);
	}

	return std::make_shared<ibHelpCorpus>(
	    localeCode, sourceTag, std::move(deduped), std::move(localErrors),
	    std::move(categoryNames));
}

} // namespace

ibHelpLoadResult LoadHelpCorpus(const ibString& localeCode,
                                const ibString& platformDir,
                                const ibString& applicationCacheDir,
                                const ibHelpClassName& className) {
	ibHelpLoadResult result;
	ibString locale = CanonicaliseLocale(localeCode);

	// Graceful language fallback: if the requested language has neither
	// a <locale>.hlk zip nor a <locale>/ directory shipped, fall back
	// to English instead of emitting a fatal "not found" error. The
	// user gets English help — better than no help — and a kWarning
	// record so operators see the substitution.
	if (locale != ibT("en") && !ResolveSource(platformDir, locale)) {
		ibHelpLoadError warn;
		warn.bucketPath = PathIn(platformDir, locale);
		warn.severity   = ibHelpLoadSeverity::kWarning;
		warn.message    = ibString::Format(
		    ibT("Help corpus for locale '%s' not shipped; falling back to 'en'."),
		    locale);
		result.errors.push_back(std::move(warn));
		locale = ibT("en");
	}

	// Outer net for the non-throwing contract. make_shared, BuildIndexes
	// (unordered_map allocations), and BuildCategoryTree (unique_ptr
	// allocations) can all throw std::bad_alloc. Catch as wide as we can
	// without swallowing programming errors — std::exception covers the
	// allocation-failure class; anything weirder falls through and the
	// process probably wanted to die anyway.
	try {
		std::shared_ptr<const ibHelpCorpus> platform =
		    LoadSource(locale, platformDir,
		               ibHelpCorpus::Source::kPlatform, className, result.errors);

		std::shared_ptr<const ibHelpCorpus> perApplication;
		if (!applicationCacheDir.empty()) {
			perApplication = LoadSource(locale, applicationCacheDir,
			                        ibHelpCorpus::Source::kPerApplication,
			                        className, result.errors);
		}

		if (perApplication) {
			result.corpus = std::make_shared<ibHelpCorpus>(
			    std::move(platform), std::move(perApplication), locale);
		} else {
			result.corpus = std::move(platform);
		}
	} catch (const std::exception& ex) {
		ibHelpLoadError e;
		e.severity = ibHelpLoadSeverity::kFatal;
		e.message  = ibString::Format(
		    ibT("Help corpus construction failed: %s - falling back to empty."),
		    Utf8(ex.what()));
		result.errors.push_back(std::move(e));
		result.corpus.reset();
	}

	// Always return a non-null corpus so callers can keep the
	// GetHelpCorpus() invariant branch-free. Both the LoadSource missing-
	// dir path and the outer catch above can leave `corpus` null. When
	// we fall back to empty here, fold any outer-catch errors into the
	// corpus's internal LoadErrors so callers see them through the same
	// surface (the help service reads errors only from corpus->LoadErrors()).
	if (!result.corpus) {
		try {
			result.corpus = std::make_shared<ibHelpCorpus>(
			    locale, ibHelpCorpus::Source::kPlatform,
			    std::vector<ibHelpEntry>{},
			    std::move(result.errors));
			result.errors.clear();
		} catch (...) {
			// If even the empty-corpus alloc fails fall to the secondary
			// no-error fallback below; appData's GetHelpCorpus invariant
			// is best-effort under OOM and a null shared_ptr here means
			// "process is past saving anyway".
		}
	}
	if (!result.corpus) {
		try {
			result.corpus = std::make_shared<ibHelpCorpus>(locale);
		} catch (...) {
			// If even the empty-corpus alloc fails, the caller's invariant
			// is best-effort — appData's lazy-init does its own fallback.
		}
	}

	return result;
}
