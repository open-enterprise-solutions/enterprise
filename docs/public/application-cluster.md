# The application cluster

**What.** `appcluster` serves the bases of a **server folder**: for each base it starts one or more
application servers (`appserver --worker=<base> --route=<n>`), holds the one port every client comes in
by, and carries each client to a server of its base. It runs as a console program or as a service of
the system. `appcluster-console` adds, changes and takes away its bases while it runs; `appcluster-tray` shows its
servers.

**Why.** The engine is C++: a fault in its memory ends its process, not one call. A base per process
keeps a fault in the base it happened in — its clients reconnect, the other bases do not notice. The
same walls are how SAP's work processes and a browser's tabs are built. Clients see one address
whatever runs behind it.

## The parts

| Part | Does |
|---|---|
| `appcluster` | Reads `server.conf`, starts each base's servers, holds the clients' port (7373 unless `Port` says another), ends TLS there, starts a fallen server again. Links `core` alone: it opens no base itself |
| `appserver` | Serves ONE base for the cluster that started it: the base's connections, sessions, locks, jobs and journal. Listens on `127.0.0.1` in the clear, on the first free port of 7500–7599. Refuses to start without `--worker` |
| `appcluster-console` | The console of the clusters, this machine's and others': the bases of each added, changed, checked and taken away while it runs, its servers started and stopped, the cluster itself started, stopped and restarted, its sessions seen and ended, its administrators and its port. It keeps the list of the clusters and nothing of what they serve |
| `appcluster-tray` | Shows each base's servers (state, process, falls, the last error) and starts, stops or restarts them over the cluster's control socket; starts the cluster when none runs. Closing it, or the console, leaves the cluster serving |

## The server folder

```
<server folder>/          --dir; by default "server" in the program folder
  server.conf             Host, Port; one group per base
  server.key              this installation's key, made at the first start
  administrators.conf     who may steer the cluster from another machine: a password's hash each
  cluster.token           the control socket's key for this machine, written at each start, removed as the cluster goes
  <Id>/                   one folder per base: its journal, infobase.conf and sys.locks; a Firebird base's files too
```

A base's group: `Kind` (the driver that opens it: `firebird` or `postgresql`), `Path` or `Server` / `Port` / `Database` / `User` /
`Password`, `Processes` (its servers
side by side, 1 when absent), and `Id` — assigned by the cluster at its first start and written back.
Firebird and PostgreSQL bases stand side by side in one folder.

**How many connections a base takes** is said in its own `infobase.conf`: `Connections`, 32 unless said. A Firebird server's memory
is mostly theirs, some 30 MB each under load: 64 people who pause between their steps were served as fast over sixteen, with 746 MB
instead of 1 036; with nobody pausing sixteen did 15 % less ([performance.md](performance.md)).

## Adding a base

1. Open `appcluster-console`. On the cluster's own machine it finds the cluster by the server folder. From another
   machine, add the cluster by its address and enter as its administrator.
2. A cluster that is not running says so, and *Start* on this machine brings it up: its service, if one is installed
   (`appcluster --install`), the program beside the console otherwise. A first start makes an empty `server.conf`; no
   file has to be written by hand.
3. *Add a base…*: its name (the last part of the clients' address), its kind, and where it lives:
   - **Firebird (file base)** — nothing more: the base gets a folder of its own in the server folder, unless another
     is named;
   - **PostgreSQL** — the database server, its port, the database, and the user with their password.

   *Create the base when there is none* makes the database on the PostgreSQL server too, and the base in it: the user
   needs the right to create databases (`CREATEDB`). Without the mark a database that is not there is refused.
4. The cluster opens the base once, in a server of its own, and keeps it only when it opened. What did not open is said
   there, in the DBMS's own words, and nothing stands in `server.conf`.

Clients reach the base at `oes://server[:port]/<name>`, or `oess://` over TLS. A base taken out of the cluster loses its
servers, never its data.

**Steering it from another machine.** The port then speaks TLS: `backend.conf` beside the cluster names a certificate and
its key. An administrator is added on the cluster's own machine — in its console there, or by
`appcluster --set-administrator=<name>`, the password typed at the keyboard. A cluster with no administrator lets nobody
in from outside.

## What it guarantees

- **A fault stays in its base.** A server that falls is started again — after a second, later and later
  after short lives. Its sessions are lost with it; its base's other servers and every other base go on.
  A server started again after a fall takes no second crash dump, so a DBMS that stays down does not fill
  the disk.
- **A client comes back to its server.** A session token ends in its route (`<hex>.<route>`), and the
  cluster carries a client that logs in by token, or a debugger's channel, to the server that route
  names while it serves. A new client goes to the serving one carrying the fewest sockets.
- **Several servers on one base share what they must:** sessions and a job's last run in the base
  (`sys_session`, `sys_job`), record locks and a job's claim in the base's lock file (`sys.locks`, in the
  base's folder) — a scheduled job runs once across them.
- **One kind of holder at a time.** Servers share a base with servers; a file base opened by a client
  shares it with other file-base processes. A server is refused a base a file-base process holds, and
  the reverse.
- **TLS at the door.** With a certificate in `backend.conf` the port speaks TLS (`oess://`); without one
  it stays on this machine. The servers behind it are reached through the cluster alone
  ([listeners.md](listeners.md)).
- **No password in the clear.** Passwords in `server.conf` are sealed with the installation's key
  (AES-256-GCM); plain text is refused. `appserver --set-password=<base>` seals one
  from the keyboard.
- **A server is nobody in the base.** It holds the base without an account of it, so no user of the base stands in
  `server.conf`, and the lists of who is in the base name people, their jobs and their requests, never the server.
- **A memory wall, said in words.** `MemoryLimit` in `backend.conf` (megabytes): at 80% no new client or
  window is let in, at 90% every call but closing and logging out is refused before it starts. On
  Windows the limit itself is a Job Object; on Linux it is the service's `MemoryMax`.
- **Who steers it is let in.** `/cluster` on the same port answers this machine with the token from the server folder,
  and anybody else only as an administrator of the cluster, over TLS. A login is verified one at a time and a refused one
  answered with a pause, so a password is not guessed at the speed of the machine. No password of a base is ever sent
  back.
- **A service like any other.** `appcluster --install` (an administrator's) makes it a Windows service,
  `--uninstall` removes it; under systemd a unit runs `appcluster --service`. Every stop — Ctrl+C,
  SIGTERM, its window closed, the service manager's — stops every server first. A cluster killed outright leaves no
  server behind either: each stops as it loses its cluster.

## Where it stops

- A base is made empty: its application is loaded into it by the studio.
- The cluster starts its servers on its own machine: one cluster, one machine.
- A server behind the cluster sees every client as `127.0.0.1`: the client's own address is not carried
  past the relay.
- The tray reaches a cluster on `127.0.0.1` only; the console reaches any.
- A base keeps its name in the cluster: another name is another base, added over the same data.
- The studio has no process of its own in the cluster: it works in the base's server.
