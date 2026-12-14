////////////////////////////////////////////////////////////////////////////
//	Description : the base's authorization server — an assistant from outside signing in as one of its users
////////////////////////////////////////////////////////////////////////////

#include "oauthServer.h"

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/lock/lockHolder.h"
#include "backend/lock/lockManager.h"
#include "backend/metadataApplication.h"          // the rights asked: External connection, Assistant
#include "backend/session/session.h"
#include "backend/session/sessionException.h"     // a login told to wait
#include "backend/session/sessionRegistry.h"      // CreateSession<T> — its body; Attach
#include "backend/settings/settingsStorage.h"
#include "backend/userInfo.h"

#include "core/crypto/dataHash.h"
#include "core/crypto/sessionToken.h"
#include "core/serialize/dataBuilder.h"
#include "core/serialize/provider/jsonProvider.h"
#include "core/utils/base64.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <initializer_list>
#include <vector>

namespace {

//*******************************************************************************************
//*                                        The book                                         *
//*******************************************************************************************

// THE ROW — a shared row of sys_settings, no user, one well-known object: who may sign in at the base's assistant
// address, and who has.
const ibGuid kBookObject(ibT("6f617574-6867-7261-6e74-730000000000"));

ibSettingsKey BookKey()
{
	return ibSettingsKey(ibSettingsCategory::Web, kBookObject);
}

// The lock manager's key a change is made under, in every process of the base.
const ibString kBookLock = ibT("OAuthGrants");

// How long each lives: a code is taken at once, an access token is renewed by its refresh token, and a grant nobody
// renewed for a month is forgotten — the assistant signs in again.
constexpr std::int64_t kCodeLifeMs   = 2LL * 60 * 1000;
constexpr std::int64_t kAccessLifeMs = 60LL * 60 * 1000;
constexpr std::int64_t kGrantIdleMs  = 30LL * 24 * 60 * 60 * 1000;
// A client registers unasked, before anybody signs in: past this many, the oldest no grant names makes room.
constexpr std::size_t  kClientLimit   = 64;
// …and says at most this much of itself.
constexpr std::size_t  kRedirectLimit = 8;
constexpr std::size_t  kNameLimit     = 100;

// A REGISTERED CLIENT (RFC 7591) — a public one: it holds no secret, its PKCE proves it.
struct ibOAuthClient {
	ibString              m_id;
	ibString              m_name;
	std::vector<ibString> m_redirects;
	std::int64_t          m_issued = 0;
};

// A GRANT — a user's yes to a client: the digests of the two tokens it holds now.
struct ibOAuthGrant {
	ibGuid       m_id;
	ibString     m_client;
	ibGuid       m_user;           // none — a base with no users
	ibString     m_refresh;
	ibString     m_access;
	std::int64_t m_expires = 0;    // the access token's end
	std::int64_t m_renewed = 0;    // the last time its tokens were issued
};

// A CODE NOT TAKEN YET — what the person signed in for, waiting for the client to come with it.
struct ibOAuthCode {
	ibString     m_digest;
	ibString     m_client;
	ibGuid       m_user;
	ibString     m_redirect;
	ibString     m_challenge;      // PKCE's S256: BASE64URL(SHA-256(verifier))
	std::int64_t m_expires = 0;
};

struct ibOAuthBook {
	std::vector<ibOAuthClient> m_clients;
	std::vector<ibOAuthGrant>  m_grants;
	std::vector<ibOAuthCode>   m_codes;
};

std::int64_t NowMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// A list's nodes, as the row holds them.
std::vector<ibDataNode> Items(const ibDataNode& node, const char* name)
{
	std::vector<ibDataNode> items;
	if (const auto list = node.FindField(name)) {
		for (const ibDataValue& item : list->AsArray()) {
			if (std::optional<ibDataNode> child = item.AsChild())
				items.push_back(std::move(*child));
		}
	}
	return items;
}

ibDataValue List(std::vector<ibDataValue> items)
{
	return ibDataValue::Array(std::move(items));
}

// The row as it is: none — an empty book, nobody registered yet.
ibOAuthBook ReadBook(ibApplicationInstance* applicationInstance)
{
	ibOAuthBook book;
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage(applicationInstance);
	ibDataNode row;
	if (storage == nullptr || !storage->Restore(BookKey(), row))
		return book;
	for (const ibDataNode& item : Items(row, "Clients")) {
		ibOAuthClient client;
		client.m_id = item.GetValue<ibString>("Id");
		client.m_name = item.GetValue<ibString>("Name");
		if (const auto redirects = item.FindField("Redirects")) {
			for (const ibDataValue& redirect : redirects->AsArray())
				client.m_redirects.push_back(redirect.AsString());
		}
		client.m_issued = item.GetValue<std::int64_t>("Issued");
		book.m_clients.push_back(std::move(client));
	}
	for (const ibDataNode& item : Items(row, "Grants")) {
		ibOAuthGrant grant;
		grant.m_id = item.GetValue<ibGuid>("Id");
		grant.m_client = item.GetValue<ibString>("Client");
		grant.m_user = item.GetValue<ibGuid>("User");
		grant.m_refresh = item.GetValue<ibString>("Refresh");
		grant.m_access = item.GetValue<ibString>("Access");
		grant.m_expires = item.GetValue<std::int64_t>("Expires");
		grant.m_renewed = item.GetValue<std::int64_t>("Renewed");
		book.m_grants.push_back(std::move(grant));
	}
	for (const ibDataNode& item : Items(row, "Codes")) {
		ibOAuthCode code;
		code.m_digest = item.GetValue<ibString>("Digest");
		code.m_client = item.GetValue<ibString>("Client");
		code.m_user = item.GetValue<ibGuid>("User");
		code.m_redirect = item.GetValue<ibString>("Redirect");
		code.m_challenge = item.GetValue<ibString>("Challenge");
		code.m_expires = item.GetValue<std::int64_t>("Expires");
		book.m_codes.push_back(std::move(code));
	}
	return book;
}

void WriteBook(ibApplicationInstance* applicationInstance, const ibOAuthBook& book)
{
	ibSettingsStorage* const storage = ibApplicationInstance::GetSettingsStorage(applicationInstance);
	if (storage == nullptr)
		ibBackendException::Error(_("the base has no settings storage"));

	ibDataNode row;
	std::vector<ibDataValue> clients;
	for (const ibOAuthClient& client : book.m_clients) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue("Id", client.m_id);
		item->SetValue("Name", client.m_name);
		std::vector<ibDataValue> redirects;
		for (const ibString& redirect : client.m_redirects)
			redirects.push_back(ibDataValue::String(redirect));
		item->AddField("Redirects", List(std::move(redirects)));
		item->SetValue("Issued", client.m_issued);
		clients.push_back(ibDataValue::Child(item));
	}
	row.AddField("Clients", List(std::move(clients)));

