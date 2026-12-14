// =============================================================================
// The base's authorization server — an assistant from outside signing in as one of its users (backend/served/
// oauthServer.h), and the base's assistant address it signs in at (frmserver/client/clientHost.cpp, the kind MCP).
//
//   1. the documents: the resource's and the server's, every door's address under the address the client asked for —
//      https as a proxy in front says it came; and the 401 that names where to sign in;
//   2. the road end to end, on SQLite: registered, the page, the person's answer, the code taken for a pair of tokens,
//      a bearer admitted — and a code taken once, a refresh token dead once renewed, its access token with it;
//   3. what cannot be trusted: a client not registered and an address it did not register are said on the page, the
//      rest sent back to the client; a wrong verifier spends the code; http only to this machine, any port;
//   4. an account whose roles do not give External connection and Assistant gets the page again, and no code;
//   5. a grant withdrawn admits nobody and renews nothing;
//   6. the kind: the base's own address offered at mcp, a person's under mcp/; through the protocol's `serve`, 401
//      without a token, the documents under it, and with one the handshake — in a session of its own, nobody to greet.
//
// PKCE is checked against RFC 7636's own pair (Appendix B), not against a challenge this file computes.
// =============================================================================

#include <gtest/gtest.h>

#include <wx/filename.h>
#include <wx/init.h>

#include <cctype>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "backend/appData.h"
#include "backend/compiler/compileCode.h"
#include "backend/databaseLayer/connectionPool.h"
#include "backend/databaseLayer/databaseQueryBuilder.h"
#include "backend/databaseLayer/sqllite/sqliteDatabaseLayer.h"
#include "backend/metaCollection/metaObject.h"           // g_metaRoleCLSID
#include "backend/metadataApplication.h"
#include "backend/served/oauthServer.h"
#include "backend/served/servedAddressRegistry.h"
#include "backend/served/servedKind.h"
#include "backend/session/sessionRegistry.h"           // Start — a base put together by hand starts its registry
#include "backend/userInfo.h"
#include "backend/utils/passwordHash.hpp"
#include "core/core_exception.h"
#include "core/fileSystem.h"                           // ibPathOf — the lock file taken off after
#include "core/guid.h"
#include "core/net/httpServer.h"
#include "core/serialize/dataBuilder.h"
#include "core/serialize/provider/jsonProvider.h"
#include "frmserver/client/clientHost.h"
#include "protocol/protocol.h"

#include "activeMetaDataAccess.h"

namespace {

// RFC 7636, Appendix B: the verifier, and the challenge S256 makes of it.
const std::string kVerifier  = "dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk";
const std::string kChallenge = "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM";

const std::string kRedirect = "https://claude.ai/api/mcp/auth_callback";
const std::string kResource = "https://example.org/trade/mcp";
const char* const kPrefix   = "/trade/mcp";

using ibForm = std::vector<std::pair<std::string, std::string>>;

// A form's value escaped — every byte but the unreserved (RFC 3986 § 2.3).
std::string Escaped(const std::string& text)
{
	static const char s_hex[] = "0123456789ABCDEF";
	std::string out;
	for (const unsigned char c : text) {
		if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
			out += static_cast<char>(c);
			continue;
		}
		out += '%';
		out += s_hex[c >> 4];
		out += s_hex[c & 15];
	}
	return out;
}

std::string Encoded(const ibForm& form)
{
	std::string out;
	for (const auto& [name, value] : form) {
		if (!out.empty())
			out += '&';
		out += name + '=' + Escaped(value);
	}
	return out;
}

// The form with these fields put in — in place of one of the same name; an empty value takes it out.
ibForm With(ibForm form, const ibForm& more)
{
	for (const auto& [name, value] : more) {
		std::erase_if(form, [&name](const auto& field) { return field.first == name; });
		if (!value.empty())
			form.emplace_back(name, value);
	}
	return form;
}

// What a client asks the authorize door for: a code, PKCE's S256, this resource.
ibForm SignInForm(const std::string& client, const std::string& redirect = kRedirect)
{
	return { { "response_type", "code" }, { "client_id", client }, { "redirect_uri", redirect }, { "state", "st-1" },
		{ "code_challenge", kChallenge }, { "code_challenge_method", "S256" }, { "resource", kResource } };
}

