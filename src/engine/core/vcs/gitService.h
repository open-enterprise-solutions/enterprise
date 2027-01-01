////////////////////////////////////////////////////////////////////////////
//	Description : Git — the `git` of this computer over a working copy, run
//	              and read: what it wrote, and whether it refused.
////////////////////////////////////////////////////////////////////////////
#ifndef _OES_GIT_SERVICE_H_
#define _OES_GIT_SERVICE_H_

#include <functional>
#include <vector>

#include "core/core.h"
#include "core/fstring.h"

// Outcome of a single git invocation. Never throws — git failures are normal
// control flow (not a repo, nothing to commit, push rejected), so the caller
// inspects `ok` + `error`.
struct ibGitResult {
	bool         ok = false;       // exit code 0
	long         exitCode = -1;
	ibString     output;           // joined stdout
	ibString     error;            // joined stderr
};

// One porcelain status entry.
struct ibGitStatusEntry {
	ibString path;
	ibString xy;                   // two-char XY code from `git status --porcelain` (e.g. " M", "??", "A ")
};

// One log entry.
struct ibGitLogEntry {
	ibString hash;                 // short hash
	ibString author;
	ibString date;                 // ISO
	ibString subject;
};

class CORE_API ibGitService {
public:
	// `workdir` — the working copy. `waiting` is called while git works, a few times a second: a window keeps painting meanwhile
	// (as ibStartWebServer's) — an address may be far away, and git may ask the person who they are in a window of its own.
	explicit ibGitService(const ibString& workdir, const std::function<void()>& waiting = {});

	// Run `git -C <workdir> <args...>` and wait for it, capturing stdout/stderr — whoever owns the repository on the disk.
	ibGitResult Run(const std::vector<ibString>& args) const;

	std::vector<ibGitStatusEntry> Status(const ibString& path = ibEmptyString) const;   // no path - the whole working copy
	std::vector<ibGitLogEntry>    Log(int maxCount, const ibString& range = ibEmptyString) const;   // no range - all there is
	ibString    CurrentBranch() const;                 // empty on detached / non-repo
	std::vector<ibString> Branches() const;            // local branch names

	const ibString& Workdir() const { return m_workdir; }

	// `git` reachable on PATH at all?
	static bool IsGitAvailable();

private:

	ibString m_workdir;
	std::function<void()> m_waiting;
};

#endif // _OES_GIT_SERVICE_H_
