#ifndef __OAUTH_SERVER_H__
#define __OAUTH_SERVER_H__

// THE BASE'S AUTHORIZATION SERVER — how an assistant from outside (a claude.ai connector) comes in at the base's
// assistant address — the kind MCP, kept: the administrator's (frmserver/client/clientHost.cpp) — as one of the base's
// users. OAuth 2.1 as MCP asks it. Held by ibApplicationInstance as the list of addresses is, reached through
// ibApplicationInstance::GetOAuthServer.
//
// ⭐ THE ROAD, as the client walks it under the address (/trade/mcp):
//   - a call with no token is answered 401 (Unauthorized), its header naming the resource's metadata —
//     .well-known/oauth-protected-resource — which names this server; this server's own,
//     .well-known/oauth-authorization-server, names the doors below;
//   - register — the client registers itself (RFC 7591): a public client, its name, where it is sent back to;
//   - authorize — a page that asks the person for a user's name and password. The account let in, and its roles giving
//     External connection and Assistant, the person is sent back with a code;
//   - token — the code taken for an access token, an hour's, and a refresh token: PKCE's S256 proves it is the
//     client that asked (RFC 7636). A refresh token is taken for a new pair, and is dead after (rotation);
//   - every call after it — its bearer admitted (Admit): the grant it was issued under, and the user.
//
// ⭐ MAY THIS ACCOUNT — External connection and Assistant, asked of a session made for the asking with the account
// installed in it, as every right is asked: a right is the roles folded by a session. The calls ask it again, each.
//
// ⭐ A TOKEN IS KEPT AS ITS DIGEST (core/crypto/sessionToken.h), in a shared row of sys_settings with no user, as the web
// addresses are: the clients, the grants, the codes not taken yet. A write is made under the lock manager's key, the
// row read again first; a read is the row's, every time. Nothing is held in a process: a token one application server
// issued is good at the next, and a grant withdrawn is withdrawn everywhere.

#include "backend/appDataCtorToken.h"
#include "backend/backend.h"

#include "core/net/httpServer.h"   // ibHttpRequest, ibHttpResponse

class ibApplicationInstance;
class ibGuid;

class BACKEND_API ibOAuthServer {
public:

	explicit ibOAuthServer(ib::AppDataCtorToken owner);
	~ibOAuthServer();

	ibOAuthServer(const ibOAuthServer&) = delete;
	ibOAuthServer& operator=(const ibOAuthServer&) = delete;

	// THE DOORS UNDER THE ADDRESS — `prefix` the address (/trade/mcp), the request's path what follows it:
	// /.well-known/…, /register, /authorize, /token; anything else 404. What goes wrong is a status; it never throws.
	// On a thread that works for this base.
	ibHttpResponse Answer(const ibHttpRequest& request, const ibString& prefix) const;

	// THE CALL'S BEARER — the grant its access token was issued under, and the user it signed in as (none in a base with
	// no users). False — no grant has that token, or it has expired: the call is answered Unauthorized.
	bool Admit(const ibHttpRequest& request, ibGuid& grant, ibGuid& user) const;

	// A GRANT ENDED, its tokens with it — the session it worked in told to go (an administrator's kick), or the account it
	// names taken off: the assistant signs in again. A grant that is not there any more is no refusal.
	void Withdraw(const ibGuid& grant) const;

	// THE ANSWER TO A CALL NOT LET IN — 401, its header naming the resource's metadata under `prefix` (RFC 9728).
	static ibHttpResponse Unauthorized(const ibHttpRequest& request, const ibString& prefix);

	// THE ADDRESS AS THE CLIENT ASKED FOR IT — https when it came over TLS or a proxy in front says it did, the host it
	// named, `prefix`: the issuer, the resource, every door's address under it — and the link a file an assistant hands a
	// person is taken by (ibClientHost::AnswerMcp).
	static ibString AddressOf(const ibHttpRequest& request, const ibString& prefix);

private:

	ibApplicationInstance* const m_applicationInstance;
};

#endif // !__OAUTH_SERVER_H__