// A request under the address, from a client behind a proxy that took https off.
ibHttpRequest Asked(const std::string& method, const std::string& rest, const std::string& query = std::string(),
	const std::string& body = std::string(), const char* type = "application/x-www-form-urlencoded")
{
	ibHttpRequest request;
	request.m_method = method;
	request.m_path = kPrefix + rest;
	request.m_query = query;
	request.m_body = body;
	request.m_headers.emplace_back("host", "example.org");
	request.m_headers.emplace_back("x-forwarded-proto", "https");
	request.m_headers.emplace_back("content-type", type);
	request.m_address = ibT("127.0.0.1");
	return request;
}

std::string Header(const ibHttpResponse& response, const std::string& name)
{
	for (const auto& header : response.m_headers) {
		if (header.first == name)
			return header.second;
	}
	return std::string();
}

// What a client was sent back with — a field of the Location's query.
std::string Told(const ibHttpResponse& response, const std::string& name)
{
	const std::string location = Header(response, "Location");
	const std::size_t query = location.find('?');
	if (query == std::string::npos)
		return std::string();
	ibHttpRequest parsed;
	parsed.m_query = location.substr(query + 1);
	return parsed.GetParameter(name);
}

ibDataNode JsonOf(const std::string& text)
{
	ibDataNode node;
	EXPECT_TRUE(ibJsonProvider().Read(ibString::FromUTF8(text), node)) << text;
	return node;
}

std::string StringOf(const ibDataNode& node, const char* name)
{
	return node.GetValue<ibString>(name).ToUtf8();
}

struct ibTokens {
	std::string m_access;
	std::string m_refresh;
};

// THE BASE: SQLite in a file of its own, the users' and the sessions' tables and the settings' — where the server keeps
// what it issued — and an application with two roles: one that gives External connection and Assistant, one that gives
// External connection alone.
struct OAuthServerFix : ::testing::Test {
	wxInitializer                                m_wxInit;
	// RunDatabase sets this thread's code style to the application's; TearDown puts it back.
	const short                                  m_codeStyle = ibCompileCode::GetCodeStyle();
	ibString                                     m_file;
	ibString                                     m_lockFile;   // this process's own: a base with no folder
	std::shared_ptr<ibMetaDataApplicationFile> cfg;
	const ibValueMetaObject*                     m_helper = nullptr;    // External connection and Assistant
	const ibValueMetaObject*                     m_outside = nullptr;   // External connection alone
	ibString                                     m_keeper;              // keeper's guid, once kept

