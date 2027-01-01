// A thin client's session outlives a dropped connection (docs/public/client-protocol.md).
//
// Cases against a file base, through the door a POST uses (ibClientHost::Call of the JSON-RPC text — a socket's packet
// goes to the same call), and the held events of a call as the server reads them. The communicator's own side — its ids
// across a dropped socket, its channels, what it holds for the next call — is tests/test_communicator.cpp.

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "backend/compiler/byteCode.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaObjectMetadata.h"

#include <wx/filename.h>
#include <wx/init.h>
#include <wx/log.h>      // wxLogStderr — a warning must not become a modal box and hang a headless run

#include "backend/appData.h"
#include "backend/appHost.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseLayer.h"
#include "backend/rpc/rpcMessage.h"     // ibRpcParseRequest — a call as the server's port reads it
#include "core/crypto/passwordHash.h"
#ifdef OES_USE_FIREBIRD
#include "backend/databaseLayer/firebird/firebirdDatabaseLayer.h"
#endif
#include "backend/session/sessionRegistry.h"
#include "backend/served/servedAddressRegistry.h"   // the browser's assistant at its web address
#include "core/build.h"               // GetPlatformVersion — the build a connect compares
#include "core/crypto/sessionToken.h"
#include "core/core_exception.h"

#include "frmserver/client/clientHost.h"

#include "protocol/protocolNode.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibSchema::ibTypes

namespace {

// Left out, Resume is 120, which is too long for a test. 0 is off. The host reads backend.conf once, before any base
// is opened, and the working directory's wins over the one beside the program, where the build puts its template.
// So the process works in a folder of this test's own with that line in it, and the locale the shipped one names; both
// go when the process does.
struct ResumeFile {
	std::filesystem::path previous;
	std::filesystem::path folder;
	ResumeFile()
	{
		std::error_code error;
		previous = std::filesystem::current_path(error);
		folder = std::filesystem::temp_directory_path(error) /
			("oes-failover-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		std::filesystem::create_directories(folder, error);
		std::ofstream(folder / "backend.conf") << "Locale=en\nResume=2\n";   // English as shipped: a test reads its sentences
		std::filesystem::current_path(folder, error);
	}
	~ResumeFile()
	{
		std::error_code error;
		std::filesystem::current_path(previous, error);
		std::filesystem::remove_all(folder, error);
	}
};

ResumeFile g_resumeFile;

struct Rpc {
	bool           ok = false;
	ibProtocolNode result;
	long long      code = 0;
	ibString       message;
};

Rpc ReadRpc(const ibString& text)
{
	Rpc rpc;
	ibProtocolNode root;
	if (!ibProtocolNode::Read(text, root)) {
		rpc.message = text;
		return rpc;
	}
	const ibProtocolNode failed = root.FindChild(ibProtocol::ibRpc::Error);
	if (failed.IsNode()) {
		rpc.code = failed.GetInt(ibProtocol::ibRpc::Code);
		rpc.message = failed.GetString(ibProtocol::ibRpc::Message);
		return rpc;
	}
	rpc.result = root.FindChild(ibProtocol::ibRpc::Result);
	rpc.ok = rpc.result.IsNode();
	if (!rpc.ok)
		rpc.message = text;
	return rpc;
}

ibString Request(long long id, const char* method, const ibProtocolNode& params)
{
	ibProtocolNode request;
	request.SetValue(ibProtocol::ibRpc::Version, "2.0")
		.SetValue(ibProtocol::ibRpc::Id, id)
		.SetValue(ibProtocol::ibRpc::Method, method)
		.SetValue(ibProtocol::ibRpc::Params, params);
	return request.Write();
}

ibString TokenHashOf(const ibString& token)
{
	unsigned char raw[ibSessionToken::kBytes];
	if (!ibSessionToken::ParseHex(token, raw))
		return ibString();
	return ibSessionToken::HashHex(raw, ibSessionToken::kBytes);
}

ibString StoredHash(const ibString& sessionId)
{
	ibConnectionScope scope = ibConnectionPool::GetFreeConnection();
	if (!scope)
		return ibString();
	ibStatementGuard statement(scope.shared(), scope->PrepareStatement(wxT("SELECT tokenHash FROM sys_session WHERE session = ?")));
	if (!statement)
		return ibString();
	statement->SetParamString(1, sessionId);
	ibResultSetGuard rows(scope.shared(), statement->RunQueryWithResults());
	if (!rows.get() || !rows->Next())
		return ibString();
	return rows->GetResultString(1);
}

bool SessionRowExists(const ibString& sessionId)
{
	ibConnectionScope scope = ibConnectionPool::GetFreeConnection();
	if (!scope)
		return false;
	ibStatementGuard statement(scope.shared(), scope->PrepareStatement(wxT("SELECT session FROM sys_session WHERE session = ?")));
	if (!statement)
		return false;
	statement->SetParamString(1, sessionId);
	ibResultSetGuard rows(scope.shared(), statement->RunQueryWithResults());
	return rows.get() && rows->Next();
}

struct Base {
	wxInitializer                          wx;
	ibString                               dir;
	ibString                               reason;
	bool                                   failed = false;   // the client is here and the base still did not open
	ibApplicationInstance*                 app = nullptr;
	std::unique_ptr<ibClientHost>          host;

	void Open()
	{
		if (!wx.IsOk()) {
			reason = wxT("wxBase init failed");
			return;
		}
		// As a headless runtime test: no modal log.
		if (wxLog::GetActiveTarget() != nullptr)
			delete wxLog::SetActiveTarget(new wxLogStderr());

		dir = wxFileName::CreateTempFileName(wxT("oes-failover"));
		wxRemoveFile(dir);
		if (!wxFileName::Mkdir(dir)) {
			failed = true;
			reason = wxT("the base directory was not made");
			return;
		}

		ibFileInstanceRequest request;
		request.m_name = wxT("failover");
		request.m_directory = dir;
		request.m_create = true;
		try {
			app = ibApplicationInstance::CreateAppDataEnv(request);
		}
		catch (const ibCoreException& err) {
			reason = err.GetErrorDescription();
		}
		if (app == nullptr) {
			// No client on this machine is a skip, the way the other Firebird tests skip. A client that
			// loaded and still did not open the base is a failure.
			bool client = false;
#ifdef OES_USE_FIREBIRD
			client = ibDatabaseLayerFirebird::IsAvailable();
#endif
			if (client) {
				failed = true;
				if (reason.IsEmpty())
					reason = wxT("the base did not open");
			}
			else
				reason = wxT("no Firebird client on this machine");
			return;
		}
		host = std::make_unique<ibClientHost>(app);
		if (ibApplicationHost::Get() == nullptr || ibApplicationHost::Get()->GetResumeSeconds() != 2u) {
			failed = true;
			reason = wxT("Resume was not 2 — backend.conf was not the one this test wrote");
		}
	}

