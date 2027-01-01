#include "core/vcs/applicationRepository.h"

#include "core/core_exception.h"
#include "core/fileSystem.h"                              // ibPathOf
#include "core/localization/dictionary.h"                 // _()
#include "core/serialize/provider/fileProvider.h"         // ibFileProvider — the application as files
#include "core/stringTokenizer.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>

namespace {

// The application's own directory of a repository: beside it stands whatever else the people keep there.
const ibChar* const kApplicationDirectory = ibT("application");

// The branch a repository made here begins with.
const ibChar* const kFirstBranch = ibT("main");

// THE LISTS OF PARTS AFTER A MERGE: each holds the lines of both sides (the attribute `merge=union`, Connect), and the folders that
// stand say which of them are true — once each, and one left with no line of its own at the end.
void SettleFolders(const std::filesystem::path& application)
{
	namespace fs = std::filesystem;
	const auto named = [](const fs::path& path) { const auto text = path.generic_u8string(); return std::string(text.begin(), text.end()); };
	try {
		for (const fs::directory_entry& list : fs::recursive_directory_iterator(application)) {
			if (list.path().filename() != ibPathOf(ibFileProvider::kFoldersFile))
				continue;
			const fs::path node = list.path().parent_path();
			std::set<std::string> standing;
			for (const fs::directory_entry& type : fs::directory_iterator(node))
				if (type.is_directory())
					for (const fs::directory_entry& part : fs::directory_iterator(type.path()))
						if (fs::is_regular_file(part.path() / ibPathOf(ibFileProvider::kNodeFile)))
							standing.insert(named(part.path().lexically_relative(node)));
			std::ostringstream settled;
			std::ifstream merged(list.path(), std::ios::binary);
			for (std::string folder; std::getline(merged, folder);)
				if (standing.erase(folder) != 0)
					settled << folder << '\n';
			merged.close();
			for (const std::string& folder : standing)
				settled << folder << '\n';
			std::ofstream written(list.path(), std::ios::binary | std::ios::trunc);
			written.exceptions(std::ios::failbit | std::ios::badbit);
			written << settled.str();
		}
	}
	catch (const std::exception& error) {
		ibCoreException::Error(ibT("%s: %s"), ibString(_("The working copy could not be written")), ibString::FromUTF8(error.what()));
	}
}

} // namespace

ibApplicationRepository::ibApplicationRepository(const ibString& directory, const ibString& author, ibEditedApplication& application,
	const std::function<void()>& waiting)
	: m_git(directory, waiting), m_author(author), m_application(application), m_waiting(waiting)
{
}

ibString ibApplicationRepository::GetApplicationDirectory() const
{
	return m_git.Workdir() + ibString(ibFILE_SEP_PATH) + kApplicationDirectory;
}

ibString ibApplicationRepository::Ask(const std::vector<ibString>& args) const
{
	const ibGitResult answer = m_git.Run(args);
	if (!answer.ok)
		ibCoreException::Error(_("Git refused it: %s"),
			(answer.error.IsEmpty() ? answer.output : answer.error).Strip(ibString::both));
	return answer.output;
}

// …the copy's own .git, not a repository its folder happens to lie in: a base may be kept in one of somebody's.
bool ibApplicationRepository::IsConnected() const
{
	std::error_code error;
	return std::filesystem::exists(ibPathOf(m_git.Workdir()) / ".git", error);
}

ibString ibApplicationRepository::GetAddress() const
{
	const ibString address = m_git.Run({ ibT("remote"), ibT("get-url"), ibT("origin") }).output.Strip(ibString::both);
	const int scheme = address.Find(ibT("://"));
	const int person = address.Find(ibT('@'));
	return scheme != ibNOT_FOUND && person > scheme ? address.Left(scheme + 3) + address.Mid(person + 1) : address;
}

std::vector<ibString> ibApplicationRepository::GetBranches() const
{
	std::vector<ibString> branches = m_git.Branches();
	for (const ibString& theirs : ibStringTokenize(
			m_git.Run({ ibT("for-each-ref"), ibT("--format=%(refname:lstrip=3)"), ibT("refs/remotes/origin") }).output, ibT("\r\n")))
		if (!theirs.IsEmpty() && theirs != ibT("HEAD") && std::find(branches.begin(), branches.end(), theirs) == branches.end())
			branches.push_back(theirs);   // …a checkout of one makes it this person's as well
	return branches;
}