	void SetUp() override
	{
		if (!m_wxInit.IsOk())
			GTEST_SKIP() << "wxBase init failed (no wxApp host)";
		if (!ibApplicationInstance::CreateAppDataEnv(ibRunMode::eFILE_MODE))
			GTEST_SKIP() << "appData env unavailable headless";
		ibConnectionPool* pool = ibApplicationInstance::GetConnectionPool();
		if (pool == nullptr)
			GTEST_SKIP() << "no connection pool after CreateAppDataEnv";
		m_lockFile = ibApplicationInstance::Get()->ResolveLockFile();
		m_file = wxFileName::CreateTempFileName(wxT("oes-oauth-server"));
		auto db = std::make_shared<ibDatabaseLayerSQLite>();
		if (m_file.IsEmpty() || !db->Open(m_file))
			GTEST_SKIP() << "SQLite open failed";
		pool->Init(db, /*poolSize=*/4, /*minIdle=*/0);

		ibDatabaseQueryBuilder q;
		q.Execute(ibCreateTable(user_table, {
			{ ibT("guid"),       ibTypeString(36),  /*notNull*/false, /*pk*/true },
			{ ibT("name"),       ibTypeString(64),  /*notNull*/true,  /*pk*/false },
			{ ibT("fullName"),   ibTypeString(128), /*notNull*/true,  /*pk*/false },
			{ ibT("changed"),    ibTypeDate(),      /*notNull*/true,  /*pk*/false },
			{ ibT("dataSize"),   ibTypeInteger(),   /*notNull*/true,  /*pk*/false },
			{ ibT("binaryData"), ibTypeBlob(),      /*notNull*/true,  /*pk*/false },
		}));
		// As the base makes it (ibApplicationInstance::CreateTableSettings).
		q.Execute(ibCreateTable(settings_table, {
			{ ibT("entryKey"),   ibTypeString(64),  false, true,  nullptr },
			{ ibT("category"),   ibTypeInteger(),   true,  false, nullptr },
			{ ibT("objectKey"),  ibTypeString(128), true,  false, nullptr },
			{ ibT("settingKey"), ibTypeString(128), true,  false, ibConst(ibValue(ibEmptyString)) },
			{ ibT("userKey"),    ibTypeString(36),  true,  false, ibConst(ibValue(ibEmptyString)) },
			{ ibT("changed"),    ibTypeDate(),      true,  false, nullptr },
			{ ibT("dataSize"),   ibTypeInteger(),   true,  false, nullptr },
			{ ibT("binaryData"), ibTypeBlob(),      true,  false, nullptr },
		}));
		ASSERT_NE(db_query->RunQuery(ibT(
			"CREATE TABLE sys_session ("
			"session TEXT PRIMARY KEY, userName TEXT, application INTEGER, "
			"started TEXT, lastActive TEXT, computer TEXT)")), -1);
		ibApplicationInstance::GetSessionRegistry()->Start();

		cfg = ibMetaData::MakeShared<ibMetaDataApplicationFile>();
		ActiveMetaDataAccess::Replace(cfg);
		m_helper = MakeRole(ibT("Helper"));
		m_outside = MakeRole(ibT("Outside"));
		ASSERT_TRUE(m_helper != nullptr && m_outside != nullptr);
		ibValueMetaObjectApplication* const root = cfg->GetRootMetaObject();
		ASSERT_TRUE(root->SetRight(ibT("ExternalConnection"), m_helper->GetAppMetaId(), true));
		ASSERT_TRUE(root->SetRight(ibT("Assistant"), m_helper->GetAppMetaId(), true));
		ASSERT_TRUE(root->SetRight(ibT("ExternalConnection"), m_outside->GetAppMetaId(), true));
		ASSERT_TRUE(cfg->RunDatabase()) << "the application in memory did not run";
	}

	void TearDown() override
	{
		if (cfg)
			cfg->CloseDatabase();
		ibCompileCode::SetCodeStyle(m_codeStyle);
		if (ibApplicationInstance::Get(/*required*/ false) != nullptr)
			ibApplicationInstance::DestroyAppDataEnv();
		if (!m_file.IsEmpty())
			wxRemoveFile(m_file);
		std::error_code error;
		if (!m_lockFile.IsEmpty())
			std::filesystem::remove(ibPathOf(m_lockFile), error);
	}

	const ibValueMetaObject* MakeRole(const ibString& name)
	{
		ibValueMetaObject* const role = cfg->CreateMetaObject(g_metaRoleCLSID, cfg->GetRootMetaObject(), false);
		if (role != nullptr)
			cfg->RenameMetaObject(role, name);
		return role;
	}

	// The base's one user, keeper, with the password given and the role given.
	void Keep(const ibString& password, const ibValueMetaObject* role)
	{
		ibUserInfo keeper;
		keeper.m_strUserGuid = ibNewUniqueGuid;
		keeper.m_strUserName = ibT("keeper");
		keeper.m_strUserFullName = ibT("Keeper");
		keeper.m_strUserPassword = ibPasswordHash::Hash(password);
		ibUserInfo::ibUserRole membership;
		membership.m_strRoleGuid = role->GetGuid().GetGuid().str();
		membership.m_strRoleName = role->GetName();
		membership.m_miRoleId = role->GetAppMetaId();
		keeper.m_roleArray.push_back(membership);
		ASSERT_TRUE(ibUserInfo::Save(keeper));
		m_keeper = keeper.m_strUserGuid;
	}

	static ibOAuthServer* OAuth() { return ibApplicationInstance::GetOAuthServer(ibApplicationInstance::Get()); }

	static ibHttpResponse Ask(const ibHttpRequest& request) { return OAuth()->Answer(request, ibString::FromUTF8(kPrefix)); }