	void Close()
	{
		host.reset();
		if (app != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		app = nullptr;
		if (!dir.IsEmpty())
			std::filesystem::remove_all(std::string(dir.utf8_str()));
	}

	Rpc Call(const ibString& text, const void* connection)
	{
		return ReadRpc(host->Call(text, connection, wxT("test")));
	}

	// A PASSWORD LOGIN AS A CLIENT MAKES ONE (protocol 11): connect on the connection — the login's Mode goes there — then
	// the login, naming the Client connect made, under the same id. A refused connect is the answer.
	Rpc LogIn(long long id, const ibProtocolNode& params, const void* connection)
	{
		ibProtocolNode connect;
		connect.SetValue(ibProtocol::ibLogin::Mode, params.GetInt(ibProtocol::ibLogin::Mode,
			static_cast<int>(ibProtocol::ibLogin::ibMode::Workspace)))
			.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);
		const Rpc connected = Call(Request(id, "connect", connect), connection);
		if (!connected.ok)
			return connected;
		ibProtocolNode login = params.Clone();
		login.SetValue(ibProtocol::ibLogin::Client, connected.result.GetString(ibProtocol::ibLogin::Client));
		return Call(Request(id, "login", login), connection);
	}
};

Base* g_base = nullptr;

ibProtocolNode PasswordLogin(bool resume = true)
{
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::User, ibString())
		.SetValue(ibProtocol::ibLogin::Password, ibString())
		.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);
	if (resume)
		params.AddItem(ibProtocol::ibLogin::Features, ibProtocol::ibLogin::FeatureResume);
	return params;
}

// A request to a web address as the web server hands it on (protocol `serve`): the entry, the method, the headers.
ibDataNode ServeCall(const ibGuid& entry, const char* method, const std::vector<std::pair<std::string, std::string>>& headers,
	const std::string& body)
{
	ibDataNode params;
	params.SetValue(ibProtocol::ibServed::Address, entry.str());
	params.SetValue(ibProtocol::ibServed::Prefix, ibString(wxT("/failover/mcp")));
	const std::string path = "/failover/mcp";
	params.SetValue(ibProtocol::ibServed::Method, ibMemoryBuffer(method, std::strlen(method)));
	params.SetValue(ibProtocol::ibServed::Path, ibMemoryBuffer(path.data(), path.size()));
	std::vector<ibDataValue> items;
	for (const auto& header : headers) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue(ibProtocol::ibServed::Name, ibMemoryBuffer(header.first.data(), header.first.size()));
		item->SetValue(ibProtocol::ibServed::Value, ibMemoryBuffer(header.second.data(), header.second.size()));
		items.push_back(ibDataValue::Child(item));
	}
	params.AddField(ibProtocol::ibServed::Headers, ibDataValue::Array(std::move(items)));
	params.SetValue(ibProtocol::ibServed::Body, ibMemoryBuffer(body.data(), body.size()));
	return params;
}

bool ListsResume(const ibProtocolNode& result)
{
	for (const ibProtocolNode& feature : result.GetList(ibProtocol::ibLogin::Features)) {
		if (feature.AsString() == ibProtocol::ibLogin::FeatureResume)
			return true;
	}
	return false;
}

} // namespace

class SessionFailover : public ::testing::Test {
protected:
	static void SetUpTestSuite()
	{
		g_base = new Base;
		g_base->Open();
	}
	static void TearDownTestSuite()
	{
		if (g_base == nullptr)
			return;
		g_base->Close();
		delete g_base;
		g_base = nullptr;
	}
	void SetUp() override
	{
		if (g_base == nullptr)
			GTEST_FAIL() << "the base was not started";
		if (g_base->failed)
			GTEST_FAIL() << g_base->reason;
		if (g_base->host == nullptr)
			GTEST_SKIP() << g_base->reason;
	}
};

TEST_F(SessionFailover, DropAndReturnByToken)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(1, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const ibString token = login.result.GetString(ibProtocol::ibLogin::Token);
	const long long frame = login.result.GetInt(ibProtocol::ibFrame::Frame);
	ASSERT_FALSE(client.IsEmpty());
	ASSERT_FALSE(token.IsEmpty());
	ASSERT_NE(frame, 0);
	ASSERT_TRUE(login.result.Has(ibProtocol::ibFrame::Frame));

	const ibString hash = TokenHashOf(token);
	ASSERT_FALSE(hash.IsEmpty());
	EXPECT_NE(hash, token);
	EXPECT_EQ(StoredHash(client), hash);

	g_base->host->Disconnect(&connection);

	ibProtocolNode frameParams;
	frameParams.SetValue(ibProtocol::ibLogin::Client, client);
	const Rpc refused = g_base->Call(Request(2, "frame", frameParams), &connection);
	EXPECT_FALSE(refused.ok);
	EXPECT_EQ(refused.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));

	int returned = 0;
	ibProtocolNode tokenParams;
	tokenParams.SetValue(ibProtocol::ibLogin::Token, token).SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);
	const Rpc again = g_base->Call(Request(3, "login", tokenParams), &returned);
	ASSERT_TRUE(again.ok) << again.message;
	EXPECT_EQ(again.result.GetString(ibProtocol::ibLogin::Client), client);
	EXPECT_FALSE(again.result.Has(ibProtocol::ibFrame::Frame));
	EXPECT_FALSE(again.result.Has(ibProtocol::ibFrame::Patch));
	EXPECT_TRUE(again.result.GetString(ibProtocol::ibLogin::Token).IsEmpty());

	ibProtocolNode since;
	since.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibLogin::Since, frame);
	const Rpc patched = g_base->Call(Request(4, "frame", since), &returned);
	ASSERT_TRUE(patched.ok) << patched.message;
	EXPECT_TRUE(patched.result.FindChild(ibProtocol::ibFrame::Patch).IsNode());
	EXPECT_EQ(patched.result.GetInt(ibProtocol::ibLogin::Since), frame);
	EXPECT_FALSE(patched.result.Has(ibProtocol::ibFrame::Title));
	EXPECT_EQ(patched.result.GetInt(ibProtocol::ibFrame::Frame), frame + 1);
}

// AN APPLICATION IS SEEN BY ITS OWN PICTURE FROM THE FIRST ANSWER, before anybody is let in: the splash is up exactly then. The
// studio is the platform's window and is told of none. (Asked of the session, which has no application yet, nothing was ever sent.)
TEST_F(SessionFailover, TheApplicationsLogoComesBeforeTheLogin)
{
	ibValueMetaObjectApplication* const root = ibApplicationInstance::GetActiveMetaData(g_base->app)->GetRootMetaObject();
	auto* const logo = dynamic_cast<ibPropertyExternalPicture*>(root->GetProperty(wxT("Logo")));
	ASSERT_NE(logo, nullptr);
	struct Restore {
		ibPropertyExternalPicture* logo;
		~Restore() { logo->SetValue(ibExternalPictureDescription()); }
	} restore{ logo };

	int connection = 0;
	// The size of the picture that came; none of it - none came.
	const auto connect = [&connection](long long id, ibProtocol::ibLogin::ibMode mode) {
		ibProtocolNode params;
		params.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version).SetValue(ibProtocol::ibLogin::Mode, static_cast<int>(mode));
		const Rpc made = g_base->Call(Request(id, "connect", params), &connection);
		EXPECT_TRUE(made.ok) << made.message;
		g_base->host->Disconnect(&connection);   // …nobody logs in by it: a studio left connected keeps the next one out
		const std::optional<ibDataValue> came = made.result.GetBody()->FindField(ibProtocol::ibLogin::Logo);
		return came ? ibPicture(came->AsBinary()).GetSize() : ibSize(0, 0);
	};
	EXPECT_EQ(connect(220, ibProtocol::ibLogin::ibMode::Workspace), ibSize(0, 0)) << "none of its own - the platform's stays";

	ibExternalPictureDescription picture;
	picture.m_img_name = "logo.svg";
	picture.m_img_buffer = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"40\" height=\"20\"><rect width=\"40\" height=\"20\" fill=\"#0a0\"/></svg>";
	picture.m_width = 40;
	picture.m_height = 20;
	logo->SetValue(picture);
	EXPECT_EQ(connect(221, ibProtocol::ibLogin::ibMode::Workspace), ibSize(40, 20)) << "as it was drawn, not a menu's 16 by 16";
	EXPECT_EQ(connect(222, ibProtocol::ibLogin::ibMode::Studio), ibSize(0, 0));
}