	std::vector<ibDataValue> grants;
	for (const ibOAuthGrant& grant : book.m_grants) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue("Id", grant.m_id);
		item->SetValue("Client", grant.m_client);
		if (grant.m_user.isValid())
			item->SetValue("User", grant.m_user);
		item->SetValue("Refresh", grant.m_refresh);
		item->SetValue("Access", grant.m_access);
		item->SetValue("Expires", grant.m_expires);
		item->SetValue("Renewed", grant.m_renewed);
		grants.push_back(ibDataValue::Child(item));
	}
	row.AddField("Grants", List(std::move(grants)));

	std::vector<ibDataValue> codes;
	for (const ibOAuthCode& code : book.m_codes) {
		auto item = std::make_shared<ibDataNode>();
		item->SetValue("Digest", code.m_digest);
		item->SetValue("Client", code.m_client);
		if (code.m_user.isValid())
			item->SetValue("User", code.m_user);
		item->SetValue("Redirect", code.m_redirect);
		item->SetValue("Challenge", code.m_challenge);
		item->SetValue("Expires", code.m_expires);
		codes.push_back(ibDataValue::Child(item));
	}
	row.AddField("Codes", List(std::move(codes)));

	if (!storage->Save(BookKey(), row))
		ibBackendException::Error(ibT("the assistants' sign-ins were not written"));
}

// What has run out, dropped: codes past their minutes, grants nobody renewed for a month. True — something was.
bool Prune(ibOAuthBook& book, std::int64_t now)
{
	const std::size_t before = book.m_codes.size() + book.m_grants.size();
	std::erase_if(book.m_codes, [now](const ibOAuthCode& code) { return code.m_expires <= now; });
	std::erase_if(book.m_grants, [now](const ibOAuthGrant& grant) { return grant.m_renewed + kGrantIdleMs <= now; });
	return book.m_codes.size() + book.m_grants.size() != before;
}

// ⭐ A CHANGE TO THE BOOK — under the lock every process of the base takes, the row read again first and what has run
// out dropped; written back when the change says it changed something. Throws what the storage and the lock throw.
void ChangeBook(ibApplicationInstance* applicationInstance, const std::function<bool(ibOAuthBook& book, std::int64_t now)>& change)
{
	ibLockManager* const locks = ibApplicationInstance::GetLockManager(applicationInstance);
	if (locks == nullptr)
		ibBackendException::Error(ibT("the base is not open"));
	ibSingleLockHolder holder(ibT("Assistant sign-in"));
	ibLockHandle claim = locks->Acquire({ ibLockItem::ForNamespace(kBookLock) }, {}, &holder);

	const std::int64_t now = NowMs();
	ibOAuthBook book = ReadBook(applicationInstance);
	const bool pruned = Prune(book, now);
	if (change(book, now) || pruned)
		WriteBook(applicationInstance, book);
}

const ibOAuthClient* FindClient(const ibOAuthBook& book, const ibString& id)
{
	const auto found = std::find_if(book.m_clients.begin(), book.m_clients.end(),
		[&id](const ibOAuthClient& client) { return !id.IsEmpty() && client.m_id == id; });
	return found != book.m_clients.end() ? &*found : nullptr;
}

//*******************************************************************************************
//*                                 Tokens, proofs, addresses                               *
//*******************************************************************************************