	// A client registered with the address given; its id, or nothing.
	static std::string Register(const std::string& redirect)
	{
		const ibHttpResponse registered = Ask(Asked(ibHttp::Post, "/register", std::string(),
			"{\"client_name\":\"Claude\",\"redirect_uris\":[\"" + redirect + "\"]}", "application/json"));
		return registered.m_status == 201 ? StringOf(JsonOf(registered.m_body), "client_id") : std::string();
	}

	// keeper's answer on the page, with the password given.
	static ibHttpResponse Answer(const std::string& client, const std::string& password, const ibForm& more = ibForm())
	{
		return Ask(Asked(ibHttp::Post, "/authorize", std::string(),
			Encoded(With(With(SignInForm(client), { { "username", "keeper" }, { "password", password } }), more))));
	}

	static ibHttpResponse TakeCode(const std::string& client, const std::string& code, const std::string& verifier = kVerifier)
	{
		return Ask(Asked(ibHttp::Post, "/token", std::string(), Encoded({ { "grant_type", "authorization_code" },
			{ "code", code }, { "redirect_uri", kRedirect }, { "client_id", client }, { "code_verifier", verifier },
			{ "resource", kResource } })));
	}

	static ibHttpResponse Renew(const std::string& client, const std::string& refresh)
	{
		return Ask(Asked(ibHttp::Post, "/token", std::string(), Encoded({ { "grant_type", "refresh_token" },
			{ "refresh_token", refresh }, { "client_id", client }, { "resource", kResource } })));
	}

	// The pair a token door issued; false — it issued none.
	static bool Take(const ibHttpResponse& issued, ibTokens& tokens)
	{
		if (issued.m_status != 200)
			return false;
		const ibDataNode node = JsonOf(issued.m_body);
		tokens.m_access = StringOf(node, "access_token");
		tokens.m_refresh = StringOf(node, "refresh_token");
		return !tokens.m_access.empty() && !tokens.m_refresh.empty();
	}

	// THE ROAD WALKED — registered, signed in as keeper, the code taken: the client and its pair of tokens.
	static bool SignIn(const std::string& password, std::string& client, ibTokens& tokens)
	{
		client = Register(kRedirect);
		if (client.empty())
			return false;
		const ibHttpResponse sent = Answer(client, password);
		return sent.m_status == 302 && Take(TakeCode(client, Told(sent, "code")), tokens);
	}

	// A call with the access token given as its bearer.
	static bool Admitted(const std::string& access, ibGuid* grant = nullptr, ibGuid* user = nullptr)
	{
		ibHttpRequest call = Asked(ibHttp::Post, std::string());
		call.m_headers.emplace_back("authorization", "Bearer " + access);
		ibGuid held, who;
		const bool admitted = OAuth()->Admit(call, held, who);
		if (grant != nullptr)
			*grant = held;
		if (user != nullptr)
			*user = who;
		return admitted;
	}
};

} // namespace

// 1 - the documents
TEST_F(OAuthServerFix, TheDocumentsNameTheDoorsUnderTheAddressAsked)
{
	ASSERT_NE(OAuth(), nullptr) << "the base holds its authorization server";

	const ibHttpResponse resource = Ask(Asked(ibHttp::Get, "/.well-known/oauth-protected-resource"));
	ASSERT_EQ(resource.m_status, 200);
	EXPECT_EQ(Header(resource, "Cache-Control"), "no-store");
	const ibDataNode named = JsonOf(resource.m_body);
	EXPECT_EQ(StringOf(named, "resource"), kResource) << "https, as the proxy in front says it came";
	const auto servers = named.FindField("authorization_servers");
	ASSERT_TRUE(servers);
	ASSERT_EQ(servers->AsArray().size(), 1u);
	EXPECT_EQ((*servers->AsArray().begin()).AsString().ToUtf8(), kResource) << "the address is its own server";

	const ibHttpResponse server = Ask(Asked(ibHttp::Get, "/.well-known/oauth-authorization-server"));
	ASSERT_EQ(server.m_status, 200);
	const ibDataNode doors = JsonOf(server.m_body);
	EXPECT_EQ(StringOf(doors, "issuer"), kResource);
	EXPECT_EQ(StringOf(doors, "authorization_endpoint"), kResource + "/authorize");
	EXPECT_EQ(StringOf(doors, "token_endpoint"), kResource + "/token");
	EXPECT_EQ(StringOf(doors, "registration_endpoint"), kResource + "/register");
	const auto methods = doors.FindField("code_challenge_methods_supported");
	ASSERT_TRUE(methods);
	ASSERT_EQ(methods->AsArray().size(), 1u);
	EXPECT_EQ((*methods->AsArray().begin()).AsString().ToUtf8(), "S256");

	// OpenID's discovery is not offered: no ID token is issued here.
	EXPECT_EQ(Ask(Asked(ibHttp::Get, "/.well-known/openid-configuration")).m_status, 404);

	EXPECT_EQ(Ask(Asked(ibHttp::Post, "/.well-known/oauth-protected-resource")).m_status, 405);
	EXPECT_EQ(Ask(Asked(ibHttp::Get, "/elsewhere")).m_status, 404);

	ibHttpRequest forged = Asked(ibHttp::Get, "/.well-known/oauth-protected-resource");
	forged.m_headers[0].second = "example.org\"><x";
	EXPECT_EQ(Ask(forged).m_status, 400) << "a host is printed into what is answered: nothing else is let through";
}