// ⭐ CONNECTED, THEN LET IN ONCE (protocol 11): connect makes the client and its session, anonymous, with the names the
// login window offers; nothing but its login is answered for it. A refused login ends it — the ticket burnt — and a client
// let in is not logged into again.
TEST_F(SessionFailover, AConnectedClientIsLetInOnce)
{
	int connection = 0;
	const auto connect = [&connection](long long id) {
		ibProtocolNode params;
		params.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);
		const Rpc made = g_base->Call(Request(id, "connect", params), &connection);
		EXPECT_TRUE(made.ok) << made.message;
		EXPECT_TRUE(made.result.Has(ibProtocol::ibLogin::Users));
		EXPECT_TRUE(made.result.Has(ibProtocol::ibLogin::Locale));
		return made.result.GetString(ibProtocol::ibLogin::Client);
	};
	const auto naming = [](const ibString& client, ibProtocolNode params) {
		params.SetValue(ibProtocol::ibLogin::Client, client);
		return params;
	};

	// Anonymous: its row is there, and nothing but its login is answered.
	const ibString client = connect(200);
	ASSERT_FALSE(client.IsEmpty());
	EXPECT_TRUE(SessionRowExists(client));
	const Rpc frame = g_base->Call(Request(201, "frame", naming(client, ibProtocolNode())), &connection);
	EXPECT_FALSE(frame.ok);
	EXPECT_EQ(frame.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));

	// A refused login ends it, its row with it; named again, it is no client.
	ibProtocolNode stranger;
	stranger.SetValue(ibProtocol::ibLogin::User, ibString(wxT("stranger")))
		.SetValue(ibProtocol::ibLogin::Password, ibString(wxT("wrong")));
	const Rpc refused = g_base->Call(Request(202, "login", naming(client, stranger)), &connection);
	EXPECT_EQ(refused.code, static_cast<long long>(ibProtocol::ibRefusal::LoginRefused));
	EXPECT_FALSE(SessionRowExists(client));
	const Rpc burnt = g_base->Call(Request(203, "login", naming(client, PasswordLogin())), &connection);
	EXPECT_EQ(burnt.code, static_cast<long long>(ibProtocol::ibRefusal::Failed));

	// Connected anew and let in; logged into again, it is refused and goes on as it was.
	const ibString again = connect(204);
	const Rpc login = g_base->Call(Request(205, "login", naming(again, PasswordLogin())), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const Rpc twice = g_base->Call(Request(206, "login", naming(again, PasswordLogin())), &connection);
	EXPECT_EQ(twice.code, static_cast<long long>(ibProtocol::ibRefusal::Failed));
	EXPECT_TRUE(g_base->Call(Request(207, "frame", naming(again, ibProtocolNode())), &connection).ok);

	g_base->host->Disconnect(&connection);
}

// ⭐ A PERSON'S LOGIN HAS THREE ANSWERS — let in; 401, the name or the password, the one that asks the person again; and
// Failed in words for whatever else kept them out. A client of another platform build is refused at connect, both
// versions said; a client below 11 logs in without connect and is refused so; a client gone is the same road. They were
// 400, 410, and 401 before that, and a client of another build asked for a password forever (2026-12-14).
TEST_F(SessionFailover, AClientOfAnotherBuildIsNotAskedForAPassword)
{
	int connection = 0;
	ibProtocolNode stranger;
	stranger.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version)
		.SetValue(ibProtocol::ibLogin::Platform, ibString(wxT("0.0.0.1")));
	const Rpc otherBuild = g_base->Call(Request(299, "connect", stranger), &connection);
	EXPECT_FALSE(otherBuild.ok);
	EXPECT_EQ(otherBuild.code, static_cast<long long>(ibProtocol::ibRefusal::Failed));
	EXPECT_NE(otherBuild.message.Find(wxT("0.0.0.1")), wxNOT_FOUND) << otherBuild.message.ToStdString();
	EXPECT_NE(otherBuild.message.Find(GetPlatformVersion()), wxNOT_FOUND) << otherBuild.message.ToStdString();

	// The same build connects, and is told the server's, which it compares the same.
	ibProtocolNode same;
	same.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version)
		.SetValue(ibProtocol::ibLogin::Platform, GetPlatformVersion());
	const Rpc connected = g_base->Call(Request(300, "connect", same), &connection);
	ASSERT_TRUE(connected.ok) << connected.message;
	EXPECT_EQ(connected.result.GetString(ibProtocol::ibLogin::Platform), GetPlatformVersion());

	ibProtocolNode older;
	older.SetValue(ibProtocol::ibLogin::User, ibString())
		.SetValue(ibProtocol::ibLogin::Password, ibString())
		.SetValue(ibProtocol::ibLogin::Protocol, 10);
	const Rpc refused = g_base->Call(Request(301, "login", older), &connection);
	EXPECT_FALSE(refused.ok);
	EXPECT_EQ(refused.code, static_cast<long long>(ibProtocol::ibRefusal::Failed));
	EXPECT_NE(refused.message.Find(wxT("10")), wxNOT_FOUND) << refused.message.ToStdString();

	ibProtocolNode gone = PasswordLogin();
	gone.SetValue(ibProtocol::ibLogin::Client, ibString(wxT("no-such-client")));
	const Rpc noClient = g_base->Call(Request(302, "login", gone), &connection);
	EXPECT_EQ(noClient.code, static_cast<long long>(ibProtocol::ibRefusal::Failed));

	g_base->host->Disconnect(&connection);
}

TEST_F(SessionFailover, ABaseWithNoUsersGivesTheAssistantItsChannel)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(1, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;

	// Open access: nobody to keep out, so the assistant's right, closed by default, is open here.
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, login.result.GetString(ibProtocol::ibLogin::Client))
		.SetValue(ibProtocol::ibMcp::Command, static_cast<int>(ibProtocol::ibMcp::ibCommand::Channel));
	const Rpc channel = g_base->Call(Request(2, "mcp", params), &connection);
	EXPECT_TRUE(channel.ok) << channel.message;

	g_base->host->Disconnect(&connection);
}

TEST_F(SessionFailover, APersonWhoseRolesDoNotGiveTheAssistantHasNoChannel)
{
	const ibString password = wxT("right-secret");

	// A user with no role, gone again with the test: the other cases log into a base with no users.
	struct OneUser {
		ibGuid guid = ibNewUniqueGuid;
		~OneUser()
		{
			ibApplicationInstanceScope working(g_base->app);
			ibUserInfo::Delete(guid);
		}
	} user;
	{
		ibApplicationInstanceScope working(g_base->app);
		ibUserInfo info;
		info.m_strUserGuid = user.guid;
		info.m_strUserName = wxT("clerk");
		info.m_strUserFullName = wxT("Clerk");
		info.m_strUserPassword = ibPasswordHash::Hash(password);
		ASSERT_TRUE(ibUserInfo::Save(info));
	}

	int connection = 0;
	ibProtocolNode credentials = PasswordLogin();
	credentials.SetValue(ibProtocol::ibLogin::User, ibString(wxT("clerk")))
		.SetValue(ibProtocol::ibLogin::Password, password);
	const Rpc login = g_base->LogIn(1, credentials, &connection);
	ASSERT_TRUE(login.ok) << login.message;

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, login.result.GetString(ibProtocol::ibLogin::Client))
		.SetValue(ibProtocol::ibMcp::Command, static_cast<int>(ibProtocol::ibMcp::ibCommand::Channel));
	const Rpc refused = g_base->Call(Request(2, "mcp", params), &connection);
	EXPECT_FALSE(refused.ok);
	EXPECT_EQ(refused.code, static_cast<long long>(ibProtocol::ibRefusal::NoRight));

	g_base->host->Disconnect(&connection);
}