// A TOKEN DRAWN — its text, handed out once, and its digest, which is all that is kept. False when the platform gave
// no randomness.
bool Draw(ibString& token, ibString& digest)
{
	const std::vector<unsigned char> raw = ibSessionToken::Generate();
	if (raw.size() != ibSessionToken::kBytes)
		return false;
	token = ibSessionToken::Hex(raw.data(), raw.size());
	digest = ibSessionToken::HashHex(raw.data(), raw.size());
	return !token.IsEmpty() && !digest.IsEmpty();
}

// …and a token presented, its digest; empty when it is no token. A digest is compared as it is: where two digests part
// says nothing of the token behind either.
ibString DigestOf(const ibString& token)
{
	unsigned char raw[ibSessionToken::kBytes];
	return ibSessionToken::ParseHex(token, raw) ? ibSessionToken::HashHex(raw, ibSessionToken::kBytes) : ibString();
}

// A letter or a digit of ASCII — what the RFCs below mean by ALPHA / DIGIT. std::isalnum asks the locale, which may say
// yes to a byte past ASCII.
bool IsAlnum(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// RFC 3986 § 2.3: the unreserved characters — a verifier's alphabet (RFC 7636 § 4.1), and what a query's value keeps.
bool IsUnreserved(char c)
{
	return IsAlnum(c) || c == '-' || c == '.' || c == '_' || c == '~';
}

// RFC 7636 § 4.6: the verifier proves the code is the client's that asked for it — BASE64URL(SHA-256(verifier)) is the
// challenge it sent. A verifier is 43 to 128 of the unreserved characters.
bool Proves(const std::string& verifier, const ibString& challenge)
{
	if (verifier.size() < 43 || verifier.size() > 128)
		return false;
	if (!std::all_of(verifier.begin(), verifier.end(), IsUnreserved))
		return false;
	ibDataHash hash(ibDataHash::Function::SHA256);
	hash.Append(verifier.data(), verifier.size());
	const ibMemoryBuffer sum = hash.GetSum();
	std::string encoded;
	ibBase64::Append(encoded, sum.GetData(), sum.GetDataLen());
	// …in the URL's alphabet, with no padding (RFC 4648 § 5).
	std::replace(encoded.begin(), encoded.end(), '+', '-');
	std::replace(encoded.begin(), encoded.end(), '/', '_');
	while (!encoded.empty() && encoded.back() == '=')
		encoded.pop_back();
	return !challenge.IsEmpty() && ibString::FromUTF8(encoded) == challenge;
}

// A HOST AS A REQUEST NAMES IT — a name or an address and a port: it is printed into the addresses below and into a
// header, so nothing else is let through.
bool IsHost(const std::string& host)
{
	return !host.empty() && host.size() <= 255 && std::all_of(host.begin(), host.end(), [](char c) {
		return IsAlnum(c) || c == '.' || c == '-' || c == ':' || c == '[' || c == ']';
	});
}

// THE ADDRESS AS THE CLIENT ASKED FOR IT — https when it came over TLS or a proxy in front says it did, the host it
// named, the prefix: the issuer, the resource, and every door's address under it.
ibString AddressOf(const ibHttpRequest& request, const ibString& prefix)
{
	const bool secure = request.m_secure || request.GetHeader("x-forwarded-proto") == "https";
	return ibString::FromUTF8((secure ? "https://" : "http://") + request.GetHeader("host")) + prefix;
}

// THE RESOURCE A CLIENT NAMES (RFC 8707) — this address: its path is the prefix. Its scheme and its host are not held
// to the request's, which a proxy in front may have changed. None named is this one.
bool IsThisResource(const ibString& resource, const ibString& prefix)
{
	if (resource.IsEmpty())
		return true;
	const std::string uri = resource.ToUtf8();
	const std::size_t scheme = uri.find("://");
	if (scheme == std::string::npos)
		return false;
	const std::size_t from = uri.find('/', scheme + 3);
	std::string path = from != std::string::npos ? uri.substr(from) : std::string();
	path.resize(std::min(path.size(), path.find_first_of("?#")));
	while (path.size() > 1 && path.back() == '/')
		path.pop_back();
	return ibString::FromUTF8(path).CmpNoCase(prefix) == 0;
}

// An address's host (RFC 3986 § 3.2.2) in lower case, its port taken off: [::1]:8080 is [::1].
std::string HostOf(const std::string& uri)
{
	const std::size_t scheme = uri.find("://");
	if (scheme == std::string::npos)
		return std::string();
	const std::size_t from = scheme + 3;
	std::string host = uri.substr(from, uri.find_first_of("/?#", from) - from);
	const std::size_t colon = host.rfind(':');
	if (colon != std::string::npos && host.find(']', colon) == std::string::npos)
		host.resize(colon);
	for (char& c : host)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return host;
}

bool IsLoopback(const std::string& uri)
{
	const std::string host = HostOf(uri);
	return uri.starts_with("http://") && (host == "localhost" || host == "127.0.0.1" || host == "[::1]");
}

// WHERE A CLIENT MAY BE SENT BACK — https anywhere, http only to this machine (a program's own listener, RFC 8252
// § 7.3); never with a fragment, a space or a control character: it goes into a header as it is.
bool IsRedirect(const std::string& uri)
{
	if (uri.size() > 2048 || uri.find('#') != std::string::npos)
		return false;
	if (std::any_of(uri.begin(), uri.end(), [](unsigned char c) { return c <= 0x20 || c == 0x7f; }))
		return false;
	if (uri.starts_with("https://"))
		return !HostOf(uri).empty();
	return IsLoopback(uri);
}

// …and one asked for, against one registered: the same text — or, on this machine, the same but the port, which a
// program picks anew each time it listens (RFC 8252 § 7.3).
bool SameRedirect(const ibString& registered, const ibString& given)
{
	if (registered == given)
		return true;
	const std::string a = registered.ToUtf8();
	const std::string b = given.ToUtf8();
	if (!IsLoopback(a) || !IsLoopback(b))
		return false;
	const auto unported = [](const std::string& uri) {
		const std::size_t from = uri.find("://") + 3;
		const std::size_t end = std::min(uri.find_first_of("/?#", from), uri.size());
		return uri.substr(0, from) + HostOf(uri) + uri.substr(end);
	};
	return unported(a) == unported(b);
}

// A query's value escaped — every byte but the unreserved (RFC 3986 § 2.3).
void AppendEscaped(std::string& out, const std::string& text)
{
	static const char s_hex[] = "0123456789ABCDEF";
	for (const char c : text) {
		if (IsUnreserved(c)) {
			out += c;
			continue;
		}
		const unsigned char byte = c;
		out += '%';
		out += s_hex[byte >> 4];
		out += s_hex[byte & 15];
	}
}

// A text in a page — the five characters that mean something there escaped.
void AppendHtml(std::string& out, const ibString& text)
{
	for (const char c : text.ToUtf8()) {
		switch (c) {
		case '&':  out += "&amp;";  break;
		case '<':  out += "&lt;";   break;
		case '>':  out += "&gt;";   break;
		case '"':  out += "&quot;"; break;
		case '\'': out += "&#39;";  break;
		default:   out += c;        break;
		}
	}
}

//*******************************************************************************************
//*                                        Answers                                          *
//*******************************************************************************************

ibHttpResponse Status(int status, const char* allow = nullptr)
{
	ibHttpResponse response;
	response.m_status = status;
	if (allow != nullptr)
		response.m_headers.emplace_back("Allow", allow);
	return response;
}

// A node as the JSON a client of OAuth reads — never cached: it may carry a token.
ibHttpResponse Json(int status, const ibDataNode& node)
{
	ibJsonProvider json;
	json.SetCompact(true);
	ibString text;
	json.Write(node, text);
	ibHttpResponse response;
	response.m_status = status;
	response.SetText(text, "application/json");
	response.m_headers.emplace_back("Cache-Control", "no-store");
	return response;
}

ibDataValue Strings(std::initializer_list<const char*> items)
{
	std::vector<ibDataValue> values;
	for (const char* item : items)
		values.push_back(ibDataValue::String(ibString::FromUTF8(item)));
	return List(std::move(values));
}

// AN OAUTH REFUSAL (RFC 6749 § 5.2) — its code, and what to make of it.
ibHttpResponse Refuse(int status, const char* error, const char* description = nullptr)
{
	ibDataNode node;
	node.AddField("error", ibDataValue::String(ibString::FromUTF8(error)));
	if (description != nullptr)
		node.AddField("error_description", ibDataValue::String(ibString::FromUTF8(description)));
	return Json(status, node);
}

// THE CLIENT SENT BACK — to the address it registered, with what it is told: a code and its state, or an error and it.
// A value that is empty is not told.
ibHttpResponse SendBack(const ibString& redirect, std::initializer_list<std::pair<const char*, std::string>> told)
{
	std::string location = redirect.ToUtf8();
	char separator = location.find('?') == std::string::npos ? '?' : '&';
	for (const auto& [name, value] : told) {
		if (value.empty())
			continue;
		location += separator;
		location += name;
		location += '=';
		AppendEscaped(location, value);
		separator = '&';
	}
	ibHttpResponse response;
	response.m_status = 302;
	response.m_headers.emplace_back("Location", location);
	response.m_headers.emplace_back("Cache-Control", "no-store");
	return response;
}

// WHAT A DOOR WAS ASKED — a GET's query, a POST's form: application/x-www-form-urlencoded is the query's own grammar.
class ibAsked {
public:

	explicit ibAsked(const ibHttpRequest& request)
	{
		m_form.m_query = request.m_method == ibHttp::Post ? request.m_body : request.m_query;
	}

	ibString operator[](const char* name) const { return ibString::FromUTF8(m_form.GetParameter(name)); }

private:
	ibHttpRequest m_form;
};

// The application as a person knows it — its synonym, else its name; else the base's.
ibString ApplicationTitle(ibApplicationInstance* applicationInstance)
{
	if (const ibMetaDataApplicationBase* const metaData = ibApplicationInstance::GetActiveMetaData(applicationInstance)) {
		if (const ibValueMetaObjectApplication* const root = metaData->GetRootMetaObject()) {
			const ibString synonym = root->GetSynonym();
			return synonym.IsEmpty() ? root->GetName() : synonym;
		}
	}
	return applicationInstance->GetInstanceName();
}

// THE PAGE — the application's name over what it says; never cached, never framed (a page that takes a password is
// not to be laid under another's), and nothing on it runs.
ibHttpResponse Page(ibApplicationInstance* applicationInstance, int status, const std::string& content)
{
	std::string page = "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
		"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><title>";
	AppendHtml(page, ApplicationTitle(applicationInstance));
	page += "</title><style>"
		"body{font-family:system-ui,-apple-system,'Segoe UI',sans-serif;background:#f3f3f1;color:#222;margin:0;"
		"display:flex;min-height:100vh;align-items:center;justify-content:center}"
		"main{background:#fff;padding:28px 32px;border-radius:8px;box-shadow:0 1px 4px rgba(0,0,0,.14);width:340px}"
		"h1{font-size:20px;margin:0 0 12px}p{font-size:14px;line-height:1.45;margin:8px 0}"
		"label{display:block;font-size:13px;margin:16px 0 4px}"
		"input{width:100%;box-sizing:border-box;padding:8px;font-size:15px;border:1px solid #bbb;border-radius:4px}"
		"button{margin-top:22px;width:100%;padding:10px;font-size:15px;border:0;border-radius:4px;background:#2d5c8a;"
		"color:#fff;cursor:pointer}.refusal{color:#b3261e}"
		"</style></head><body><main><h1>";
	AppendHtml(page, ApplicationTitle(applicationInstance));
	page += "</h1>";
	page += content;
	page += "</main></body></html>";

	ibHttpResponse response;
	response.m_status = status;
	response.SetContent(std::move(page), "text/html; charset=utf-8");
	response.m_headers.emplace_back("Cache-Control", "no-store");
	response.m_headers.emplace_back("X-Frame-Options", "DENY");
	response.m_headers.emplace_back("Content-Security-Policy", "default-src 'none'; style-src 'unsafe-inline'; frame-ancestors 'none'");
	response.m_headers.emplace_back("Referrer-Policy", "no-referrer");
	return response;
}

ibHttpResponse RefusalPage(ibApplicationInstance* applicationInstance, const ibString& refusal)
{
	std::string content = "<p class=\"refusal\">";
	AppendHtml(content, refusal);
	content += "</p>";
	return Page(applicationInstance, 400, content);
}

// THE PAGE THAT ASKS — who asks and where the person is sent back after; the last try's refusal; the form, carrying
// what the client asked for back to the same door.
ibHttpResponse LoginPage(ibApplicationInstance* applicationInstance, const ibAsked& asked, const ibOAuthClient& client,
	const ibString& redirect, const ibString& user, const ibString& refusal)
{
	std::string content = "<p>";
	AppendHtml(content, ibString::Format(_("%s asks to work in this application as you: with your roles' rights, and no others."),
		client.m_name.IsEmpty() ? client.m_id : client.m_name));
	content += "</p><p>";
	AppendHtml(content, ibString::Format(_("Once you log in, you are sent back to %s."), ibString::FromUTF8(HostOf(redirect.ToUtf8()))));
	content += "</p>";
	if (!refusal.IsEmpty()) {
		content += "<p class=\"refusal\">";
		AppendHtml(content, refusal);
		content += "</p>";
	}
	content += "<form method=\"post\" action=\"authorize\"><label for=\"user\">";
	AppendHtml(content, _("User"));
	content += "</label><input id=\"user\" name=\"username\" autocomplete=\"username\" autofocus value=\"";
	AppendHtml(content, user);
	content += "\"><label for=\"password\">";
	AppendHtml(content, _("Password"));
	content += "</label><input id=\"password\" name=\"password\" type=\"password\" autocomplete=\"current-password\">";
	for (const char* name : { "response_type", "client_id", "state", "code_challenge", "code_challenge_method", "resource" }) {
		content += "<input type=\"hidden\" name=\"";
		content += name;
		content += "\" value=\"";
		AppendHtml(content, asked[name]);
		content += "\">";
	}
	content += "<input type=\"hidden\" name=\"redirect_uri\" value=\"";
	AppendHtml(content, redirect);
	content += "\"><button type=\"submit\">";
	AppendHtml(content, _("Log in"));
	content += "</button></form>";
	return Page(applicationInstance, 200, content);
}

// ⭐ WHO SIGNS IN, AND MAY THEY LET AN ASSISTANT IN — let into a session made for the asking by name and password and
// brought up, as every login is (ibSessionRegistry::Attach: the check, held back a while after a refused one, the start),
// then External connection and Assistant asked of it as every right is (a right is the roles a session folded), and the
// session ended at once. A base with no users keeps nobody out. The refusal the person is shown, or none — let in,
// `user` the account (none in a base with no users). A base that cannot ask throws.
ibString Admits(ibApplicationInstance* applicationInstance, const ibString& name, const ibString& password,
	const ibString& address, ibGuid& user)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(applicationInstance);
	if (registry == nullptr)
		ibBackendException::Error(_("appData unavailable"));
	ibSessionHolder holder = applicationInstance->CreateSession<ibSession>(ibSessionKind::Assistant,
		ibGuid(ibGuid::newGuid()).str(), address);
	if (!holder)
		ibBackendException::Error(_("appData unavailable"));
	ibSession* const session = holder.Get();
	ibString refusal;
	session->Submit([&]() {
		if (!registry->Attach(session, name, password)) {
			refusal = _("Wrong user or password entered!");
			return;
		}
		// The application the session took, held by it while it is asked.
		const ibMetaDataApplicationBase* const metaData = session->GetMetaData();
		if (metaData == nullptr || !metaData->AccessRight_ExternalConnection() || !metaData->AccessRight_Assistant())
			refusal = _("This account's roles do not give the External connection and Assistant rights.");
		else if (session->GetUserInfo().IsOk())
			user = ibGuid(session->GetUserInfo().m_strUserGuid);
	}).get();
	return refusal;
}

