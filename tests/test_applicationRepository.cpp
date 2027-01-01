// THE APPLICATION IN A GIT REPOSITORY - two people, each with a working copy and an application of their own, over a folder
// that becomes the repository: a put, a send, a get, the same place changed by both, the same number given twice. Skipped
// where there is no git, as test_gitService.cpp.
#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaObjectMetadata.h"
#include "core/core_exception.h"
#include "core/fileSystem.h"
#include "core/guid.h"
#include "core/vcs/applicationRepository.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {

// ONE OF THE PEOPLE: the application they edit and their copy of the repository.
struct Person : ibEditedApplication {

	Person(const ibString& folder, const wxChar* name)
		: copy(folder + ibString(ibFILE_SEP_PATH) + name, name, *this) {}

	void SaveApplicationToFiles(const ibString& directory) override { Check(app.SaveApplicationToFiles(directory)); }
	void LoadApplicationFromFiles(const ibString& directory) override { Check(app.LoadApplicationFromFiles(directory)); }
	void SaveDatabase() override { ++saved; }
	static void Check(bool done) { if (!done) ibCoreException::Error(wxT("The application was not written, or not read")); }

	ibValueMetaObject* Add(const wxChar* name) {
		ibValueMetaObject* const catalog = app.CreateMetaObject(g_metaCatalogCLSID, app.GetRootMetaObject(), /*runObject*/ false);
		app.RenameMetaObject(catalog, name);
		return catalog;
	}
	ibValueMetaObject* Find(const wxChar* name) {
		return app.FindAnyObjectByFilter<ibValueMetaObject>(ibString(name), g_metaCatalogCLSID);
	}

	ibMetaDataApplicationFile app;
	ibApplicationRepository copy;
	int saved = 0;
};

struct ApplicationRepository : ::testing::Test {

	void SetUp() override {
		if (!ibGitService::IsGitAvailable())
			GTEST_SKIP() << "git not on PATH";
		m_folder = ibTextOf(std::filesystem::temp_directory_path() / ibPathOf(ibString(wxT("oes-repository-")) + ibGuid(ibGuid::newGuid()).str()));
		std::filesystem::create_directories(ibPathOf(m_folder));
		m_address = m_folder + ibString(ibFILE_SEP_PATH) + wxT("everybody");
		// A git that has never been told who sits here, whatever this computer's own says.
		const ibString settings = m_folder + ibString(ibFILE_SEP_PATH) + wxT("gitconfig");
		std::ofstream(ibPathOf(settings)).close();
		SetVariable("GIT_CONFIG_GLOBAL", settings.ToUtf8().c_str());
		SetVariable("GIT_CONFIG_NOSYSTEM", "1");
	}
	void TearDown() override {
		for (const char* const name : { "GIT_CONFIG_GLOBAL", "GIT_CONFIG_NOSYSTEM", "GIT_TEST_ASSUME_DIFFERENT_OWNER" })
			SetVariable(name, "");
		std::error_code error;
		if (!m_folder.IsEmpty())
			std::filesystem::remove_all(ibPathOf(m_folder), error);
	}

	// A variable of this process, and so of the git it runs; empty - none.
	static void SetVariable(const char* name, const char* value) {
#ifdef _WIN32
		_putenv_s(name, value);
#else
		*value != 0 ? setenv(name, value, 1) : unsetenv(name);
#endif
	}

	// What a verb refused with - empty, when it did not.
	template <class Verb>
	static ibString Refusal(Verb&& verb) {
		try { verb(); return ibString(); }
		catch (const ibCoreException& refused) { return refused.GetErrorDescription(); }
	}

	ibString m_folder, m_address;
};

} // namespace

// A part is called as the application names it, whichever of its files has changed.
TEST_F(ApplicationRepository, APartIsNamedByAnyOfItsFiles) {
	const auto part = [](const wxChar* path) { return ibApplicationRepository::GetPartName(ibString(path)); };
	EXPECT_EQ(part(wxT("application/application.json")), ibString());
	EXPECT_EQ(part(wxT("application/NodeFolders.txt")), ibString());
	EXPECT_EQ(part(wxT("application/Catalog/Goods/node.json")), ibString(wxT("Catalog.Goods")));
	EXPECT_EQ(part(wxT("application/Catalog/Goods/NodeFolders.txt")), ibString(wxT("Catalog.Goods")));
	EXPECT_EQ(part(wxT("application/Document/Sale/ObjectModule.Module.txt")), ibString(wxT("Document.Sale.ObjectModule")));
}