// A VIEW'S READS BESIDE THE CLIENT'S CALLS (protocol 9) — a connection bound by the key the client's own asks for reads as
// that one does; a stranger's does not, and the key is not given to it. Gone, it reads no more; the client stays.
TEST_F(SessionFailover, AViewsReadsHaveAConnectionOfTheirOwn)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(1, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);

	// A read of a control no form has — let in, it is answered that there is nothing there.
	ibProtocolNode read;
	read.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibFetch::Control, 999999);
	const auto code = [](const Rpc& rpc) { return static_cast<ibProtocol::ibRefusal>(rpc.code); };

	int channel = 0;
	EXPECT_EQ(code(g_base->Call(Request(2, "fetch", read), &channel)), ibProtocol::ibRefusal::NoSession);

	ibProtocolNode ask;
	ask.SetValue(ibProtocol::ibLogin::Client, client)
		.SetValue(ibProtocol::ibFetch::Command, static_cast<int>(ibProtocol::ibFetch::ibCommand::Channel));
	EXPECT_EQ(code(g_base->Call(Request(3, "fetch", ask), &channel)), ibProtocol::ibRefusal::NoSession);
	const Rpc key = g_base->Call(Request(4, "fetch", ask), &connection);
	ASSERT_TRUE(key.ok) << key.message;

	ibProtocolNode bind;
	bind.SetValue(ibProtocol::ibLogin::Client, client)
		.SetValue(ibProtocol::ibFetch::Command, static_cast<int>(ibProtocol::ibFetch::ibCommand::Listen))
		.SetValue(ibProtocol::ibFetch::Channel, key.result.GetString(ibProtocol::ibFetch::Channel));
	const Rpc bound = g_base->Call(Request(5, "fetch", bind), &channel);
	ASSERT_TRUE(bound.ok) << bound.message;
	EXPECT_TRUE(g_base->host->Connected(&channel));

	EXPECT_EQ(code(g_base->Call(Request(6, "fetch", read), &channel)), ibProtocol::ibRefusal::NotFound);
	EXPECT_EQ(code(g_base->Call(Request(7, "fetch", read), &connection)), ibProtocol::ibRefusal::NotFound);

	g_base->host->Disconnect(&channel);
	EXPECT_EQ(code(g_base->Call(Request(8, "fetch", read), &channel)), ibProtocol::ibRefusal::NoSession);
	EXPECT_EQ(code(g_base->Call(Request(9, "fetch", read), &connection)), ibProtocol::ibRefusal::NotFound);

	g_base->host->Disconnect(&connection);
}

// THE BROWSER'S ASSISTANT — no port of its own: the session registers a web address (mcp Register) and is answered there
// (protocol `serve`, the kind MCP) to a request presenting its token, and from no other site; taken off, nothing answers.
TEST_F(SessionFailover, TheBrowsersAssistantIsAnsweredAtItsWebAddress)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(1, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const auto mcp = [&client](ibProtocol::ibMcp::ibCommand command, const void* on, ibDataNode& result) {
		ibDataNode params;
		params.SetValue(ibProtocol::ibLogin::Client, client);
		params.SetValue(ibProtocol::ibMcp::Command, static_cast<std::int32_t>(command));
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		return g_base->host->Call(ibProtocol::ibMethod::Mcp, params, result, refusal, error, on) ? ibProtocol::ibRefusal::None : refusal;
	};

	// Whether the person's server runs, as the assistant access page asks it (schema McpServer, Running).
	long long asked = 10;
	const auto running = [&client, &connection, &asked]() {
		ibProtocolNode params;
		params.SetValue(ibProtocol::ibLogin::Client, client)
			.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::McpServer));
		const Rpc shown = g_base->Call(Request(++asked, "schema", params), &connection);
		EXPECT_TRUE(shown.ok) << shown.message;
		return shown.result.GetBool(ibProtocol::ibSchema::ibMcpServer::Running);
	};
	EXPECT_FALSE(running());

	// The Client id is no bearer: another connection registers nothing for it.
	int stranger = 0;
	ibDataNode none;
	EXPECT_EQ(mcp(ibProtocol::ibMcp::ibCommand::Register, &stranger, none), ibProtocol::ibRefusal::NoSession);

	// Nothing given — the path and the token drawn, and the session's entry among the base's addresses.
	ibDataNode registered;
	ASSERT_EQ(mcp(ibProtocol::ibMcp::ibCommand::Register, &connection, registered), ibProtocol::ibRefusal::None);
	const ibString path = registered.GetValue<ibString>(ibProtocol::ibMcp::Path);
	const std::string token(registered.GetValue<ibString>(ibProtocol::ibMcp::Token).ToUtf8());
	EXPECT_TRUE(path.StartsWith(ibT("mcp/"))) << path.ToStdString();
	EXPECT_EQ(token.size(), 2 * ibSessionToken::kBytes);
	EXPECT_TRUE(running()) << "the address raises the person's server, as the client's port does";
	ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry(g_base->app);
	ASSERT_NE(registry, nullptr);
	ibGuid entry;
	for (const ibServedAddress& address : registry->GetServedAddressArray()) {
		if (address.m_path == path) {
			EXPECT_EQ(address.m_kind, ibString(ibT("MCP")));
			EXPECT_FALSE(address.IsKept());
			entry = address.m_id;
		}
	}
	ASSERT_TRUE(entry.isValid());

	const auto serve = [&entry](const char* method, const std::vector<std::pair<std::string, std::string>>& headers) {
		ibDataNode result;
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		EXPECT_TRUE(g_base->host->Call(ibProtocol::ibMethod::Serve, ServeCall(entry, method, headers,
			R"({"jsonrpc":"2.0","id":1,"method":"ping"})"), result, refusal, error)) << error.ToStdString();
		const ibMemoryBuffer body = result.GetValue<ibMemoryBuffer>(ibProtocol::ibServed::Body);
		return std::make_pair(result.GetValue<std::int32_t>(ibProtocol::ibServed::Status),
			std::string(static_cast<const char*>(body.GetData()), body.GetDataLen()));
	};
	const std::pair<std::string, std::string> bearer{ "authorization", "Bearer " + token };

	const auto answered = serve(ibHttp::Post,{ bearer, { "content-type", "application/json" } });
	EXPECT_EQ(answered.first, 200) << answered.second;
	EXPECT_NE(answered.second.find("\"result\""), std::string::npos) << answered.second;
	EXPECT_EQ(serve(ibHttp::Post,{ { "authorization", "Bearer " + std::string(token.size(), '0') } }).first, 401);
	EXPECT_EQ(serve(ibHttp::Post,{}).first, 401);
	EXPECT_EQ(serve(ibHttp::Get, { bearer }).first, 405);
	EXPECT_EQ(serve(ibHttp::Post,{ bearer, { "host", "server" }, { "origin", "https://elsewhere" } }).first, 403);
	EXPECT_EQ(serve(ibHttp::Post,{ bearer, { "host", "server" }, { "origin", "https://server" } }).first, 200);

	// Registered again with what it was given — the same address; then taken off, and nothing answers there.
	ibDataNode again;
	{
		ibDataNode params;
		params.SetValue(ibProtocol::ibLogin::Client, client);
		params.SetValue(ibProtocol::ibMcp::Command, static_cast<std::int32_t>(ibProtocol::ibMcp::ibCommand::Register));
		params.SetValue(ibProtocol::ibMcp::Path, path);
		params.SetValue(ibProtocol::ibMcp::Token, ibString::FromUTF8(token));
		ibProtocol::ibRefusal refusal = ibProtocol::ibRefusal::None;
		ibString error;
		ASSERT_TRUE(g_base->host->Call(ibProtocol::ibMethod::Mcp, params, again, refusal, error, &connection)) << error.ToStdString();
	}
	EXPECT_EQ(again.GetValue<ibString>(ibProtocol::ibMcp::Path), path);
	EXPECT_EQ(registry->GetServedAddressArray().size(), 1u) << "a second registration replaces the first";
	ibDataNode off;
	ASSERT_EQ(mcp(ibProtocol::ibMcp::ibCommand::Unregister, &connection, off), ibProtocol::ibRefusal::None);
	EXPECT_TRUE(registry->GetServedAddressArray().empty());
	EXPECT_FALSE(running()) << "and goes down with it";

	g_base->host->Disconnect(&connection);
}

