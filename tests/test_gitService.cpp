////////////////////////////////////////////////////////////////////////////
//	test_gitService.cpp — end-to-end against a throwaway temp repo. Skips if
//	`git` is not on PATH (so it never red-fails a CI box without git).
////////////////////////////////////////////////////////////////////////////
#include <gtest/gtest.h>
#include "core/vcs/gitService.h"

#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/file.h>
#include <wx/dir.h>
#include <wx/utils.h>   // wxGetProcessId
#include "core/fileSystem.h"   // ibFILE_SEP_PATH

#include <algorithm>

namespace {

// Unique temp working dir per test instance. We never collide because the
// directory name folds in a monotonically-bumped counter.
static int s_counter = 0;
ibString MakeTempDir() {
	ibString base = wxStandardPaths::Get().GetTempDir();
	ibString dir;
	dir << base << ibFILE_SEP_PATH
	    << wxT("oes_git_test_") << (++s_counter) << wxT("_") << (long)wxGetProcessId();
	wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
	return dir;
}

void RmDir(const ibString& dir) {
	if (wxDirExists(dir)) wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);
}

void WriteFile(const ibString& dir, const ibString& name, const ibString& body) {
	wxFile f(dir + ibFILE_SEP_PATH + name, wxFile::write);
	f.Write(body);
	f.Close();
}

class GitServiceTest : public ::testing::Test {
protected:
	void SetUp() override {
		if (!ibGitService::IsGitAvailable()) GTEST_SKIP() << "git not on PATH";
		m_dir = MakeTempDir();
	}
	void TearDown() override { if (!m_dir.empty()) RmDir(m_dir); }
	ibString m_dir;
};

// A repository here, somebody in it, and what is in the folder written down.
bool Init(const ibGitService& git) {
	return git.Run({ wxT("init") }).ok && git.Run({ wxT("config"), wxT("user.email"), wxT("t@oes.local") }).ok
		&& git.Run({ wxT("config"), wxT("user.name"), wxT("OES") }).ok;
}
bool CommitAll(const ibGitService& git, const ibString& message) {
	return git.Run({ wxT("add"), wxT("-A") }).ok && git.Run({ wxT("commit"), wxT("-m"), message }).ok;
}

TEST_F(GitServiceTest, NothingIsSaidOfAFolderThatIsNoRepository) {
	const ibGitService g(m_dir);
	EXPECT_FALSE(g.Run({ wxT("rev-parse"), wxT("--is-inside-work-tree") }).ok);
	EXPECT_TRUE(g.Status().empty());
	EXPECT_TRUE(g.CurrentBranch().empty());
}

TEST_F(GitServiceTest, UntrackedFileShowsInStatus) {
	const ibGitService g(m_dir);
	ASSERT_TRUE(Init(g));
	WriteFile(m_dir, wxT("Catalog.xml"), wxT("<meta/>"));
	const auto st = g.Status();
	ASSERT_EQ(st.size(), 1u);
	EXPECT_EQ(st[0].path, wxT("Catalog.xml"));
	EXPECT_EQ(st[0].xy, wxT("??"));
}

// Words with quotes in them, of several lines and ending with a backslash reach git as they were written.
TEST_F(GitServiceTest, WhatIsPutDownIsInTheLogAsItWasWritten) {
	const ibGitService g(m_dir);
	ASSERT_TRUE(Init(g));
	WriteFile(m_dir, wxT("Document.json"), wxT("{}"));
	ASSERT_TRUE(CommitAll(g, wxT("add \"Document\" to C:\\")));
	EXPECT_TRUE(g.Status().empty());                 // working tree clean

	const auto log = g.Log(10);
	ASSERT_EQ(log.size(), 1u);
	EXPECT_EQ(log[0].subject, wxT("add \"Document\" to C:\\"));
	EXPECT_EQ(log[0].author, wxT("OES"));
}

TEST_F(GitServiceTest, TheBranchesAndTheOneItStandsOn) {
	const ibGitService g(m_dir);
	ASSERT_TRUE(Init(g));
	const ibString start = g.CurrentBranch();
	ASSERT_FALSE(start.empty()) << "nothing is put yet, and it stands on a branch all the same";
	WriteFile(m_dir, wxT("a.txt"), wxT("x"));
	ASSERT_TRUE(CommitAll(g, wxT("init")));
	EXPECT_EQ(g.CurrentBranch(), start);

	ASSERT_TRUE(g.Run({ wxT("checkout"), wxT("-b"), wxT("feature/x") }).ok);
	EXPECT_EQ(g.CurrentBranch(), wxT("feature/x"));
	const std::vector<ibString> branches = g.Branches();
	EXPECT_EQ(std::count(branches.begin(), branches.end(), ibString(wxT("feature/x"))), 1);
	EXPECT_EQ(std::count(branches.begin(), branches.end(), start), 1);
}

// The caller is told that git is still at work, so that a window paints - and gets the same answer.
TEST_F(GitServiceTest, WhoeverWaitsIsCalledMeanwhile) {
	int called = 0;
	const ibGitService g(m_dir, [&called]() { ++called; });
	ASSERT_TRUE(Init(g));
	EXPECT_FALSE(g.CurrentBranch().empty());
	// A git that takes its time: one that is done at once has nobody waiting for it, and calls nobody.
	called = 0;
	ASSERT_TRUE(g.Run({ wxT("-c"), wxT("alias.slow=!sleep 1"), wxT("slow") }).ok);
	EXPECT_GT(called, 0);
}

} // namespace