TEST_F(ApplicationRepository, OnePutsAndTheOtherGets) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	anna.Add(wxT("Goods"));
	EXPECT_FALSE(anna.copy.IsConnected());
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); }), ibString());
	EXPECT_TRUE(anna.copy.IsConnected());
	EXPECT_EQ(anna.copy.GetHistory(10).size(), 1u) << "an empty repository takes the application as it is";
	EXPECT_TRUE(anna.copy.GetChanges().empty()) << "written twice, it is the same files";

	// The other connects, and has the application that stands there.
	ASSERT_EQ(Refusal([&] { boris.copy.ConnectFolder(m_address); }), ibString());
	ASSERT_NE(boris.Find(wxT("Goods")), nullptr);
	EXPECT_TRUE(boris.copy.GetChanges().empty());
	boris.Find(wxT("Goods"))->SetComment(wxT("not put"));
	EXPECT_FALSE(Refusal([&] { boris.copy.Get(); }).IsEmpty()) << "a change of one's own is put first";
	boris.Find(wxT("Goods"))->SetComment(ibString());

	anna.Add(wxT("Warehouses"));
	const std::vector<ibGitStatusEntry> changes = anna.copy.GetChanges();
	EXPECT_FALSE(changes.empty());
	ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("Warehouses are kept")); }), ibString());
	EXPECT_FALSE(Refusal([&] { anna.copy.Put(wxT("Again")); }).IsEmpty()) << "nothing has changed since";
	ASSERT_EQ(Refusal([&] { anna.copy.Send(); }), ibString());

	ASSERT_EQ(Refusal([&] { boris.copy.Get(); }), ibString());
	EXPECT_NE(boris.Find(wxT("Warehouses")), nullptr);
	EXPECT_EQ(boris.copy.GetHistory(10).front().subject, ibString(wxT("Warehouses are kept")));
	EXPECT_EQ(boris.copy.GetHistory(10).front().author, ibString(wxT("anna")));
	EXPECT_EQ(anna.saved, 2) << "what the copy holds the base holds: the connection, the put";
	EXPECT_EQ(boris.saved, 2) << "…the connection, the get";
}

// A FOLDER ON THE NETWORK IS SOMEBODY ELSE'S: whoever connected first made it, and git reads no repository of another owner unless told.
TEST_F(ApplicationRepository, AFolderAnotherPersonMadeIsReadAndWritten) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	anna.Add(wxT("Goods"));
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); }), ibString());
	SetVariable("GIT_TEST_ASSUME_DIFFERENT_OWNER", "1");
	ASSERT_EQ(Refusal([&] { boris.copy.ConnectFolder(m_address); }), ibString());
	ASSERT_NE(boris.Find(wxT("Goods")), nullptr);
	boris.Find(wxT("Goods"))->SetComment(wxT("his"));
	ASSERT_EQ(Refusal([&] { boris.copy.Put(wxT("his")); EXPECT_TRUE(boris.copy.Send()); boris.copy.Fetch(); }), ibString());
	EXPECT_EQ(boris.copy.GetHistory(10).size(), 2u);
}

// An address is a repository that is there: a folder with nothing in it is none, and is not made one behind the person's back.
TEST_F(ApplicationRepository, AnAddressIsARepositoryThatIsThere) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	anna.Add(wxT("Goods"));
	EXPECT_FALSE(Refusal([&] { anna.copy.Connect(m_address); }).IsEmpty());
	EXPECT_FALSE(anna.copy.IsConnected());
	EXPECT_FALSE(std::filesystem::exists(ibPathOf(m_address)));
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); boris.copy.Connect(m_address); }), ibString());
	EXPECT_NE(boris.Find(wxT("Goods")), nullptr);
	// The copy is an ordinary one: what somebody keeps beside the application is no change of it.
	std::ofstream(ibPathOf(m_folder + ibString(ibFILE_SEP_PATH) + wxT("boris") + ibString(ibFILE_SEP_PATH) + wxT("notes.txt"))) << "mine";
	EXPECT_TRUE(boris.copy.GetChanges().empty());
}

