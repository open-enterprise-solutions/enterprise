// =============================================================================
// web.conf, read by the web server and written by the studio that publishes its base (core/server/webConfig.h).
// =============================================================================

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "core/diagnostics/crashGuard.h"
#include "core/fileSystem.h"
#include "core/server/webConfig.h"

namespace {

class WebConfigTest : public ::testing::Test {
protected:

	void SetUp() override
	{
		m_path = std::filesystem::temp_directory_path() / ("oes-webconf-" + std::to_string(ibCrashGuard::CurrentPidPortable())
			+ "-" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
		std::filesystem::remove_all(m_path);
		std::filesystem::create_directories(m_path / "trade");
		m_folder = ibTextOf(m_path);
	}
	void TearDown() override
	{
		std::error_code error;
		std::filesystem::remove_all(m_path, error);
	}

	void Write(const std::string& text) const { std::ofstream(m_path / "web.conf", std::ios::binary) << text; }
	std::string Text() const
	{
		std::ifstream file(m_path / "web.conf", std::ios::binary);
		return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
	}
	ibWebConfig Read() const
	{
		ibWebConfig config;
		ibString error;
		EXPECT_TRUE(config.Read(m_folder, error)) << error.ToUtf8();
		return config;
	}
	ibWebPublication FileBase(const ibString& name) const
	{
		ibWebPublication base;
		base.m_name = name;
		base.m_kind = ibT("firebird");
		base.m_directory = ibTextOf(m_path / "trade");
		return base;
	}

	std::filesystem::path m_path;
	ibString m_folder;
};

} // namespace

TEST_F(WebConfigTest, AFolderWithNoFilePublishesNothingOnTheDefaultPort)
{
	const ibWebConfig config = Read();
	EXPECT_TRUE(config.m_publications.empty());
	EXPECT_EQ(config.m_httpPort, ibPort::Web.m_first);
	EXPECT_FALSE(config.m_httpsPort.has_value());
	EXPECT_EQ(config.m_host, ibString(ibT("127.0.0.1")));
}

TEST_F(WebConfigTest, WhatAPersonWroteIsReadAgainstTheFolder)
{
	Write("; ours\nHost=\nHttpPort=\nCertificate=tls/our.pem\nOrigins=https://a.example , https://b.example\nServiceWait=5\n"
		"[trade]\nKind=Firebird\nDirectory=trade\nDebug=true\n[remote]\nKind=server\nAddress=oes://srv:7373/Books\n");
	const ibWebConfig config = Read();
	EXPECT_TRUE(config.m_host.IsEmpty()) << "every interface";
	EXPECT_FALSE(config.m_httpPort.has_value());
	EXPECT_EQ(config.m_httpsPort, ibPort::WebSecure.m_first) << "a certificate is named, and no port";
	EXPECT_EQ(ibPathOf(config.m_certificate), m_path / "tls" / "our.pem");
	EXPECT_EQ(config.m_origins, (std::vector<ibString>{ ibT("https://a.example"), ibT("https://b.example") }));
	EXPECT_EQ(config.m_serviceWait, 5);
	EXPECT_EQ(config.m_serviceWorkers, 8);
	ASSERT_EQ(config.m_publications.size(), 2u);
	EXPECT_EQ(config.m_publications[0].m_kind, ibString(ibT("firebird")));
	EXPECT_EQ(ibPathOf(config.m_publications[0].m_directory), m_path / "trade");
	EXPECT_TRUE(config.m_publications[0].m_debug);
	EXPECT_EQ(config.m_publications[1].m_address, ibString(ibT("oes://srv:7373/Books")));
}

TEST_F(WebConfigTest, WhatIsNoPortAndWhatIsNoKindIsSaid)
{
	for (const char* const text : { "HttpPort=eighty\n", "HttpPort=70000\n", "[trade]\nKind=paper\n" }) {
		Write(text);
		ibWebConfig config;
		ibString error;
		EXPECT_FALSE(config.Read(m_folder, error)) << text;
		EXPECT_FALSE(error.IsEmpty()) << text;
	}
}

TEST_F(WebConfigTest, ABaseIsPublishedRenamedAndTakenOffAndTheRestOfTheFileStays)
{
	Write("; ours\nHost=127.0.0.1\n[remote]\n; the office's\nKind=server\nAddress=oes://srv/Books\n");
	ibString error;
	ASSERT_TRUE(Read().WritePublication(FileBase(ibT("trade")), error)) << error.ToUtf8();
	ASSERT_TRUE(Read().WriteHttpPort(8099, error)) << error.ToUtf8();
	{
		const ibWebConfig config = Read();
		EXPECT_EQ(config.m_httpPort, 8099);
		const ibWebPublication* const published = config.FindPublication(FileBase(ibT("whatever")));
		ASSERT_NE(published, nullptr) << "the same folder is the same base, whatever it is named";
		EXPECT_EQ(published->m_name, ibString(ibT("trade")));
		ibWebPublication remote;
		remote.m_kind = ibT("server");
		remote.m_address = ibT("OES://SRV/books");
		ASSERT_NE(config.FindPublication(remote), nullptr);
	}
	ASSERT_TRUE(Read().DeletePublication(ibT("trade"), error)) << error.ToUtf8();
	EXPECT_EQ(Read().FindPublication(FileBase(ibT("trade"))), nullptr);
	EXPECT_EQ(Read().m_publications.size(), 1u);
	EXPECT_NE(Text().find("; ours"), std::string::npos);
	EXPECT_NE(Text().find("; the office's"), std::string::npos);
}

TEST_F(WebConfigTest, ANameStandsInTheAddressAsItIsWritten)
{
	ibString error;
	for (const ibChar* const name : { ibT("trade"), ibT("Trade-2026"), ibT("a_b.c~d") })
		EXPECT_TRUE(ibWebConfig::CheckName(name, error)) << ibString(name).ToUtf8();
	for (const ibChar* const name : { ibT(""), ibT("a/b"), ibT("our trade"), ibT("торгівля"), ibT("a]") })
		EXPECT_FALSE(ibWebConfig::CheckName(name, error)) << ibString(name).ToUtf8();
}

// Who serves the folder is who wrote the file and lives still; the file taken away is what asks it to go.
TEST_F(WebConfigTest, TheRunFileNamesTheServerWhileItLives)
{
	const ibWebConfig config = Read();
	ibWebRun run, read;
	EXPECT_FALSE(config.ReadRunFile(read));
	run.m_pid = static_cast<long>(ibCrashGuard::CurrentPidPortable());
	run.m_url = ibT("http://127.0.0.1:8080/");
	run.m_names = { ibT("trade"), ibT("remote") };
	ASSERT_TRUE(config.WriteRunFile(run));
	ASSERT_TRUE(config.ReadRunFile(read));
	EXPECT_EQ(read.m_pid, run.m_pid);
	EXPECT_EQ(read.m_url, run.m_url);
	EXPECT_EQ(read.m_names, run.m_names);
	EXPECT_TRUE(config.RemoveRunFile());
	EXPECT_FALSE(config.HasRunFile());

	run.m_pid = 0x7FFFFFF0;   // nobody's
	ASSERT_TRUE(config.WriteRunFile(run));
	EXPECT_FALSE(config.ReadRunFile(read)) << "the one who wrote it has ended";
}