// .well-known/oauth-protected-resource (RFC 9728) — this address, and the server that lets one in to it: the same.
ibHttpResponse ProtectedResource(const ibHttpRequest& request, const ibString& prefix)
{
	if (request.m_method != ibHttp::Get)
		return Status(405, ibHttp::Get);
	const ibString address = AddressOf(request, prefix);
	ibDataNode node;
	node.AddField("resource", ibDataValue::String(address));
	node.AddField("authorization_servers", List({ ibDataValue::String(address) }));
	node.AddField("bearer_methods_supported", Strings({ "header" }));
	return Json(200, node);
}

// .well-known/oauth-authorization-server (RFC 8414) — the doors, and what they take. MCP asks a server for this or
// OpenID's discovery, and its clients read both: no openid-configuration, whose document promises an ID token, the
// keys it is signed with, and nothing of it is here.
ibHttpResponse AuthorizationServer(const ibHttpRequest& request, const ibString& prefix)
{
	if (request.m_method != ibHttp::Get)
		return Status(405, ibHttp::Get);
	const ibString issuer = AddressOf(request, prefix);
	ibDataNode node;
	node.AddField("issuer", ibDataValue::String(issuer));
	node.AddField("authorization_endpoint", ibDataValue::String(issuer + ibT("/authorize")));
	node.AddField("token_endpoint", ibDataValue::String(issuer + ibT("/token")));
	node.AddField("registration_endpoint", ibDataValue::String(issuer + ibT("/register")));
	node.AddField("response_types_supported", Strings({ "code" }));
	node.AddField("grant_types_supported", Strings({ "authorization_code", "refresh_token" }));
	node.AddField("code_challenge_methods_supported", Strings({ "S256" }));
	node.AddField("token_endpoint_auth_methods_supported", Strings({ "none" }));
	return Json(200, node);
}