TEST_F(OAuthServerFix, WhoComesWithoutATokenIsToldWhereToSignIn)
{
	const ibHttpResponse refused = ibOAuthServer::Unauthorized(Asked(ibHttp::Post, std::string()), ibString::FromUTF8(kPrefix));
	EXPECT_EQ(refused.m_status, 401);
	EXPECT_EQ(Header(refused, "WWW-Authenticate"),
		"Bearer realm=\"OES\", resource_metadata=\"" + kResource + "/.well-known/oauth-protected-resource\"");
	EXPECT_FALSE(Admitted("not-a-token"));
	EXPECT_FALSE(Admitted(std::string(64, 'a'))) << "a token of the right shape that nobody was issued";
}

// 2 - the road
TEST_F(OAuthServerFix, AnAssistantSignsInAndRenewsItsTokens)
{
	Keep(ibT("right-secret"), m_helper);

	const std::string client = Register(kRedirect);
	ASSERT_FALSE(client.empty());

	// The page: who asks, where the person goes back to — and nothing that lets it be laid under another page.
	const ibHttpResponse page = Ask(Asked(ibHttp::Get, "/authorize", Encoded(SignInForm(client))));
	ASSERT_EQ(page.m_status, 200) << page.m_body;
	EXPECT_NE(page.m_body.find("Claude"), std::string::npos);
	EXPECT_NE(page.m_body.find("claude.ai"), std::string::npos);
	EXPECT_NE(page.m_body.find("name=\"password\""), std::string::npos);
	EXPECT_EQ(Header(page, "X-Frame-Options"), "DENY");
	EXPECT_EQ(Header(page, "Cache-Control"), "no-store");

	// The person's answer: sent back with a code and the client's state.
	const ibHttpResponse sent = Answer(client, "right-secret");
	ASSERT_EQ(sent.m_status, 302) << sent.m_body;
	EXPECT_EQ(Header(sent, "Location").rfind(kRedirect + "?", 0), 0u);
	EXPECT_EQ(Told(sent, "state"), "st-1");
	const std::string code = Told(sent, "code");
	ASSERT_FALSE(code.empty());

	// The code taken for a pair.
	const ibHttpResponse issued = TakeCode(client, code);
	ASSERT_EQ(issued.m_status, 200) << issued.m_body;
	EXPECT_EQ(Header(issued, "Cache-Control"), "no-store");
	const ibDataNode pair = JsonOf(issued.m_body);
	EXPECT_EQ(StringOf(pair, "token_type"), "Bearer");
	EXPECT_EQ(pair.GetValue<std::int64_t>("expires_in"), 3600);
	ibTokens first;
	ASSERT_TRUE(Take(issued, first));

	ibGuid grant, user;
	ASSERT_TRUE(Admitted(first.m_access, &grant, &user));
	EXPECT_TRUE(grant.isValid());
	EXPECT_EQ(user, ibGuid(m_keeper)) << "the grant names the account it signed in as";

	const ibHttpResponse again = TakeCode(client, code);
	EXPECT_EQ(again.m_status, 400);
	EXPECT_EQ(StringOf(JsonOf(again.m_body), "error"), "invalid_grant") << "a code is taken once";

	// Renewed: a new pair under the same grant, and the old pair dead.
	ibTokens second;
	ASSERT_TRUE(Take(Renew(client, first.m_refresh), second));
	EXPECT_NE(second.m_access, first.m_access);
	EXPECT_NE(second.m_refresh, first.m_refresh);
	ibGuid renewed;
	EXPECT_TRUE(Admitted(second.m_access, &renewed));
	EXPECT_EQ(renewed, grant);
	EXPECT_FALSE(Admitted(first.m_access)) << "the access token renewed past";
	const ibHttpResponse spent = Renew(client, first.m_refresh);
	EXPECT_EQ(spent.m_status, 400);
	EXPECT_EQ(StringOf(JsonOf(spent.m_body), "error"), "invalid_grant") << "a refresh token is good once";
	EXPECT_EQ(Renew(Register(kRedirect), second.m_refresh).m_status, 400) << "another client's refresh token";
}

