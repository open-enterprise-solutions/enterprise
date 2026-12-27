// What the application cluster and whoever steers it say to each other (core/server/clusterControl.h), and the config the
// cluster writes as it is asked (core/server/serverConfig.h): a base kept as it was said, taken out alone, an
// administrator, and the driver a kind of a base is opened by (backend/databaseLayer/databaseDriver.h).

#include <gtest/gtest.h>

#include "backend/backend_exception.h"
#include "backend/databaseLayer/databaseDriver.h"
#include "core/crypto/passwordHash.h"
#include "core/fileSystem.h"
#include "core/guid.h"
#include "core/serialize/dataBuilder.h"
#include "core/server/clusterControl.h"
#include "core/server/serverConfig.h"

#include <filesystem>
#include <fstream>
#include <iterator>

namespace {

// A server folder of a test's own, gone with it.
class ServerFolder {
public:
	ServerFolder() :
		m_path(std::filesystem::temp_directory_path() / ("oes_cluster_" + ibGuid(ibGuid::newGuid()).str().ToUtf8()))
	{
		std::filesystem::create_directories(m_path);
	}
	~ServerFolder()
	{
		std::error_code ignored;
		std::filesystem::remove_all(m_path, ignored);
	}

	ibString GetPath() const { return ibTextOf(m_path); }