// register (RFC 7591) — a public client: its name and the addresses it is sent back to, nothing kept of the rest.
ibHttpResponse Register(ibApplicationInstance* applicationInstance, const ibHttpRequest& request)
{
	if (request.m_method != ibHttp::Post)
		return Status(405, ibHttp::Post);
	ibDataNode asked;
	try {
		if (!ibJsonProvider().Read(request.GetText(), asked))
			return Refuse(400, "invalid_client_metadata");
	}
	catch (const ibCoreException&) {
		return Refuse(400, "invalid_client_metadata");
	}

	ibOAuthClient client;
	client.m_id = ibGuid(ibGuid::newGuid()).str();
	client.m_name = asked.GetValue<ibString>("client_name").Left(kNameLimit);
	if (const auto redirects = asked.FindField("redirect_uris")) {
		for (const ibDataValue& redirect : redirects->AsArray()) {
			const ibString uri = redirect.AsString();
			if (client.m_redirects.size() == kRedirectLimit || !IsRedirect(uri.ToUtf8()))
				return Refuse(400, "invalid_redirect_uri", "https, or http to this machine; no fragment");
			client.m_redirects.push_back(uri);
		}
	}
	if (client.m_redirects.empty())
		return Refuse(400, "invalid_redirect_uri", "no redirect_uris");

	bool kept = false;
	ChangeBook(applicationInstance, [&](ibOAuthBook& book, std::int64_t now) {
		if (book.m_clients.size() >= kClientLimit) {
			auto oldest = book.m_clients.end();
			for (auto it = book.m_clients.begin(); it != book.m_clients.end(); ++it) {
				const bool granted = std::any_of(book.m_grants.begin(), book.m_grants.end(),
					[&it](const ibOAuthGrant& grant) { return grant.m_client == it->m_id; });
				if (!granted && (oldest == book.m_clients.end() || it->m_issued < oldest->m_issued))
					oldest = it;
			}
			if (oldest == book.m_clients.end())
				return false;
			book.m_clients.erase(oldest);
		}
		client.m_issued = now;
		book.m_clients.push_back(client);
		kept = true;
		return true;
	});
	if (!kept)
		return Status(503);

	std::vector<ibDataValue> redirects;
	for (const ibString& redirect : client.m_redirects)
		redirects.push_back(ibDataValue::String(redirect));
	ibDataNode node;
	node.AddField("client_id", ibDataValue::String(client.m_id));
	node.AddField("client_id_issued_at", ibDataValue::Int(client.m_issued / 1000));
	node.AddField("client_name", ibDataValue::String(client.m_name));
	node.AddField("redirect_uris", List(std::move(redirects)));
	node.AddField("grant_types", Strings({ "authorization_code", "refresh_token" }));
	node.AddField("response_types", Strings({ "code" }));
	node.AddField("token_endpoint_auth_method", ibDataValue::String(ibT("none")));
	return Json(201, node);
}