// 3 - what cannot be trusted
TEST_F(OAuthServerFix, WhatCannotBeTrustedIsRefused)
{
	Keep(ibT("right-secret"), m_helper);
	const std::string client = Register(kRedirect);
	ASSERT_FALSE(client.empty());

	// Nobody to send back to — said on the page.
	const ibHttpResponse stranger = Ask(Asked(ibHttp::Get, "/authorize", Encoded(SignInForm("no-such-client"))));
	EXPECT_EQ(stranger.m_status, 400);
	EXPECT_TRUE(Header(stranger, "Location").empty());
	EXPECT_NE(stranger.m_body.find("is not registered here"), std::string::npos);
	const ibHttpResponse elsewhere = Ask(Asked(ibHttp::Get, "/authorize",
		Encoded(SignInForm(client, "https://elsewhere.example/callback"))));
	EXPECT_EQ(elsewhere.m_status, 400);
	EXPECT_TRUE(Header(elsewhere, "Location").empty()) << "never sent where the client did not register";

	// The rest — told to the client, at its own address, with its state.
	const ibHttpResponse noProof = Ask(Asked(ibHttp::Get, "/authorize",
		Encoded(With(SignInForm(client), { { "code_challenge", "" } }))));
	EXPECT_EQ(noProof.m_status, 302);
	EXPECT_EQ(Told(noProof, "error"), "invalid_request") << "PKCE is required";
	EXPECT_EQ(Told(noProof, "state"), "st-1");
	EXPECT_EQ(Told(Ask(Asked(ibHttp::Get, "/authorize",
		Encoded(With(SignInForm(client), { { "code_challenge_method", "plain" } })))), "error"), "invalid_request");
	EXPECT_EQ(Told(Ask(Asked(ibHttp::Get, "/authorize",
		Encoded(With(SignInForm(client), { { "response_type", "token" } })))), "error"), "unsupported_response_type");
	EXPECT_EQ(Told(Ask(Asked(ibHttp::Get, "/authorize",
		Encoded(With(SignInForm(client), { { "resource", "https://example.org/trade/other" } })))), "error"), "invalid_target");

	// A wrong verifier spends the code: the right one after it finds none.
	const std::string code = Told(Answer(client, "right-secret"), "code");
	ASSERT_FALSE(code.empty());
	EXPECT_EQ(TakeCode(client, code, std::string(43, 'x')).m_status, 400);
	EXPECT_EQ(TakeCode(client, code).m_status, 400);

	// …as does another client coming with it.
	const std::string taken = Told(Answer(client, "right-secret"), "code");
	ASSERT_FALSE(taken.empty());
	EXPECT_EQ(TakeCode(Register(kRedirect), taken).m_status, 400);

	// http only to this machine — and there on any port, which a program picks anew each time it listens.
	EXPECT_TRUE(Register("http://elsewhere.example/callback").empty());
	EXPECT_TRUE(Register("https://elsewhere.example/callback#part").empty());
	const std::string local = Register("http://127.0.0.1:33418/callback");
	ASSERT_FALSE(local.empty());
	EXPECT_EQ(Ask(Asked(ibHttp::Get, "/authorize", Encoded(SignInForm(local, "http://127.0.0.1:51004/callback")))).m_status, 200);
	EXPECT_EQ(Ask(Asked(ibHttp::Get, "/authorize", Encoded(SignInForm(local, "http://127.0.0.1:51004/other")))).m_status, 400);

	// A wrong password, last — a refused login holds the next one back a while: the page again, no code.
	const ibHttpResponse wrong = Answer(client, "wrong-secret");
	EXPECT_EQ(wrong.m_status, 200);
	EXPECT_TRUE(Header(wrong, "Location").empty());
}