TEST_F(SessionFailover, LostCallIsNotExecutedTwice)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(10, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const long long frame = login.result.GetInt(ibProtocol::ibFrame::Frame);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibLogin::Since, frame);
	const ibString firstText = g_base->host->Call(Request(11, "frame", params), &connection, wxT("test"));
	const Rpc first = ReadRpc(firstText);
	ASSERT_TRUE(first.ok) << first.message;
	const long long drawn = first.result.GetInt(ibProtocol::ibFrame::Frame);

	const ibString againText = g_base->host->Call(Request(11, "frame", params), &connection, wxT("test"));
	EXPECT_EQ(againText, firstText);

	const Rpc third = g_base->Call(Request(12, "frame", params), &connection);
	ASSERT_TRUE(third.ok) << third.message;
	// The repeated id did not draw a frame. A new id draws the next one, not the one after that.
	EXPECT_EQ(third.result.GetInt(ibProtocol::ibFrame::Frame), drawn + 1);
}

TEST_F(SessionFailover, ExpiredWindowClosesTheSession)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(20, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const ibString token = login.result.GetString(ibProtocol::ibLogin::Token);
	ASSERT_TRUE(SessionRowExists(client));

	g_base->host->Disconnect(&connection);
	const std::size_t seconds = ibApplicationHost::Get()->GetResumeSeconds();
	ASSERT_LE(seconds, 5u);
	std::this_thread::sleep_for(std::chrono::seconds(seconds + 2));

	int returned = 0;
	ibProtocolNode tokenParams;
	tokenParams.SetValue(ibProtocol::ibLogin::Token, token);
	const Rpc again = g_base->Call(Request(21, "login", tokenParams), &returned);
	EXPECT_FALSE(again.ok);
	EXPECT_EQ(again.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));
	EXPECT_FALSE(SessionRowExists(client));
}

TEST_F(SessionFailover, WrongTokenIsRefusedAndTheSessionStays)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(30, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	ASSERT_TRUE(SessionRowExists(client));

	int other = 0;
	ibProtocolNode bad;
	bad.SetValue(ibProtocol::ibLogin::Token, ibString(wxT("not-a-token")));
	const Rpc malformed = g_base->Call(Request(31, "login", bad), &other);
	EXPECT_FALSE(malformed.ok);
	EXPECT_EQ(malformed.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));

	ibProtocolNode unknown;
	unknown.SetValue(ibProtocol::ibLogin::Token, ibString(wxT("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef")));
	const Rpc refused = g_base->Call(Request(32, "login", unknown), &other);
	EXPECT_FALSE(refused.ok);
	EXPECT_EQ(refused.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));
	EXPECT_TRUE(SessionRowExists(client));

	ibProtocolNode frameParams;
	frameParams.SetValue(ibProtocol::ibLogin::Client, client);
	const Rpc still = g_base->Call(Request(33, "frame", frameParams), &connection);
	EXPECT_TRUE(still.ok) << still.message;
}

// The door of every client: a login that comes again too soon is refused as a login is, which asks the person again,
// and says how long to wait, not that the password is wrong.
TEST_F(SessionFailover, ALoginThatComesAgainTooSoonIsToldToWait)
{
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::User, ibString(wxT("nobody")))
		.SetValue(ibProtocol::ibLogin::Password, ibString(wxT("wrong")))
		.SetValue(ibProtocol::ibLogin::Protocol, ibProtocol::Version);

	const Rpc wrong = g_base->LogIn(40, params, nullptr);
	EXPECT_FALSE(wrong.ok);
	EXPECT_EQ(wrong.code, 401);

	const Rpc again = g_base->LogIn(41, params, nullptr);
	EXPECT_FALSE(again.ok);
	EXPECT_EQ(again.code, 401);
	EXPECT_TRUE(again.message.Contains(wxT("try again"))) << again.message;
	EXPECT_NE(again.message, wrong.message);
}

TEST_F(SessionFailover, LiveSessionIsNotTakenByToken)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(40, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const ibString token = login.result.GetString(ibProtocol::ibLogin::Token);
	ASSERT_FALSE(token.IsEmpty());

	int intruder = 0;
	ibProtocolNode tokenParams;
	tokenParams.SetValue(ibProtocol::ibLogin::Token, token);
	const Rpc stolen = g_base->Call(Request(41, "login", tokenParams), &intruder);
	EXPECT_FALSE(stolen.ok);
	EXPECT_EQ(stolen.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));

	ibProtocolNode frameParams;
	frameParams.SetValue(ibProtocol::ibLogin::Client, client);
	const Rpc still = g_base->Call(Request(42, "frame", frameParams), &connection);
	ASSERT_TRUE(still.ok) << still.message;
	const Rpc intruderFrame = g_base->Call(Request(43, "frame", frameParams), &intruder);
	EXPECT_FALSE(intruderFrame.ok);
	EXPECT_EQ(intruderFrame.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));
}

// ⭐ A CALL IS ANSWERED WHATEVER IS IN IT — a Client that is no text among the rest: it was read before the guard that says
// so, and the caller waited for ever, whichever method it called (2026-12-23, found by tests/fuzz/protocol.mjs).
TEST_F(SessionFailover, AClientThatIsNoTextIsRefusedAndNotLeftWaiting)
{
	ibProtocolNode node;
	node.SetValue("a", 1);
	ibProtocolNode number, child;
	number.SetValue(ibProtocol::ibLogin::Client, 5);
	child.SetValue(ibProtocol::ibLogin::Client, node);
	long long id = 900;
	for (const char* const method : { "frame", "schema", "event", "respond", "fetch", "close", "logout" }) {
		for (const ibProtocolNode* const params : { &number, &child }) {
			const Rpc answer = ReadRpc(g_base->host->Call(Request(++id, method, *params), nullptr, wxT("test")));
			EXPECT_FALSE(answer.ok) << method;
			EXPECT_NE(answer.code, 0) << method << ": " << answer.message;
		}
	}
}