// Another application in the base is no change of the repository's: not one part of it is offered as deleted.
TEST_F(ApplicationRepository, AnotherApplicationIsNotPutInPlaceOfTheRepositorys) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris")), other(m_folder, wxT("other"));
	anna.Add(wxT("Goods"));
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); boris.copy.ConnectFolder(m_address); }), ibString());
	EXPECT_TRUE(boris.copy.GetChanges().empty());
	const ibString files = m_folder + ibString(ibFILE_SEP_PATH) + wxT("files");
	other.Add(wxT("Patients"));
	ASSERT_EQ(Refusal([&] { other.SaveApplicationToFiles(files); boris.LoadApplicationFromFiles(files); }), ibString());
	EXPECT_NE(Refusal([&] { boris.copy.GetChanges(); }).Find(wxT("another one")), wxNOT_FOUND);
	EXPECT_FALSE(Refusal([&] { boris.copy.Put(wxT("all of it")); }).IsEmpty());
	EXPECT_EQ(boris.copy.GetHistory(10).size(), 1u);
}

// WHAT THE OTHERS HAVE SENT IS KNOWN WHEN THE SERVER IS ASKED, and nothing of it is taken: how many puts wait, and a branch of theirs
// among those to choose from. Until then the number stood at 0 whatever they had sent, and a branch made by another was not offered.
TEST_F(ApplicationRepository, TheServerIsAskedWhatTheOthersSent) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	anna.Add(wxT("Goods"));
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); }), ibString());
	ASSERT_EQ(Refusal([&] { boris.copy.ConnectFolder(m_address); }), ibString());

	anna.Add(wxT("Warehouses"));
	ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("Warehouses are kept")); anna.copy.Send(); }), ibString());
	ASSERT_EQ(Refusal([&] { anna.copy.Checkout(wxT("prices"), true); }), ibString());
	anna.Add(wxT("Prices"));
	ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("Prices")); anna.copy.Send(); }), ibString());

	ASSERT_EQ(Refusal([&] { boris.copy.Fetch(); }), ibString());
	int ahead = -1, behind = -1;
	boris.copy.GetDistance(ahead, behind);
	EXPECT_EQ(ahead, 0);
	EXPECT_EQ(behind, 1);
	EXPECT_EQ(boris.Find(wxT("Warehouses")), nullptr) << "asked, not taken";

	const std::vector<ibString> branches = boris.copy.GetBranches();
	EXPECT_EQ(std::count(branches.begin(), branches.end(), ibString(wxT("prices"))), 1);
	EXPECT_EQ(std::count(branches.begin(), branches.end(), boris.copy.GetBranch()), 1) << "one's own is said once";
	ASSERT_EQ(Refusal([&] { boris.copy.Checkout(wxT("prices"), false); }), ibString());
	EXPECT_NE(boris.Find(wxT("Prices")), nullptr);
}

TEST_F(ApplicationRepository, WhatBothChangedIsSaid_AndNothingIsTaken) {
	Person anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	anna.Add(wxT("Goods"));
	ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(m_address); }), ibString());
	ASSERT_EQ(Refusal([&] { boris.copy.ConnectFolder(m_address); }), ibString());

	// One place, two words for it.
	anna.Find(wxT("Goods"))->SetComment(wxT("hers"));
	boris.Find(wxT("Goods"))->SetComment(wxT("his"));
	ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("hers")); anna.copy.Send(); }), ibString());
	ASSERT_EQ(Refusal([&] { boris.copy.Put(wxT("his")); }), ibString());
	EXPECT_FALSE(boris.copy.Send()) << "hers are there first";
	const std::vector<ibString> met = boris.copy.Get();
	ASSERT_EQ(met.size(), 1u);
	EXPECT_NE(met.front().Find(wxT("Goods")), wxNOT_FOUND) << met.front();
	const std::vector<ibGitLogEntry> theirs = boris.copy.GetIncoming(10);
	ASSERT_EQ(theirs.size(), 1u) << "what he has not taken, and nothing of his own";
	EXPECT_EQ(theirs.front().subject, ibString(wxT("hers")));
	EXPECT_EQ(boris.Find(wxT("Goods"))->GetComment(), ibString(wxT("his")));
	EXPECT_TRUE(boris.copy.GetChanges().empty()) << "undone whole";

	ASSERT_EQ(Refusal([&] { boris.copy.Get(ibApplicationRepository::ibResolution::Theirs); }), ibString());
	EXPECT_EQ(boris.Find(wxT("Goods"))->GetComment(), ibString(wxT("hers")));
	EXPECT_TRUE(boris.copy.Send());
	EXPECT_TRUE(boris.copy.GetIncoming(10).empty());
}