// authorize — a GET is the page, a POST the person's answer to it. What cannot be trusted to send anybody back to — a
// client not registered, an address it did not register — is said on the page; the rest is said to the client
// (RFC 6749 § 4.1.2.1).
ibHttpResponse Authorize(ibApplicationInstance* applicationInstance, const ibHttpRequest& request, const ibString& prefix)
{
	if (request.m_method != ibHttp::Get && request.m_method != ibHttp::Post)
		return Status(405, "GET, POST");
	const ibAsked asked(request);
	const ibOAuthBook book = ReadBook(applicationInstance);
	const ibOAuthClient* const client = FindClient(book, asked["client_id"]);
	if (client == nullptr)
		return RefusalPage(applicationInstance, _("This assistant is not registered here: add it again."));
	ibString redirect = asked["redirect_uri"];
	if (redirect.IsEmpty() && client->m_redirects.size() == 1)
		redirect = client->m_redirects.front();
	else if (std::none_of(client->m_redirects.begin(), client->m_redirects.end(),
		[&redirect](const ibString& registered) { return SameRedirect(registered, redirect); }))
		return RefusalPage(applicationInstance, _("The address to send you back to is not one this assistant registered."));

	const std::string state = asked["state"].ToUtf8();
	if (asked["response_type"] != "code")
		return SendBack(redirect, { { "error", "unsupported_response_type" }, { "state", state } });
	if (asked["code_challenge"].IsEmpty() || asked["code_challenge_method"] != "S256")
		return SendBack(redirect, { { "error", "invalid_request" }, { "error_description", "PKCE with S256 is required" },
			{ "state", state } });
	if (!IsThisResource(asked["resource"], prefix))
		return SendBack(redirect, { { "error", "invalid_target" }, { "state", state } });
	if (request.m_method == ibHttp::Get)
		return LoginPage(applicationInstance, asked, *client, redirect, ibString(), ibString());

	// ⭐ THE PERSON'S ANSWER — the login, then the rights; a login told to wait is said on the page, as the client's
	// window says it.
	const ibString user = asked["username"];
	ibGuid signedIn;
	ibString refusal;
	try {
		refusal = Admits(applicationInstance, user, asked["password"], request.m_address, signedIn);
	}
	catch (const ibBackendSessionException& err) {
		if (err.GetKind() != ibBackendSessionException::Kind::LoginThrottled)
			throw;
		refusal = err.GetErrorDescription();
	}
	if (!refusal.IsEmpty())
		return LoginPage(applicationInstance, asked, *client, redirect, user, refusal);

	ibString code, digest;
	if (!Draw(code, digest))
		return Status(503);
	ChangeBook(applicationInstance, [&](ibOAuthBook& changed, std::int64_t now) {
		ibOAuthCode waiting;
		waiting.m_digest = digest;
		waiting.m_client = client->m_id;
		waiting.m_user = signedIn;
		waiting.m_redirect = redirect;
		waiting.m_challenge = asked["code_challenge"];
		waiting.m_expires = now + kCodeLifeMs;
		changed.m_codes.push_back(std::move(waiting));
		return true;
	});
	return SendBack(redirect, { { "code", code.ToUtf8() }, { "state", state } });
}

