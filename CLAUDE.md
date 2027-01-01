# OES Enterprise — AI Context File

This file gives an AI assistant (Claude Code or similar) the context needed to work effectively in this repository without reading every source file.

---

## What This Project Is

**Open Enterprise Solutions (OES)** is a C++20 cross-platform low-code enterprise application platform. It lets developers define business applications through metadata (object types, forms, modules) and a built-in scripting language, without writing low-level code.

**"Cross-platform" here is measured, not aspirational.** The platform core — metadata, the
language and its compiler, the bytecode interpreter, the query engine, the database layer and the
form layer — builds from one code base and runs an **identical suite** under three toolchains on
two architectures: MSVC on Windows x64, GCC on Linux x64, and Apple Clang on macOS 15 **arm64**.
Every application (`appworkspace`, `appstudio`, `appserver`, `webserver`, `appcluster`, `appcluster-console`,
`launcher`, `coderunner`, `simple-plugin`) links on every platform.

The suite GROWS, so the number here is a reading and not a property: **919** on 2026-08-03 when
the three jobs first agreed; about 3 900 `TEST` cases live in `tests/` on 2026-12-22 (CI's
`ctest -E` holds back the target that needs a live PostgreSQL, and runs it in a job of its own).
Read the current figure off the last run rather than from here.

One boundary, so the claim is not read wider than it is: of the four drivers, all compile everywhere and
**SQLite executes** in every job — Firebird and PostgreSQL load their clients at run time, which the
general runners do not have, so each executes in a job of its own: `tests-firebird` (the pinned
Firebird 5 kit laid out as `_fb/`, the embedded engine) and `tests-postgres` (a live PostgreSQL 16).
Details and the day's findings: [docs/portability.md](docs/portability.md).

The runtime executes compiled bytecode, renders forms through wxWidgets, and stores all application data in a relational database (Firebird by default).

---

## Tech Stack

| Area | Technology |
|---|---|
| Language | C++20 (no modules) |
| GUI | wxWidgets 3.3.4 (git submodule at `src/3rdparty/wxWidgets`) |
| Build (Windows) | MSBuild — `enterprise.sln` (Visual Studio 2022, toolset v143) |
| Build (cross-platform) | CMake — `CMakeLists.txt` at repo root; macOS / Linux build supported, Windows uses MSBuild |
| Primary database | Firebird (embedded) |
| Other databases | PostgreSQL (production), ODBC (CMake `OES_USE_*` opt-in, and the base an MSSQL layer derives from); SQLite is always embedded but is for **tests and logging only, never production** |
| License | PolyForm Noncommercial 1.0.0 — source-available, **not** open source (LICENSE.md). Noncommercial use and evaluation (a business trying it before deciding) are free; so is commercial use of the 2.0 line's pre-release builds (preview, beta — any build, no warranty, feedback and platform changes back as pull requests), until six months after 2.0.0 is published. After that, commercial use needs a license from the licensor, and that license covers the licensor's own builds only. The wxWidgets-derived widget sources keep the wxWindows Library Licence — see NOTICE.md |

---

## Repository Layout

```
enterprise/
├── enterprise.sln           # MSBuild solution (30 C++ projects; folders: services / exec / plugins / 3rdparty)
├── Common.props             # Shared output paths and macros
├── ConfigurationDefs.props  # Per-configuration preprocessor defines
├── CLAUDE.md                # This file
├── docs/                     # PUBLIC documentation — start with README.md
│   ├── README.md             # map of the public documents
│   ├── development.md        # HOW WE WORK — pull requests, commits, code and design rules, tests
│   ├── writing-code.md       # HOW WE WRITE CODE — names, classes, holders, refusals, the diff
│   ├── where-it-lives.md     # THE MAP OF DOORS — what the engine already does, and where; look before adding
│   ├── ai-context.md         # READ FIRST if you are an AI generating metadata / scripts
│   ├── ARCHITECTURE.md
│   ├── BUILD.md
│   ├── portability.md        # rules for code that must compile on MSVC and GCC/Clang
│   ├── release-notes/
│   └── private/              # ⚠ PRIVATE SUBMODULE (open-enterprise-solutions/enterprise-docs):
│       │                     # design docs, arcs, plans. It resolves for members of the organisation
│       │                     # and is simply EMPTY for everyone else — the build never needs it, and
│       │                     # CI fetches every submodule .gitmodules names but this one. The map below is inside it.
│       ├── README.md             # START HERE — every private document by subject, and how far to trust each: as it is / arc / not built / history
│       ├── ui-palette.md         # Interior-design palette — source of truth for UI colours
│       ├── deskgui.md            # The desktop's user interface library — custom-drawn engine (wxUniversal fork + Luna), its controls, layout
│       ├── query-engine-layers.md # THE FLOOR PLAN — L1–L5 taxonomy, one house (read first for the query arc)
│       ├── query-one-road.md     # one translation, two executors — the SQL renderer and the base in memory (BUILT)
│       ├── data-composer.md      # L5 — declarative composition over the query language
│       ├── table-model.md        # tables/lists/trees — ibDataViewModel + ibValueModel + RunComposerPage (fetch = web road)
│       ├── column-groups.md      # a row is N bands — column groups (stack/row/in-cell), width law, resize drag
│       ├── report-engine.md      # Report metaobject + spreadsheet document (runtime shape)
│       ├── command-interface.md  # Interface metaobject = subsystem + command bar
│       ├── job-manager.md        # scheduled + background work — the engine (built)
│       ├── session-parameters.md # values that exist once per session — metatype, module, write window
│       ├── shared-attributes.md  # one declaration, many objects — composition, the copy, propagation
│       ├── query-constructor.md  # the shell over the AST: nine tabs, package, temp tables, ALLOWED (BUILT)
│       ├── query-builder.md      # reading only what is read; the reader's filter followed to its table (built; the `{…}` places dropped)
│       ├── query-builder-plan.md # PLAN — its piece 1: unread outputs and unread LEFT JOINs left out (built, accepted 12-22)
│       ├── scheduled-jobs.md     # the metadata over it: two metatypes, one verb (BUILT)
│       ├── plugins.md            # plugin ABI 2 — capability boundary (diagnostics / script / metadata)
│       ├── script-language.md    # THE LANGUAGE REFERENCE — dialects, keywords, LINQ, global API
│       ├── form-engine.md        # RUNTIME forms — build, identity (the form key), open, close
│       ├── home-page.md          # the start page — one tab, N runtime forms (composite doc/view)
│       ├── event-dispatcher.md   # events hold a named handler OR a lambda — one CallAsEvent door, polymorphic dispatch
│       ├── client-event-subscription.md # DESIGN — the thin client sends only what the server listens for; the rest folds into Pending
│       ├── view-only.md          # read-only forms — rights matryoshka, control read-only, command greying
│       ├── user-form-editor.md   # "Change form" — the USER re-arranges an open form (whitelisted props, queued commands)
│       ├── property-system.md    # ibPropertyObject + object inspector — the skeleton (5 surfaces)
│       ├── metadata-tree.md      # Studio navigator + external reports/data tools
│       ├── compatibility-version.md # the version an application declares — the USER's step up, gating code AND schema
│       ├── metadata-lifecycle.md # load/run/save/close — the metaobject events in order + external DataTool/Report
│       ├── metadata-containers.md # the ibMetaData family — mechanism + varieties (application vs external DataTool/Report)
│       ├── form-editor.md        # visual designer — panels, undo/redo, drag-to-create
│       ├── spreadsheet-document.md # the SERVER-side document — cells, parameters, areas, notifiers
│       ├── spreadsheet-editor.md # the grid behind templates and report output
│       ├── sheet-formats.md      # reading/writing foreign tables — xlsx in and out, docx out, the registry
│       ├── printing.md           # Print / Print Preview — the two roads, pagination, what is NOT built
│       ├── system-functions.md   # the global script API — 113 functions + 8 procedures (2026-12-27)
│       ├── database-modes.md     # HISTORY — the file/server axis, removed 2026-10-06; where a base puts its artefacts
│       ├── debugger-architecture.md # the transport (WebSocket), why the debuggee is the server
│       ├── technology-journal.md # ibJournal — the engine's running commentary (wxLog* lives in one file)
│       ├── database-layer.md     # driver abstraction — lineage, what's ours, adding a driver
│       ├── script-value-types.md # every script type — creatable vs vended
│       ├── fnumber.md            # ibNumber — exact-decimal number in 8 bytes (tagged word + bignum tier)
│       ├── compiler-pipeline.md  # the spine: translate → compile → execute, runtime assembly
│       ├── factories.md          # ctor registries + the two-phase Init idiom
│       ├── enumerations.md       # the enum template system + RECIPE to add one
│       ├── descriptions.md       # the ibXxxDescription storage-shape pattern
│       ├── source-object.md      # what a form binds to — the metadata-free source node
│       ├── reference-registry.md # one reference object per identity, per session — the live table
│       ├── main-frame.md         # one base, the studio's and the workspace's windows, startup phases
│       ├── session-ownership.md  # the window owns the session — holder/watch, open & close paths
│       ├── designer-editors.md   # code / role / interface editors
│       ├── wx-fork.md            # forked + vendored widget layer (dataview, grid, charts)
│       ├── pictures.md           # three picture kinds, one description
│       ├── serialization-io.md   # ibWriterMemory/ibReaderMemory, chunks, compression (⚠ licensing)
│       ├── ROADMAP.md            # state of the platform — landed / in flight / not built
│       ├── naming-plan.md        # PLAN — file/folder renames (nothing applied)
│       ├── metaobject-naming.md  # PLAN — user-visible taxonomy: studio labels, script names, tree order
│       ├── restructure-plan.md   # PLAN — grouping, declaration order, naming (nothing applied)
│       └── application-compare.md  # Compare/Merge feature — walker, model, Apply paths
└── src/
    ├── 3rdparty/wxWidgets/  # Submodule (wxWidgets 3.3.4)
    └── engine/
        ├── core/            # core.dll     — shared meanings under backend and frmclient: ids, ibString/ibNumber/
        │                    #   ibDateTime/ibGuid, fileSystem, serialize (dataBuilder, JSON), ibCoreException,
        │                    #   ibLocalization, build stamp; no wx
        ├── backend/         # backend.dll  — engine, compiler, DB, metadata, debugger; links core
        ├── protocol/        # protocol.dll — the client protocol: protocol.h (names/numbers, no deps; the studio's messages in protocolStudio.h) + the talking side
        ├── frmserver/       # frmserver.dll — server-side forms, the client host; includes protocol.h only
        ├── deskgui/         # deskgui.dll — the desktop's user interface: the root is the API (deskgui.h, app — the desktop program's base `ibWxApp`, console — the servers' boot, header-only, typeconv, dateconv, strvararg — an ibString in wx's varargs); docview/
        │                    #   the doc/view; univ/ the custom-drawn engine and all that inherits it (ctrl, dataview, grid, theme); links core
        ├── frmclient/       # frmclient.dll — the thin client's graphics library and its communicator; links core, protocol, deskgui
        ├── fileserver/      # fileserver.dll — a file base loaded into the thin client's process
        ├── appworkspace/    # appworkspace.exe (thin client)
        ├── webserver/       # webserver.exe (the bases' transport for browsers: the site + the client protocol)
        ├── appstudio/       # appstudio.exe (studio)
        ├── apptesting/      # apptesting.exe (the application testing: a base's scenarios run, all of it taken back)
        ├── launcher/        # launcher.exe  (connection chooser)
        ├── appserver/       # appserver.exe (the application server)
        ├── appcluster/      # appcluster.exe (servers per base, the port and routing, restarts; console or a service)
        ├── appcluster-tray/ # appcluster-tray.exe (the cluster's tray: its servers, its verbs, starting it)
        ├── appcluster-console/ # appcluster-console.exe (the clusters' console: their bases added, changed, taken away)
        ├── coderunner/      # coderunner.exe
        └── simple-plugin/   # simple-plugin.dll (example)
```