void ibApplicationRepository::Fetch()
{
	Ask({ ibT("fetch"), ibT("--prune"), ibT("origin") });
}

void ibApplicationRepository::GetDistance(int& ahead, int& behind) const
{
	ahead = behind = 0;
	const std::vector<ibString> counts = ibStringTokenize(
		m_git.Run({ ibT("rev-list"), ibT("--left-right"), ibT("--count"), ibT("HEAD...@{upstream}") }).output, ibT(" \t\r\n"));
	if (counts.size() < 2)
		return;   // nothing sent yet: there is no other side to stand apart from
	ahead = std::atoi(counts[0].ToUtf8().c_str());
	behind = std::atoi(counts[1].ToUtf8().c_str());
}

std::vector<ibGitStatusEntry> ibApplicationRepository::GetChanges() const
{
	m_application.SaveApplicationToFiles(GetApplicationDirectory());
	Ask({ ibT("add"), ibT("-A"), ibT("--"), kApplicationDirectory });
	// ⭐ ANOTHER APPLICATION IN THE BASE than the repository's - a new base under an old address, one loaded over it - has not one part of
	// it: each would stand among the person's changes as deleted, a press from being so. Its own line of the manifest says which it is.
	if (!Ask({ ibT("diff"), ibT("--cached"), ibT("--name-only"), ibT("--diff-filter=M"), ibT("-G"), ibT("^  \"Guid\""), ibT("--"),
			ibString(kApplicationDirectory) + ibT("/") + ibFileProvider::kManifest }).IsEmpty())
		ibCoreException::Error(_("The application edited in this base is another one than the repository's. Disconnect, and connect this one to a repository of its own"));
	return m_git.Status(kApplicationDirectory);
}

ibString ibApplicationRepository::GetDifference(const ibString& path) const
{
	return Ask({ ibT("diff"), ibT("--cached"), ibT("--"), path });
}

ibString ibApplicationRepository::GetPartName(const ibString& path)
{
	// A folder a kind, a folder a part: what lies in it is the part's own — its node, the list of its parts, a text by its name.
	const ibString file = path.AfterLast(ibT('/'));
	ibString part = path.AfterFirst(ibT('/')).BeforeLast(ibT('/'));   // …past the application's own directory
	if (part.IsEmpty())
		return part;
	if (file != ibFileProvider::kNodeFile && file != ibFileProvider::kFoldersFile) {
		const ibString text = file.BeforeLast(ibT('.'));
		ibString module;
		part << ibT(".") << (text.EndsWith(ibT(".Module"), &module) ? module : text);   // the module itself: its field is named for the kind
	}
	part.Replace(ibT("/"), ibT("."));
	return part;
}

void ibApplicationRepository::CheckConnect(const ibString& address) const
{
	if (!ibGitService::IsGitAvailable())
		ibCoreException::Error(_("There is no Git on this computer: install it, and connect again"));
	if (address.IsEmpty())
		ibCoreException::Error(_("Say the repository's address, or a folder everybody sees"));
	if (IsConnected())
		ibCoreException::Error(_("The application is connected to a repository already: %s"), GetAddress());
}

void ibApplicationRepository::ConnectFolder(const ibString& folder, const std::function<bool()>& replace)
{
	namespace fs = std::filesystem;
	CheckConnect(folder);
	std::error_code error;
	if (!fs::exists(ibPathOf(folder), error) || fs::is_empty(ibPathOf(folder), error)) {
		fs::create_directories(ibPathOf(folder), error);
		if (const ibGitResult made = ibGitService(folder, m_waiting).Run({ ibT("init"), ibT("--bare"), ibT("--shared"), ibT("--initial-branch"), kFirstBranch }); !made.ok)
			ibCoreException::Error(_("Git refused it: %s"), made.error);
	}
	// The git that writes into the folder is one of its own, and is told nothing of what the person's was (ibGitService::Run): whose the
	// folder is would stop them at their first put, connected and up to date. An address answers by the git of its host.
	Clone(folder, { ibT("-c"), ibT("remote.origin.receivepack=git -c 'safe.directory=*' receive-pack"),
		ibT("-c"), ibT("remote.origin.uploadpack=git -c 'safe.directory=*' upload-pack") }, replace);
}