// 4 - the rights
TEST_F(OAuthServerFix, AnAccountWhoseRolesDoNotGiveTheAssistantGetsNoCode)
{
	Keep(ibT("right-secret"), m_outside);
	const std::string client = Register(kRedirect);
	ASSERT_FALSE(client.empty());

	const ibHttpResponse refused = Answer(client, "right-secret");
	EXPECT_EQ(refused.m_status, 200) << "the page again, saying why";
	EXPECT_TRUE(Header(refused, "Location").empty());
	EXPECT_NE(refused.m_body.find("do not give the External connection and Assistant rights"), std::string::npos);
}

// 5 - a grant withdrawn
TEST_F(OAuthServerFix, AGrantWithdrawnAdmitsNobodyAndRenewsNothing)
{
	Keep(ibT("right-secret"), m_helper);
	std::string client;
	ibTokens tokens;
	ASSERT_TRUE(SignIn("right-secret", client, tokens));
	ibGuid grant;
	ASSERT_TRUE(Admitted(tokens.m_access, &grant));

	OAuth()->Withdraw(grant);
	EXPECT_FALSE(Admitted(tokens.m_access));
	EXPECT_EQ(Renew(client, tokens.m_refresh).m_status, 400);
	OAuth()->Withdraw(grant);   // not there any more: no refusal
}