---

## Key Architectural Decisions

### 1. ibDatabaseLayer Abstraction

All database access goes through the abstract `ibDatabaseLayer` interface (`src/engine/backend/databaseLayer/databaseLayer.h`). The four concrete drivers (Firebird, PostgreSQL, SQLite, ODBC) implement this interface. Code everywhere uses `db_query->RunQuery(...)` or `db_query->PrepareStatement(...)`. Never access driver classes directly. A base is opened by its kind, a string (`firebird`,
`postgresql` — server.conf's `Kind`): the driver registered under it, `ibDatabaseDriver` (`databaseLayer/databaseDriver.h`,
`DATABASE_DRIVER_REGISTER` beside the layer); a kind nobody registered is refused by name, and the cluster's console offers
the kinds the server says it has (`appserver --kinds`).

### 2. ibValue Universal Type

`ibValue` (`src/engine/backend/compiler/value.h`) is the single value type used for all script variables. The tag is the `ibValueTypes` enum (`core/core.h`, `: unsigned char`): primitives `TYPE_EMPTY` (=0, the "undefined" value), `TYPE_BOOLEAN`, `TYPE_NUMBER`, `TYPE_DATE`, `TYPE_STRING`, `TYPE_NULL`; references `TYPE_REFFER` (owned, ref-counted) / `TYPE_CONST_REFFER` (non-owned, read-only); object kinds `TYPE_VALUE`, `TYPE_ENUM`, `TYPE_OLE`, `TYPE_FUNCTION` (lambda), `TYPE_ITERATOR`. Arithmetic and comparison operations have type-dispatched variants (the `TYPE_DELTA*` opcode offset scheme in `codeDef.h`).

`ibValueMetaObject` extends `ibValue`, meaning metadata objects (Catalog definitions, Document definitions, etc.) can be stored in and returned from script variables.

The payload is ONE union word: `bool` / date / reference / `ibString m_sData` / `ibNumber m_fData`. The string and the number are each a pointer-sized handle to a shared, counted block (copy = atomic `+1`, a write detaches), so `sizeof(ibValue)` is 24 on x64 (2026-09-29: the reference count sits in the padding before the union; pinned by `tests/test_value.cpp`, the 32-bit layout is not). The union's empty state is all-zero bits, valid as an empty string and as the number 0 at once; every change of kind destroys the old one and zeroes the word. `GetString()` returns `ibString` by value; `wxString` is a conversion at the widget edge (`ToWxString()`).

### 2a. ibNumber — exact-decimal lazy-grow

`ibNumber` (`src/engine/core/fnumber.h`) is the numeric storage type used by `ibValue::m_fData`. It is **not** a typedef for ttmath::Big — that dependency was removed; the class is self-contained.

