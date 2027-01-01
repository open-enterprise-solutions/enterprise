#ifndef __APPLICATION_REPOSITORY_H__
#define __APPLICATION_REPOSITORY_H__

/////////////////////////////////////////////////////////////////////////////
// THE APPLICATION IN A GIT REPOSITORY — how several people develop one: each
// in a base of their own, each puts their changes into the repository and
// takes the others' out of it.
//
// The working copy and git are THE DEVELOPER'S - on the computer the studio runs on, as their access to the repository is: a key, a
// stored login, a window git asks them in. The server hands the edited application over as files and takes it back so
// (ibEditedApplication); in the copy it lies as a directory, one file a part (ibFileProvider, docs/public/application-files.md), and git
// does the rest — history, branches, the merge of two people's work, whatever host the repository is on. Nothing is captured or
// locked: two edits of different parts meet by themselves, two of one place are said, and the person takes one side.
//
// ⚠ WHAT IS KEPT IS THE EDITED APPLICATION, not the one the base runs: a put
// writes what the studio shows, a get replaces it, and what the base runs is
// not touched until the person updates it. ⭐ And what the copy holds is SAVED in
// the base with the same verb: a studio closed after a get without saving came
// back with the application before it, and the others' parts stood among the
// person's changes as deleted - one press from being so (2027-01-01).
//
// Every verb does what it says or RAISES, in git's own words; what a person is asked next - to take the others' first, whose side
// to keep - is an answer.
/////////////////////////////////////////////////////////////////////////////

#include "core/vcs/gitService.h"

// THE EDITED APPLICATION, AS A REPOSITORY NEEDS IT — written into a directory as files, read out of one in place of what is edited, kept
// in its base. Each does it or raises; where the person has been told of it already, the refusal says so (IsErrorHandled).
class ibEditedApplication {
public:

	virtual ~ibEditedApplication() = default;

	virtual void SaveApplicationToFiles(const ibString& directory) = 0;
	virtual void LoadApplicationFromFiles(const ibString& directory) = 0;
	virtual void SaveDatabase() = 0;
};

class CORE_API ibApplicationRepository {
public:

	// WHOSE WORK WINS where both sides changed one place — asked only after a get that said there is such a place.
	enum class ibResolution : int {
		Refuse = 0,   // neither: the get is undone, and the files are answered
		Mine,
		Theirs,
	};

	// `directory` — the working copy; `author` — whose name the puts bear where git knows none of this person; `waiting` — called while
	// git works (ibGitService).
	ibApplicationRepository(const ibString& directory, const ibString& author, ibEditedApplication& application,
		const std::function<void()>& waiting = {});

	bool IsConnected() const;
	// Where the repository is — a password or a token in it left out: it is shown.
	ibString GetAddress() const;
	ibString GetBranch() const { return m_git.CurrentBranch(); }
	// The person's branches, and the others' as the server had them when it was last asked.
	std::vector<ibString> GetBranches() const;
	std::vector<ibGitLogEntry> GetHistory(int count) const { return m_git.Log(count); }
	// …and of the others' alone, those this person has not taken - as the server had them when it was last asked.
	std::vector<ibGitLogEntry> GetIncoming(int count) const { return m_git.Log(count, ibT("HEAD..@{upstream}")); }
	// How many of this person's puts have not been sent, and how many of the others' have not been taken - as the server had them
	// when it was last asked.
	void GetDistance(int& ahead, int& behind) const;
	// …the server asked: what the others have sent is known, and nothing of it is taken.
	void Fetch();

	// WHAT IS CHANGED IN THE EDITED APPLICATION since the last put: written into the working copy and asked of git. A part
	// a line — `Catalog.Goods`, the file it lies in; and what is changed in one of them, as a difference of its text.
	std::vector<ibGitStatusEntry> GetChanges() const;
	ibString GetDifference(const ibString& path) const;

	// A REPOSITORY CONNECTED, by its address. An empty one takes the edited application as its first put; the application of one that holds
	// it is read in place of the edited one - `replace` asked first: no, and nothing is connected.
	void Connect(const ibString& address, const std::function<bool()>& replace = nullptr);
	// …a folder everybody sees: with nothing in it, it becomes the repository - several people on one network need no host.
	void ConnectFolder(const ibString& folder, const std::function<bool()>& replace = nullptr);
	void Disconnect();

	void Put(const ibString& message);
	// False - the others have put something since, and it is to be taken first.
	bool Send();
	// The files both sides changed in one place, when nothing was taken because of them; none - it is taken.
	std::vector<ibString> Get(ibResolution resolution = ibResolution::Refuse);
	void Checkout(const ibString& branch, bool create);

	// The part a file of GetChanges is of: a node's, a text's with its name - `Catalog.Goods.ObjectModule`. Empty - the application's own.
	static ibString GetPartName(const ibString& path);

private:

	// Refused where there is nothing to connect with, or one is connected already; and connected - `settings` the copy's own from its first
	// run of git (clone's options).
	void CheckConnect(const ibString& address) const;
	void Clone(const ibString& address, const std::vector<ibString>& settings, const std::function<bool()>& replace);
	// The application's own directory in the working copy — the rest of a repository is not touched.
	ibString GetApplicationDirectory() const;
	// A part both sides met in, as one of them has it: `side` - git's name of it.
	void TakePart(const ibString& part, const ibString& side);
	// The working copy's application read into the edited one; refused, `undo` — git's words — puts the working copy back.
	void Load(const std::vector<ibString>& undo = {});
	// What git answered; raised when it refused.
	ibString Ask(const std::vector<ibString>& args) const;

	ibGitService          m_git;
	ibString              m_author;
	ibEditedApplication&  m_application;
	std::function<void()> m_waiting;
};

#endif // !__APPLICATION_REPOSITORY_H__
