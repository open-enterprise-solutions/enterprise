/////////////////////////////////////////////////////////////////////////////
// Immutable help-corpus snapshot.
//
// Holds every help entry for one locale of one OES process. Single-corpus-
// per-process model (design v5 §3.1 / §6.1) — there is no per-session
// corpus accessor. Session identity flows into HTTP auth / cache-key
// concerns only, not into corpus ownership.
//
// Lifecycle:
//   1. LoadHelpCorpus(locale, platformDir, configDir) — non-throwing
//      factory in helpLoader.h. Builds two source corpora (platform +
//      per-application) and merges them through the merging constructor below
//      into a single immutable snapshot.
//   2. appData publishes the resulting shared_ptr<const ibHelpCorpus>
//      via atomic_store_explicit (§3.4). Readers grab a snapshot through
//      appData->GetHelpCorpus() and hold it through their operation —
//      no locks on the hot path, no UAF on reload.
//   3. ReloadHelpCorpus() builds a new snapshot on a worker thread,
//      serialised by appData's reload mutex, and atomically swaps the
//      published shared_ptr. Old snapshots stay alive until the last
//      reader releases.
//
// Indexes are built once in the constructor. All read paths are
// concurrent-safe by virtue of immutability.
//
// See docs/private/syntax-helper-design.md §3 for the full contract.
/////////////////////////////////////////////////////////////////////////////

#ifndef _IB_HELP_CORPUS_H_
#define _IB_HELP_CORPUS_H_

#include "core/core.h"
#include "core/syntaxHelper/helpCategory.h"
#include "core/syntaxHelper/helpEntry.h"
#include "core/syntaxHelper/helpLoadError.h"
#include "core/stringUtils.h"   // ibCaseFoldLess - the prefix index's order

#include <cstdint>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

// Internal entry-index type — opaque slot number into m_entries. Public
// API returns const ibHelpEntry* pointers; this is used only inside the
// index implementation.
using ibHelpEntryIndex = std::uint32_t;

class CORE_API ibHelpCorpus final {
public:
	// Source tag for the merging constructor. The platform corpus ships
	// with OES (data/help/<locale>/), the per-application corpus is rebuilt
	// from the active application (applicationCacheDir/help/<locale>/).
	// On id collision the per-application entry wins as an overlay; the merge
	// records a kWarning in the result's errors list. See §3.6.
	enum class Source {
		kPlatform,
		kPerApplication,
	};

	// Construct an empty corpus. Used as the fallback when LoadHelpCorpus
	// fails completely so appData's accessor invariant
	// (returns non-null shared_ptr) holds without special-case code.
	explicit ibHelpCorpus(const ibString& locale);

	// Single-source constructor. The loader produces one of these per
	// source (platform / per-application), then hands them to the merging
	// constructor below.
	// `categoryNames` is the locale's `_categories.json` dictionary, key →
	// display name. It is passed IN rather than read here because the corpus
	// does not know about files — the loader owns every source medium.
	ibHelpCorpus(const ibString&                   locale,
	             Source                            source,
	             std::vector<ibHelpEntry>          entries,
	             std::vector<ibHelpLoadError>      loadErrors,
	             std::map<ibString, ibString>      categoryNames = {});

	// Merging constructor — composes platform + per-application into a single
	// immutable snapshot. Platform entries are added first; per-application
	// entries with the same id overlay the platform entry (recorded as
	// kWarning in the merged errors list) and are tagged
	// fromApplication=true.
	ibHelpCorpus(std::shared_ptr<const ibHelpCorpus> platform,
	             std::shared_ptr<const ibHelpCorpus> perApplication,
	             const ibString&                     locale);

	// No copy / move — the corpus is owned through shared_ptr; accidental
	// duplication of the indexes would defeat the snapshot-share design.
	ibHelpCorpus(const ibHelpCorpus&)            = delete;
	ibHelpCorpus& operator=(const ibHelpCorpus&) = delete;
	ibHelpCorpus(ibHelpCorpus&&)                 = delete;
	ibHelpCorpus& operator=(ibHelpCorpus&&)      = delete;

	// === Read path ========================================================

	// Tree root for the helpTreeView (Phase 3 Contents tab). Owned by the
	// corpus; non-null even on an empty corpus (the root has no children
	// in that case).
	const ibHelpCategory* GetRoot() const;

