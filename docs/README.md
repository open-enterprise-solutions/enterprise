# Documentation

Start with **[development.md](development.md)**, which describes how the platform is built:
branches and pull requests, code rules, the design rules changes are reviewed against, tests and
CI. Then **[writing-code.md](writing-code.md)**, how the code itself is written.

| Document | What it holds |
|---|---|
| [development.md](development.md) | How we work: pull requests, commits, code, design rules, tests, speed, documentation |
| [writing-code.md](writing-code.md) | How we write code: names, classes, casts, holders, one copy of a fact, refusals, threads, the client/server wire, the diff |
| [where-it-lives.md](where-it-lives.md) | What the engine already does, and where: look before you write something new |
| [BUILD.md](BUILD.md) | Building on Windows, macOS and Linux, database drivers, CI |
| [portability.md](portability.md) | The rules for code that must compile on MSVC, Clang and GCC, and what breaking them cost |
| [ARCHITECTURE.md](ARCHITECTURE.md) | The system, directory by directory |
| [ai-context.md](ai-context.md) | Context for an AI assistant that generates metadata or scripts |
| [public/](public/) | Design documents anyone may read — how a subsystem works, and why it is shaped that way |
| [release-notes/](release-notes/) | What each release changed |

Building an application, start with [reports.md](public/reports.md), [testing.md](public/testing.md),
[application-description.md](public/application-description.md) (what an application says of itself, read by a module) and
[application-files.md](public/application-files.md) (an application in a repository, several people on it); every other one is listed in
[public/README.md](public/README.md).

Outside this folder: [the user's guide](https://open-es.github.io/guide/)
(installing, first steps, the studio, metadata, forms, the language — in English, Russian and Ukrainian),
[readme.md](../readme.md) (what OES is, quick start, platforms, tests and CI),
[CONTRIBUTING.md](../CONTRIBUTING.md) (what sending a pull request means),
[SECURITY.md](../SECURITY.md) (reporting a vulnerability; what protects a base),
[NOTICE.md](../NOTICE.md) (third-party components and their licenses) and
[CLAUDE.md](../CLAUDE.md) (layout, naming, key decisions; also the context file for assistants).

## `public/` and `private/`

Design documents come in two kinds. The ones anyone may read — how a subsystem works, why an
interface has its shape, what a mechanism guarantees — live in [public/](public/), in this
repository. Its README says what belongs there.

Arcs in progress, plans and anything that stays inside the organisation live in a private
submodule at `docs/private/`. It opens for members of the Open Enterprise Solutions organisation:

```
git submodule update --init --checkout docs/private
```

Its [README](private/README.md) lists every document there by subject and says how far to trust each: as it is, an
arc with its state at the top, not built, or history.

For everyone else the directory stays empty, and links into it from code and from the documents
above will not open. Nothing in the build or the tests depends on it.