TEST_F(SessionFailover, StudioGetsNoToken)
{
	int connection = 0;
	ibProtocolNode params = PasswordLogin();
	params.SetValue(ibProtocol::ibLogin::Mode, static_cast<int>(ibProtocol::ibLogin::ibMode::Studio));
	const Rpc login = g_base->LogIn(55, params, &connection);
	ASSERT_TRUE(login.ok) << login.message;
	EXPECT_TRUE(login.result.GetString(ibProtocol::ibLogin::Token).IsEmpty());
	EXPECT_FALSE(ListsResume(login.result));
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	g_base->host->Disconnect(&connection);
	EXPECT_FALSE(SessionRowExists(client));
}

// A TAB CLOSED SINCE IS CLOSED - code closed the form in the moment the person did: the second close is answered the frame, not
// refused in a box. One the frame never had is refused (2026-12-26).
TEST_F(SessionFailover, ATabClosedTwiceIsClosed)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(70, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	ibProtocolNode open;
	open.SetValue(ibProtocol::ibLogin::Client, client);
	open.SetValue(ibProtocol::ibFile::Extension, ibString(wxT("txt")));
	const Rpc opened = g_base->Call(Request(71, "open", open), &connection);
	ASSERT_TRUE(opened.ok) << opened.message;
	const long long tab = opened.result.GetInt(ibProtocol::ibFrame::ActiveTab);
	ASSERT_GT(tab, 0) << opened.result.Write().ToUtf8();

	const auto close = [&](long long id, long long tabId) {
		ibProtocolNode params;
		params.SetValue(ibProtocol::ibLogin::Client, client);
		params.SetValue(ibProtocol::ibFrame::Tab, tabId);
		return g_base->Call(Request(id, "close", params), &connection);
	};
	EXPECT_TRUE(close(72, tab).ok);
	const Rpc again = close(73, tab);
	EXPECT_TRUE(again.ok) << again.message;
	const Rpc never = close(74, tab + 1000);
	EXPECT_FALSE(never.ok);
	EXPECT_EQ(never.code, static_cast<long long>(ibProtocol::ibRefusal::NotFound));
}

// The studio's syntax helper asks the server for the names its articles do not write up, and what one offers.
TEST_F(SessionFailover, TheSyntaxHelperAsksForATypeAndWhatItOffers)
{
	int connection = 0;
	ibProtocolNode login = PasswordLogin();
	login.SetValue(ibProtocol::ibLogin::Mode, static_cast<int>(ibProtocol::ibLogin::ibMode::Studio));
	const Rpc opened = g_base->LogIn(60, login, &connection);
	ASSERT_TRUE(opened.ok) << opened.message;
	const ibString client = opened.result.GetString(ibProtocol::ibLogin::Client);

	const auto ask = [&](long long id, const char* field) {
		ibProtocolNode args;
		args.SetValue(field, ibString(wxT("Array")));
		ibProtocolNode params;
		params.SetValue(ibProtocol::ibLogin::Client, client);
		params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Types));
		params.SetValue(ibProtocol::ibSchema::Args, args);
		return g_base->Call(Request(id, "schema", params), &connection);
	};

	const Rpc listed = ask(61, ibProtocol::ibSchema::ibTypes::Query);
	ASSERT_TRUE(listed.ok) << listed.message;
	bool found = false;
	for (const ibProtocolNode& row : listed.result.FindChild(ibProtocol::ibSchema::ibTypes::Types).Children())
		found = found || row.GetString(ibProtocol::ibSchema::ibTypes::Name) == ibString(wxT("Array"));
	EXPECT_TRUE(found);

	const Rpc members = ask(62, ibProtocol::ibSchema::ibTypes::Name);
	ASSERT_TRUE(members.ok) << members.message;
	EXPECT_FALSE(members.result.FindChild(ibProtocol::ibSchema::ibTypes::Methods).Children().empty());

	g_base->host->Disconnect(&connection);
}

// THE THEME IS THE CLIENT'S (Max, 2026-11-24: "nothing is kept on the backend, the client decides as it starts"): the
// frame places it in Tools, offers no schema for it, and a call of it is refused - nothing of it is kept here.
TEST_F(SessionFailover, TheThemeIsTheClientsAlone)
{
	int connection = 0;
	const Rpc opened = g_base->LogIn(130, PasswordLogin(), &connection);
	ASSERT_TRUE(opened.ok) << opened.message;

	const ibDataNode* const frame = opened.result.GetBody();
	ASSERT_NE(frame, nullptr);
	if (const auto schemas = frame->FindField(ibProtocol::ibFrame::Schemas))
		for (const ibDataValue& kind : schemas->AsArray())
			EXPECT_NE(kind.AsInt(), static_cast<std::int64_t>(ibProtocol::ibSchema::ibKind::Style));

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, opened.result.GetString(ibProtocol::ibLogin::Client));
	params.SetValue(ibProtocol::ibSchema::Schema, static_cast<int>(ibProtocol::ibSchema::ibKind::Style));
	EXPECT_FALSE(g_base->Call(Request(131, "schema", params), &connection).ok);
	g_base->host->Disconnect(&connection);
}

TEST_F(SessionFailover, NoTokenWithoutASocket)
{
	const Rpc login = g_base->LogIn(50, PasswordLogin(), nullptr);
	ASSERT_TRUE(login.ok) << login.message;
	EXPECT_TRUE(login.result.GetString(ibProtocol::ibLogin::Token).IsEmpty());
	EXPECT_FALSE(ListsResume(login.result));
	EXPECT_TRUE(login.result.Has(ibProtocol::ibFrame::Frame));
}

TEST_F(SessionFailover, RepeatedIdWithoutOptInRunsAgain)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(60, PasswordLogin(false), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	EXPECT_FALSE(login.result.GetString(ibProtocol::ibLogin::Token).IsEmpty());
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const long long frame = login.result.GetInt(ibProtocol::ibFrame::Frame);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibLogin::Since, frame);
	const Rpc first = g_base->Call(Request(61, "frame", params), &connection);
	ASSERT_TRUE(first.ok) << first.message;
	const Rpc again = g_base->Call(Request(61, "frame", params), &connection);
	ASSERT_TRUE(again.ok) << again.message;
	EXPECT_EQ(again.result.GetInt(ibProtocol::ibFrame::Frame), first.result.GetInt(ibProtocol::ibFrame::Frame) + 1);
}

TEST_F(SessionFailover, OlderIdAndADifferentCallAreRefused)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(70, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const long long frame = login.result.GetInt(ibProtocol::ibFrame::Frame);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibLogin::Since, frame);
	const Rpc first = g_base->Call(Request(71, "frame", params), &connection);
	ASSERT_TRUE(first.ok) << first.message;
	const long long drawn = first.result.GetInt(ibProtocol::ibFrame::Frame);

	ibProtocolNode next = params;
	const Rpc second = g_base->Call(Request(72, "frame", next), &connection);
	ASSERT_TRUE(second.ok) << second.message;

	const Rpc replay = g_base->Call(Request(71, "frame", params), &connection);
	EXPECT_FALSE(replay.ok);
	EXPECT_EQ(replay.code, 400);

	ibProtocolNode other = params;
	other.SetValue(ibProtocol::ibLogin::Since, frame + 50);
	const Rpc mismatch = g_base->Call(Request(72, "frame", other), &connection);
	EXPECT_FALSE(mismatch.ok);
	EXPECT_EQ(mismatch.code, 400);

	const Rpc onward = g_base->Call(Request(73, "frame", params), &connection);
	ASSERT_TRUE(onward.ok) << onward.message;
	EXPECT_EQ(onward.result.GetInt(ibProtocol::ibFrame::Frame), drawn + 2);
}

