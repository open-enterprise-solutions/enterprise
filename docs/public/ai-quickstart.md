# Building an application with an assistant

**What.** The studio carries an MCP server. An assistant that speaks MCP - Claude Code, Claude
Desktop, any MCP client - reads and edits the application, applies it, runs code in the
application, composes reports and reads their cells back. What it builds is an ordinary
application: the same metadata, modules and forms a person makes with the mouse.

**Why.** An application is a description the platform turns into tables, forms and reports. An
assistant that can apply its own description and run it checks what it wrote the way a person does -
by running it - instead of guessing.

## Connect

1. Take the build for your platform from the
   [nightly release](https://github.com/open-enterprise-solutions/enterprise/releases/tag/nightly)
   (Windows, Linux, macOS; the database engine is inside) and unpack it.
2. Start `launcher`, press **Add**, choose **File (local database)**, pick an empty folder, save.
   Open it with **Studio (GUI)**.
3. In the studio: **Tools → Options… → Assistant access (MCP)**. Tick *Let an assistant reach this
   session* and press **Start now**.
4. Under *Give this to your assistant*: **Copy the configuration** for any MCP client, or **Copy the
   command** for Claude Code - one line, `claude mcp add --transport http oes <address> --header
   "Authorization: Bearer <key>"`.

The key is made once and kept, so a connected assistant stays connected. Whoever holds it can do in
this studio what you can.
The port opens on your own machine, `127.0.0.1:7374`, whatever server the base is on: the client carries it there. It does not listen off this machine.

Each program has a port and a key of its own, so an assistant may be at all three at once: the studio 7374, the workspace 7375, the testing application 7376.

In the workspace the same access is in **Tools → Options… → Assistant access** and its window at the bottom of **Administration**, for a person whose role has the *Assistant* right, and for everyone in a base with no users. In the browser the page is **Tools → Options…**: started, the access answers at an address beside the page, `https://server/<publication>/mcp/<…>`, published on the web server while it runs, with a key of its own; that browser keeps both for the person. It shows the application and no record of it; the *Data assistant* right adds what works with the data under that person's roles: running a report, opening a list or a document in their window, adding or correcting a value.

An assistant with nobody at it - a claude.ai connector - signs in at the base's own address as one of its users instead: [web-addresses.md](web-addresses.md#an-assistant-from-outside).

## The first request

Say what the business keeps and what it wants to see, in plain words:

> Build an application for a small service company: clients, services with a price, an order that
> lists services, and sales by client and service. Apply it, start the application, post three
> orders, and show sales by month.

The assistant creates the objects, writes the posting code, applies the application, runs the
application and reads the report back. The studio shows what it does as it does it; change
anything in plain words, or with the mouse.

The application's tests are the assistant's too: ask for a [scenario](testing.md) of each rule that matters, and it writes them, runs
them as each user and says how they came out - nothing they write stays in the base.

## Where it stops

- One studio answers per address and port: with two open on the same port, the first one does.
- A change that restructures stored data is applied with the base held exclusively.
- The assistant works in the base the studio has open, and in nothing else.
