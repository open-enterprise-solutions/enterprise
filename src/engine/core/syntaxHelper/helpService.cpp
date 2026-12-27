/////////////////////////////////////////////////////////////////////////////
// ibHelpService — see helpService.h for the contract.
/////////////////////////////////////////////////////////////////////////////

#include <atomic>   // std::atomic — MSVC supplied this transitively
#include "core/syntaxHelper/helpService.h"

#include "core/syntaxHelper/helpCorpus.h"

#include "core/fileSystem.h"
#include "core/diagnostics/journal.h"   // the load's errors are written there

namespace {

// Resolve the platform corpus directory. Returns the first root that
// contains either <root>/<locale>.hlk zip (prod layout) or
// <root>/<locale>/ directory (dev / unpacked). helpLoader's
// ResolveSource picks zip-first inside the chosen root. On no hit
// returns the prod path candidate — the loader will surface a kFatal
// and the service publishes an empty corpus snapshot.
ibString ResolvePlatformDir(const ibString& locale)
{
	const ibString programDir = ibProgramFolder();

	auto hasLocale = [&](const ibString& root) -> bool {
		return ibFileExists(root + ibFILE_SEP_PATH + locale + ibT(".hlk"))
		    || ibDirExists(root + ibFILE_SEP_PATH + locale);
	};

	// Candidate 1: <program folder>/help — prod layout. Inside a bundle that
	// folder is beside the .app, not Contents/MacOS/. PostBuildEvent copies
	// syntaxHelper/<locale>/ into here in 1.1; 1.1b will switch
	// the layout to <locale>.hlk and the service will gain a ZipSource.
	ibString platformDir = programDir + ibFILE_SEP_PATH + ibT("help");

#if defined(__IBOSX__)
	if (!hasLocale(platformDir)) {
		// Inside the bundle (Contents/Resources), which is not the program folder.
		const std::filesystem::path exeDir = ibPathOf(ibExecutablePath()).parent_path();
		const ibString c = ibTextOf(exeDir.parent_path() / "Resources" / "help");
		if (hasLocale(c)) platformDir = c;
	}
#endif

	// Dev fallback: the source tree's syntaxHelper, found walking up from the executable as lang and fonts are.
	if (!hasLocale(platformDir)) {
		const ibString sources = ibProgramSubfolder(ibT("syntaxHelper"));
		if (!sources.IsEmpty() && hasLocale(sources))
			platformDir = sources;
	}

	// Last resort: <cwd>/syntaxHelper — running from repo root.
	if (!hasLocale(platformDir)) {
		const ibString cwdCandidate = ibGetCwd() + ibFILE_SEP_PATH
			+ ibT("syntaxHelper");
		if (hasLocale(cwdCandidate)) platformDir = cwdCandidate;
	}

	return platformDir;
}

}   // namespace

ibHelpService::ibHelpService(const ibString& locale, const ibHelpClassName& className)
	: m_locale(CanonicaliseLocale(locale)), m_className(className)
{
}

ibHelpService::~ibHelpService() = default;

std::shared_ptr<const ibHelpCorpus> ibHelpService::GetCorpus() const
{
	// Atomic-load. No lock on the hot path — readers never race with
	// the publisher because the handle is an atomically-loaded
	// shared_ptr and the pointed-at corpus is immutable. Whoever finds
	// none reads it, the others waiting: an empty fallback corpus is
	// published where it could not be read, so this never answers null.
	//
	// When Apple Clang's libc++ has std::atomic<std::shared_ptr>
	// (portability.md § 1.11), switch m_corpus to it — the public
	// ABI of GetCorpus / Reload does not change.
	if (std::shared_ptr<const ibHelpCorpus> corpus = std::atomic_load_explicit(&m_corpus, std::memory_order_acquire))
		return corpus;
	std::lock_guard<std::mutex> lk(m_mutex);
	const std::shared_ptr<const ibHelpCorpus> read = std::atomic_load_explicit(&m_corpus, std::memory_order_acquire);
	return read != nullptr ? read : LoadCorpus();
}

void ibHelpService::Reload()
{
	// Serialise concurrent rebuild requests so two builders don't
	// publish in arbitrary order (Phase 5 may fire reload from a
	// application save while a manual hot-key also triggers it).
	// The mutex covers BOTH the build AND the atomic_store —
	// latest waiter wins.
	std::lock_guard<std::mutex> lk(m_mutex);
	LoadCorpus();
}

std::shared_ptr<const ibHelpCorpus> ibHelpService::LoadCorpus() const
{
	const ibString platformDir = ResolvePlatformDir(m_locale);
	ibHelpLoadResult result =
	    LoadHelpCorpus(m_locale, platformDir, ibEmptyString, m_className);

	// What the load refused or doubted — a file not read, an article skipped, a class_id that names no class — is
	// the JOURNAL's. The corpus keeps the list (LoadErrors) and nobody read it, so a wrong id stayed silent
	// (2026-11-14, the corpus review). A warning, not an error: the help is not what the person asked for.
	for (const ibHelpLoadError& err : result.corpus->LoadErrors())
		ibJournalWarning(ibT("help"), ibT("%s: %s"), err.bucketPath, err.message);

	// Errors live inside the corpus snapshot — readers reach them via
	// GetCorpus()->LoadErrors(). No parallel error vector on the
	// service itself; one shared_ptr publish, both surfaces visible
	// together, no torn-publish data race possible.
	std::atomic_store_explicit(&m_corpus,
	                            result.corpus,
	                            std::memory_order_release);
	return result.corpus;
}