namespace {

// The protocol's `serve`, as the web server writes it for a request under /trade/mcp over TLS (webserver/webServer.cpp).
ibDataNode ServeCall(const ibGuid& entry, const std::string& method, const std::string& rest, const std::string& body,
	const std::string& bearer = std::string())
{
	const std::string path = kPrefix + rest;
	ibDataNode params;
	params.SetValue(ibProtocol::ibServed::Address, entry.str());
	params.SetValue(ibProtocol::ibServed::Prefix, ibString::FromUTF8(kPrefix));
	params.SetValue(ibProtocol::ibServed::Method, ibMemoryBuffer(method.data(), method.size()));
	params.SetValue(ibProtocol::ibServed::Path, ibMemoryBuffer(path.data(), path.size()));
	params.SetValue(ibProtocol::ibServed::Query, ibMemoryBuffer());
	ibForm headers = { { "host", "example.org" }, { "content-type", "application/json" } };
	if (!bearer.empty())
		headers.emplace_back("authorization", "Bearer " + bearer);
	std::vector<ibDataValue> list;
	for (const auto& [name, value] : headers) {
		auto header = std::make_shared<ibDataNode>();
		header->SetValue(ibProtocol::ibServed::Name, ibMemoryBuffer(name.data(), name.size()));
		header->SetValue(ibProtocol::ibServed::Value, ibMemoryBuffer(value.data(), value.size()));
		list.push_back(ibDataValue::Child(header));
	}
	params.AddField(ibProtocol::ibServed::Headers, ibDataValue::Array(std::move(list)));
	params.SetValue(ibProtocol::ibServed::Body, ibMemoryBuffer(body.data(), body.size()));
	params.SetValue(ibProtocol::ibServed::Secure, true);
	return params;
}

std::string BytesOf(const ibDataNode& node, const char* field)
{
	const ibMemoryBuffer bytes = node.GetValue<ibMemoryBuffer>(field);
	return std::string(static_cast<const char*>(bytes.GetData()), bytes.GetDataLen());
}

std::string HeaderOf(const ibDataNode& result, const std::string& name)
{
	if (const auto list = result.FindField(ibProtocol::ibServed::Headers)) {
		for (const ibDataValue& item : list->AsArray()) {
			const std::optional<ibDataNode> header = item.AsChild();
			if (header && BytesOf(*header, ibProtocol::ibServed::Name) == name)
				return BytesOf(*header, ibProtocol::ibServed::Value);
		}
	}
	return std::string();
}

const std::string kInitialize = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{"
	"\"protocolVersion\":\"2025-03-26\",\"capabilities\":{},\"clientInfo\":{\"name\":\"test\",\"version\":\"1\"}}}";

} // namespace

// 6 - the kind
TEST_F(OAuthServerFix, TheBasesAssistantAddressLetsInWhoSignedIn)
{
	const ibServedKind* const kind = ibServedKind::Find(ibT("MCP"));
	ASSERT_NE(kind, nullptr) << "the kind registers itself with the engine";
	const std::vector<ibServedAddress> offers = kind->Offer();
	ASSERT_EQ(offers.size(), 1u);
	EXPECT_EQ(offers[0].m_path, ibString(ibT("mcp"))) << "the base's own, at mcp";

	// A session's entry lies under mcp/; the base's own where the administrator puts it.
	ibServedAddressRegistry* const registry = ibApplicationInstance::GetServedAddressRegistry();
	ASSERT_NE(registry, nullptr);
	ibServedAddress owned = offers[0];
	owned.m_owner = ibGuid::newGuid();
	ibString refusal;
	try {
		registry->Register(owned);
	}
	catch (const ibCoreException& err) {
		refusal = err.GetErrorDescription();
	}
	EXPECT_NE(refusal.Find(ibT("under mcp/")), ibNOT_FOUND) << refusal.ToStdString();
	const ibGuid id = registry->Register(offers[0]);

	Keep(ibT("right-secret"), m_helper);
	std::string client;
	ibTokens tokens;
	ASSERT_TRUE(SignIn("right-secret", client, tokens));

	ibClientHost host(ibApplicationInstance::Get());
	ibProtocol::ibRefusal refused = ibProtocol::ibRefusal::None;
	ibString error;

	// No token: 401, naming where to sign in — https, as the web server says it came.
	ibDataNode stranger;
	ASSERT_TRUE(host.Call(ibProtocol::ibMethod::Serve, ServeCall(id, ibHttp::Post, std::string(), kInitialize), stranger,
		refused, error)) << error.ToStdString();
	EXPECT_EQ(stranger.GetValue<std::int32_t>(ibProtocol::ibServed::Status), 401);
	EXPECT_EQ(HeaderOf(stranger, "WWW-Authenticate"),
		"Bearer realm=\"OES\", resource_metadata=\"" + kResource + "/.well-known/oauth-protected-resource\"");

	// The documents under it, through the same entry.
	ibDataNode document;
	ASSERT_TRUE(host.Call(ibProtocol::ibMethod::Serve, ServeCall(id, ibHttp::Get, "/.well-known/oauth-authorization-server",
		std::string()), document, refused, error)) << error.ToStdString();
	EXPECT_EQ(document.GetValue<std::int32_t>(ibProtocol::ibServed::Status), 200);
	EXPECT_EQ(StringOf(JsonOf(BytesOf(document, ibProtocol::ibServed::Body)), "issuer"), kResource);

	// With the token: the handshake, in a session of its own — nobody at it to greet.
	ibDataNode greeted;
	ASSERT_TRUE(host.Call(ibProtocol::ibMethod::Serve, ServeCall(id, ibHttp::Post, std::string(), kInitialize, tokens.m_access),
		greeted, refused, error)) << error.ToStdString();
	const std::string answer = BytesOf(greeted, ibProtocol::ibServed::Body);
	ASSERT_EQ(greeted.GetValue<std::int32_t>(ibProtocol::ibServed::Status), 200) << answer;
	const auto result = JsonOf(answer).FindChild("result");
	ASSERT_TRUE(result) << answer;
	const ibString instructions = result->GetValue<ibString>("instructions");
	EXPECT_NE(instructions.Find(ibT("signed in from outside")), ibNOT_FOUND) << instructions.ToStdString();
	EXPECT_EQ(instructions.Find(ibT("`chat_say` a greeting")), ibNOT_FOUND) << "no window, nobody to greet";
}