TEST_F(SessionFailover, DuplicateIdRunsOnce)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(80, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	const long long frame = login.result.GetInt(ibProtocol::ibFrame::Frame);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, client).SetValue(ibProtocol::ibLogin::Since, frame);
	const ibString text = Request(81, "frame", params);
	ibString first;
	ibString second;
	std::thread one([&]() { first = g_base->host->Call(text, &connection, wxT("test")); });
	std::thread two([&]() { second = g_base->host->Call(text, &connection, wxT("test")); });
	one.join();
	two.join();
	const Rpc a = ReadRpc(first);
	const Rpc b = ReadRpc(second);
	ASSERT_TRUE(a.ok) << a.message;
	ASSERT_TRUE(b.ok) << b.message;
	EXPECT_EQ(first, second);
	EXPECT_EQ(a.result.GetInt(ibProtocol::ibFrame::Frame), frame + 1);

	const Rpc third = g_base->Call(Request(81, "frame", params), &connection);
	ASSERT_TRUE(third.ok) << third.message;
	EXPECT_EQ(ReadRpc(g_base->host->Call(text, &connection, wxT("test"))).result.GetInt(ibProtocol::ibFrame::Frame), frame + 1);

	const Rpc next = g_base->Call(Request(82, "frame", params), &connection);
	ASSERT_TRUE(next.ok) << next.message;
	EXPECT_EQ(next.result.GetInt(ibProtocol::ibFrame::Frame), frame + 2);
}

TEST_F(SessionFailover, AnotherConnectionDoesNotReadTheCachedAnswer)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(90, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, client);
	const ibString text = Request(91, "frame", params);
	const Rpc first = g_base->Call(text, &connection);
	ASSERT_TRUE(first.ok) << first.message;

	int other = 0;
	const ibString stolenText = g_base->host->Call(text, &other, wxT("test"));
	const Rpc stolen = ReadRpc(stolenText);
	EXPECT_FALSE(stolen.ok);
	EXPECT_EQ(stolen.code, static_cast<long long>(ibProtocol::ibRefusal::NoSession));

	const ibString cachedText = g_base->host->Call(text, &connection, wxT("test"));
	const Rpc cached = ReadRpc(cachedText);
	EXPECT_TRUE(cached.ok) << cached.message;
	EXPECT_NE(stolenText, cachedText);
	EXPECT_EQ(cached.result.GetInt(ibProtocol::ibFrame::Frame), first.result.GetInt(ibProtocol::ibFrame::Frame));
}

TEST_F(SessionFailover, StartModuleThatAsksDoesNotHangTheLogin)
{
	// The application is up as the base opens, before anybody logs in.
	ibMetaDataApplicationBase* const meta = ibApplicationInstance::GetActiveMetaData(g_base->app);
	ASSERT_NE(meta, nullptr);
	ibValueMetaObjectApplication* const rootObject = meta->GetRootMetaObject();
	ASSERT_NE(rootObject, nullptr);
	ibValueMetaObjectModule* const module = const_cast<ibValueMetaObjectModule*>(rootObject->GetObjectModule());
	ASSERT_NE(module, nullptr);
	// The cache key is the application digest, not the module text. A login that already compiled
	// the empty module would serve that bytecode again, and onStart would never ask. Drop the row —
	// the one the application holds and the table's — whenever the text changes, the same way an
	// apply retires it.
	ibByteCodeStorage* const storage = meta->GetByteCodeStorage();
	ASSERT_NE(storage, nullptr);
	struct Restore {
		ibValueMetaObjectModule* module;
		ibByteCodeStorage*       storage;
		ibString                 text;
		~Restore()
		{
			module->SetModuleText(text);
			storage->Invalidate(module->GetGuid().GetGuid());
		}
	} restore{ module, storage, module->GetModuleText() };
	const bool words = rootObject->GetCompileSyntax() == ibProgramSyntax::syntax_ves;
	module->SetModuleText(words
		? wxT("Procedure onStart()\n")
		  wxT("\tQuestion(\"stay\", QuestionMode.Ok);\n")
		  wxT("EndProcedure\n")
		: wxT("Procedure onStart() {\n")
		  wxT("\tQuestion(\"stay\", QuestionMode.Ok);\n")
		  wxT("}\n"));
	storage->Invalidate(module->GetGuid().GetGuid());

	int connection = 0;
	auto pending = std::async(std::launch::async, [&]() {
		return g_base->LogIn(120, PasswordLogin(), &connection);
	});
	ASSERT_EQ(pending.wait_for(std::chrono::seconds(10)), std::future_status::ready)
		<< "login hung behind a start module that asks";
	const Rpc login = pending.get();
	ASSERT_TRUE(login.ok) << login.message;
	EXPECT_FALSE(login.result.GetString(ibProtocol::ibLogin::Token).IsEmpty());
	const ibProtocolNode request = login.result.FindChild("Request");
	ASSERT_TRUE(request.IsNode()) << "the start module's question was not on the login answer: "
		<< login.result.Write().ToUtf8();
	EXPECT_EQ(request.GetString("Text"), wxT("stay"));

	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	ibProtocolNode response;
	response.SetValue("Button", static_cast<long long>(wxOK));
	ibProtocolNode answer;
	answer.SetValue(ibProtocol::ibLogin::Client, client);
	answer.SetValue("Id", request.GetString("Id"));
	answer.SetValue("Response", response);
	const Rpc responded = g_base->Call(Request(121, "respond", answer), &connection);
	EXPECT_TRUE(responded.ok) << responded.message;
}