// ONE TAKES AWAY WHAT THE OTHER CHANGED: it is said, and the side chosen is the part whole.
TEST_F(ApplicationRepository, APartTakenAwayByOneAndChangedByTheOther) {
	using ibResolution = ibApplicationRepository::ibResolution;
	for (const ibResolution side : { ibResolution::Mine, ibResolution::Theirs }) {
		const wxString pass(side == ibResolution::Mine ? wxT("mine") : wxT("theirs"));
		const ibString address = m_address + ibString(pass);
		Person anna(m_folder, (pass + wxT("-anna")).wc_str()), boris(m_folder, (pass + wxT("-boris")).wc_str());
		anna.Add(wxT("Goods"));
		anna.Add(wxT("Warehouses"));
		ASSERT_EQ(Refusal([&] { anna.copy.ConnectFolder(address); boris.copy.ConnectFolder(address); }), ibString());

		anna.Find(wxT("Goods"))->MarkAsDeleted();
		boris.Find(wxT("Goods"))->SetComment(wxT("his"));
		ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("no goods")); anna.copy.Send(); boris.copy.Put(wxT("his")); }), ibString());
		EXPECT_FALSE(boris.copy.Get().empty());
		std::vector<ibString> met;
		ASSERT_EQ(Refusal([&] { met = boris.copy.Get(side); }), ibString());
		EXPECT_TRUE(met.empty());
		EXPECT_EQ(boris.Find(wxT("Goods")) != nullptr, side == ibResolution::Mine);
		EXPECT_NE(boris.Find(wxT("Warehouses")), nullptr);
		EXPECT_TRUE(boris.copy.GetChanges().empty()) << "what was taken is what the application is written as";
		EXPECT_TRUE(boris.copy.Send());
	}
}

// Each application counts its own parts, so two people who add one each give both the same number: told by name, before the
// edited application is touched.
TEST_F(ApplicationRepository, TwoPartsOfOneNumberAreRefused) {
	Person first(m_folder, wxT("first")), anna(m_folder, wxT("anna")), boris(m_folder, wxT("boris"));
	first.Add(wxT("Goods"));
	for (Person* const person : { &first, &anna, &boris })   // the first gives the application; the two take it, and count on from it alike
		ASSERT_EQ(Refusal([&] { person->copy.ConnectFolder(m_address); }), ibString());

	const ibValueMetaObject* const hers = anna.Add(wxT("Warehouses"));
	const ibValueMetaObject* const his = boris.Add(wxT("Customers"));
	ASSERT_EQ(hers->GetAppMetaId(), his->GetAppMetaId()) << "the numbers met: the test proves something";
	ASSERT_EQ(Refusal([&] { anna.copy.Put(wxT("hers")); anna.copy.Send(); boris.copy.Put(wxT("his")); }), ibString());
	const ibString refused = Refusal([&] { boris.copy.Get(); });
	EXPECT_NE(refused.Find(wxT("Warehouses")), wxNOT_FOUND) << refused;
	EXPECT_NE(refused.Find(wxT("Customers")), wxNOT_FOUND) << refused;
	EXPECT_NE(boris.Find(wxT("Customers")), nullptr);
	EXPECT_EQ(boris.Find(wxT("Warehouses")), nullptr);
}