void ibApplicationRepository::Connect(const ibString& address, const std::function<bool()>& replace)
{
	CheckConnect(address);
	Clone(address, {}, replace);
}

void ibApplicationRepository::Clone(const ibString& address, const std::vector<ibString>& settings, const std::function<bool()>& replace)
{
	namespace fs = std::filesystem;
	std::error_code error;
	const fs::path copy = ibPathOf(m_git.Workdir());
	fs::create_directories(copy.parent_path(), error);
	// The address is one whatever it begins with: an option there would name a program of this computer to run.
	std::vector<ibString> clone = { ibT("clone") };
	clone.insert(clone.end(), settings.begin(), settings.end());
	clone.insert(clone.end(), { ibT("--"), address, m_git.Workdir() });
	if (const ibGitResult cloned = ibGitService(ibTextOf(copy.parent_path()), m_waiting).Run(clone); !cloned.ok) {
		fs::remove_all(copy, error);
		ibCoreException::Error(_("Git refused it: %s"), cloned.error);
	}

	// Set in the copy, and so for every verb: names of any script written as they are, texts byte for byte.
	for (const auto& [key, value] : { std::pair<const ibChar*, const ibChar*>
		{ ibT("core.quotepath"), ibT("false") }, { ibT("core.autocrlf"), ibT("false") }, { ibT("core.longpaths"), ibT("true") } })
		Ask({ ibT("config"), key, value });
	// …and who the person is, where their git has never been told: a put has an author.
	for (const auto& [key, value] : { std::pair<const ibChar*, ibString>
		{ ibT("user.name"), m_author }, { ibT("user.email"), ibT("studio@localhost") } })
		if (!m_git.Run({ ibT("config"), ibT("--get"), key }).ok)
			Ask({ ibT("config"), key, value });
	// Two people who each added a part have each added a line to the list of them: both lines stay.
	std::ofstream attributes(copy / ".git" / "info" / "attributes", std::ios::binary | std::ios::app);
	attributes << (ibString(ibFileProvider::kFoldersFile) + ibT(" merge=union\n")).ToUTF8();
	attributes.close();
	if (!attributes)
		ibCoreException::Error(_("The working copy could not be written"));

	if (fs::exists(ibPathOf(GetApplicationDirectory()), error)) {
		if (replace && !replace()) {
			fs::remove_all(copy, error);
			return;
		}
		try {
			Load();   // nothing to put back: a copy whose application was refused goes whole
		}
		catch (...) {
			fs::remove_all(copy, error);
			throw;
		}
		return;
	}
	if (!m_git.Run({ ibT("rev-parse"), ibT("--verify"), ibT("HEAD") }).ok)
		Ask({ ibT("symbolic-ref"), ibT("HEAD"), ibString(ibT("refs/heads/")) + kFirstBranch });
	Put(_("The application as it was connected"));
	Send();
}

void ibApplicationRepository::Disconnect()
{
	std::error_code error;
	std::filesystem::remove_all(ibPathOf(m_git.Workdir()), error);
	if (error)
		ibCoreException::Error(_("The working copy was not removed: %s"), ibString::FromUTF8(error.message().c_str()));
}

void ibApplicationRepository::Put(const ibString& message)
{
	if (message.Strip(ibString::both).IsEmpty())
		ibCoreException::Error(_("Say what has been changed: it is what the others will read"));
	if (GetChanges().empty())
		ibCoreException::Error(_("Nothing has been changed since the last put"));
	m_application.SaveDatabase();
	Ask({ ibT("commit"), ibT("-m"), message });
}

bool ibApplicationRepository::Send()
{
	const ibGitResult sent = m_git.Run({ ibT("push"), ibT("-u"), ibT("origin"), ibT("HEAD") });
	if (sent.ok)
		return true;
	Fetch();   // why: the others were first - or what git says of it
	int ahead = 0, behind = 0;
	GetDistance(ahead, behind);
	if (behind == 0)
		ibCoreException::Error(_("Git refused it: %s"), sent.error);
	return false;
}