TEST_F(SessionFailover, ByteCodeStorageHoldsWhatItCompiledAndDetachedSavesNothing)
{
	ibMetaDataApplicationBase* const meta = ibApplicationInstance::GetActiveMetaData(g_base->app);
	ASSERT_NE(meta, nullptr);
	ASSERT_NE(meta->GetByteCodeStorage(), nullptr) << "an application that runs holds its bytecode";

	// ⚠ A STORAGE HOLDS ONLY UNDER A DIGEST, and this base's application has none: it was made here and never saved,
	// and the digest is computed from the saved blob (metadataApplicationQuery.cpp). The studio saves a new
	// application on its first load, so one that runs in a person's base has it. The storages below are made over a
	// application that answers one — the only thing ibByteCodeStorage's constructor asks of it.
	struct Saved : ibMetaDataApplicationFile {
		ibString GetApplicationMD5() const override { return wxT("bytecode-storage-test"); }
	} saved;
	ibByteCodeStorage storage(&saved);

	// A module nobody has: its row is this test's alone, and goes with it.
	const ibGuid module = ibGuid::newGuid();
	struct Restore {
		ibByteCodeStorage* storage;
		ibGuid             module;
		~Restore() { storage->Invalidate(module); }
	} restore{ &storage, module };

	int compiled = 0;
	const auto compile = [&](ibByteCode& bc) {
		++compiled;
		bc.m_id = module;
		bc.m_version = ibGuid::newGuid();
		return true;
	};

	// A miss compiles, and what was compiled is held: the second asking compiles nothing, and is given the same code.
	const ibByteCodeConstPtr first = storage.Load(module, nullptr, compile);
	ASSERT_NE(first, nullptr);
	EXPECT_EQ(compiled, 1);
	EXPECT_EQ(storage.Load(module, nullptr, compile), first);
	EXPECT_EQ(compiled, 1);

	// Under another parent it is that parent's child - a code of its own, the same one, compiled of nothing.
	const ibByteCodePtr parent = std::make_shared<ibByteCode>();
	const ibByteCodeConstPtr moved = storage.Load(module, parent, compile);
	ASSERT_NE(moved, nullptr);
	EXPECT_EQ(compiled, 1);
	EXPECT_NE(moved, first);
	EXPECT_EQ(moved->m_parent, parent);
	EXPECT_EQ(first->m_parent, nullptr) << "a code given out is written no more";
	EXPECT_TRUE(moved->m_version == first->m_version);
	EXPECT_EQ(storage.Load(module, parent), moved);

	// It was saved as well. A storage made now — another process opening the same application — reads the row with
	// the application's others, before anything is asked of it.
	{
		ibByteCodeStorage opened(&saved);
		const ibByteCodeConstPtr read = opened.Load(module, nullptr);
		ASSERT_NE(read, nullptr);
		EXPECT_TRUE(read->m_version == first->m_version);
		EXPECT_EQ(opened.Load(module, nullptr), read) << "a row is read out once";
	}

	// A detached one compiles for its own sessions and holds what it compiled, and the table does not see it.
	const ibGuid other = ibGuid::newGuid();
	const auto compileOther = [&](ibByteCode& bc) {
		bc.m_id = other;
		bc.m_version = ibGuid::newGuid();
		return true;
	};
	ibByteCodeStorage detached(&saved);
	detached.Detach();
	const ibByteCodeConstPtr own = detached.Load(other, nullptr, compileOther);
	ASSERT_NE(own, nullptr);
	EXPECT_EQ(detached.Load(other, nullptr), own);

	ibByteCodeStorage after(&saved);
	EXPECT_EQ(after.Load(other, nullptr), nullptr) << "a replaced application saved a row";

	// One with no digest - an external report's - holds nothing, and what stands on its code finds it as any other.
	ibByteCodeStorage external(nullptr);
	const ibByteCodeConstPtr alone = external.Load(module, nullptr, compile);
	ASSERT_NE(alone, nullptr);
	EXPECT_EQ(external.Load(module, nullptr), nullptr);
	EXPECT_EQ(ibByteCode::Find(module), alone);
}

TEST_F(SessionFailover, DetachedSessionSaysUntilWhen)
{
	int watcher = 0;
	const Rpc admin = g_base->LogIn(130, PasswordLogin(false), &watcher);
	ASSERT_TRUE(admin.ok) << admin.message;
	const ibString adminId = admin.result.GetString(ibProtocol::ibLogin::Client);

	int connection = 0;
	const Rpc login = g_base->LogIn(131, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	g_base->host->Disconnect(&connection);

	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, adminId);
	params.SetValue("Schema", static_cast<int>(ibProtocol::ibSchema::ibKind::ActiveUser));

	bool found = false;
	ibString last;
	for (int attempt = 0; attempt < 15 && !found; ++attempt) {
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		const ibString text = g_base->host->Call(Request(140 + attempt, "schema", params), &watcher, wxT("test"));
		last = text;
		const Rpc list = ReadRpc(text);
		if (!list.ok)
			continue;
		for (const ibProtocolNode& row : list.result.FindChild("Sessions").Children()) {
			if (row.GetString("Session") == client
				&& row.GetString("Activity").Find(wxT("detached until")) != wxNOT_FOUND)
				found = true;
		}
	}
	EXPECT_TRUE(found) << last;
}

// An administrator ends the session of a client whose connection broke: its Exit had nobody to be told to, and the
// session held the base till the resume window passed (2026-12-27, a structure's change refused for nobody at work).
TEST_F(SessionFailover, ADetachedSessionToldToGoGoesAtOnce)
{
	int connection = 0;
	const Rpc login = g_base->LogIn(160, PasswordLogin(), &connection);
	ASSERT_TRUE(login.ok) << login.message;
	const ibString client = login.result.GetString(ibProtocol::ibLogin::Client);
	g_base->host->Disconnect(&connection);

	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(g_base->app);
	ASSERT_NE(registry, nullptr);
	const std::shared_ptr<ibSession> session = registry->Find(client).Share();
	ASSERT_NE(session, nullptr) << "detached, it waits for its client";
	EXPECT_TRUE(session->Close(true));

	bool gone = false;
	for (int attempt = 0; attempt < 50 && !gone; ++attempt) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		gone = session->State() == ibSessionState::Gone;
	}
	EXPECT_TRUE(gone) << "told to go, it still holds the base";
}

// What the client holds for the next call goes in its Pending as the communicator puts it there (ibProtocolNode::AddItem
// of each event), and the server reads it so: a list of events, each with its Args.
TEST(SubscribedEvents, TheServerReadsHeldEventsAsTheClientWritesThem)
{
	const auto event = [](int control, const char* name, int value) {
		ibProtocolNode args;
		args.SetValue(name, value);
		ibProtocolNode node;
		node.SetValue(ibProtocol::ibEvent::Control, control)
			.SetValue(ibProtocol::ibEvent::Event, static_cast<int>(ibProtocol::ibEvent::ibKind::Row))
			.SetValue(ibProtocol::ibEvent::Args, args);
		return node;
	};
	ibProtocolNode params;
	params.SetValue(ibProtocol::ibLogin::Client, ibString(wxT("client-1")));
	params.AddItem(ibProtocol::ibLogin::Pending, event(3, ibProtocol::ibEvent::Row, 20));
	params.AddItem(ibProtocol::ibLogin::Pending, event(7, ibProtocol::ibEvent::Row, 500));
	ibProtocolNode request;
	request.SetValue(ibProtocol::ibRpc::Id, 2)
		.SetValue(ibProtocol::ibRpc::Method, ibProtocol::MethodName(ibProtocol::ibMethod::Frame))
		.SetValue(ibProtocol::ibRpc::Params, params);
	ibMemoryBuffer packet;
	request.Write(packet);

	ibRpcRequest read;
	ibString parseError;
	ASSERT_TRUE(ibRpcParseRequest(packet, read, parseError)) << parseError;
	const auto pending = read.m_params.FindField(ibProtocol::ibLogin::Pending);
	ASSERT_TRUE(pending);
	ASSERT_EQ(pending->Kind(), ibDataKind::Array);
	ASSERT_EQ(pending->AsArray().size(), 2u);
	const ibDataValue& last = pending->AsArray()[1];
	ASSERT_EQ(last.Kind(), ibDataKind::Child);
	EXPECT_EQ(last.AsChild()->GetValue<std::int32_t>(ibProtocol::ibEvent::Event),
		static_cast<std::int32_t>(ibProtocol::ibEvent::ibKind::Row));
	EXPECT_EQ(last.AsChild()->GetValue<std::int32_t>(ibProtocol::ibEvent::Control), 7);
	const auto args = last.AsChild()->FindChild(ibProtocol::ibEvent::Args);
	ASSERT_TRUE(args);
	EXPECT_EQ(args->GetValue<std::int32_t>(ibProtocol::ibEvent::Row), 500);
}

TEST(SessionFailoverResume, AbsentIs120AndZeroIsOff)
{
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(false, 0), 120u);
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(true, 0), 0u);
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(true, 2), 2u);
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(true, -1), 120u);
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(true, 30 * 60), static_cast<std::size_t>(30 * 60));
	EXPECT_EQ(ibApplicationHost::ResumeSeconds(true, 30 * 60 + 1), static_cast<std::size_t>(30 * 60));
}