- `sizeof(ibNumber) == 8` always. Single tagged `uint64_t`: bit 0 = tag (0 = immediate, so all-zero bits are the number 0), bits [16:1] = exp10, bits [63:17] = 47-bit signed mantissa. Most values stay inline (immediate tier).
- Heap tier: exact decimal, magnitude grows by demand. Supports 200+ fractional digits (high-precision decimal). It lives in ONE counted `SharedBig` block from the pool (`core/memory/memoryPool.h`, as `ibString`'s): the count, the exponent, the sign, then the 32-bit limbs; copies share it, and a write goes in place only when the number holds it alone and the limbs fit. The arithmetic works on a `BigImpl { std::vector<uint32_t> limbs; bool negative; int32_t exp; }` (`LoadBig` / `StoreBig`).
- Self-contained: no ttmath dependency. Schoolbook Add/Sub/Mul + base-2 long-division Div live in `fnumber.cpp`. MSVC x86/x64 use `_addcarry_u32`/`_subborrow_u32` intrinsics; portable fallback elsewhere.
- **Immediate fast paths.** `*` / `/` and `Compare` short-circuit two immediate-INTEGER operands (`exp10 == 0`) through a single `int64` op — no `BigImpl`, no `10^30` inflate, no long division — via the private `TryImmInts` gate. `+` / `-` (`+=` / `-=`) go further, through `TryImmAligned`: two immediate operands are aligned to the smaller exponent (integers are the case where it is 0) and added as `int64`, so money arithmetic — `SUM(Amount)` over a register, `1518500.00 + 17000.00` — no longer drops to `BigImpl` either (2026-09-12). Every fast path fires only when the result fits immediate (and, for `/`, the division is exact), so the value is exactly the one the `BigImpl` path computes; exactness is preserved. Common arithmetic / comparison is a few ns; non-exact decimal division still pays the full exact long-division cost (inherent, not a regression). ⚠ Build a zero with the default constructor, not `0.00`: `ibNumber(double)` prints the double and parses the text back to be exact about it, which on a per-cell path is the whole cost of the read (the Firebird `GetResultNumber` did exactly that until 2026-09-12).
- Buffer / wire: `ibMemoryBuffer GetBuffer()` plus `bool GetBuffer(ibWriterMemory&)` / `bool SetBuffer(const ibReaderMemory&)` — chunk-encapsulated I/O with internal `kIbNumberChunk` ID. Compact-zero encoding: zero produces 0-byte buffer, no allocation.
- 128-bit raw: `To128Bytes(uint8_t[16])` / `From128Bytes` for Firebird SQL_INT128 columns.
- Tests: `tests/test_number.cpp` (gtest). Micro-benchmarks (DISABLED by default) live in `tests/bench_runtime.cpp` — `RuntimeBench` (interpreter) / `NumberBench` (ibNumber) / `ParserBench` (compile), each printed next to a native-C++ baseline. Build Release and run:
  `oes_tests --gtest_also_run_disabled_tests --gtest_filter=*Bench*`.

### 3. ibProcUnit Bytecode Interpreter

Scripts are compiled to bytecode by `ibCompileCode` and executed by `ibProcUnit`. This is a simple stack machine. Each compilation unit produces an `ibByteCode` containing an instruction array and a function table. `ibProcUnit::Execute()` dispatches on `ibByteUnit::m_numOper`.

The compiler is a single-pass recursive descent parser with a deferred-call-resolution second pass for forward function references.

### 4. Two-DLL Architecture

`backend.dll` has zero UI code. The wxWidgets GUI is the clients': `frmclient.dll` under `appworkspace` and `appstudio`, `launcher` and `coderunner` on `deskgui.dll` (the desktop's user interface library, which frmclient places too; coderunner's window is its frame, `ibFrame`). The forms are `frmserver.dll`'s, which reaches the engine through abstract C++ interfaces exported by `backend.dll` and a client through the protocol. This allows the backend to run headless (the application server, the web server's file bases, the tests).

Under both sits **`core.dll`** (`src/engine/core/`, `CORE_API` / `CORE_EXPORTS` and the platform `__IBMSW__` / `__IBOSX__` / `__IBGTK__` in `coreApi.h`; its text is `ibString` throughout — UTF-16, `ibChar` = `char16_t` on every OS, `wc_str()` its one wide boundary — and of wx it includes nothing: `ibString`'s and `ibVariant`'s conversion to and from `wxString` is templates over a declared `wxString`, made only in a program that includes wx (`fstring.h`), and the programs' wx side is the desktop library's, header-only (`deskgui/app.h`, `deskgui/console.h` — a server includes the second and links no deskgui); its encodings are `ibCodePage` (`core/codePage.h`), its zip `ibZipReader` / `ibZipWriter` (`core/zip/zip.h` — a format, beside `json/` and `xml/`), its PDF `ibPdfDocument` (`core/pdf/pdfDocument.h` — libharu behind the DC's words, the one door to it), its `.conf` files `ibFileConfig`, its zlib wx's bundled build on Windows and the system's elsewhere): what the engine and its clients mean by the same words — ids and `ibValueTypes` (`core/core.h`), `ibVariant` (`core/variant.h`, the one value type: a primitive or a counted reference, its lifecycle, serialization and compare, no base, no factory — the engine's `ibValue` adds the runtime and the factory, the thin client's a small factory; `ibVariantPtr<T>` in `core/variant_ptr.h`), `clsid.h`, `ibString` (+ pool), `ibNumber`, `ibDateTime`, `ibGuid`, `ibFormatString`, `memory/` (`ibMemoryBuffer`, `ibReaderMemory` / `ibWriterMemory`, lz), `serialize/` (`ibDataNode`, the binary provider; `provider/` — JSON, XML, files), `json/` and `xml/` (the formats' text), `ibCoreException`, `localization/` (`ibLocalization`, `ibDictionary` — the engine's `_()`, the process locale `locale.h`, a number in words `numberInWords.h`, the calendar's names `calendarName.h`, a date pattern `datePattern.h` (`DLF`), the week's first day `firstWeekDay.h` (`ibFirstWeekDay`), a number's separators `numberSeparator.h` (`L`), a string's order `collation.cpp` (`ibString::Cmp` / `<` — Unicode's, no language; `==` and the hash stay the characters'), a locale's language `ibLanguageOf` (`locale.h`), a letter and its case `character.cpp` (`fstring.h`'s `ibIsAlpha` / `ibToUpper` … past ASCII), a time zone `timeZone.h` (`ibTimeZone` — the IANA rules ICU's data carries) — ICU behind them, static, its data inside core.dll, these the doors to it), `system.h` (the machine: host, user, system, environment, command line), `diagnostics/` (the technology journal — one per process, wx chained in by the program — and the crash guard), `description/` (the schemas both sides share — source path, command path, calc schedule, choice link, home page; ids and nodes, never a value), `query/` (the query language's words: keywords, scalar calls, unfold, balance role), `graphics/` (`ibPicture`, `ibFont`, `ibColour`, `ibPoint`/`ibSize`/`ibRect` — data; the conversion to wx is each side's), `ibProgramFolder` (`fileSystem.h` — where `backend.conf`, `lang/`, `plugins/`, `_fb/` and the other programs are looked for: the executable's folder, or on macOS the one that holds the `.app`, never `Contents/MacOS`), `ibProgramSubfolder` (a folder the program ships — `lang/`, `fonts/`, the help's sources: beside it, else, run from a build tree, the first met walking up from the executable) and `ibDiagnosticFolder` (where the journal, the dumps and `oes-debug.log` go: the same folder, except `~/Library/Logs/OES` for a program running from a macOS bundle), `GetBuildId`/`GetBuildStamp`. It reads no base, runs no script, draws no window.

- Chain: core → backend → frmserver ⇄ protocol ⇄ frmclient → appworkspace; fileserver = backend + frmserver inside the client process.
- backend links core PUBLIC; every project that links `backend.lib` also links `core.lib`; protocol links core; deskgui links core; frmclient links core + protocol + deskgui. `protocol.h` itself stays dependency-free.
- The code of backend, frmserver, protocol and fileserver names no wx — no type, macro or header (a comment may still
  name the wx call a line replaced), and they link no wx: `ibString` ⇄ `wxString` is templates in `core/fstring.h`,
  made only where a program includes wx; called on the server it is a compile error. What they took from wx is the core's: `ibNOT_FOUND`, `ibASSERT` / `ibFAIL_MSG`
  (`coreApi.h`), `ibRegEx` (`core/regEx.h`, over ICU's), `ibON_BLOCK_EXIT_SET` / `ibON_BLOCK_EXIT_NULL`
  (`core/scopeGuard.h`), a sizer's `ibAlignment` / `ibOrientation` / `ibDirection`
  (`core/graphics/geometry.h`, wx's numbers); a message box's buttons and icon are `ibProtocol::ibRequest::ibMessage::ibStyle`.
  frmserver's doc/view (`frmserver/docView/`) has no wx RTTI: a template holds its document class's `std::type_index`
  and two functions that make the document and its view (`ibDocManager::AddDocTemplate<TDoc, TView>`,
  `FindTemplate(const std::type_index&)`).
- Not in core: `typeconv` (fonts/colours — `deskgui/typeconv.h`), frmclient's `dataProtocol` seam, a value's storage.
- Same class names as before the move; `backend/backend_core.h` includes the core headers (it is the remnant of the engine's original "core"). frmclient's `backend/backend_core.h` / `backend.h` / `backend_exception.h` are facades that include core.

### 5. Throw-By-Value Exception Pattern

Backend exceptions are thrown by value and caught by const reference, standard
C++ style. `ibBackendException` **derives from `std::exception`** (2026-08-12) —
before that it did not, and every generic boundary (`catch (const std::exception&)`)
let it fall through to `catch (...)`, where the message it carries was thrown away
at the exact moment something decided to stop. `what()` returns the description as
**UTF-8 bytes** held once in the exception; `GetErrorDescription()` returns the
`ibString`. It has a virtual destructor so catching by the base class preserves the
dynamic type for `dynamic_cast` and downstream re-catches.

Since 2026-10-08 the base of every refusal is **`ibCoreException`** (`core/core_exception.h`,
`: std::exception`, static `Error(format, …)`): `ibBackendException` derives from it, and
frmclient's `ibBackendException` is an alias of it. The core throws it itself (fs read past a
block's end, wrong value kind, malformed JSON). A handler that only tells a person what went
wrong catches `ibCoreException`. The core's carries its text, and the thread's chain of texts
(`GetLastError` — a script's `ErrorDescription()` — `DrainLastErrors`): the base's ctor pushes it.

Whatever refused — the run, the engine, the core, a lock, a query — a script's `Try` takes it, or the run says it
with the module and the line it met it at, from its first frame as it leaves (`ibBackendException::ProcessError`;
`IsErrorHandled` on `ibCoreException` = said). The core knows no module and no line: the run's place
(`ibProcUnitState::m_errorPlace`) is a refusal's place. Only the script family carries its own —
`ibBackendScriptException` (`GetErrorModule` / `GetErrorLine`), with `ibBackendCompileException` (born placed
and said) and `ibBackendRuntimeException` (placed by the frame it happened in); `ibBackendException::Error`
is the engine's own refusal.

Since it derives, **handler order is required, not preferred**: derived before base
(`ibBackendException` before `ibCoreException` before `std::exception`), always. And the description is DATA — `ibJournalError(source, ibT("%s"), …)`,
never as the format string. Full rules: [docs/private/exceptions.md](docs/private/exceptions.md).

```cpp
// throw (usually through a static Error() helper that formats the message)
ibBackendRuntimeException::Error(_("..."), arg);         // internally: throw ibBackendRuntimeException(msg);
throw ibBackendInterruptException();

// catch (generic)
catch (const ibBackendException& err) {
    ibJournalInfo(ibT("source"), ibT("%s"), err.GetErrorDescription());
    // rethrow (same in-flight object, preserves m_errorHandled):
    throw;
}

// catch (derived first, base second — order matters)
catch (const ibBackendAccessException& err) { ... }
catch (const ibBackendException& err)       { ... }
```

`ibBackendException::ProcessError` is called from inside the procUnit catch
block; it formats/dispatches the error, and the catch rethrows the same
exception object after it has returned (`std::current_exception`).

### 6. Metadata CLSID System

Every class in the metadata and value system is identified by an `ibClassId` (`uint64_t`). It is **KIND-TYPED**: the high byte is a class KIND (`ibClassKind` enum in `clsid.h`), the low 56 bits are the body. This lets stateless helpers — `IsReference(clsid)` / `IsObject` / `IsManager` / `IsEnum` / `IsControl` / `IsMetadata` / … — read a class's kind straight from the id, with **no `ibMetaData` lookup** (used heavily by L3 to classify columns by bit instead of pulling the metadata).

- **Static types**: body = `ib_clsid_hash(name)` (FNV-1a 64) masked to 56 bits; kind = the **registrar** (the `*_TYPE_REGISTER` macro family — `metadata_to_clsid` / `value_to_clsid` / `control_to_clsid` / `system_to_clsid` / `enum_to_clsid` / `context_to_clsid` / `primitive_to_clsid` / `picture_to_clsid`). The kind comes from WHERE a type is registered, **never** from the string prefix (a `"VL_TROW"` registered via `SYSTEM_TYPE_REGISTER` is System-kinded). The legacy `"XX_YYY"` string is kept only as an opaque unique KEY for the body; PascalCase names (`"Catalog"`, `"Number"`, `"Button"`) feed the 2-arg macro form (clsid = `<kind>_to_clsid(hash(name))`).
- **Dynamic metaobject values**: the high byte is ONE code for the kind AND the metaclass — each kind a block of codes (`kIbClsidBlocks`: its ANY first, then a code a metaclass it lists, then four plugins'), read back by `clsid_kind` / `clsid_metaclass` through `kIbClsidCodes`, so a family is one range (`CatalogRef` its code, `AnyRef` its block; `clsid_admits`, SQL's `BETWEEN`); a static kind is its own code, below 0x10. The body is the **application's metaId** — `ibAppMetaId` (`core/appMetaId.h`), 53 bits of the body's 56: the metaId its 32 (the application's own, package 0, as it always was), a package's number above them, 21 bits folded from its guid into [1, 2²¹) (`make_packageId`) — so every id is a number a double holds exactly (constructive, no hash → `(kind, application's metaId)` unique BY CONSTRUCTION); made by `reference_to_clsid(ibAppMetaId, metaclass)` / `object_to_clsid` / `manager_to_clsid` / … / `externalObject_to_clsid`, mirroring `ibCtorObjectMetaType`; read back with `clsid_appMetaId`. A code is stored in every value: a kind's new metaclass goes at the end of its list, no block ever moves. The old `"R_42"` name-hash grammar is gone.
- **`ibAppMetaId` is a structure, not a number**: no conversion to an int; an integer narrower than 64 bits is refused at compile time, by the constructor and by the assignment — made as `ibAppMetaId(package, metaId)` or taken whole from 64 bits. It is a field of the metadata with its package: a type, a meta-description, a choice parameter, a membership, the journal's object, an MCP id, a predefined item's attribute — and every door named `*ByMetaId` takes it. Where it travels as a number, the number is 64 bits and of a family: `ibQueryId` (`core/core.h`) — the query layer's: a column (`GetColumnId()`, an attribute's is its application metaId's value), a row's key, a table (`GetQueryTableId`, a temp table 0); `ibSourceId` — a source path's hop, only where a path is walked (a field's hop is its application metaId's value); `ibModelId` — a model's column, a table's field (`GetColumnId()` of `ibValueModel`); a number of no family is `std::int64_t`. A bare `ibMetaId` stays only inside one tree: the metaobject's own counter. A form's element — a control, an attribute, a command — is an `ibFormId` (`core/formId.h`): laid out as an `ibAppMetaId` and a type of its own, the package that added it and its number in the form's counter (0 — the form's own, wherever the form is); the form's KIND is `ibFormType`.
- `string_to_clsid()` is **removed** — every callsite uses a per-kind generator. `make_clsid(name, kind)` is the common entry; `make_clsid(name, ibClassKind_None)` is the escape for synthetic, unregistered ids (application-compare umbrellas, tool ids).

CLSIDs appear in serialised application files and the DB; the kind-typing changed every value, so the AOT cache version was bumped to `kAOTFormatVersion` = 16 (now 41 — the constant lives in `compiler/byteCodeFormat.h`, every bump is recorded with its reason in the version history of `byteCodeAOT.cpp`, and `tests/test_byteCodeFormat.cpp` fails when the opcode list moves without one) and persisted CLSID blobs regenerate. Uniqueness: dynamic is constructive (impossible to collide); static is hash-bodied but collision is only possible WITHIN a kind among the tens of names there (negligible) and is caught by the registry's duplicate-clsid check. Tests: `tests/test_clsid.cpp`.

### 7. Metadata open/close — `ibMetaImage`

`ibMetaData` (`src/engine/backend/metaData.h`) holds an open application as a single runtime image: `std::shared_ptr<ibMetaImage> m_image`. **Its presence is the open state** — `IsOpen()` is just `m_image != nullptr`. A `LoadGuard` RAII transaction creates the image at the start of a run and drops it (rolling the load back) if the run does not complete. The image owns the type-ctor registry (`ibCtorRegistry<ibCtorMetaValueType> m_factoryCtors`, which owns ctors via `shared_ptr`), the module storage, and the compile-value cache built by `CreateStudioCache()` (studio kinds only; `nullptr` otherwise). Subclass accessors (`GetModuleStorage`, `GetCompileCache`, …) all guard `m_image`.

### 8. The query engine — one door, one IR, two executors

Every front-end — the query text (read in `core/query`), LINQ, the composer, lists, object reads — lowers into the one
L3 door, `ibDataQueryBuilder` (`backend/query/dataQueryBuilder.h`), where the rights and the row restrictions stand.
The provider of the source (`backend/query/provider/`) turns the door's spec into `ibQueryIR`
(`databaseLayer/databaseQueryBuilder.h`), never SQL text, and the IR has two executors:

- `ibQueryRenderer` spells it through the driver's `ibDialectDictionary` — the base's own SQL;
- `ibQueryInterpreter` (`databaseLayer/databaseQueryInterpreter.h`) runs it over rows held in the process, in a space
  of the base in memory (`ibMemorySpace`, `databaseMemoryBase.h`), when no single connection can read every source.

There is no second translation for memory: a composition is made one source (`ibQueryComposer::OverComposite`) or is
copied into a space and read there by the same one (`OverMemorySpace`). A change to what a query means is made in the
lowering or the provider, once. Floor plan: [query-engine-layers.md](docs/private/query-engine-layers.md); the language
for its users: [docs/public/query-language.md](docs/public/query-language.md).

---

## Important Patterns

### Accessing the Database

```cpp
// Global macro — std::shared_ptr<ibDatabaseLayer>
db_query->RunQuery(ibT("INSERT INTO %s ..."), tableName);

ibPreparedStatement* stmt = db_query->PrepareStatement(ibT("SELECT * FROM %s WHERE id = ?"), table);
stmt->SetParamInt(1, id);
ibDatabaseResultSet* rs = stmt->RunQueryWithResults();
```

### Accessing Application State

A process holds one base or several (`ibApplicationHost` → `ibApplicationInstance`); there is no global
current base. `appData` is the base of the session the calling thread works for — a thread with no session
and no bound base gets an exception (`ibApplicationInstance::Get(false)` answers null instead, for teardown).

```cpp
appData->GetAppMode();           // ibRunMode enum (static GetAppMode())
db_query;                        // std::shared_ptr<ibDatabaseLayer> (macro = GetDatabaseLayer()), the thread's base
appData->GetUserInfo();          // const ibUserInfo& — current logged-in user
activeMetaData->GetRootMetaObject();  // root of the metadata tree (ibValueMetaObjectApplication*)
```

A base's own service (the registry, the job manager, the MCP server) holds its base — it is built with
`ib::AppDataCtorToken{ this }` and asks `GetApplicationInstance()` — and never reaches for "the current" one.

### Calling a Script Function from C++

```cpp
ibProcUnit unit;
unit.Execute(byteCode);
ibValue result;
unit.CallAsFunc(ibT("FunctionName"), result, arg1, arg2);
```

### Creating a Form

```cpp
ibFormPtr<ibBackendValueForm> form = ibBackendValueForm::CreateNewForm(   // born held — never keep it in a T*
    ibFormRequest(),    // name, window key (m_formGuid — empty to auto-generate), choice condition
    metaFormObject,     // const ibValueMetaObjectFormBase* (creator), or nullptr
    ownerControl,       // ibBackendControlFrame* or nullptr
    sourceObject        // ibSourceDataObject* or nullptr
);
```

---

## Known Issues

### Password Hashing — PBKDF2-HMAC-SHA256

New passwords are hashed via `ibPasswordHash::Hash` (`src/engine/core/crypto/passwordHash.{h,cpp}`) using PBKDF2-HMAC-SHA256 at 600k iterations (OWASP 2023) with a 16-byte system-RNG salt, stored in PHC-style format `$pbkdf2-sha256$<iter>$<saltB64>$<hashB64>`. `Verify` knows this form only — a bare MD5 is no password; callers use `NeedsRehash` + `Hash` to re-hash one below the policy's iterations on a successful login (see `ibApplicationInstance::AuthenticateUser`). MD5 stays in-tree for metadata integrity (`ibMD5::ComputeMd5`) — **never** reuse it for passwords.

Argon2id (OWASP #1, memory-hard) would be the stronger option but requires vendoring an external library; revisit when the threat model calls for it.

### Empty Catch Blocks

About 30 `catch (...) {}` sites exist in `backend.dll` — they live in
RAII destructors, Firebird driver rollback paths, and connection-pool
cleanup. The pattern is intentional: a destructor that throws is
worse than a swallowed error during cleanup, and a rollback that
fails on an already-failed transaction is a no-op. They are
**not** the "swallow real errors in production code paths" pattern.

When adding new code, follow the existing rule: `catch (...) {}`
only inside dtors / cleanup helpers, never in business logic. In
business code, log or rethrow.

---

## Build Commands

### Windows — MSBuild (preferred)

```cmd
# Release x64 from Developer Command Prompt
msbuild enterprise.sln /p:Configuration=Release /p:Platform=x64 /m

# Debug x64
msbuild enterprise.sln /p:Configuration=Debug /p:Platform=x64 /m
```

Output lands in `bin\<Platform>\<Configuration>\` — `Platform` is `Win32` (x86)
or `Win64` (x64), e.g. `bin\Win64\Release\`, `bin\Win32\Debug\`.

MSBuild needs no cmake: the backend project computes the engine half of the bytecode cache key (see *Runtime
infrastructure*) in an inline MSBuild task, by the rule of `compiler/engineFingerprint.cmake`, to the same hash.

### CMake (macOS / Linux)

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3   # cap parallelism on 16 GB RAM
```

DB driver options (all default OFF; SQLite is always embedded, no flag):
`OES_USE_FIREBIRD`, `OES_USE_POSTGRESQL`, `OES_USE_ODBC`.
See `docs/BUILD.md` for per-platform requirements.

---

## Running It — and the door an assistant comes in through

**Nothing here should have to be guessed.** This section exists because it was: an assistant lost a
turn on 2026-09-04 inventing `/F"…"` for the database folder, and the exe answered by vanishing —
no window, no dump, six lines in the journal and a stop. The options are below; a wrong one is now
also written into the technology journal with the accepted list beside it.

### Start a client on a folder base

```cmd
bin\Win32\Debug\appstudio.exe   --file=F:\projects\oes-bin\examples\fb_test301
bin\Win32\Debug\appworkspace.exe --file=F:\projects\oes-bin\examples\fb_test301
```

`--file=` is the **folder**, not a `.fdb`. Started with no `--file` and no `--address`, the studio asks for the folder with
a picker. A base an application server serves takes `--address=oes://server[:port]/<base>`, a web server's publication
`--address=` its link as the browser shows it (`https://server/<base>/`). **A base on a DBMS (PostgreSQL) is an application
server's and is opened by no client**: the cluster's console adds it, and its address, login and password stay with the
cluster, which decides whom to let in. The full list is `ibAppClient::OnInitCmdLine` (`frmclient/app.h`, the thin client's
program both derive from, reads it into `appData`: `address`, `trusted`, `file`, `ibuser`, `ibpwd`, `locale`; the
application adds `--debug`, the studio `--load-database=<unload>`: the base of `--file` made from an unload, nothing shown,
exit 0 or 1 — how the nightly makes `examples/fb_test_buh`, kept as its `database.osv`). The application's account is
`--ibuser` / `--ibpwd`. A password is better handed on stdin (`core/launchTicket.h`): every process of the machine can
read one on the command line, and the journal says the flag was there.

### The MCP server — how an assistant reaches the platform

**The port is the client's; the tools are the engine's.** The thin client opens the port on the person's
own machine (`frmclient/backend/mcp/mcpServer.h`) — the studio on `http://127.0.0.1:7374/`, the
application on 7375 (`ibPort::Assistant`, `core/net/ports.h`) — and carries every message, as it is,
over a connection of its own (`ibProtocol::ibMcp`) to the engine's MCP server (`frmserver/mcp`, one per
client, `ibClientHost::GetMcpServer`): in the studio's own process for a file base (fileserver), in the
application server for a base it serves. What a message means, the tools and their rights are all the
engine's. Nothing answers until that client is running with an application open — a refused
connection means the process is not up, not that the feature is missing. The port is off until a person
turns it on; the address, the port and the token are in the client's MCP settings, kept on that machine
for that person. The token is made the first time the settings are read and never made again behind
anyone's back.

**The first call must be `chat_say`.** Every other verb is refused until an assistant has said who
it is, what it sees and what it means to do — because the person at that studio is watching a
window that would otherwise stay silent while their application is read and changed. The refusal
text says exactly this, so the rule teaches itself.

Then the ones worth knowing before starting: `platform_state` (what is open, which dialect),
`metadata_tree` (the map), `app_run` (start the application — `appworkspace` by default, or `webserver`; **`restart: true`** after changing a
module — a running client keeps the bytecode it came up with), `debug_sandbox` (run statements
inside a stopped runtime, always rolled back; answers with `microseconds`), and the two journals —
`journal_read` for what the INSTALLATION did (logins, writes, postings: the accountant's record)
and `trace_read` for what the ENGINE did (the SQL as sent, query roads, driver traffic, and the
crash dump matched to the run that ended). `trace_read` reads files, so it answers for the process
under the debugger as well as for the studio itself.

---

## Branch Strategy

| Branch | Purpose |
|---|---|
| `master` | Release-tagged commits; stable |
| `develop` | Active development; target branch for all PRs |

All feature work happens on branches cut from `develop`. Pull requests target `develop`. Releases are merged from `develop` to `master` and tagged. How a pull request is taken, and the rules a change is reviewed against: [docs/development.md](docs/development.md); how the code itself is written: [docs/writing-code.md](docs/writing-code.md).

---

## Naming Conventions

| Element | Convention | Example |
|---|---|---|
| Public classes (backend) | `ib` prefix | `ibDatabaseLayer`, `ibValueMetaObject` |
| Public classes (frmserver / frmclient) | `ib` prefix | `ibValueForm`, `ibVisualHost` |
| Member variables | `m_` prefix | `m_pByteCode`, `m_strName` |
| Static members | `s_` prefix | `s_instance`, `s_listKeyWord` |
| Compile-time constants | `g_` prefix | `g_metaCatalogCLSID` |
| Macros (singletons) | lower camelCase | `appData`, `db_query`, `activeMetaData`, `debugServer` |
| File names | camelCase or lowerCamelCase | `compileCode.cpp`, `databaseLayer.h` |
| Metaobject aspect files | `<metatype>Metadata<Aspect>.cpp` | `chartOfAccountsMetadataSchema.cpp` |
| CLSID strings | `XX_YYY` pattern | `"MD_CAT"`, `"VL_NUMB"` |

**Per-metatype file split.** A metatype's implementation is one translation unit per ASPECT, all
beside its header in `metaCollection/partial/` and named after the metatype rather than the C++
class: `catalogMetadata.cpp` (the metaobject: ctor, lifecycle events, `ReadData` / `WriteData`),
`catalogMetadataProperty.cpp`, `catalogMetadataMenu.cpp`, `catalogMetadata_res.cpp`. The runtime
value, its manager and its commands carry no `Metadata` infix (`catalogObject.cpp`,
`catalogManager.cpp`, `catalogAction.cpp`); a base FAMILY takes its base header's name
(`commonObjectSchema.cpp`, `commonObjectProperty.cpp`).

**Everything a metaobject contributes to the database SCHEMA goes in
`<metatype>MetadataSchema.cpp`** — `ContributeTables` plus the `m_beforeChange` / `m_afterChange`
rules attached to the tables it declares — so the schema story for a metatype is one file, not a
section of a large one. A metatype has one only when it declares something of its own:
`commonObjectSchema.cpp` (the record / enum / register / hierarchy families — where a catalog's
and a document's tables come from), `metaStoredValueObjectSchema.cpp` (the stored-value family's
column in `sys_const` — a constant, a feature option), and `accountingRegister`, `accumulationRegister`, `calculationRegister`,
`chartOfAccounts`, `chartOfCalculationTypes`, `chartOfCharacteristicTypesMetadataSchema.cpp`. Full aspect table:
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) § `src/engine/backend/metaCollection/`.

---

## Metadata Object Types

The 13 business object types and their C++ classes (the registered set is `METADATA_TYPE_REGISTER`):

| Type | Class | Header |
|---|---|---|
| Catalog | `ibValueMetaObjectCatalog` | `metaCollection/partial/catalog.h` |
| Document | `ibValueMetaObjectDocument` | `metaCollection/partial/document.h` |
| Enumeration | `ibValueMetaObjectEnumeration` | `metaCollection/partial/enumeration.h` |
| Constant | `ibValueMetaObjectConstant` | `metaCollection/partial/constant.h` |
| InformationRegister | `ibValueMetaObjectInformationRegister` | `metaCollection/partial/informationRegister.h` |
| AccumulationRegister | `ibValueMetaObjectAccumulationRegister` | `metaCollection/partial/accumulationRegister.h` |
| DataTool | `ibValueMetaObjectDataTool` | `metaCollection/partial/dataTool.h` |
| Report | `ibValueMetaObjectReport` | `metaCollection/partial/dataReport.h` |
| ChartOfCharacteristicTypes | `ibValueMetaObjectChartOfCharacteristicTypes` | `metaCollection/partial/chartOfCharacteristicTypes.h` |
| ChartOfAccounts | `ibValueMetaObjectChartOfAccounts` | `metaCollection/partial/chartOfAccounts.h` |
| AccountingRegister | `ibValueMetaObjectAccountingRegister` | `metaCollection/partial/accountingRegister.h` |
| ChartOfCalculationTypes | `ibValueMetaObjectChartOfCalculationTypes` | `metaCollection/partial/chartOfCalculationTypes.h` |
| CalculationRegister | `ibValueMetaObjectCalculationRegister` | `metaCollection/partial/calculationRegister.h` |

Two more stand in the tree beside them. **`DocumentJournal`** (`partial/documentJournal.h`) keeps no records of its
own: it is one union of its documents, each read under its own rights. **`Sequence`** (`partial/sequence.h`, a register's
heir) says up to which moment the postings are in order: the registrations a document's posting writes, and a border per
key the engine moves back ([docs/private/sequence-arc.md](docs/private/sequence-arc.md)). And three carry an
application's behaviour rather than its data: `ScheduledJob` (a reference whose every row is a job,
`partial/parameterizedJob.h`; the fixed one is `PredefinedJob`), `EventHandler` (`metaEventHandlerObject.h`) and
`HTTPService` with its `URLTemplate` / `HTTPServiceMethod` (`metaHttpServiceObject.h`).

A **`SharedAttribute`** is declared once under Shared and then exists as a real attribute inside
every object checked into its **composition** — its own metaId, its own column, its own place in
restructuring. The copy (`SharedAttributeColumn`) delegates its type to the declaration and cannot
be edited where it sits. Membership rides `ibCompositionObject` (`backend/compositionHelper.h`) — a
mechanism of its own, deliberately not the section one ([docs/private/shared-attributes.md](docs/private/shared-attributes.md)).

One further metatype is neither a business object nor stored anywhere: **`SessionParameter`** — an
`ibValueMetaObjectAttribute` whose owner is the SESSION rather than a table. Declared under Shared
beside the jobs, set once per session by the **session module** (a second module property on the
application root, `SetSessionParameters`), and writable nowhere else — a write outside that module
raises, which is what row-level access can be filtered by safely. Reached as `SessionParameters.<Name>`
([docs/private/session-parameters.md](docs/private/session-parameters.md)).

**`FeatureOption`** (Shared, `MD_FOPT`) is a stored value like a constant — both derive
`ibValueMetaObjectStoredValue` (`metaCollection/metaStoredValueObject.h`; the constant adds `Type` and
`FillCheck`) — Boolean, one value per base, kept in `sys_const`, that also decides what the interface
SHOWS. Membership lives on the MEMBER, like a section's (`ibFeatureOptionObject`,
`featureOptionHelper.h`); opening an option shows them as a check tree, as a section or a shared
attribute does (MCP: `option_include`). Switched off, its members are **not available** — a third state
beside deleted and disabled, and deliberately NOT `IsAllowed`: the metadata, the schema and every query
stay as they are. ONE VERB everywhere: `IsAvailable()` — the gate `ibFeatureOptionGate`
(`featureOption/featureOptionGate.h`), a column (`ibBackendSourceColumn`; a model's column in its family's
words, `ibValueModelColumnInfo::IsColumnAvailable`),
a binding (asked of the columns it walks through, never of a path's numbers: the first hop is a form-local id),
a form element (its own *User visibility → Feature options* AND its parent's answer; "no source picked"
is the other question, `IsUnbound`), a settings path (`ibSettingsFieldTree::IsAvailable`; a quick filter
asks the composer) and the composers' own (`ibDataComposer::IsAvailable` — L5-1 over its source's fields,
L5-2 over its storage's columns) — the path laid out as hops by `ibQueryColumnFromPath`, walked by
`ibQueryConstructorModel::WalkPath` (the longest prefix a field is named, then `WalkFrom` by type).
Synthetic columns carry it (AND over what they are made of, `ibIsWalkAvailable` for a walk): a register
view's column `StandsFor` its attribute, an alias forwards, a nested query's and a computed output's take
it when made. A user's setting on an unavailable field STAYS: a grouping or a selected field on it is not
printed (`ApplyAvailableStructure`, `GetAvailableGroupDesc`, `SelectedFor`), a filter or a sort still applies. The
studio sees everything it EDITS; a composer answers as the application wherever it runs (it opens
`ibFeatureOptionGate::AsApplication` itself — in the studio the outermost scope reads the values afresh). An option may `Require` another (off above = off here); `InitialValue` answers while nothing
was ever written (the value column is created holding it: a field's DEFAULT is the column's write of the value a
fresh row holds — `ibBackendQueryColumn::CreateValue`, the type factory's pair repeated on the column: an attribute's
column makes it as its attribute does, any other of its type over its application, `GetMetaData`; structureBatch.cpp). Reached as `FeatureOptions.<Name>.Get()` ([docs/public/feature-options.md](docs/public/feature-options.md)).

A report's **composer** — a data composer declared inside the report: what to read and how to fold it — is
a `Template` of the `Composer` kind. What a template holds is ONE `ibTemplateDescription`
(core/description/templateDescription.h): its kind and the live schema of that kind, written by the schema's own
`*Memory` with the kind added; the other kind's schema asked for raises (2026-11-03; a composer was a metatype of
its own, `MD_CMPS`). What a template of a kind DOES — its events, its
menu, the value code is handed — is the kind's `ibTemplateProvider` (metaTemplateObject.h), not an `if` in the
template. The kind is chosen in a dialog when the template is added, as a form's is, and once — under any
owner, a document's or a data tool's too; `GetTemplate(name)` returns a fresh composition. The report names one
of them `DefaultComposer`, and a report that declares one needs no form — the generated form is a spreadsheet
bound to that composer. Embedded and external reports both have them, being the same metaobject. See
[docs/private/report-engine.md](docs/private/report-engine.md) §4f.

Other registered metatypes are **not** top-level business objects either; among them `ExternalDataTool`,
`ExternalReport`,
`AccountDimensionKindsTable` (renamed from `SubcontoKindsTable` on 2026-08-12 —
*subconto* was a calque; the concept is an **account dimension**, and its KIND is a
characteristic. The CLSID key `MD_SKTB` stayed, being an opaque body key rather than a name),
`AccumulationRegisterTotals` (the totals table became a
metaobject in its own right on 2026-07-29, rather than a bit on the register's id), and
`ConstantColumn` (`ibValueMetaObjectConstantColumn`; same day: a constant stopped BEING a column of `sys_const` and now HAS one —
it derives `ibValueMetaObjectAttributeBase`, so the form layer no longer casts it into a class it does
not derive from).

---

## Application Serialization

Metadata is serialized through the format-agnostic **`ibDataNode`** tree
(`src/engine/core/serialize/dataBuilder.h`). A metaobject contributes its
state into an `ibDataNode` tree; a pluggable **`ibFormatProvider`** then writes
that tree to bytes (and reads it back).

- **Entry points:** `ibMetaDataApplicationBase::LoadApplicationFromFile(fileName)` /
  `SaveApplicationToFile(fileName)` (`metadataApplication.h`).
- **`ibBinaryProvider`** (`dataBuilder.{h,cpp}`) — the packet, OES-RPC 1.0: the node's own
  bytes, the same in memory, in storage and on the client protocol's WebSocket (its layout in
  `dataBuilder.h`'s header). This is the round-trip path (Write + Read).
- **`ibJsonProvider`** (`serialize/provider/jsonProvider.{h,cpp}`) — JSON. `Write` emits JSON for
  diff/inspection; `Read` is a full parser: MCP and the client protocol's HTTP `POST` parse every
  JSON-RPC request through it (`rpc/rpcMessage.cpp`, before any login), as does the thin client
  (`frmclient/backend/serialize/dataProtocol.cpp`), so it refuses nesting past
  `ibJsonProvider::kMaxNesting` (256); `ibFileProvider` reads an application's node files through it.
  The view is lossy by design (Date → ISO string, Guid → its text, the type by name with a synthetic
  `TypeDesc`): a typed reader gets a date or a guid back from its text, but Write→Read does not give
  the same bytes — use `ibBinaryProvider`, or `ibXmlProvider` for text.
  A type is named only by the injected `SetTypeResolver` (no built-in fallback — the
  engine's resolvers, e.g. `ibMetaTypeResolver`, name built-in types from the static
  registry); `SetTypeLookup` supplies the name→clsid inverse. Tests: `tests/test_jsonProvider.cpp`.
- **`ibXmlProvider`** (`serialize/provider/xmlProvider.{h,cpp}`) — the node as XML, on the core's
  own XML (`core/xml/xmlText.h`, expat). Unlike the JSON view it loses nothing: a field that is not
  a string names its kind (`Kind="Number|Bool|Date|Binary|Empty|Array"`), a date keeps its
  milliseconds, a string XML 1.0 cannot hold goes as base64 — Write→Read→Write gives the same text.
  Refuses nesting past `ibXmlProvider::kMaxNesting` (256); types by the same `SetTypeResolver` /
  `SetTypeLookup`. Tests: `tests/test_xmlProvider.cpp`.
- **`ibFileProvider`** (`serialize/provider/fileProvider.{h,cpp}`) — an application as a directory
  of files: `Catalog/Goods/node.json` (the node in `ibJsonProvider`'s form), module texts and
  binaries beside it, from any depth of a value (`ObjectModule.Module.txt`). Laid out in memory (`files`, one field a file); `Publish` / `Collect`
  touch the disk. Entry points: `SaveApplicationToFiles` / `LoadApplicationFromFiles` (a directory, or
  the set of files), the Studio's *Application* menu, MCP `app_export_files` /
  `app_import_files`. Records and user accounts are excluded.
  See [application-files.md](docs/public/application-files.md). Tests: `tests/test_fileProvider.cpp`.
- The old XML/JSON application layer is **gone**: `metadataApplicationXML.cpp` /
  `metadataApplicationJSON.cpp` and the `SaveConfigToXML` / `LoadConfigFromXML`
  / `SaveConfigToJSON` / `LoadConfigFromJSON` methods no longer exist.

### What is serialized

All 13 business object types with: attributes (full type qualifiers), tabular
sections, forms (control tree + module code), object/manager modules, predefined
values, default form assignments, MetaDescription bindings (Owner, Generation,
RegisterRecord, ChartOfCharacteristicTypes, ChartOfAccounts), QuickChoice,
WriteMode, Periodicity, RegisterType, dimensions, resources, enum values. CLSID
stored as the 64-bit `ibClassId` hash.

### ibValue Serialization

A value packs itself into an **`ibDataNode`** — the same tree metadata is written through, so every provider (binary, JSON) comes for free and a text form is a rendering rather than a second implementation. The old `S: OES Serialize;;;…` string envelope is **gone** (2026-08-04).

- `compiler/value.h` — `Serialize(node)` / `Deserialize(node)` write and read the HEADER (the `IsTransferable` gate, then the type); the virtual `DoSerialize` / `DoDeserialize` are the CHILD's contents. The default knows the primitives only; composites override and ask their elements the same question.
- `compiler/valueSerialization.cpp` — `ibValue::FromNode(node)`, THE mechanism for turning a node into a value: read the type, create through the value registry, hand over the whole node.
- `metadataSerialization.cpp` — `ibMetaData::Serialize(value, node)` / `Deserialize(node)`, the DOOR. It creates the types only an application has (references, enum members — ids derived from metaIds) and redirects everything else to `ibValue::FromNode`. A value is blind to metadata.
- **Failure raises** (an `ibBackendException`; its heir `ibBackendRuntimeException` for a value with no packed form): a type nobody has, a value that cannot be created or read, a value with no packed form. Never a quiet empty — that is indistinguishable from a legitimately empty value.
- Bytes are the provider's choice at the callsite (`ibBinaryProvider` / `ibJsonProvider`), not a second pair of methods.

See `docs/private/serialization-io.md` §4a.

---

## Compiler Quick Reference

- **Opcodes:** defined in `src/engine/core/compiler/codeDef.h` as `OPER_*` enumerators. Call-family: `OPER_CALL` (named call — its frame is the call, whatever lambdas the body makes), `OPER_CALL_METHOD` (per-class method; a context method's call carries its number and its name's hash — `ibString::GetHashNoCase`, the one every member row keeps — so the interpreter compares two integers and asks by name only when they differ), `OPER_CALL_LINQ` (universal pipeline op dispatched by `ibLinqMethod` enum id, no string lookup), `OPER_CALL_LAMBDA` (dynamic call — target read from a slot at runtime, must wrap an `ibValueFunction`). Lambda body fences `OPER_LFUNC` (the active materialiser) / `OPER_ENDLFUNC`. (`OPER_FUNC_PTR` is retired — `OPER_LFUNC` materialises the lambda value.) The ternary `?(cond, a, b)` has no opcode of its own: it compiles as If does (`OPER_IF`, the chosen branch writes the result, `OPER_GOTO` over the other), so only the chosen branch runs — a call or a raise in the other one does not happen. (`OPER_ITER`, which computed both, is gone — 2026-10-09.)
- **Keywords:** 65, defined as `KEY_*` enumerators (`KEY_IF`=0 … `KEY_SHARED`) in the same file — includes access modifiers (`Public`/`Private`/`Protected`), the memoisation modifier (`Cached` — a SECOND axis that combines with an access one, legal on a Function only), preprocessor (`#Define`/`#Ifdef`/…), the LINQ block (`From`/`Where`/`Select`/`Join`/`Group`/…), the access-policy filter (`Restrict`) and the block's lock (`Lock` [`Shared`]). The matching token strings are `s_listKeyWord[]` in `translateCode.cpp`, in lock-step index order with the enum.
- **Built-in globals:** 113 functions + 8 procedures = 121 as of 2026-12-27, registered in `ibValueSystemFunction` (`src/engine/backend/system/systemManager.cpp`); count drifts as features land — grep `AppendFunc\|AppendProc` for the live total
- **Syntax modes:** VES (`If…Then…EndIf`, Visual-Basic-style, a legacy business-scripting dialect) and CES (`if (…) { … }`, C-flavoured); both compile to the same bytecode. The mode is the session's (`ibCompileState`, `compiler/compileState.h` — its application's, taken when its runtime is built; a thread with no session has its own): a process may hold bases written in different syntaxes. **CES is the default** for new applications (2026-05-10); existing serialised applications preserve their stored Syntax. The stored token is `ves` / `ces` (`ProgramSyntax.ves` / `.ces`; `vbs` was renamed on 2026-11-19 and is not read).
- **Anonymous functions:** `Function(args) ... EndFunction` and `Procedure(args) ... EndProcedure` (or CES `Function(args) { … }`) work as expressions — assignable to slots, callable through variables. Backed by `ibValueFunction` (`compiler/procUnitLambda.h`, CLSID `VL_FUNC`). Lambda's compile-context return kind is `RETURN_LAMBDA_FUNCTION` / `RETURN_LAMBDA_PROCEDURE` (`compileCode.h`). A lambda runs on the unit it was written in (`ibValueFunction::m_procUnit`, weak — refused once that module has ended), with its frame list laid on the call's frame (`ibRunContext::m_ppArrayContext`, which every frame carries); eval-in-lambda reads the outer frames from that list in `CompileExpression`. **Closure capture: a lambda takes the variables it references, not the frames** (2026-11-03; it took whole frames from 2026-05-11). The compiler lists them in `ibByteFunction::m_listCaptured` as (depth, slot) — depth 0 on the function they live in, which makes them cells (heap `ibValue`s) on entry (`ibRunContext::Capture`), depth ≥ 1 on each lambda that takes them; at runtime the lambda holds, per outer frame, an `ibRunCaptureContext` with just those cells, and outer-function locals resolve at depth ≥ 1 as before. See `docs/private/lambda.md`, `docs/private/closure-capture.md`.
- **Debugger ports:** 7700–7709 (`ibPort::Debugger`, `src/engine/core/net/ports.h`) — every process that can be debugged listens on the first free one, the studio looks in all of them

### Bytecode resolver (kind-driven, AOT-ready)

`ibByteCode` carries everything needed for cross-bc resolve, with no runtime dependency on the compile-context.

- `m_listVar`: `std::vector<ibByteCodeVarInfo>` — `ibVarKind` enum (`byteCode.h`): `Local / Export / External / Context / ContextProp / Protected`.
- `m_listFunc`: `std::vector<ibByteFunction>` — `ibFnKind` enum: `Local / Export / ContextMethod / Lambda / Protected` (the `Lambda` kind landed with the anonymous-function feature; cross-bc invisible, name-keyed lookups filter via `IsLambda()`).
- `m_listLocals` (per-function): same vector shape as `m_listVar`.
- Cross-table refs: `ContextProp / ContextMethod` carry `m_parentRef` indexing back into `m_listVar`.
- `ibByteBinder` reads `m_listVar` directly and binds slots whose kind ∈ `{External, Context}` (`IsBindRequired()`).
- Eval / watch expressions use `ibCompileEval` (in `procUnit.cpp`; `ibCompileCode::IsExpressionOnly()` is the virtual it overrides): the host's module and the procedure it stopped in are the expression's parent compile contexts, made from the bytecode, so a name is found as a line of the host finds it.
- A value that carries a module is `ibValueModuleDataObject<TValue>` (`moduleInfo.h`; the descriptor `ibRuntimeModuleDataObject` is constructed only through it). It binds FIRST, so the module's names head the value's member table; a class below binds its own. Every row carries the level of the binder that appended it, and a method without data gets its place on that level, from 0 — so a class switches on `GetMethodData(n, this, &Self::Fill…)` (its own enum, `ibNOT_FOUND` for another binder's row; `GetPropData(n, this, &Self::Fill…)` asks a property's row the same; a KIND of row is a filler of its own rather than an alias — a form's `FillFormControls` / `FillFormAttributes`, a record's `FillDataAttributes` / `FillDataTables`) and hands every other row up — the template answers it by the name (`ExecAsProc` / `ExecAsFunc`, the trusted window). A manager does the same: its base puts the module's methods first, each subclass binds its own verbs (`FillManagerMethods`).

See `docs/private/eval-scope-refactor.md` for the full architecture.

### Runtime infrastructure (landed)

- **Worker pool** — `ibWorkerPool` (`src/engine/backend/session/workerPool.h`) + headless implementation (`workerPoolHeadless.{h,cpp}`). Each session has a queue + an atomic "leased" flag (`workerPoolHeadless.h`); sessionless callers fall back to a `thread_local ibProcUnitState ts_fallbackPUState` in `session.cpp` (`ibSession::GetPUState`).
- **AOT bytecode cache** — `byteCodeAOT.cpp` serialises a compiled `ibByteCode` to a memory stream; deserialisation reverses the compile step without re-running the parser. Persisted in `sys_bytecode_cache`, looked up by **`(descriptor_id, application_md5)`**, where `application_md5` holds `ibByteCodeCache::CacheKey` — an MD5 of three things: `kAOTFormatVersion` (`compiler/byteCodeFormat.h`), `kEngineFingerprint` (a SHA-256 of every file under `backend/compiler/`, `backend/system/` and `core/compiler/` — the compiler, the interpreter, the built-in registry, the translator — written at build time into a generated `engineFingerprintBuild.h` — by `compiler/engineFingerprint.cmake` under CMake, by the `EngineFingerprint` task of `backend.vcxproj` under MSBuild, one rule and one hash), and the application's own digest (`ibMetaData::GetApplicationMD5()`). So an application save, a compiler change or a new built-in each make every older row unreachable, and `Invalidate()` is hygiene rather than correctness. The build stamp is no longer part of the key (2026-10-10): `core` is not rebuilt when the compiler changes, so a stale blob kept its key. Written by the RUNTIME lazily on first call to a descriptor; the Studio never writes it. See [docs/private/compiler-pipeline.md](docs/private/compiler-pipeline.md) §4a.
- **Per-session runtime image** — each `ibSession` owns `m_root : ibValuePtr<ibValueModuleManagerRuntimeApplication>` (built in `CreateRoot`; `GetManagerModule()`). Studio / coderunner edit-time managers come from `GetEditModuleManager(metaData)` / `EditModuleManagerFor(metaData)`, kept separate from the per-session runtime root.

---

## What Not To Do

- Do not add any wxWidgets `#include` to `core.dll` / `protocol.dll` / `backend.dll` / `frmserver.dll` /
  `fileserver.dll` source files — they have no wx include path and link no wx; a picture, a colour, a font there is
  the core's data (`core/graphics`)
- Do not give `core.dll` any wx (its zlib on Windows is wx's bundled build, nothing else), no base, no script, no
  metadata — it sits under frmclient as well as backend
- **Do not raise a MODAL from the engine.** `backend.dll` has no modal boxes of its own (verified
  2026-09-02; the last two were leftovers from when the studio and the engine were one binary —
  a `wxMessageBox` about a breakpoint, and a `ShowModalMessage` that showed a person a C++ function
  signature). A modal blocks the window until somebody clicks it, so a caller that is not a person —
  an assistant over MCP, a background job, the web server — is simply frozen, while the sentence
  that would explain it stands on somebody else's screen. Instead: state it with
  `ibValueSystemFunction::Message` (it asks the SESSION for its frame, so desktop shows and web
  queues), and where a caller can act on the reason, hand it back — `bool Verb(…, ibString* refusal)`.
  The only modals left in the backend are `Alert` / `Question`, which exist because a SCRIPT asked
  for one.
- Do not use raw `RunQueryWithResults(ibT("...%s..."), userInput)` for user-supplied values — use `ibPreparedStatement`
- Do not commit changes to `enterprise.sln` project GUIDs or global section entries unless you are adding/removing a project
- Do not define `NDEBUG` in Debug configurations
- **Do not add an AI agent as a git co-author.** No `Co-Authored-By:` trailer for Claude / Cursor / Codex / Copilot / etc., and no “Generated with …” footer in commit messages or pull-request bodies. The human who asked for the change is the only author — [docs/development.md](docs/development.md) §1; `.github/lint.sh` refuses it.
- Do not catch `const ibBackendException*` and swallow it silently
- **Do not cover a lying function with a `dynamic_cast` or `const_cast` in engine code** (`src/engine`): redo the
  function or make the missing door, and do not copy a cast because a neighbour has one. Put the type the callers know
  in the signature, ask the object through the virtual it already has, probe an `ibValue` with `ConvertToValue`, make
  non-const what changes. The roads and the one narrow use that stays:
  [docs/writing-code.md §4](docs/writing-code.md#4-casts).
- **Do not teach the schema differ a metadata case.** `DiffSnapshots`, `DiffColumnInto` and
  `NeedsRegeneration` compare two DECLARED snapshots and know nothing about metadata. When an apply
  goes wrong, fix the declaration (`DescribeTable`), not the differ — the banner in
  `backend/query/provider/database/structure/schemaSnapshot.h` says why and how to tell.
- **Do not wave off a slow Debug build with "Release will be fast".** Speed is accepted in the DEBUG
  build (Max, 2026-09-12: *"if debug works at a normal level, release will work fine — the debug
  build is the most serious examiner"*). What a checked build (MSVC, `_ITERATOR_DEBUG_LEVEL=2`) makes
  expensive is a real fault it magnifies. Every iterator is registered under ONE global lock, so
  count iterators, not comparisons. Every allocation fills its memory, so count allocations, not
  bytes. Every container, even an empty one, allocates a proxy, so a node full of empty containers
  pays for each. On a hot path: look values up by position (`ibRowValues::find_value`), keep a row in
  one `ibRowMetaValues` rather than a `std::map`, and move or swap what a stitch hands on. The payroll
  sheet at 40 000 employees ([docs/private/payroll-arc.md § 11.9](docs/private/payroll-arc.md)) is the worked example.

---

## Token Economy

Every tool call is a round trip that re-reads the whole context, so cost = turns × context size.

- **One turn, many calls.** Independent edits, reads and checks go out together in one response, not one per turn.
- **Read pieces, not files.** `Grep` for the place first, then `Read` with `offset`/`limit`; a build goes to a log and only the filtered errors come back.
- **Wide searches go to an `Explore` agent** — it reads in its own context and returns the conclusion.
- **One arc, one session.** After an arc is pushed and its lessons are in memory, start fresh (`/clear`).

---

## AI Agents

Specialized agents for OES development tasks. Defined in `~/.claude/agents/oes-*.md`.

### Security Scanner (`oes-security-scanner`)
Checks code for vulnerabilities: SQL injection (string concatenation in queries instead of `ibPreparedStatement`), buffer overflows (strcpy/sprintf), hardcoded credentials, unsafe file access, memory leaks (missing RAII). Flags MD5 password hashing as critical.

### Code Reviewer (`oes-code-reviewer`)
Reviews code against C++20 standards and OES architecture rules: RAII, const-correctness, explicit constructors, cross-platform compatibility (MSVC/Clang/GCC), naming conventions (`ib` prefix, `m_` members), no GUI headers in backend.

### Test Writer (`oes-test-writer`)
Generates Google Test tests. Naming: `TEST(ClassName, Method_Condition_Expected)`. Uses MockDatabaseLayer for unit tests, real SQLite for integration tests. Handles throw-by-value / catch-by-const-ref exceptions (see decision #5).

### CMake Writer (`oes-cmake-writer`)
Generates and fixes CMakeLists.txt. Target-based approach, C++20, compatible with MSVC 2022/Clang/GCC 11+. Handles wxWidgets submodule, optional DB drivers (OES_USE_FIREBIRD, etc.).

### System Architect (`oes-system-architect`)
Evaluates architecture, identifies coupling issues, circular dependencies, two-DLL separation violations. Proposes incremental refactoring plans.

### Performance Engineer (`oes-performance-engineer`)
Optimizes DB queries, bytecode interpreter (ibProcUnit), form rendering, memory usage. Profile before optimizing.

### Debugger (`oes-debugger`)
Diagnoses build errors (MSVC vs Clang), runtime crashes, logic bugs. Knows common OES pitfalls: circular includes, ibGuid conversion, empty catch blocks.

### Database Expert (`oes-database-expert`)
Schema design, query optimization, cross-DB compatibility (Firebird/PostgreSQL, plus SQLite for tests). All queries through ibPreparedStatement.

### Deployment Wizard (`oes-deployment-wizard`)
CI/CD, cross-platform builds (MSBuild + CMake), release management. PRs → develop, releases → master with tag.

### Code Refactorer (`oes-code-refactorer`)
Fixes MSVC-specific code for Clang/GCC, breaks circular includes, modernizes to C++20 where appropriate. One refactoring per PR.