	// id → entry. Returns nullptr if the id is not in the corpus.
	const ibHelpEntry* FindById(const ibString& id) const;

	// All entries in deterministic order (by id ascending). Cheap — entries
	// are stored contiguously; this returns pointers into that storage.
	std::vector<const ibHelpEntry*> AllEntries() const;

	// Prefix search over `nameLocal` and `nameEn` (case-insensitive,
	// NFC-normalised). Used by the Phase 3 Index tab's filter textbox.
	std::vector<const ibHelpEntry*> SearchPrefix(const ibString& prefix) const;

	// Token search over name + signature tokens (Phase 1 — no description
	// tokens; description tokens land in Phase 6 behind a feature flag,
	// §3.5). Used by the Phase 3 Search tab.
	std::vector<const ibHelpEntry*> SearchText(const ibString& query) const;

	// === Diagnostics ======================================================

	// Stable digest of the corpus's on-disk source — SHA-256 over all
	// loaded files (buckets + _categories.json) of the locale,
	// concatenated with locale and schema_version. Truncated to 16 hex
	// chars. Used as the HTTP ETag (§6.1).
	ibString Fingerprint() const;

	int             EntryCount() const;
	const ibString& Locale()     const;

	// Errors collected during construction (and during merge, if this
	// corpus came out of the merging constructor). Never throws — even
	// in the empty-fallback path the vector is well-formed.
	const std::vector<ibHelpLoadError>& LoadErrors() const;

private:
	// Backing storage. Entries are stored by value so pointers remain
	// stable for the corpus's lifetime (§3.4 lifetime contract).
	std::vector<ibHelpEntry> m_entries;

	// id → slot in m_entries.
	std::unordered_map<ibString, ibHelpEntryIndex> m_byId;

	// Case-insensitive name lookups, used by the resolver.
	std::unordered_map<ibString, std::vector<ibHelpEntryIndex>> m_byNameEn;
	std::unordered_map<ibString, std::vector<ibHelpEntryIndex>> m_byNameLocal;

	// Ordered prefix index. Value is a vector because multiple entries
	// can share the same normalised prefix key (e.g. several entries
	// with the same identifier in different kinds). In the order of names
	// matched without case (ibCaseFoldLess) - character by character, so names
	// that start alike stand together for the prefix walk; in ibString's own
	// order, the one a sort puts words in, "ё" falls between "е" and "еа".
	std::map<ibString, std::vector<ibHelpEntryIndex>, ibCaseFoldLess> m_prefixIndex;

	// Token → entries. Built from name + signature tokens only in Phase 1.
	std::unordered_map<ibString, std::vector<ibHelpEntryIndex>> m_tokenIndex;

	// Root of the category tree. Owned.
	std::unique_ptr<ibHelpCategory> m_root;

	// Category key → display name, from the locale's `_categories.json`.
	// ⚠ THIS DICTIONARY EXISTED IN ALL THREE LOCALES AND NOTHING READ IT: the
	// file shipped inside every .hlk, ibHelpCategory::displayName was declared
	// and never assigned, and the tree view fell back to showing the raw key
	// ("global_functions" instead of its title, "Global functions"). Wired 2026-09-04.
	std::map<ibString, ibString> m_categoryNames;

	// Source-file digest used by Fingerprint(). Computed once at
	// construction time so the accessor is trivial.
	ibString m_fingerprint;

	ibString                     m_locale;
	std::vector<ibHelpLoadError> m_loadErrors;

	// Internal helpers — used by the constructors only.
	void BuildIndexes();
	void BuildCategoryTree();

	// Free-function accessor used by helpResolver — keeps the resolver
	// independent of the corpus's internal storage layout. CORE_API
	// on the friend declaration must match the linkage on the real
	// declaration in helpResolver.h, otherwise MSVC raises C2375 on
	// a dllexport build. clang/gcc accept either form, but matching is
	// the portable spelling.
	friend CORE_API std::vector<const ibHelpEntry*> ResolveByName(
	    const ibHelpCorpus&, const ibString&, const struct ibHelpResolveHint&);
};

#endif // _IB_HELP_CORPUS_H_
