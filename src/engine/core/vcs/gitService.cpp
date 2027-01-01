////////////////////////////////////////////////////////////////////////////
//	Description : Git service implementation — see gitService.h.
////////////////////////////////////////////////////////////////////////////
#include "core/vcs/gitService.h"

#include "core/startProcess.h"   // ibRunProcess
#include "core/stringTokenizer.h"

#include <chrono>
#include <future>

// ---------------------------------------------------------------------------
// arg quoting — we build the command string ourselves (ibRunProcess, which
// captures the output, takes a string, not an argv), so every arg is
// wrapped to survive spaces and to block shell injection from UI-supplied
// branch names / commit messages.
// ---------------------------------------------------------------------------
static ibString QuoteArg(const ibString& a) {
#ifdef __IBMSW__
	// Wrap in double quotes, escape embedded quotes by doubling — and the backslashes at the end, which would
	// escape the closing one: a folder may be given as `D:\`.
	ibString s = a; s.Replace(ibT("\""), ibT("\"\""));
	for (size_t at = a.length(); at > 0 && a[at - 1] == ibT('\\'); --at)
		s += ibT("\\");
	return ibT("\"") + s + ibT("\"");
#else
	// POSIX shells: single-quote, and close/escape/reopen for any embedded '.
	ibString s = a; s.Replace(ibT("'"), ibT("'\\''"));
	return ibT("'") + s + ibT("'");
#endif
}

ibGitService::ibGitService(const ibString& workdir, const std::function<void()>& waiting)
	: m_workdir(workdir), m_waiting(waiting) {}

bool ibGitService::IsGitAvailable() {
	ibString out, err;
	return ibRunProcess(ibT("git --version"), out, err) == 0;
}

ibGitResult ibGitService::Run(const std::vector<ibString>& args) const {
	// ⭐ A FOLDER EVERYBODY SEES IS SOMEBODY ELSE'S on the disk - whoever connected first made it - and git reads no repository of another
	// owner unless it is told to: the second person could not connect. The person named this one, so these runs of git are told; their
	// own git outside the studio is left as they set it.
	ibString cmd = ibT("git -c ") + QuoteArg(ibT("safe.directory=*")) + ibT(" -C ") + QuoteArg(m_workdir);
	for (const ibString& arg : args)
		cmd += ibT(" ") + QuoteArg(arg);

	ibGitResult r;
	if (m_waiting) {
		std::future<long> ended = std::async(std::launch::async, [&]() { return ibRunProcess(cmd, r.output, r.error); });
		while (ended.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
			m_waiting();
		r.exitCode = ended.get();
	}
	else
		r.exitCode = ibRunProcess(cmd, r.output, r.error);
	r.ok = (r.exitCode == 0);
	return r;
}

std::vector<ibGitStatusEntry> ibGitService::Status(const ibString& path) const {
	std::vector<ibGitStatusEntry> result;
	std::vector<ibString> args = { ibT("status"), ibT("--porcelain") };
	if (!path.IsEmpty())
		args.insert(args.end(), { ibT("--"), path });
	const ibGitResult r = Run(args);
	if (!r.ok) return result;

	ibStringTokenizer lines(r.output, ibT("\n"));
	while (lines.HasMoreTokens()) {
		const ibString line = lines.GetNextToken();
		if (line.length() < 4) continue;          // "XY path"
		ibGitStatusEntry e;
		e.xy = line.substr(0, 2);
		e.path = line.substr(3);
		// rename form "old -> new" — keep the new path
		const int arrow = e.path.Find(ibT(" -> "));
		if (arrow != ibNOT_FOUND) e.path = e.path.substr(arrow + 4);
		result.push_back(e);
	}
	return result;
}

std::vector<ibGitLogEntry> ibGitService::Log(int maxCount, const ibString& range) const {
	std::vector<ibGitLogEntry> result;
	// unit-separator delimited so subjects with spaces stay intact
	std::vector<ibString> args = { ibT("log"), ibString::Format(ibT("-n%d"), maxCount),
		ibT("--pretty=format:%h\x1f%an\x1f%ad\x1f%s"), ibT("--date=short") };
	if (!range.IsEmpty())
		args.push_back(range);
	const ibGitResult r = Run(args);
	if (!r.ok) return result;

	ibStringTokenizer lines(r.output, ibT("\n"));
	while (lines.HasMoreTokens()) {
		const ibString line = lines.GetNextToken();
		const std::vector<ibString> f = ibStringTokenize(line, ibT("\x1f"), ibTOKEN_RET_EMPTY_ALL);
		if (f.size() < 4) continue;
		ibGitLogEntry e;
		e.hash = f[0]; e.author = f[1]; e.date = f[2]; e.subject = f[3];
		result.push_back(e);
	}
	return result;
}

ibString ibGitService::CurrentBranch() const {
	// …by the name it stands on: a repository with nothing put yet has a branch, and no HEAD to ask about.
	const ibGitResult r = Run({ ibT("symbolic-ref"), ibT("--quiet"), ibT("--short"), ibT("HEAD") });
	return r.ok ? r.output.Strip(ibString::both) : ibString();   // detached
}

std::vector<ibString> ibGitService::Branches() const {
	std::vector<ibString> result;
	const ibGitResult r = Run({ ibT("branch"), ibT("--format=%(refname:short)") });
	if (!r.ok) return result;
	ibStringTokenizer t(r.output, ibT("\n"));
	while (t.HasMoreTokens()) {
		const ibString b = t.GetNextToken().Trim();
		if (!b.empty()) result.push_back(b);
	}
	return result;
}