// token — a code taken for a pair of tokens, or a refresh token for a new pair; the one taken is dead after.
ibHttpResponse Token(ibApplicationInstance* applicationInstance, const ibHttpRequest& request, const ibString& prefix)
{
	if (request.m_method != ibHttp::Post)
		return Status(405, ibHttp::Post);
	const ibAsked asked(request);
	const ibString kind = asked["grant_type"];
	const bool byCode = kind == "authorization_code";
	if (!byCode && kind != "refresh_token")
		return Refuse(400, "unsupported_grant_type");
	if (!IsThisResource(asked["resource"], prefix))
		return Refuse(400, "invalid_target");

	ibString access, accessDigest, refresh, refreshDigest;
	if (!Draw(access, accessDigest) || !Draw(refresh, refreshDigest))
		return Status(503);
	const ibString given = DigestOf(asked[byCode ? "code" : "refresh_token"]);
	const ibString clientId = asked["client_id"];
	const ibString redirect = asked["redirect_uri"];

	bool issued = false;
	ChangeBook(applicationInstance, [&](ibOAuthBook& book, std::int64_t now) {
		if (given.IsEmpty())
			return false;
		if (byCode) {
			const auto found = std::find_if(book.m_codes.begin(), book.m_codes.end(),
				[&given](const ibOAuthCode& code) { return code.m_digest == given; });
			if (found == book.m_codes.end())
				return false;
			// A code is taken once, whatever comes of it.
			const ibOAuthCode code = *found;
			book.m_codes.erase(found);
			if (code.m_client != clientId || (!redirect.IsEmpty() && redirect != code.m_redirect)
				|| !Proves(asked["code_verifier"].ToUtf8(), code.m_challenge))
				return true;
			ibOAuthGrant grant;
			grant.m_id = ibGuid::newGuid();
			grant.m_client = code.m_client;
			grant.m_user = code.m_user;
			grant.m_refresh = refreshDigest;
			grant.m_access = accessDigest;
			grant.m_expires = now + kAccessLifeMs;
			grant.m_renewed = now;
			book.m_grants.push_back(std::move(grant));
			issued = true;
			return true;
		}
		const auto found = std::find_if(book.m_grants.begin(), book.m_grants.end(),
			[&given](const ibOAuthGrant& grant) { return grant.m_refresh == given; });
		if (found == book.m_grants.end() || (!clientId.IsEmpty() && found->m_client != clientId))
			return false;
		found->m_refresh = refreshDigest;
		found->m_access = accessDigest;
		found->m_expires = now + kAccessLifeMs;
		found->m_renewed = now;
		issued = true;
		return true;
	});
	if (!issued)
		return Refuse(400, "invalid_grant");

	ibDataNode node;
	node.AddField("access_token", ibDataValue::String(access));
	node.AddField("token_type", ibDataValue::String(ibT("Bearer")));
	node.AddField("expires_in", ibDataValue::Int(kAccessLifeMs / 1000));
	node.AddField("refresh_token", ibDataValue::String(refresh));
	return Json(200, node);
}

} // namespace