std::vector<ibString> ibApplicationRepository::Get(ibResolution resolution)
{
	if (const size_t own = GetChanges().size(); own != 0)
		ibCoreException::Error(_("Put your own changes first: %d of them are not in the repository"), static_cast<int>(own));

	const ibString before = Ask({ ibT("rev-parse"), ibT("HEAD") }).Strip(ibString::both);
	Fetch();

	std::vector<ibString> merge = { ibT("merge"), ibT("-m"), _("The others' changes taken") };
	if (resolution != ibResolution::Refuse) {
		merge.push_back(ibT("-X"));
		merge.push_back(resolution == ibResolution::Mine ? ibT("ours") : ibT("theirs"));
	}
	merge.push_back(ibT("@{upstream}"));
	if (const ibGitResult merged = m_git.Run(merge); !merged.ok) {
		const std::vector<ibString> met = ibStringTokenize(m_git.Run({ ibT("diff"), ibT("--name-only"), ibT("--diff-filter=U") }).output, ibT("\r\n"));
		if (met.empty() || resolution == ibResolution::Refuse) {
			m_git.Run({ ibT("merge"), ibT("--abort") });
			if (met.empty())
				ibCoreException::Error(_("Git refused it: %s"), merged.error.IsEmpty() ? merged.output : merged.error);
			return met;
		}
		// One side took away what the other changed: there is no line to choose between, so the part is the chosen side's whole.
		std::set<ibString> parts;
		for (const ibString& path : met)
			parts.insert(path.BeforeLast(ibT('/')));
		for (const ibString& part : parts)
			TakePart(part, resolution == ibResolution::Mine ? ibT("HEAD") : ibT("@{upstream}"));
		Ask({ ibT("commit"), ibT("--no-edit") });
	}
	SettleFolders(ibPathOf(GetApplicationDirectory()));
	Ask({ ibT("add"), ibT("-A"), ibT("--"), kApplicationDirectory });
	if (!m_git.Status(kApplicationDirectory).empty())
		Ask({ ibT("commit"), ibT("--amend"), ibT("--no-edit") });
	if (Ask({ ibT("rev-parse"), ibT("HEAD") }).Strip(ibString::both) != before)
		Load({ ibT("reset"), ibT("--hard"), before });
	return {};
}

// Its own files alone where both sides have it: what stands under it are parts of their own, merged by themselves. Where one
// has taken it away, all that was under it went with it.
void ibApplicationRepository::TakePart(const ibString& part, const ibString& side)
{
	const bool both = m_git.Run({ ibT("rev-parse"), ibT("--verify"), ibT("--quiet"), ibT("HEAD:") + part }).ok
		&& m_git.Run({ ibT("rev-parse"), ibT("--verify"), ibT("--quiet"), ibT("@{upstream}:") + part }).ok;
	const ibString files = both ? ibT(":(glob)") + part + ibT("/*") : part;
	Ask({ ibT("rm"), ibT("-r"), ibT("-f"), ibT("-q"), ibT("--ignore-unmatch"), ibT("--"), files });
	m_git.Run({ ibT("checkout"), side, ibT("--"), files });   // …nothing of it there: taken away
}

void ibApplicationRepository::Checkout(const ibString& branch, bool create)
{
	if (create) {
		Ask({ ibT("checkout"), ibT("-b"), branch });   // …from where the person stands, their changes with them
		return;
	}
	if (const size_t own = GetChanges().size(); own != 0)
		ibCoreException::Error(_("Put your own changes first: %d of them are not in the repository"), static_cast<int>(own));
	const ibString before = GetBranch();
	Ask({ ibT("checkout"), branch });
	Load({ ibT("checkout"), before });
}

void ibApplicationRepository::Load(const std::vector<ibString>& undo)
{
	try {
		m_application.LoadApplicationFromFiles(GetApplicationDirectory());
		m_application.SaveDatabase();
	}
	catch (...) {
		if (!undo.empty())
			m_git.Run(undo);
		throw;
	}
}