	void Write(const char* file, const std::string& text) const
	{
		std::ofstream(m_path / file, std::ios::binary) << text;
	}
	std::string Read(const char* file) const
	{
		std::ifstream in(m_path / file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	}

private:
	std::filesystem::path m_path;
};

ibConfiguredInstance OnServer()
{
	ibConfiguredInstance base;
	base.m_name = ibT("trade");
	base.m_id = ibGuid(ibGuid::newGuid()).str();
	base.m_kind = ibT("postgresql");
	base.m_server = ibT("10.0.0.5");
	base.m_port = ibT("5433");
	base.m_database = ibT("trade$db");   // a dollar is a dollar: the file expands variables
	base.m_user = ibT("oes");
	base.m_processes = 3;
	return base;
}

} // namespace

TEST(ClusterControl, TheListIsReadAsItWasWritten)
{
	ibClusterInfo info;
	info.m_host = ibT("0.0.0.0");
	info.m_port = 7373;
	info.m_folder = ibT("C:\\oes\\server");
	info.m_kinds = { { ibT("firebird"), ibT("Firebird"), true }, { ibT("postgresql"), ibT("PostgreSQL"), false } };
	info.m_bases.push_back(OnServer());
	info.m_bases.front().m_password = ibT("enc:secret");
	ibClusterServer server;
	server.m_base = ibT("trade");
	server.m_route = 2;
	server.m_state = ibClusterState::Fallen;
	server.m_falls = 4;
	server.m_cause = ibT("the server closed the connection");
	server.m_sockets = 7;
	server.m_memory = 5LL * 1024 * 1024 * 1024;   // past 32 bits
	info.m_servers.push_back(server);
	info.m_administrators = { ibT("Ivan") };

	ibDataNode written;
	ibClusterControl::WriteInfo(written, info);
	const ibString text = ibClusterControl::WriteText(written);
	EXPECT_EQ(text.find(ibString(ibT("secret"))), ibString::npos) << "a base's password was sent back";

	ibDataNode message;
	ibClusterInfo read;
	ASSERT_TRUE(ibClusterControl::ReadText(text, message));
	ASSERT_TRUE(ibClusterControl::ReadInfo(message, read));
	EXPECT_EQ(read.m_port, 7373);
	EXPECT_EQ(read.m_folder, info.m_folder);
	ASSERT_EQ(read.m_kinds.size(), 2u);
	EXPECT_TRUE(read.m_kinds[0].m_file);
	EXPECT_EQ(read.m_kinds[1].m_name, ibString(ibT("PostgreSQL")));
	ASSERT_EQ(read.m_bases.size(), 1u);
	EXPECT_EQ(read.m_bases[0].m_database, ibString(ibT("trade$db")));
	EXPECT_EQ(read.m_bases[0].m_processes, 3u);
	ASSERT_EQ(read.m_servers.size(), 1u);
	EXPECT_EQ(read.m_servers[0].m_state, ibClusterState::Fallen);
	EXPECT_EQ(read.m_servers[0].m_memory, server.m_memory);
	EXPECT_EQ(read.m_servers[0].m_cause, server.m_cause);
	ASSERT_EQ(read.m_administrators.size(), 1u);
}

// None typed — the cluster keeps the one it has; an empty one typed — there is none any more.
TEST(ClusterControl, APasswordNotTypedIsNotAnEmptyOne)
{
	ibClusterBaseRequest request;
	request.m_base = OnServer();
	request.m_create = true;

	const auto sent = [&request]() {
		ibDataNode written, message;
		ibClusterControl::WriteBase(written, request);
		ibClusterBaseRequest read;
		if (ibClusterControl::ReadText(ibClusterControl::WriteText(written), message))
			ibClusterControl::ReadBase(message, read);
		return read;
	};
	ibClusterBaseRequest read = sent();
	EXPECT_FALSE(read.m_password.has_value());
	EXPECT_TRUE(read.m_create);
	EXPECT_EQ(read.m_base.m_server, request.m_base.m_server);

	request.m_password = ibString();
	read = sent();
	ASSERT_TRUE(read.m_password.has_value());
	EXPECT_TRUE(read.m_password->IsEmpty());
}

TEST(ClusterControl, WhatIsNoMessageIsNotRead)
{
	ibDataNode message;
	EXPECT_FALSE(ibClusterControl::ReadText(ibT("{ \"Port\": "), message));
	ibDataNode answer;
	answer.SetValue(ibClusterControl::Answer, 1);
	ibClusterInfo info;
	EXPECT_FALSE(ibClusterControl::ReadInfo(answer, info)) << "an answer was taken for the list";
}

// The cluster writes the file a person writes too: their comments and their other bases stay as they are.
TEST(ServerConfig, ABaseIsWrittenAndTakenOutAlone)
{
	const ServerFolder folder;
	folder.Write("server.conf", "; ours\nPort=7400\n\n[books]\n; the accountants'\nKind=firebird\nPath=D:\\bases\\books\n");
	const ibServerConfig config(folder.GetPath());
	ibString error;
	const ibConfiguredInstance base = OnServer();
	ASSERT_TRUE(config.WriteInstance(base, error)) << error.ToStdString();

	std::vector<ibConfiguredInstance> read = config.ReadInstances();
	ASSERT_EQ(read.size(), 2u);
	EXPECT_EQ(read[0].m_path, ibString(ibT("D:\\bases\\books")));
	EXPECT_EQ(read[1].m_name, base.m_name);
	EXPECT_EQ(read[1].m_id, base.m_id);
	EXPECT_EQ(read[1].m_database, base.m_database);
	EXPECT_EQ(read[1].m_processes, 3u);

	// Changed, what it does not say any more is not left behind.
	ibConfiguredInstance changed = base;
	changed.m_port.Clear();
	changed.m_processes = 1;
	ASSERT_TRUE(config.WriteInstance(changed, error)) << error.ToStdString();
	read = config.ReadInstances();
	ASSERT_EQ(read.size(), 2u);
	EXPECT_TRUE(read[1].m_port.IsEmpty());
	EXPECT_EQ(read[1].m_processes, 1u);

	ASSERT_TRUE(config.DeleteInstance(base.m_name, error)) << error.ToStdString();
	read = config.ReadInstances();
	ASSERT_EQ(read.size(), 1u);
	EXPECT_EQ(read[0].m_name, ibString(ibT("books")));
	const std::string text = folder.Read("server.conf");
	EXPECT_NE(text.find("; ours"), std::string::npos);
	EXPECT_NE(text.find("; the accountants'"), std::string::npos);
	EXPECT_EQ(text.find("trade"), std::string::npos) << text;
	unsigned short port = 0;
	EXPECT_TRUE(config.ReadPort(port, error));
	EXPECT_EQ(port, 7400);
}

// A base of a first config, where there was none.
TEST(ServerConfig, AFirstConfigTakesABase)
{
	const ServerFolder folder;
	const ibServerConfig config(folder.GetPath() + ibFILE_SEP_PATH + ibT("server"));
	ibString error;
	EXPECT_FALSE(config.HasConf());
	ASSERT_TRUE(config.CreateConf(error)) << error.ToStdString();
	EXPECT_TRUE(config.HasConf());
	EXPECT_TRUE(config.ReadInstances().empty());
	ASSERT_TRUE(config.WriteInstance(OnServer(), error)) << error.ToStdString();
	EXPECT_EQ(config.ReadInstances().size(), 1u);
}

// The name stands in the clients' address and heads the group: what would break either is no name.
TEST(ServerConfig, ANameThatBreaksTheAddressIsRefused)
{
	ibString error;
	ibConfiguredInstance base = OnServer();
	EXPECT_TRUE(ibServerConfig::CheckInstance(base, error)) << error.ToStdString();
	for (const ibChar* const name : { ibT(""), ibT(" trade"), ibT("tr/ade"), ibT("tr]ade"), ibT("tr?ade"), ibT("tr\"ade"), ibT("tr\nade") }) {
		base.m_name = name;
		error.Clear();
		EXPECT_FALSE(ibServerConfig::CheckInstance(base, error)) << ibString(name).ToStdString();
		EXPECT_FALSE(error.IsEmpty());
	}
	base = OnServer();
	base.m_port = ibT("70000");
	EXPECT_FALSE(ibServerConfig::CheckInstance(base, error));
	base = OnServer();
	base.m_database = ibT("trade\nUser=root");   // a line of its own would be another key
	EXPECT_FALSE(ibServerConfig::CheckInstance(base, error));
}

TEST(ServerConfig, AnAdministratorIsKeptByTheHash)
{
	const ServerFolder folder;
	const ibServerConfig config(folder.GetPath());
	ibString error;
	EXPECT_TRUE(config.ReadAdministrators().empty());
	ASSERT_TRUE(config.WriteAdministrator({ ibT("Ivan"), ibPasswordHash::Hash(ibT("word")) }, error)) << error.ToStdString();
	std::vector<ibClusterAdministrator> read = config.ReadAdministrators();
	ASSERT_EQ(read.size(), 1u);
	EXPECT_TRUE(ibPasswordHash::Verify(ibT("word"), read[0].m_password)) << "the hash's dollars were read as variables";
	EXPECT_FALSE(ibPasswordHash::Verify(ibT("other"), read[0].m_password));
	EXPECT_FALSE(config.DeleteAdministrator(ibT("Petro"), error));
	EXPECT_TRUE(config.DeleteAdministrator(ibT("Ivan"), error));
	EXPECT_TRUE(config.ReadAdministrators().empty());
	EXPECT_FALSE(config.WriteAdministrator({ ibT("a]b"), ibString() }, error));
}

// A build without a driver says which kind it does not open, instead of failing in silence.
TEST(DatabaseDriver, AKindNobodyRegisteredIsRefusedByName)
{
	try {
		ibDatabaseDriver::Get(ibT("abacus"));
		FAIL() << "a driver for a kind nobody registered";
	}
	catch (const ibBackendException& err) {
		EXPECT_NE(err.GetErrorDescription().find(ibString(ibT("abacus"))), ibString::npos) << err.GetErrorDescription().ToStdString();
	}
}