//*******************************************************************************************
//*                                     ibOAuthServer                                       *
//*******************************************************************************************

ibOAuthServer::ibOAuthServer(ib::AppDataCtorToken owner) :
	m_applicationInstance(owner.GetApplicationInstance())
{
}

ibOAuthServer::~ibOAuthServer() = default;

ibHttpResponse ibOAuthServer::Answer(const ibHttpRequest& request, const ibString& prefix) const
{
	const ibString path = ibString::FromUTF8(request.m_path);
	if (path.length() < prefix.length())
		return Status(404);
	if (!IsHost(request.GetHeader("host")))
		return Status(400);
	const ibString rest = path.Mid(prefix.length());
	try {
		if (rest == ibT("/.well-known/oauth-protected-resource"))
			return ProtectedResource(request, prefix);
		if (rest == ibT("/.well-known/oauth-authorization-server"))
			return AuthorizationServer(request, prefix);
		if (rest == ibT("/register"))
			return Register(m_applicationInstance, request);
		if (rest == ibT("/authorize"))
			return Authorize(m_applicationInstance, request, prefix);
		if (rest == ibT("/token"))
			return Token(m_applicationInstance, request, prefix);
	}
	catch (const ibCoreException& err) {
		ibJournalError(ibT("oauth"), ibT("%s %s: %s"), ibString::FromUTF8(request.m_method), path, err.GetErrorDescription());
		return Status(503);
	}
	return Status(404);
}

bool ibOAuthServer::Admit(const ibHttpRequest& request, ibGuid& grant, ibGuid& user) const
{
	const ibString given = ibString::FromUTF8(request.GetHeader("authorization"));
	if (!given.StartsWith(ibT("Bearer ")))
		return false;
	const ibString digest = DigestOf(given.Mid(7).Trim(true).Trim(false));
	if (digest.IsEmpty())
		return false;
	try {
		const ibOAuthBook book = ReadBook(m_applicationInstance);
		const std::int64_t now = NowMs();
		for (const ibOAuthGrant& held : book.m_grants) {
			if (held.m_access == digest && now < held.m_expires) {
				grant = held.m_id;
				user = held.m_user;
				return true;
			}
		}
	}
	catch (const ibCoreException& err) {
		ibJournalError(ibT("oauth"), ibT("a bearer could not be looked up: %s"), err.GetErrorDescription());
	}
	return false;
}

void ibOAuthServer::Withdraw(const ibGuid& grant) const
{
	try {
		ChangeBook(m_applicationInstance, [&grant](ibOAuthBook& book, std::int64_t) {
			return std::erase_if(book.m_grants, [&grant](const ibOAuthGrant& held) { return held.m_id == grant; }) > 0;
		});
	}
	catch (const ibCoreException& err) {
		ibJournalError(ibT("oauth"), ibT("the grant %s was not withdrawn: %s"), grant.str(), err.GetErrorDescription());
	}
}

ibHttpResponse ibOAuthServer::Unauthorized(const ibHttpRequest& request, const ibString& prefix)
{
	ibHttpResponse response;
	response.m_status = 401;
	std::string challenge = "Bearer realm=\"OES\"";
	if (IsHost(request.GetHeader("host")))
		challenge += ", resource_metadata=\"" + AddressOf(request, prefix).ToUtf8() + "/.well-known/oauth-protected-resource\"";
	response.m_headers.emplace_back("WWW-Authenticate", challenge);
	response.SetContent("{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32001,\"message\":"
		"\"Unauthorized: sign in at this address (OAuth) - the header names where.\"}}", "application/json");
	return response;
}
