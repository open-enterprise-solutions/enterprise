# Web addresses

A web server publishes a base under a name — `https://server/trade/` — and carries its clients there:
the page and `/trade/client`. What else the base answers under that name is the base's own list of
**web addresses**. Each entry is a path under the publication (`es/desk` is answered at
`/trade/es/desk` and under it), a **kind** — which code answers there — and, for a kind that answers for
one, the application's object it answers for.

## Why the list is the base's

A web server may publish one base on many machines, and a base may be published by many web servers.
Keeping the list in the base means one registration reaches every one of them: each web server asks the
base for its list when it publishes it and is told every change, and mounts or unmounts within seconds.
The web server keeps no copy of its own and decides nothing about an entry: it hands each request to the
base, as it came, and writes back what the base answers.

## Where it is kept

- **Kept entries** are registered by an administrator and live in the base (`sys_settings`, category
  *Web*) — they survive a restart, and every application server of the same base sees them.
- **A session's own entries** go with the session that registered them: a person's assistant in the
  browser.

## The kinds

| Kind | Entry | Answers |
|---|---|---|
| `HTTPService` | kept; offered for each HTTP service at `es/<RootURL>` | the service's module, a session per request ([http-services.md](http-services.md)) |
| `MCP` | a session's, registered from the browser's **Tools → Options…** at `mcp/<…>` | that person's assistant, `POST` with `Authorization: Bearer <key>` ([client-protocol.md](client-protocol.md#the-assistant)) |
| `MCP` | kept; offered at `mcp` | an assistant from outside, signed in as one of the base's users ([below](#an-assistant-from-outside)) |

A path is segments of letters, digits and `. _ ~ -`, with no slash at either end; the first segment is
never `client`. Two entries never have the same path. A kind nobody registered is refused, and so is an
entry its kind does not take.

## Publishing a base

**Administration → Web addresses…** in the studio opens the base on the web without a file being written by
hand. Above is its publication on this computer:

- **Publish** - the base is served under the name and the port written there, a folder's base or an
  application server's alike. The studio writes it into `web.conf` of the `web` folder beside the program and
  starts the web server, which goes on when the studio is closed. Pressed again, it takes the name or the
  port changed. The server reads its folder as it starts, so it is started again each time, and the person is
  asked first when it serves other bases too.
- **Stop** - the base is taken off; the web server goes with its last one.
- **Open in the browser**, **Copy the address** - the page as a person opens it, or the address of the chosen line.

The line under them says how the base stands: published and at which address, or not, or published and not
opened by the server, whose journal then says why. `web.run` beside `web.conf` names the server that
serves the folder; taken away, it asks that server to stop.

A computer that is to publish its bases after a restart has the web server as a service:
`webserver --install` ([browser-client.md](browser-client.md)).

## Doing it

- **Administration → Web addresses…** in the studio (the *Data administration* right): every address the base may
  answer at, whole, with a tick - what the application offers is registered by it, what is registered taken
  off. **Another address…** registers a path typed by hand.
- Over MCP, in the studio: `address_list`, `address_register`, `address_unregister`.
- On the wire: the client protocol's `addresses` and `serve` ([client-protocol.md](client-protocol.md#web-addresses)).

## An assistant from outside

An assistant with nobody at it - a claude.ai connector, any MCP client that signs in - works at the
base's own MCP address, `https://server/trade/mcp`, as one of the base's users.

- **Signing in** is OAuth 2.1 as MCP asks it. A call with no token is 401, its `WWW-Authenticate`
  naming `.well-known/oauth-protected-resource`; the server's metadata is at
  `.well-known/oauth-authorization-server`, under the address and at the site's root
  (`/.well-known/oauth-authorization-server/trade/mcp`); no OpenID discovery, no ID token. Under the address:
  `register` (dynamic registration, public clients), `authorize`, `token`.
- **The person** signs in on the base's own page with a user's name and password. The account's roles
  must give *External connection* and *Assistant*; reading the data needs *Data assistant* too.
- **PKCE with S256** is required. A client is sent back only to an address it registered: `https`
  anywhere, `http` to this machine on any port.
- **Tokens:** an access token lasts an hour; a refresh token is good once and gives a new pair. A grant
  that nobody renews for 30 days is forgotten. The base keeps the tokens' digests only (`sys_settings`,
  *Web*), so a token one application server issued works at every other.
- **Each grant works in a session of its own**, of the kind *Assistant* in Active Users. The session
  ends after 30 minutes idle and the grant stays. Ending the session from Active Users ends the grant;
  the assistant signs in again. If the account is removed, the grant goes with it.
- **Every call** asks for both rights again. No window: tools that open one (`report_show`,
  `window_run`) are refused, and no greeting comes first.
- **To stop an assistant:** end its session in Active Users, take either right off the account's roles,
  remove the account, or remove the address.
- **HTTPS:** the web server's own TLS, or a proxy in front that sets `X-Forwarded-Proto: https`.

## The web server's side

A request to a mounted address is queued and answered by a worker of the web server's own. Three keys
of `web.conf` bound it:

| Key | Default | What it bounds |
|---|---|---|
| `ServiceWorkers` | 8 | the workers that carry requests to the bases |
| `ServiceCalls` | 64 | the requests waiting or in flight; one more is answered 503 with `Retry-After: 5` |
| `ServiceWait` | 60 | seconds a request may take; past it the caller is answered 504 |

A base that cannot be reached answers 502. A path no entry has is 404, as before.

## Where it stops

- A kind is what a feature registers; the two above are the platform's.
- A 504 tells the caller, not the base: the base finishes the request it was handed.
- The list is edited in the studio; the browser does not show it.
