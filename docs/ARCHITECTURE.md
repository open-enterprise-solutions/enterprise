# OES Architecture

## Table of Contents

1. [System Overview](#system-overview)
2. [Layer Descriptions](#layer-descriptions)
3. [Application Bootstrap and Ownership](#application-bootstrap-and-ownership)
4. [Module Descriptions](#module-descriptions)
5. [Bytecode Engine](#bytecode-engine)
6. [Metadata System](#metadata-system)
7. [Sessions and Runtime Ownership](#sessions-and-runtime-ownership)
8. [Database Abstraction](#database-abstraction)
9. [Form System](#form-system)
10. [Debugger Architecture](#debugger-architecture)
11. [Key Data Flows](#key-data-flows)
12. [Localization (UI gettext)](#localization-ui-gettext)

---

## System Overview

```
  TOOLS                        THIN CLIENTS                              SERVERS
  coderunner                   appstudio · appworkspace ·          appserver
                               apptesting
            │                            │                                       │
            │                            ▼                                       ▼
            │                  ┌───────────────────┐  client protocol  ┌───────────────────┐
            │                  │  frmclient.dll    │  WS / POST,       │  frmserver.dll    │
            │                  │  protocol.dll     │◄─────────────────►│  fileserver.dll — │
            │                  └───────────────────┘  OES-RPC          │  a file base, in  │
            │                                                          │  the client       │
            │                                                          └─────────┬─────────┘
            ▼                                                                    ▼
  ┌────────────────────────────────────────────────────────────────────────────────────┐
  │  backend.dll — ibApplicationHost → its bases · ibMetaDataApplication ·           │
  │  ibCompileCode / ibProcUnit · ibDataQueryBuilder (queries) · composer · sessions · │
  │  locks · jobs · ibDatabaseLayer (+4 drivers) · ibDebuggerServer                    │
  └──────────────────────────────────────────┬─────────────────────────────────────────┘
                                             ▼
        Database tier — Firebird, PostgreSQL (production) · SQLite (tests, logging) · ODBC

  appcluster  ── appserver --worker processes, one or more per base; holds the clients' port and carries their sockets on
  webserver   ── browsers to application servers' bases (relayed) and to file bases (fileserver, in-process)
  launcher    ── the connection chooser: lists the bases, starts a client or the web server on one; holds none
  core.dll    ── under every library above, the client's as well as the engine's;
                 appcluster and appcluster-tray link it alone
```

Two roads lead into one engine, and a tool sits on it directly (`coderunner` links `backend` and wx, with no form);
the **launcher** holds no base — it lists them and starts the programs that open them, on `core`, `deskgui` and
`protocol`. A **thin client** draws only: its forms live in `frmserver.dll` beside the engine, and the two
talk the [client protocol](public/client-protocol.md) — across the network to an application server, or inside the
client's own process to a file base (`fileserver.dll`, loaded for it). The **servers** hold bases for clients who come
over that protocol. Under all of them sits `core.dll` — see [Core Layer](#core-layer-coredll).

---

## Layer Descriptions

### Application Layer (executables)

Each executable provides a `wxApp` (a console one, `wxAppConsole`) subclass. What it links decides what it is: the
tool and the servers link `backend` and pick the run mode and the kind of their own session; the thin ones link
`frmclient` + `protocol` and hold no base — unless they open a file base, when `fileserver`, loaded for it, brings the
engine into their process; the launcher links `deskgui` + `protocol` and holds none; the cluster and its tray link
`core` alone:

| Executable | Run Mode (`ibRunMode`) | Own session (`ibSessionKind`) | Purpose |
|---|---|---|---|
| `launcher.exe` | — | — | Connection chooser: a file base, a base of the server cluster (`server[:port]` and its name), a web server's publication by its link; starts the two clients on it |
| `appstudio.exe` | its host's | `Studio` (on the server) | The studio as a thin client: an application server's base by its address (`oes://host:port/base`, `oess://` over TLS) or a web server's publication by its link (`https://host/base/`), or a file base opened in its own process |
| `appworkspace.exe` | its host's | `Workspace` (on the server) | The workspace as a thin client, by the same two roads; holds no base of its own and runs no code |
| `apptesting.exe` | its host's | `Testing` (on the server) | Runs the scenarios of a base: each in a session of its own, as the person or the role asked, several beside each other, and everything it wrote taken back ([testing.md](public/testing.md)); started by the studio with its debugger, or by itself |
| `appserver.exe` | `eSERVER_MODE` | `Service` | The application server: serves one base of its server folder for the cluster, headless; protocol clients are `Workspace` / `Studio` |
| `appcluster.exe` | — | — | The application cluster: a console program — or a service of the system — on `core.dll` alone; `appserver --worker=<base> --route=<n>` for each base of its folder, as many as its `Processes`, started again when one falls; holds the clients' port and carries each socket on to the server its session lives in |
| `appcluster-tray.exe` | — | — | The cluster's tray, on `core.dll` alone: shows the cluster's servers and steers them over its control socket; starts the cluster — its service, or the program — when none runs |
| `appcluster-console.exe` | — | — | The clusters' console, on `core.dll`, `deskgui.dll` and `protocol.dll`: a list of clusters, this machine's and others'; the bases of each added, changed, checked and taken away while it runs, its servers steered, its sessions seen and ended, its administrators and its port |
| `webserver.exe` | `eFILE_MODE` (the file bases it opens) | — | The web gateway: browsers over HTTP(S) and WebSocket to file bases it opens and to application servers' bases |
| `coderunner.exe` | `eSANDBOX_MODE` | — | Executes a single script module |

> The run mode says only how the process holds the base — serving it (`eSERVER_MODE`) or as a file base for the one who started it (`eFILE_MODE`). What a session works in is its kind: either mode hosts studios, workspaces and jobs alike, and `StudioMode()` / `WorkspaceMode()` are answered by the current session's kind. The base loads and runs its application as it opens, before any session is let in; every session takes a reference to it, and a studio's session works in an editable application of its own.

### Core Layer (`core.dll`)

`src/engine/core/` — what the engine and its clients mean by the same words. Under `backend` and `frmclient`; of wx
only its bundled zlib (`wxzlib`, on Windows), and privately Asio, llhttp, expat, LodePNG, lunasvg, zint, libharu, ICU and Mbed TLS; reads no base, runs no script, draws no window. No metadata, no
factories, no checks: a schema stores ids and structure.

| Unit | Holds |
|---|---|
| `coreApi.h` | what every header of the core stands on, with no include of its own: `IB_EXPORT` / `IB_IMPORT` (every module's API macro is spelled with them) and `IB_EXPORT_VTABLE` (every module's `*_API_VTABLE`), `CORE_API` / `CORE_API_VTABLE` / `CORE_EXPORTS`, `IB_FORCEINLINE` / `IB_NOINLINE`, the platform — `__IBMSW__` / `__IBOSX__` / `__IBGTK__` — and the string's character and literal, `ibChar` (`char16_t` on every OS) / `ibT("…")` (`u"…"`); what wx's macros were to the engine — `ibNOT_FOUND` (-1), `ibASSERT` / `ibASSERT_MSG` / `ibFAIL_MSG` (checked in a Debug build; a failure is said once per place, to the handler `ibCrashGuard::SetAssertHandler` sets, else to the journal and stderr), `ibMAKE_UNIQUE_NAME` |
| `core.h` | `coreApi.h`, and id typedefs (`ibSourceId` — a source's field, `ibQueryId` — a query's field, `ibModelId` — a table's column, `ibRoleId`, `ibFormType` — a form's kind, `ibActionId`, `ibPictureId`, `ibVersionId`; `ibMetaId` — a metaobject's field, `ibPackageId` — a package's, `ibAppMetaId` — a metaobject's with its package, are `appMetaId.h`'s; `ibFormId` — a form's element with its package, `formId.h`'s) and `make_packageId`, `ibValueTypes`, `ibDateFractions`, `ibCtorObjectType`, the primitives' class ids (`g_valueUndefinedCLSID`, `g_valueBooleanCLSID` … `g_valueNullCLSID`) and `GetIdByVT`, `COMPONENT_TYPE_*`, the packed value node's field names `kValueFieldClsid` "t" / `kValueFieldData` "v" |
| `variant`, `variant_ptr.h` | `ibVariant` — THE value of the system: a flag, a number, a date, a text, or a counted reference to an object derived from it; its lifecycle, node serialization, the compare family (`CompareValueEQ` …). No base class, no factory; copying a value (`CloneValue`) and looking one up by text (`FindValue`) are the runtime's, not the variant's. A literal, a property's value, a cell, a sheet parameter are each one; the engine's `ibValue` (+ runtime, factory) and the thin client's (+ a small factory) derive from it. `ibVariantPtr<T>` — a counted, typed holder |
| `clsid.h`, `fstring`, `fnumber`, `fdatetime`, `fboolean`, `guid`, `stringUtils.h` | `ibClassId`, `ibString` (+ pool, `ibEmptyString`), `ibNumber`, `ibDateTime` (a wall-clock reading, no wx; free-form text read by `fdatetimeParse.cpp` — [date-model.md](public/date-model.md)), `ibBoolean`, `ibGuid`. The core's text is `ibString` throughout; `wxString` meets it only in `fstring.h`, the conversion both ways |
| `codePage.h` | `ibCodePage` — how a text becomes bytes and back: UTF-8, UTF-16, windows-1251, cp866 by name, the machine's ANSI / OEM pages (UTF-8 off Windows); `Decode` / `Encode` over `ibMemoryBuffer` |
| `compiler/` | the script language's words and its text: `codeDef.h` (opcodes, keywords), `ibTranslateCode` (the lexer — `s_listKeyWord`; its constant is an `ibVariant`), `ibParseCode` (what a module text declares, read without compiling it — the procedures window, autocomplete, the module outline), `ibFoldCode` (where a module's text folds — both code editors'), `ibLinqBlock` (LINQ's block syntax as parts). The compiler and the interpreter are the backend's |
| `formatString` | `ibFormatString` — the `Format` string as a value: `Parse` / `Render`, `Apply(const ibVariant&)`, `FromTypeDesc` (the format a type description gives, over either side's description) |
| `regEx`, `scopeGuard.h` | `ibRegEx` — a regular expression over ICU's: Perl's grammar as wx's PCRE2 was, `\p{L}` a letter of any alphabet, `ibRE_ICASE` Unicode's case folding, a pattern that does not compile is an answer (`Compile` false); `^` and `$` are a line's ends and `.` does not cross one. `ibON_BLOCK_EXIT_SET` / `ibON_BLOCK_EXIT_NULL` — a variable takes a value when its block ends, however it ends |
| `memory/` | `ibMemoryBuffer` (bytes: shared until written, the string's shape, no wx), `ibMemoryPool` (the per-thread block pool of strings and buffers), `ibWriterMemory` / `ibReaderMemory` (chunked byte streams over a buffer), lz block compression, `ibZlibDeflate` / `ibZlibInflate` (zlib's form — a stored blob's). A read, seek or advance past the end of a block, or a zero-terminated string with no terminator inside it, is refused (`ibCoreException`) in every build |
| `serialize/` | `ibDataNode` / `ibDataValue` and `ibBinaryProvider` (the node's own bytes); `provider/` — `ibJsonProvider`, `ibXmlProvider`, `ibFileProvider`. A type is named only by the injected resolver (`SetTypeResolver`). The JSON and XML readers refuse nesting deeper than 256 (`kMaxNesting`, the root counted) |
| `json/` | `ibJsonText` — how a string is spelled in JSON, said once: the JSON provider's view and the script's `JSONWriter` both escape through it |
| `xml/` | XML read and written by the engine itself, never through wx: `ibXmlParser` (a pull parser over expat, `src/3rdparty/expat`, behind a pointer — no header names its types), `ibXmlWriter`, `ibXmlDocument` / `ibXmlNode` (a document held whole as a tree, read with that parser, from a string or straight from a file's bytes — the one road to a tree: the workbook reader's and `ibXmlProvider`'s), the encodings by `ibCodePage` (`core/codePage.h`), `ibXmlNodeType`. What a script sees of it is `backend/system/value/valueXml.h` |
| `zip/` | `ibZipReader` / `ibZipWriter` — the zip format over std streams: stored and deflated entries, UTF-8 names, ZIP64. A format, beside `json/` and `xml/`, not memory: a backup, a workbook's and a document's package, the help and the web site are zips |
| `pdf/` | `ibPdfDocument` — a PDF drawn page by page in the DC's words (fills, rules, clipped and turned text in a TrueType font handed in as bytes), points with y down; libharu (`src/3rdparty/libharu`, taken as released) underneath, included nowhere else. The spreadsheet's PDF format (`backend/sheetFormat/sheetFormatPdf.cpp`) lays a sheet out on it |
| `exception` | `ibCoreException : std::exception` — the base of every refusal (see [Exception taxonomy](#exception-taxonomy)) |
| `description/` | the schemas both sides read and write the same way: `ibSourceDescription` (a binding path as hops), `ibCommandDescription` (a command path as hops), `ibCalcScheduleDescription`, the three ways a choice is narrowed (`choiceLinkDescription.h`: `ibChoiceTypeLinkDescription`, `ibChoiceParameterLinksDescription`, `ibChoiceParametersDescription`), `ibChoicesDescription` (a switch's items), `ibPredefinedDescription` (the declared items), `ibTemplateDescription` (a template's kind and that kind's schema), `ibCompositionDescription` (what a list and a report are: filter, sort, grouping, structure, parameters, variants — every value in it packed as a node, restored by the side's `backend_composition.h` against its application, which also holds the check `ibValidateSettings`), `ibHomePageDescription`, `ibJobScheduleDescription` (when a job is due, as fields and masks — what they mean, and whether they are well formed, is `ibJobScheduleRules`, `job/`), `ibPictureDescription` (an engine picture's id, an application's Guid or the image bytes — whether the engine has that id is asked by whoever reads it), `ibSpreadsheetDescription`, `ibStandardCommandDescription` (the action a tool runs — a system id or a handler's name), `ibTypeDescription` / `ibMetaDescription` (a type as clsids + qualifiers; a binding as metaIds — the ids alone, no names: an id that names nothing is dropped by whoever reads it). A schema holds ids and nodes, never a value |
| `graphics/` | a picture, a font, a colour, a point, a size, a rect — as DATA, for both sides and for a page: `ibPicture` (a PNG's bytes; its size, scaled and read from a master's Base-64 by LodePNG, drawn from SVG by lunasvg and said as SVG), `ibFont` (face, style, weight, fractional size, family, underlined, struck through), `ibColour` (RGBA or none), `ibPoint` / `ibSize` / `ibRect` (wx's, byte for byte), a sizer's words `ibAlignment` / `ibOrientation` / `ibDirection` (`geometry.h`, wx's numbers — a stored value reads the same). The conversion to wx is each window's (the thin client: `ibProtocolImage`, `frmclient/win/picture.h`); the backend and frmserver have no wx image. The backend and frmserver hold fonts, colours, points and sizes only as these (property cells, form defaults, sheet cells); `typeconv` (`Font`/`Colour`/`Point`/`Size` ⇄ wx) lives in `deskgui/typeconv.h` |
| `tabular/` | `tabularModelView` — the table's model view, ONE for the server's tables and the thin client's: `ibDataViewModel` (values, hierarchy, the paged fetch, the notifier, `SubmitFetchAsync` — a thread of the model's own, bare: no session, no base), `ibDataViewItem` / `ibDataViewObject`, `ibDataViewItemAttr` (a row's look — colours as `ibColour`; the font it lays over a view's is the side's, `ibEffectiveFont` beside each data view), `ibFetchDirection`, `s_constIgnoreParent`. The server's models bind the fetch thread to the asker's base in `ibDataViewModelProvider` (`backend/tabularModel.h`) |
| `query/` | the query language's words: `ibQueryKeyword` + the keyword and scalar-call tables (`queryKeywords`), `ibQueryDimUnfold` (`queryUnfold.h`), `ibBalanceRole` (`queryBalanceRole.h`), the period units (`queryPeriodUnits.h`). `ibQueryAggregatesFor` / `ibQueryAggregateCallsFor` — the aggregates a type admits: the lowering refuses by it, every window offers by it. `ibQueryConstructorField` — a field a source or a text offers (name, caption, type, picture, available); `ibQuerySourceParameter` — a source call's parameter. The L4-1 text itself (since 2026-10-20): `queryLexer`, `queryParser`, `queryAST.h` / `queryAstExpr.h` (one AST, shared with LINQ), `queryRender`, `queryRewrite`, and what they give back when a text does not read (`queryRefusal`). `anyQueryConstructorModel` — the query constructor's model, held by either side. Names stay strings here; resolving them against an application is the backend's lowering |
| `job/` | `ibJobScheduleRules` — what a schedule means at a moment: allowed, the next one, its sentence, well formed |
| `spreadsheet/`, `composition/` | `ibSpreadsheetObject` — the sheet as a model, ONE class for the engine and the thin client, each side adding its listener and its values; `ibSheetFormat` — a foreign table file read into it and written out of it; `ibCompositionTheme` — the palette a report is painted in |
| `net/` | the engine's HTTP: `ibHttpServer` — HTTP/1.1 and WebSocket over plain TCP or TLS, asynchronous (Asio; llhttp parses; Mbed TLS), a waiting socket a buffer, not a thread; it refuses oversized and slow requests and foreign origins by itself, and plain HTTP off this machine unless the owner allows it (`m_clearBeyondMachine` — the debugger's alone; `ibIsLoopback` says what is this machine). `ibHttpClient` / `ibWebSocketClient` / `ibHttpPost` — the connections out (the web server's, the thin client's, the debugger's, a script's HTTP), over TLS when handed a client's trust (`ibTlsClientContext`, made once for all of a caller's sockets); `ibWebSocketRelay` — a socket carried on to a server (the web server's, the cluster's); `ibIoThreads` — the I/O threads that carry them, a server's or a process's that listens on nothing. Asio stays in this folder: whoever holds the threads hands on the threads |
| `server/` | `ibServerConfig` — the server folder (`server.conf`, `server.key`, `cluster.token`), read by the application server and the cluster; `clusterControl.h` — the words of the cluster's control socket (states, fields, verbs) |
| `crypto/`, `tls/` | `ibFieldCipher` — AES-256-GCM over Mbed TLS (the server's secrets, the protected fields); the session's bearer token (CTR-DRBG bytes, SHA-256 kept); the Mbed TLS configuration (threading on: two handshakes at once) |
| `fiber/` | `ibFiber` — a stackful fiber pinned to its thread: a script that waits parks on one (`workerPoolHeadless`); `ibFiberLocals` — the values a parked fiber must not leak into the next session on the thread |
| `syntaxHelper/` | the syntax helper's corpus — `ibHelpService` (the process's, reloaded atomically), `ibHelpCorpus`, its loader and resolver |
| `startProcess`, `launchTicket` | `ibStartProcess` — a program started from any thread, not waited for; a child's passwords on its stdin, never on its command line; `ibRunProcess` (waited for, its output read); `ibStopProcess` / `ibKillProcess` / `ibProcessExists` |
| `system` | the system as it is: `ibHostName`, `ibUserName`, `ibOsDescription`; this process's `ibSetEnv` and `ibCommandLineArguments` |
| `dynamicLibrary` | `ibDynamicLibrary` — a library loaded at run time by path, asked for its functions; `CanonicalizeName` / `Extension` — the file a library's name is on this system. The database clients, the protocol's fileserver and the plugin manager load through it |
| `pictureRegistry`, `picturePredefined`, `fileKind`, `typeName`, `utils/base64.h` | the pictures a process registered, by number, as data; the file kinds the platform writes, in one table; a class's name as the source writes it (`ibTypeInfoName`); base64 straight into and out of `ibString` |
| `logger/`, `mcp/`, `settings/` | the journal's question and row (`ibLogFilter`, `ibLogRow`; the reader is the server's), `ibMcpSettings`, the settings shelf's words (`ibSettingsCategory`, `ibComposerSettingsEntry`; the storage is the server's) |
| `roleCompositionMode.h`, `selectorDataType.h`, `propertyChoiceMode.h` | one vocabulary each: how a role combines, what shape a type is picked in, how many of a property's choices are held |
| `localization/` | `ibLocalization` — template (`ibLocalizationEntryArray` or `en = '…'; ru = '…';`) + a language in, that language's text out; missing language → the first written. The owner passes the language — on each side `ibBackendLocalization::GetTranslateGetRawLocText` says the session's, so a reader passes only the text. `ibDictionary` — the engine's own gettext: `_()`, `ibPLURAL`, `ibGETTEXT_IN_CONTEXT`, `ibGetTranslation`, the language the thread's base's ([translations.md](public/translations.md)). `locale.h` — the process locale, wx's locale subsystem ported over ICU's names: `ibSystemLanguage`, `ibSetLocale` (a language by any of its names — POSIX, BCP 47, in English — a language alone with CLDR's likely region). `numberInWords.h` — `ibNumberInWords`, a number in words by its language's rules. `calendarName.h` — `ibCalendarName`, a month's, a weekday's and the half of the day's name as the language says it (`ibDateTime::MonthName` and its kin ask it). `datePattern.h` — `ibDatePattern`, the pattern a language writes for a CLDR skeleton, in the engine's letters (`Format`'s `DLF`). `firstWeekDay.h` — `ibFirstWeekDay`, the day a language's week starts on (the client's calendar). `numberSeparator.h` — `ibDecimalSeparator` / `ibGroupSeparator`, the characters a language separates a number with (`Format`'s `L`; `NDS` / `NGS` win). `collation.cpp` — `ibString::Cmp` (`fstring.h`) and with it `operator<`: the order a sort puts words in, Unicode's (CLDR root), every alphabet at once and no language asked, since one list holds any — every sort, a script's `<`, `Min` / `Max`; two texts equal as words and apart as characters are told apart by the characters' numbers, so 0 is the same text. `==`, the hash, `IsSameAs` and an ordered map's key (`std::less<ibString>`) are the characters'. `ibLanguageOf` (`locale.h`, `language.cpp`) — a locale's language, a language ICU has data for. `character.cpp` — a letter and its case past ASCII, as Unicode has them: the `char32_t` overloads of `ibIsAlpha` / `ibIsUpper` / `ibIsLower` / `ibToLower` / `ibToUpper` (`fstring.h`), not the process locale's. `timeZone.h` — `ibTimeZone`, a zone by its IANA name and a reading told on its clock and back (`ToLocal` / `ToUniversal`), by the rules ICU's data carries, the same on every system ([date-model.md](public/date-model.md)). All over ICU (`src/3rdparty/icu`, static, its data inside core.dll and never a file — `language.cpp` says so as core loads), read in these files alone |
| `diagnostics/` | the technology journal (`ibTechJournal`, `ibJournal*`) — ONE per process, the engine's, the protocol's and the client's lines in one file; `ibCrashGuard` (idempotent `Install`), leak tracker, `debugTrace.h`. The programs' wx side is the desktop library's, header-only: `deskgui/app.h` and `deskgui/console.h` ([Entry-point helpers](#entry-point-helpers)) |
| `build` | `GetBuildId` / `GetBuildStamp`, the program version (`OES_VERSION_MAJOR` / `_MINOR` / `_RELEASE` — every version resource reads them too) |
| `version.rc2`, `program.manifest`, `server.manifest` | what every program's and library's resources share: the version block (company, product, copyright, the version from `build.h`) and the manifest merged into every executable's (supported OS, long paths); the second one is `appserver`'s and `webserver`'s alone (the segment heap) |
| `fileSystem` | `ibProgramFolder` — where the files a program shares are looked for (`backend.conf`, `lang/`, `help/`, `plugins/`, `_fb/`, `web/`, `server/`, the other programs): the executable's folder, or on macOS the folder that holds the `.app`. `ibDiagnosticFolder` — where `journal/`, `crashdumps/` and `oes-debug.log` go: the program folder, except for a program running from a macOS bundle, which writes under `~/Library/Logs/OES` |
| `core.cpp` | `DllMain`: `DLL_THREAD_DETACH` drains the `ibString` pool for every process that holds one, engine or not |

- Links: backend → core (PUBLIC); protocol → core; frmclient → core + protocol; appworkspace, appstudio → frmclient +
  protocol + core; webserver → protocol + core; appcluster, appcluster-tray → core alone; launcher, appcluster-console → deskgui +
  protocol + core.
- Not in core: `typeconv` (fonts/colours/GDI, dates ⇄ `wxDateTime`; in the GUI sides only, not in backend since 2026-10-13), frmclient's `dataProtocol` seam, the value's storage (each side's own),
  the data view controls (deskgui's, `deskgui/univ/dataview/`).
- Every executable and library carries a version resource: its `<name>.rc` beside the project names the file and its
  kind and includes `core/version.rc2`; a program with a window adds its icon. Every executable merges
  `core/program.manifest`, the two servers `core/server.manifest` too; wx adds the common-controls one by itself.

### Backend Layer (`backend.dll`)

The backend is the core engine. It is self-contained — no GUI dependencies. Key objects:

- **`ibApplicationHost`** (`src/engine/backend/appHost.h`) — the PROCESS: the bases it holds, and what belongs to the process rather than to any base — the plugins, the platform locale and the syntax-helper corpus, the one worker pool, the limits read from `backend.conf`. See [Processes and bases](#processes-and-bases).
- **`ibApplicationInstance`** (`src/engine/backend/appData.h`) — ONE BASE: its connection pool, lock manager, session registry, job manager, settings storage, temporary files, logger and metadata. A process holds one (a thin client's file base, the application server, the tests) or several (the web server, a file base per publication). Reached through the `appData` macro, which answers the base of the session the thread works for — there is no global current base. Per-session state (user info, ProcUnits, frame) lives on `ibSession`; sys_user on `ibUserInfo`; the sys_session snapshot on `ibSessionSnapshot` produced by `ibSessionRegistry`.
- **`ibMetaDataApplication`** (`src/engine/backend/metadataApplication.h`) — loads, saves, and manages the metadata tree (all business objects). Accessed via `activeMetaData` — the calling session's own application. Stores compile cache (compiled bytecode) per module descriptor; runtime instances live in sessions.
- **`ibSession` / `ibSessionRegistry`** (`src/engine/backend/session/`) — per-session state and the base's session manager (one registry per base). The session is reachable via `ibSession::Current()`: the calling thread's own binding, else the base's fallback — the process's own session in that base (never a job's or a web tab's). `ibSessionScope` and `ibSessionThreadBinding` are the RAII helpers that bind a session to the calling thread. See [Sessions and Runtime Ownership](#sessions-and-runtime-ownership).
- **`ibDebuggerServer`** (`src/engine/backend/debugger/debugServer.h`) — the debuggee's port: a WebSocket on the core's HTTP that takes one studio and relays debugger events.

### Thin client layer (`protocol.dll`, `frmserver.dll`, `deskgui.dll`, `frmclient.dll`, `fileserver.dll`)

The desktop front (`frontend.dll`, the thick `designer.exe` / `enterprise.exe`, the old web `wfrontend.dll`) was removed
on 2026-10-27; it is kept on the branch `oes/thick_client`. It carried two functions at once — the forms' logic and
their drawing. The thin client splits them, with the
[client protocol](public/client-protocol.md) between: **`frmserver`** holds the forms on the server and answers clients;
**`frmclient`** keeps the frame it was answered (its communicator) and draws it (main window, document/view, controls,
editors) for **`appworkspace.exe`** and
**`appstudio.exe`**, on **`deskgui`** — the desktop's user interface library (the custom-drawn engine and the controls and dialogs built on it,
which the launcher places too; it links `core` alone); **`protocol`** is
the contract both keep (`protocol.h`, no dependencies — `frmserver` includes it only) and the talking side's library
(`frmclient` and the web server link it). **`fileserver`** puts `backend` + `frmserver` into the client's process for a
file base. `core`, `backend`, `frmserver`, `protocol` and `fileserver` include and link no wx; `ibString` ⇄
`wxString` is templates in `core/fstring.h`, made only in a program that includes wx. `frmserver`'s doc/view (`frmserver/docView/`) is wx's without its
RTTI: a template holds its document class's `std::type_index` and the two functions that make the document and its view
(`AddDocTemplate<TDoc, TView>`). `frmclient` does not link `backend`; it links `core` (node and JSON, string, number, date, guid, exception,
localization — the same classes the engine uses). The schemas (type, settings, sheet, composition), the table's model view
and the words both sides speak (a query's fields and aggregates, a schedule's rules, the journal's question, the settings
shelf) are core's, one copy for both sides; `frmclient/backend/` keeps reduced copies of the rest — same names and classes, only
what the client's windows use (the type factories, a value fitted to its type, a composition's values restored) —
meeting the wire at `frmclient/backend/serialize/dataProtocol.h`; its `backend_core.h` / `backend.h` /
`backend_exception.h` just include core. Chain: core → backend → frmserver ⇄ protocol ⇄ frmclient → appworkspace,
appstudio. The studio keeps beside it what only a studio's windows need (`appstudio/backend/`: its
debugger client among them). See [thin-client.md](public/thin-client.md).

Form objects:
- **`ibValueForm`** — an open form, on each side of the wire: the server's (`frmserver/visualView/ctrl/form.h`) holds the control tree and answers user events; the client's (`frmclient/visualView/ctrl/form.h`) draws it.
- **`ibVisualHost` / `ibVisualHostClient`** — who holds a form and takes its controls through their life (`frmserver/visualView/visualHost.h`, no window: the frame it draws), and the client's view of a tab drawn from that frame (`frmclient/visualView/visualHostClient.h`).
- **Doc-view frames** — backend-facing interface `ibBackendDocFrame` (`backend/backend_mainFrame.h`); the server's implementation is `ibClientFrame` (`frmserver/client/clientFrame.h`: the frame of one client, held on the server — a script's `OpenForm`, `Message`, `Question` land there). The client's window is `ibFrontendMainFrame` (`frmclient/mainFrame/mainFrame.h`); coderunner has `ibFrameCodeRunner`. The frame is owned by the `ibSession` that created it (no process-level singleton on the backend side); backend code reaches it through `ibSession::Current()->GetFrame()` or `ibSession::CurrentFrame()`.
- **`ibCodeEditor`** (`frmclient/win/editor/codeEditor/`) — the Scintilla-based script editor of the studio. Highlighter, fold parser (core's `ibFoldCode`), auto-indent on Enter, format / increase / decrease indent, comment add/remove, Ctrl-Space autocomplete, GotoLine + ProceduresAndFunctions dialogs all live here. Debugger integration is a studio-only concern, kept out of the base via virtual hooks (`IsDebuggerEnterLoop`, `OnEditDebugPoint`, `OnPatchModule`, `OnEvaluateToolTip`, `RefreshBreakpointMarkers`, …); `ibCodeEditorStudio` (`appstudio/win/editor/codeEditor/codeEditorStudio.h`) overrides them. `coderunner` carries its own copy of the old desktop editor (`coderunner/win/editor/codeEditor/`, with its dialogs in `coderunner/win/dlgs/`), with no document behind it.

---

## Application Bootstrap and Ownership

### Processes and bases

A process holds **one base or several**. `ibApplicationHost` (`backend/appHost.h`) is the process: it owns its bases (`std::unique_ptr<ibApplicationInstance>`, in the order they were opened) and whatever is the process's rather than a base's. `ibApplicationInstance` (`backend/appData.h`) is one base and owns that base's subsystems. A thin client's file base (`fileserver`) and the application server (`appserver.exe`, started by the cluster, `appcluster.exe`: a base per process, so a fault in one does not take the others) hold one base; the web server holds the file bases it publishes, one per publication; the tests hold one. Design and decisions: `docs/private/multi-base-process.md`.

There is **no global current base**. A thread reaches a base through a chain of owners: its session → the session's registry → the base → the process. `ibApplicationInstance::Get()` (the `appData` macro) answers the base of the session the thread works for, else the base the thread is bound to (`ibApplicationInstanceScope`: the thread opening or closing a base, a model's read thread, the web server's HTTP threads). A thread with neither is refused with an exception; `Get(false)` answers null instead, for destructors and teardown. A base's own service threads (the registry, the job tick) do not bind — they hold their base and ask it. Every `Get*()` returns `nullptr` before the first base opens and after the last one closes.

| Owner | Holds |
|---|---|
| `ibApplicationHost` — the process | its bases; the plugins (loaded once); the platform locale and the syntax-helper corpus; ONE worker pool for every base; the limits of `backend.conf` (`Workers`, `Bases`, `MemoryLimit`, the default `Connections`) |
| `ibApplicationInstance` — a base | connection pool (sized by the base's own `infobase.conf`), lock manager, L4 queryable factory, session registry, job manager, settings storage, temporary files, logger, active metadata |
| `ibSession` | its connection holder, its runtime (ProcUnits), its frame or visual host |

A connection layer knows its pool (`ibDatabaseLayer::GetPool`), so a transaction is pinned in the base it runs in, never in "the current" one.

### Opening a base

```
  exe-specific main()
    • argv parsing, runMode pick
    • ibCrashGuard::Install (headless) OR ibWxApp::OnInit (GUI)
    • ibApplicationInstance::CreateAppDataEnv(ibFileInstanceRequest)  ← the type is the run mode; name, locale,
                                                      the folder, a PostgreSQL server when named (else Firebird)
      or CreateAppDataEnv(ibServerInstanceRequest)  ← the server folder + the base's name: the DBMS is read
                                                      from server.conf by the opening itself
          │
          ├─ ibApplicationHost::Ensure(runMode)   the process comes up with its first base;
          │                                       one beyond backend.conf `Bases` is refused
          ├─ the driver opens the database        Firebird file / PostgreSQL server
          ├─ new ibApplicationInstance            its subsystems, in init order (below)
          └─ ibApplicationInstance::Open          ONE road for every kind of base:
               listed in the process, the opening thread working for it,
               pool (infobase.conf `Connections`), CanOpen (held by another process?),
               system tables + migrations (the application's too), locale, logger, platform jobs,
               then the application — loaded and run before any session is let in — the session registry
               and the job manager.
               Refused or thrown → closed again, alone; the other bases stay.
```

### Construction order (`ibApplicationInstance::ibApplicationInstance`)

The init list is **the** ordering contract:

| # | Field | Why this slot |
|---|---|---|
| 1 | `m_connectionPool` | Everything else needs DB access. `Open` inits it once the database is open. |
| 2 | `m_lockManager` | Its holder names the pool from the token — it never asks "the current" one. |
| 3 | `m_queryableFactory` | L4 query-engine source factory; its descriptors follow the metadata's open/close. |
| 4 | `m_sessionRegistry` | After the pool, so the first session can already check connections out. Its work runs on the process's worker pool. |
| 5 | `m_jobManager` | The base's scheduled jobs; each run opens a session of its own. |
| 6 | `m_settingsStorage` | sys_settings — what people saved on their forms and lists. |
| 7 | `m_tempStorage` | sys_file — the sessions' temporary files; a connection of its own from the pool, as the lock manager's. |

The MCP server is not the base's: the engine's is one per client (`frmserver/mcp`, `ibClientHost::GetMcpServer`), and the port is the client's, on the person's machine.

`m_logger` is created by `Open` (`CreateLogger`) after the tables exist. `m_activeMetaData` — the application's `ibMetaDataApplication` — is made, loaded and run by `Open` (`CreateActiveMetaData(applicationInstance, flags)`, the flags from the request: the debug server), before any session is let in; an application that does not come up refuses the base. Launcher and coderunner have none. It is held for the sessions to come: a session takes its own reference when it is let in and lets it go when it leaves. A studio's session (`Studio`) takes none: it makes the application it edits, an `ibMetaDataApplicationStorage`, and holds it alone (`ibSession::AcquireMetaData`). Its apply replaces the active one with the application it published (`ReplaceActiveMetaData`); sessions already working finish on the old one, which closes with its last holder. The job manager starts with the base, at the end of `Open` — jobs need no user. Every metadata — an application, an external report or data tool, an application file — is made by `ibMetaData::MakeShared` and held by `shared_ptr` by whoever works in it. The plugins and the syntax-helper corpus (constructed in `InitLocale()` once the locale is settled — see `docs/private/syntax-helper-design.md`) are the process's.

### Closing a base (`ibApplicationHost::Close` → `ibApplicationInstance::Close`)

Two steps. The base is first **closed while it is still listed** — its sessions, removing their rows as the registry stops, ask `ibApplicationHost::HasRegistry` whether their registry still stands, and the answer must be yes — and only then taken out of the set and freed, an empty shell:

```
ibApplicationInstance::Close() {
    m_jobManager->Stop();               // nothing of ours still runs against what goes next
    m_sessionRegistry->Stop();          // drains this base's work off the shared pool, DELETEs sys_session
    m_activeMetaData->OnDestroy();
    release(m_activeMetaData);          // the base's reference — its last holder closes it, while the pool stands
    m_connectionPool->Shutdown();
    // then every field is released in reverse declaration order, each emptied under the
    // process's lock first, so a question asked after it is gone reads "none"
}
```

`ibApplicationHost::CloseAll` closes every base newest first, then the process: its worker pool is joined, then the plugins unload. `Close()` is idempotent — the destructor runs it again over the shell. If a new subsystem joins, add its hook to `Close()` and append the field in declaration order so it dies before its dependencies.

### Token pattern for subsystem construction

Every owned subsystem's ctor takes `ib::AppDataCtorToken` (`backend/appDataCtorToken.h`). Its ctor is private and only `ibApplicationInstance`, `ibApplicationHost` and `ibSession` are friends, so external code that tries `new ibSessionRegistry(…)` gets a compile error. The token also says **whose**: a base mints `AppDataCtorToken{ this }` and the subsystem reads its owner off it (`GetApplicationInstance()`); the host mints a null one for the process's share (the plugins, the corpus); a studio's session mints one with its base for the application it edits.

Why a token instead of a friend declaration on each subsystem header? Friends scattered across seven headers mean refactoring the owner ripples into every owned class. One token type keeps the "who can build subsystems" decision in one place; subsystem headers declare their ctors public.

Unit tests build subsystems directly (no full appData) — the test CMake target defines `OES_TESTING`, which opens the token's default ctor inside test TUs only. Production builds (sln / CMake non-test) leave it undefined and the gate stays closed.

### The application server (`appserver.exe`, `src/engine/appserver/`)

A headless process that serves **one base** of its **server folder** for the application cluster, which starts it (`--worker=<base>`, and `--route=<n>` — which of the base's servers it is); nothing else starts one. The folder is `--dir`, by default `server` in the program folder — beside the executable, or beside the `.app` inside a macOS bundle:

```
<server folder>/
  server.conf      Host, Port — the cluster's; one group per base: Kind=firebird|postgresql, Id, Path or
                   Server/Port/Database/User/Password, Processes (its servers side
                   by side, 1 when absent) — the Id is assigned by the cluster at its first start
                   and written back
  server.key       this installation's key, made at the first start
  <Id>/            one folder per base: its journal (oeslog) and infobase.conf; a Firebird base's sys.fdb too
```

- **Settings in three layers**, key by key: built-in values → `backend.conf` (the process: `Locale`, `Workers`, `Bases`, `MemoryLimit`, the default `Connections`) → the base's `infobase.conf` (`Connections` to ITS DBMS). `Workers`, `Bases` and `MemoryLimit` are a maximum, 0 = no limit (the pool grows as sessions bring work); `Connections` 0 = the default; a value that cannot be used is said in the journal (`ibApplicationHost::ReadCount`).
- **The memory limit** (`MemoryLimit`, megabytes). The process must stay below it, because embedded Firebird does not survive an allocation failure at the wall. At 80% (`IsMemoryLimitNear`) no new client or window is let in; at 90% (`IsMemoryFull`) every call but `Close` and `Logout` is refused before it takes a fiber (`ibClientHost::Call`, `NotNow`). On Windows the limit itself is a Job Object (`SetMemoryLimit`), with stacks committed ahead (`ibFiber::kStackCommit`, `StackCommitSize`), since a stack page refused later ends the process. On Linux only the refusals stand, on resident memory; the wall is `MemoryMax` on the service. Measured on Debug x86: 400 operators at once against 1000 MB peak at 915 MB, all refused in words, and the process returns to 283 MB. Firebird's page cache is per attachment in SuperClassic, so the driver asks for 256 pages (4 MB, `isc_dpb_num_buffers`).
- **Secrets** are sealed in `server.conf` with AES-256-GCM (`ibFieldCipher`, key in `server.key`); plain text is refused. `appserver --set-password=<base>` reads one from the keyboard and seals it.
- **Opening:** its base through `ibApplicationInstance::CreateAppDataEnv` in `eSERVER_MODE`, then a session of kind `Service` made in it. Nobody is let into that session: it holds the base, has no account of it, and no list of who is in the base shows it (`ibSessionSnapshot::IsServer`). A base that does not open is said, and the server ends: the cluster shows that line as the cause.
- **Who may come in** (`ibServiceExclusivePolicy`, asked at open by `CanOpen` and at every session by `CanAdd`): application servers (`eSERVER_MODE`) share a base with application servers, file bases with file bases — a file-base process (a thin client's file base, the web host) is refused while a server serves the base, and a server while a file base uses it. The row's run mode decides, whatever its kind: a server's thin clients are the server's. What several servers on one base share lies in the base and beside it: `sys_session` and a job's clock (`sys_job`) in its tables; the record locks and a job's claim in the base's lock file, `sys.locks`, in the base's folder.
- **Journal:** every line about a base carries its name — `(trade1) source …`. The console shows the server's own lines and every warning and error; the running commentary stays in the file.
- **Its port** (`clientListener`): `WS /<base>/client` and `POST /<base>/client` over the core's HTTP (`core/net`, Asio) — a waiting socket costs a buffer, not a thread. On `127.0.0.1` in the clear, the first free one of 7500–7599 (`ibPort::Workers`, `core/net/ports.h`), said on stdout (`serving <port>`): the clients come in by the cluster's port, TLS there, and the cluster carries them on. `ClientConnections` (backend.conf, 1000) at once; a socket that has not connected a client goes 15 s after it opened.
- **Each person's assistant** (MCP): a server per client (`ibClientHost::GetMcpServer`), answering what that client's port carries over a connection of its own (`ibProtocol::ibMcp`). The server opens no port for it.
- **Its sessions' tokens end in its route** — `<hex>.<route>` (`ibSessionToken::WithRoute`), the login's Token and the debugger's Channel key alike: only the hex is the bearer and only it is hashed; the route is how the cluster carries a client that comes back to this server.
- **Stop:** `stop` on stdin, stdin closing (the cluster gone) or SIGTERM raises a flag; the main thread ends the server's session, then closes the base. Started again after a fall it is given `--again`: its first error takes no dump — the first start took one, and a dump at every start would fill the disk while a DBMS stays down. On Windows it leaves the console the cluster gave it as it starts: that console's closing is the cluster's to hear, which then stops its servers itself.
- **Not yet:** creating a new base (only the studio creates the system tables). It is not a service of the system itself — the cluster is, and runs it.

### The application cluster (`appcluster.exe`, `src/engine/appcluster/`)

A console program over the same server folder that links `core.dll` alone (of wx, the base). A base's fault stays in the base's process:

- reads `server.conf` (`ibServerConfig`, `core/server/`), writes each new base's `Id`, and starts `appserver --worker=<base> --route=<n>` for each base, as many as its `Processes` (1 when absent) — children whose pipes it holds (`ibWorkerPipe`). A base's first server starts alone; its others once it serves. A tray's start or restart of a base's server reads its `Processes` again: servers are added, or the last ones stopped;
- holds the config's port — `Port`, 7373 (`ibPort::Clients`) unless another is written; taken, it is refused, never moved off — and carries each client's WebSocket `/<base>/client` on to a server of its base (`ibClusterRoute` chooses, `ibWebSocketRelay` carries, `core/net/`): by the first message, the server its token's route names — a login by Token, a debugger's Listen by its Channel — while that one serves, else the serving one carrying the fewest sockets; clients do not change. TLS ends there: the port goes through the listener's door with `backend.conf`'s certificate, the servers listen on `127.0.0.1` in the clear;
- a server that falls is started again (after 1 s, or later and later after short lives); its sessions are lost with it, the other bases and its base's other servers do not notice;
- **a service of the system**, as Apache is: `appcluster --install` (an administrator's) installs it to start with Windows, `--service` is how the service manager runs it, `--uninstall` removes it; under systemd a unit runs `appcluster --service` and SIGTERM stops it. Ctrl+C, SIGTERM, its console window closed and the manager's stop all stop it the same way: every server first. A window's closing ends the process as soon as it is answered, so it is answered once the stop is done (`ibCrashGuard::InstallStopSignals`, `MarkStopped`);
- **the control socket** `/cluster` on the same port (`core/server/clusterControl.h`): from this machine (`ibIsLoopback`) with the token written into the server folder at each start (`cluster.token`, removed as the cluster goes), from anywhere by the login of an administrator (`administrators.conf`), over TLS. The cluster sends its list — the port, the bases, their servers, the kinds of a base it opens — once somebody is let in and on every change; verbs come back, each answered by its Id (`appClusterControl.cpp`). `ibClusterConnection` (`core/server/clusterConnection.h`) is that socket for the tray and the console alike;
- **its bases come and go while it serves**: a base added or changed is opened once by a server of its own (`appserver --check=<base> [--create]`) from a config of its own in `<server folder>/check`, and written into `server.conf` only when it opened; one deleted goes with its servers, its data stay. A first start with no config makes an empty one. The kinds of a base are the drivers registered in the servers (`ibDatabaseDriver`, `appserver --kinds`), nobody else's list.

**The tray** (`appcluster-tray.exe`, `src/engine/appcluster-tray/`) is a program of its own and no part of the cluster: it shows the servers of each base ("trade #2" when there are several) — state, process, falls, and why it fell (the last error it said) — with Start / Stop / Restart and Stop the cluster, over the control socket; a fallen server's two read "Start now" and "Do not start again". Not running, the cluster is started from it: its service if one is installed, the program beside the tray otherwise; a cluster that ends with an error is said in a message box. A tray closed leaves the cluster serving.

**The console** (`appcluster-console.exe`, `src/engine/appcluster-console/`) is the launcher's relative: the launcher goes into what is set up, the console sets up what the clusters bring up. The clusters and what they hold stand in a tree (`ibConsoleFrame`), what is picked out in it in a table beside; a base, an administrator, the port are asked for in dialogs that close once the cluster has done it. It keeps the list of clusters alone (`clusterList.h`: a server folder of this machine, or an address and an administrator's name — never a password).

- **Not yet:** the studio's own process, the client's address past the relay (servers see `127.0.0.1`), the tray of a cluster whose `Host` names an address off this machine (it reaches `127.0.0.1` only; the console reaches any).

### The web server (`webserver.exe`, `src/engine/webserver/`)

A transport between browsers and bases: it holds no forms and runs no code of its own. Links `protocol` and `core`, not `backend`.

- **Publications** — `web.conf` in the web folder (`--dir`, by default `web` beside the program), or one named on the command line (`--file` / `--server`). One group per publication: `Kind=firebird` + `Directory` — a file base opened in this process through `fileserver` and held as a server holds its bases (a connection per browser); `Kind=server` + `Address=oes://host:port/base` — a base of an application server, relayed (`oess://` over TLS, trusting the system's store or `Trusted=`'s PEM file, made once per publication).
- **Routes:** `WS /<publication>/client` — a connection, each binary message one OES-RPC packet of the [client protocol](public/client-protocol.md), the base's notifications pushed; `POST /<publication>/client` — one request; the site's files from `Root` (`www`) at `/`, with ETag/304, and in gzip to a browser that takes it; a packed site's (`www.wpk`) under `/~<hash>/`, a folder named by what is in them, which the browser keeps till a release changes it — the page alone (`index.html`, its `<base>` naming the folder) is asked for at every start; `lang/` and
  `/<publication>/lang/` — the program folder's catalogues (`lang/<code>/open_es.po`), the page's own words in the
  person's language from the dictionary the thin client reads.
- **The site** is [the browser client](public/browser-client.md) (`webserver/www/`): native ES modules with no build, the form drawn from the frame as the thin client draws it; a release serves it from its pack `web/www.wpk`.
- **Transport:** the core's (`core/net`) — Asio (standalone) + llhttp, TLS by Mbed TLS. HTTP serves loopback only; on any other interface plain HTTP only sends the browser on to HTTPS. Answers of 1 KB and more are deflated on `?compress=deflate`; a page of another site (`Origin` not in `Origins`) is refused.
- **A service of the system:** `webserver --install [--dir=…]` (an administrator's) — the Windows service `webserver`
  («OES Web Server»), started with the system as LocalSystem, `--uninstall` removes it; under systemd a unit runs
  `webserver --service --dir=…`. One to a machine, as the cluster's; the same door (`core/server/systemService.h`).
  As a service it serves as by hand: every publication of `web.conf` opened as it starts, an application server's
  base reached again when its server comes back.
- **Stop:** Ctrl+C, Ctrl+Break, the console closing, SIGTERM or the service manager — the listeners stop, then every
  base it opened closes.

### Entry-point helpers

Two header-only helpers of the desktop library (`deskgui/app.h`, `deskgui/console.h`) cover the boilerplate a binary needs at startup. Header-only = no library compiles them (a server links no deskgui); both helpers only call the core's `CORE_API` (`ibCrashGuard`, `ibTechJournal`) plus wx primitives the binary already links. The programs that do not include them — `appcluster`, `appcluster-tray` — derive from `wxApp` / `wxAppConsole` and call `ibCrashGuard::Install` in their own `OnInit`.

| Binary type | Helper | What it wires |
|---|---|---|
| GUI (`coderunner` / `launcher` / `appcluster-console` / `appworkspace` / `appstudio`) | `ibWxApp` base class (`deskgui/app.h`) | `wxApp::OnInit` → `ibCrashGuard::Install`, wx's log chained into the journal (`ibJournalLogTarget`, when the journal is open) and the journal's lines echoed into wx (`ibTechJournal::SetEcho`, taken away in `CleanUp`) + `DoOnInit()`; `OnRun` → try/catch around `DoOnRun()`; 3 exception overrides (main-loop / unhandled / fatal) — the refusal it says and goes on is `ibCoreException`, nothing above the core. Subclass overrides only `GetExeName()` + optional `DoOnRun()`. |
| Console (`appserver` / `webserver`) | `ibOesConsoleBoot` RAII (`deskgui/console.h` — header-only: the server links no deskgui) | Single object that holds a `wxInitializer` and calls `ibCrashGuard::Install`. `IsOk()` checks the wx init result. |

### Crash plumbing layers

```
  core/diagnostics/crashGuard.{h,cpp}     ─── CORE_API. Headless:
                                              SEH filter / signal handlers /
                                              minidump writer / SIGABRT (Win: every
                                              terminate, any thread or fiber) /
                                              std::set_terminate (POSIX) /
                                              <exe>_terminate.log + <exe>_startup.log /
                                              MessageBoxW (Win) | fprintf+stderr (POSIX)
                                              No wx UI, no main loop required.

  deskgui/app.h                           ─── Header-only. wxApp pipeline:
                                              wxMessageBox, wxLogError,
                                              wxTheApp->CallAfter. Delegates
                                              logging to crashGuard.

  deskgui/console.h                       ─── Header-only. RAII boot helper for
                                              console binaries. Wraps wxInitializer +
                                              crashGuard::Install.
```

### Exception taxonomy

```
ibCoreException : std::exception          ─── core/core_exception.h. The base of every
  │                                            refusal; thrown by the core itself
  │                                            (read past a block's end, wrong value
  │                                            kind, malformed JSON). frmclient's
  │                                            ibBackendException is an alias of it.
  │
  ibBackendException                      ─── engine base; per-thread error chain
    │                                          (PushLastError / DrainLastErrors).
    │
    ├── ibBackendDatabaseException        ─── DB-tier failure. Enum Kind:
    │     │                                    ConnectionLost / Syntax / Constraint /
    │     │                                    Deadlock / Timeout / Unknown.
    │     │                                    IsRetryable() derived from Kind.
    │     │
    │     └── ibDatabaseLayerException    ─── Concrete driver throw. Adds
    │                                          GetDriverErrorCode() + GetSqlState().
    │                                          Created via static Throw(...).
    │
    ├── ibBackendQueryException           ─── THIS TIER could not do its job.
    │     │                                    Kind: TranslationFailure /
    │     │                                    UnsupportedNode / PoolExhausted.
    │     │                                    (query/queryException.h)
    │     │
    │     ├── ibBackendQuerySourceException ── THE QUERY does not hold up.
    │     │                                    Carries line + column, so the
    │     │                                    constructor can point at the text.
    │     │
    │     └── ibBackendQueryLinqException  ─── THE PIPELINE does not hold up.
    │                                          A LINQ door fails at a STAGE, not
    │                                          at a caret — one type in place of
    │                                          the "LINQ: " prefix spelled by hand.
    │
    ├── ibBackendSessionException         ─── The SESSION refuses. Kind:
    │                                          SingleUserHeld / OthersActive /
    │                                          NoSession / NoConnection /
    │                                          LoginThrottled / RegistryRefused /
    │                                          WrongPhase.
    │                                          (session/sessionException.h)
    │
    ├── ibBackendLockException            ─── The LOCKS refuse: a holder met,
    │                                          or the lock file. Kind:
    │                                          VersionChanged / RowLockTimeout /
    │                                          LockConflict / Deadlock / LockFile /
    │                                          UnsupportedKey / NoManager.
    │                                          (lock/lockException.h)
    │
    ├── ibBackendAccessException          ─── A right was refused; `subject`
    │                                          names WHAT, when affordable.
    │
    ├── ibBackendScriptException          ─── A failure of a module's code: carries
    │   │                                      its module and its line.
    │   ├── ibBackendCompileException     ─── Refused before it ran — born placed
    │   │                                      and said (ProcessError, compile).
    │   └── ibBackendRuntimeException     ─── The run's own refusal (static
    │                                          Error()).
    │
    └── ibBackendInterruptException       ─── The user stopped the program.
```

A handler that only tells a person what went wrong catches `ibCoreException`. A script's `Try` takes any refusal; one
no `Try` takes is said with the module and the line the run met it at (`ProcessError`), whatever refused. The core
knows no line: the run's place is a refusal's place, and only the script family carries its own. What reaches
`ibWxApp`'s main loop is journalled, and the loop continues.

⭐ **Each subsystem owns its exception TYPE; `Kind` says what went wrong inside it.** One type
plus a string would make every handler match on message TEXT. The division is by WHO refused,
which is what a caller can act on — see [exceptions.md](private/exceptions.md).

⚠ `NoConnection` moved from the query type to the session one on 2026-08-14: *"there is no
connection to work on"* is the session refusing, not the query tier failing at its job, and holding
the kind in both places would have been two names for one refusal with nothing to choose between
them.

Per-driver `ClassifyDatabaseError(int nativeCode)` on each `ibDatabaseErrorReporter` subclass maps the driver's native code (Firebird `isc_*` gds, PG SQLSTATE int, ODBC SQLSTATE, SQLite result code) to a Kind. The mapping is regression-tested in `tests/test_dbTaxonomy.cpp` — if a future driver bump flips `SQLITE_CONSTRAINT (19)` away from `Kind::Constraint`, the test fails before code that branches on `IsRetryable()` silently misroutes.

`catch` discipline:
- **Inside RAII destructors and rollback / cleanup paths**: `catch (...) {}` is intentional (a destructor that throws is worse than a swallowed error during cleanup).
- **Inside business logic**: never swallow — log via the per-thread chain, rethrow, or surface via `ibCrashGuard::LogStartupError` / `ibWxApp::OnExceptionInMainLoop`.

---

## Module Descriptions

### `src/engine/backend/compiler/`

| File | Class | Role |
|---|---|---|
| `core/compiler/translateCode.h/cpp` | `ibTranslateCode` | Lexer: tokenises source text into `ibLexem` stream — the core's, so the thin side reads a text by the same rules |
| `compileCode.h/cpp` | `ibCompileCode` | Parser and code generator: consumes lexemes, emits `ibByteCode` |
| `byteCode.h` | `ibByteCode`, `ibByteUnit` | Bytecode container: array of `ibByteUnit` instructions |
| `byteCodeAOT.cpp` | `ibByteCode::SerializeAOT/DeserializeAOT` | Binary persistence for the AOT cache (`sys_bytecode_cache.bc_blob`); host-endian linear format with magic `'PBC1'` + format version; the history of every version bump |
| `byteCodeFormat.h` | `kAOTFormatVersion` | The format version (43 on 2026-12-29): written into every blob and into the cache key. Bumped when an opcode is added, removed or renumbered, or changes what it does |
| `cache/byteCodeCache.h/cpp` | `ibByteCodeCache` | The AOT cache's rows: `Load` / `Save` / `Invalidate` by descriptor, under `CacheKey` |
| `engineFingerprint.cmake` | — | Build-time script (run by CMake and by `backend.vcxproj`): a SHA-256 of every file under `compiler/`, `system/` and `../core/compiler/` (the translator), written to the generated `engineFingerprintBuild.h` as `kEngineFingerprint` — only when it changes |
| `procUnit.h/cpp` | `ibProcUnit` | Interpreter: executes `ibByteCode` against a variable stack |
| `procContext.h/cpp` | `ibRunContext` | Execution context: local variable frame, call stack |
| `value.h/cpp` | `ibValue` | The runtime value: `ibVariant` (core) + members, iterators, script dispatch, the class factory; `CloneValue` packs and creates through the factory — tag enum `ibValueTypes` in `core/core.h`: `TYPE_EMPTY` (=0, the "undefined" value), `TYPE_BOOLEAN`, `TYPE_NUMBER` (`ibNumber`), `TYPE_DATE`, `TYPE_STRING`, `TYPE_NULL`, `TYPE_REFFER` / `TYPE_CONST_REFFER`, object kinds `TYPE_VALUE` / `TYPE_ENUM` / `TYPE_OLE` / `TYPE_FUNCTION` / `TYPE_ITERATOR` |
| `core/compiler/codeDef.h` | enums | Opcode (`OPER_*`) and keyword (`KEY_*`) definitions |
| `compileState.h` | `ibCompileState` | The code style a session's modules compile in (CES / VES) — the session's, `thread_local` for a thread with none |

### `src/engine/backend/databaseLayer/`

| File | Class | Role |
|---|---|---|
| `databaseLayer.h/cpp` | `ibDatabaseLayer` | Abstract base: Open/Close/RunQuery/PrepareStatement/Transactions |
| `databaseResultSet.h/cpp` | `ibDatabaseResultSet` | Abstract result set cursor |
| `preparedStatement.h` | `ibPreparedStatement` | Abstract prepared statement |
| `connectionPool.h`, `connectionScope.h`, `connectionHolder.h` | `ibConnectionPool`, `ibConnectionScope`, `ibDatabaseConnectionHolder` | A base's connections: the pool, a connection taken for a scope, whose connection a statement runs on |
| `databaseQueryBuilder.h/cpp` | `ibQueryIR`, `ibDatabaseQueryBuilder`, `ibQueryRenderer` | A query as a structured description, and the renderer that spells it through the driver's `ibDialectDictionary` (`GetDialect()`) — SQL text is written here and nowhere above |
| `databaseQueryInterpreter.h/cpp`, `databaseMemoryBase.h/cpp` | `ibQueryInterpreter`, `ibDatabaseLayerMemory`, `ibMemorySpace` | The same description run over rows held in the process: the base in memory, one for the process (`ibQueryMemoryManager`), a space of its own for each execution |
| `databaseMaterializeBuilder.h/cpp` | `ibMaterializeSpec`, `ibMaterializeSql` | The triggers and views that keep a derived table (a register's totals), in each engine's own shape |
| `databaseProfiler.h/cpp` | — | The statements the database got, for a measurement |
| `firebird/` | `ibDatabaseLayerFirebird` | Firebird 5 driver — an older engine is refused as the base opens (INT128 via `SQL_INT128`) |
| `postgres/` | `ibDatabaseLayerPostgres` | PostgreSQL driver |
| `sqllite/` | `ibDatabaseLayerSQLite` | SQLite 3 driver (note: directory named `sqllite`) |
| `odbc/` | `ibDatabaseLayerODBC` | ODBC generic driver |

> Concrete driver classes use the `ib<Base><Vendor>` suffix pattern: `ibDatabaseLayer<Vendor>`, `ibDatabaseResultSet<Vendor>`, `ibPreparedStatement<Vendor>` (e.g. `ibDatabaseResultSetFirebird`, `ibPreparedStatementPostgres`).

### `src/engine/backend/query/`

The source-agnostic query floor — L3 and the contracts every tier speaks — plus the schema
projection the restructuring runs on. Whatever reads — a query's text, LINQ, a composition, a list, an object —
lowers into the door `ibDataQueryBuilder`, which asks the rights and lays the row restrictions; the source's provider
turns what the door holds into `ibQueryIR`, and the [database layer](#srcenginebackenddatabaselayer) executes that in
the base's SQL or over rows in memory. There is one translation, whichever of the two runs it. **The floor plan is
[query-engine-layers.md](private/query-engine-layers.md); it is the one to read first** and this table only
says which file is where.

| File | Holds |
|---|---|
| `dataQueryBuilder.h/cpp` | `ibDataQueryBuilder` — THE DOOR: read, aggregate, totals, write; every front-end ends here |
| `querySelector.h`, `queryResult.cpp`, `queryRowCursor.h`, `queryRamTable.*` | what a read hands back: a selection walked level by level, and the folds it runs over a cursor |
| `queryableFactory.*` | the sources a name resolves to — an application's metaobjects, and the platform's own (`ibPlatformSourceRegister`) |
| `queryProvider.h/cpp` | `ibBackendQueryProvider` — the interface every provider answers. The providers are the kitchen: `provider/`, and nothing in `query/`'s root includes from there |
| `provider/queryComposer.h/cpp` | `ibQueryComposer`, which the door runs a whole query through (the door's verbs and the folds a selection runs are declared in the face, defined here): sources one connection reads are made one source (`OverComposite`), the rest are copied into a space of the base in memory and read there by the same translation (`OverMemorySpace`). Each provider lives in a folder of its own under `provider/` |
| `provider/composedQueryable.h/cpp` | `ibComposedQueryable` — a join or a union read as one source |
| `queryable.h` | `ibBackendQueryable` — the source-navigation contract L3 reads a metaobject through. A pure mixin, no data, second base so `ibValue` stays at offset 0 |
| `queryColumn.h` | `ibBackendQueryColumn` — the column counterpart. Deliberately a LIGHT header (an attribute derives from it), so nothing GUI-shaped may enter |
| `core/query/queryAST.h`, `queryParser.*`, `queryLexer.*`, `queryRender.*`, `queryRewrite.*` | the L4-1 text query — one AST shared with LINQ, its reader, its writer, and the rules that move a term (`WHERE` → `HAVING`); the core's since 2026-10-20, so the thin side reads a text by the same rules |
| `queryLowering.h`, `lowering/` | L4 → the single L3 door: name resolution, aggregate rules, `DescribeOutput`, package execution, `LOCK` (`queryLock.cpp`) |
| `queryHierarchy.{h,cpp}` | `ibQueryHierarchyScope` — the parent walk and the "whom does this row report under" map, asked of the COLUMN through the provider (one read, not one per node). Left the accounting register in 2026-08-13 |
| `queryException.{h,cpp}` | `ibBackendQueryException` (this tier failed) and `ibBackendQuerySourceException` (the query itself does not hold up — carries line + column) |
| `provider/database/structure/schemaSnapshot.{h,cpp}` | `ibSchemaSnapshot` + `DiffSnapshots` — projects an application into tables / columns / indexes and turns a PAIR of them into DDL. Knows nothing about metadata, and never asks the live database anything ([schema-authority.md](private/schema-authority.md)) |
| `provider/database/structure/schemaBuilder.*`, `structureBuilder.*`, `structureBatch.*` | applying that difference: rendering and running the DDL, the deferred second phase, and its compensation |
| `provider/database/structure/derivedStateBuilder.cpp` | L3-4 — regenerating what a changed declaration made stale |
| `tempTableQueryable.h`, `tempColumn.h`, `queryTempStore.*`; `provider/database/tempTableManager.*` | temp tables as ordinary sources — in the base and in memory (`ibTempTableManager` decides how long one in the base lives; `ibQueryTempDataStore` owns a package's, and its `LOCK`s while the query runs) |
| `provider/database/dbTableProvider.cpp`, `columnCodec.*`, `columnSpread.h`, `registerQueryLowering.h` | the DB-backed provider: read, aggregate and the two NON-terminal endings (`BuildAggregateRelation` / `BuildReadRelation`) that let a reading hand back a relation instead of rows; the value codec; the registers' lowering |
| `provider/computed/computedProvider.*` | the computed provider — a source whose rows the engine computes itself (a calculation register's base, a value table, a nested query the server cannot take), read in a space of the base in memory |
| `provider/queryProviderInternal.h` | the words the composer's folds over rows in memory share; nothing outside `provider/` includes it |
| `provider/logger/logQueryable.*` | `Journal.Events` — the registration journal as a source of every application, read through the journal's reader and computed in memory |

### `src/engine/backend/metaCollection/`

Metadata object hierarchy. Every business object type extends `ibValueMetaObject` (defined in `metaObject.h`), which itself extends `ibValue` so metadata objects can be passed as script values.

**One translation unit per ASPECT — `<metatype>Metadata<Aspect>.cpp`.** A metatype's files sit
together in `metaCollection/partial/`, named after the metatype (the file name follows the metatype,
not the C++ class: `chartOfAccounts*`, not `ibValueMetaObjectChartOfAccounts*`). The METAOBJECT's
aspects carry the `Metadata` infix; the runtime value, its manager and its commands do not.

| File | Holds |
|---|---|
| `chartOfAccounts.h` | the class declarations |
| `chartOfAccountsMetadata.cpp` | the metaobject — ctor, lifecycle events, `ReadData` / `WriteData` |
| `chartOfAccountsMetadataSchema.cpp` | **the database schema** — `ContributeTables` plus the restructuring guards those tables carry |
| `chartOfAccountsMetadataProperty.cpp` | the property hooks (`OnPropertyChanged`, …) |
| `chartOfAccountsMetadataMenu.cpp` | the studio context menu |
| `chartOfAccountsMetadata_res.cpp` | the embedded icons |
| `chartOfAccountsObject.cpp`, `…Manager.cpp`, `…Manager_impl.cpp`, `…Action.cpp`, `…Enum.{h,cpp}` | the runtime value, its manager, its commands, the enum value types the family registers — none of these is the metaobject, hence no infix |

Aspects in use: `Schema`, `Property`, `Menu`, `_res`, plus three one-of-a-kind readings that earn a
file each — `accumulationRegisterMetadataTotals.cpp`, `informationRegisterMetadataSlice.cpp`,
`metaStoredValueObjectQuery.cpp` (a constant's and a feature option's value in `sys_const`). A base FAMILY is
named after its base header instead of a metatype: `commonObject.cpp`, `commonObjectSchema.cpp`,
`commonObjectProperty.cpp`, `commonObjectAction.cpp`, `commonObjectMetaQuery.cpp`, `commonObjectEnum.{h,cpp}`;
the stored-value family (constant, feature option) — `metaStoredValueObject*.cpp`.

**The rule for new code:** everything a metaobject contributes to the database SCHEMA —
`ContributeTables` and the `m_beforeChange` / `m_afterChange` rules attached to the tables it
declares — goes in `<metatype>MetadataSchema.cpp`, so "what does this become in the database" is one
file per metatype rather than a section of a large one. Eight exist: `commonObjectSchema.cpp` (the
record / enum / register / hierarchy families; predefined items and their section lines, and what every
item must declare), `accumulationRegisterMetadataSchema.cpp` (the derived
totals bundle), `accountingRegisterMetadataSchema.cpp` (the two-sided totals bundle and its views),
`chartOfAccountsMetadataSchema.cpp` (the analytics-ceiling rule; a predefined account's analytics),
`chartOfCharacteristicTypesMetadataSchema.cpp` (a predefined characteristic's `Type`),
`chartOfCalculationTypesMetadataSchema.cpp` (a predefined calculation type's relation lines),
`metaStoredValueObjectSchema.cpp` (a constant or a feature option: one column in the shared external `sys_const`),
`calculationRegisterMetadataSchema.cpp` (the lookup indexes `_DIX` / `_RIX`, and the recalculation's marks
where `UseRecalculation` is on). Each level adds its own rule to a table (`m_beforeChange += …`); the
differ asks them all. Declaring the table and
declaring the rule that guards it are the same statement, so they cannot drift apart —
[query-engine-layers.md](private/query-engine-layers.md) § L3.

### `src/engine/backend/debugger/`

| File | Class | Role |
|---|---|---|
| `debugServer.h/cpp` | `ibDebuggerServer` | The debuggee's port — a WebSocket at `/debugger` on the core's HTTP, one studio at a time; owned by the running application |
| `debugClient.h/cpp`, `debugClientAsync.cpp`, `debugClientQuery.cpp` | `ibDebuggerClient` | The studio's end (a studio's session on the server): the connection, the events told every bridge, the breakpoints kept in the base |
| `debugClientBridge.h/cpp` | `ibDebuggerClientBridge` | Bridge between client socket and UI |
| `runtimeProfiler.h/cpp` | `ibRuntimeProfiler` | A measurement: which lines of which modules the runs spent their time on — of every session (the studio's Debug menu, `profile_start` / `profile_stop`) or of one run (`code_run {profile}`) |
| `debugDefs.h` | enums | `CommandId`, `EventId`, `ConnectionType` |

### `src/engine/backend/system/`

| File | Class | Role |
|---|---|---|
| `systemManager.h/cpp` | `ibValueSystemFunction` | Built-in function dispatcher; registers 113 functions + 8 procedures = 121 built-ins as of 2026-12-27 (count drifts as features land; grep `AppendFunc\|AppendProc` for the live total) |
| `systemEnum.h` | enums | System-level enumeration constants |

### `src/engine/frmserver/visualView/`

| File/Dir | Content |
|---|---|
| `ctrl/form.h/cpp` | `ibValueForm`, form control collection, action wiring |
| `ctrl/frame.h/cpp` | `ibControlFrame` base class for all controls |
| `ctrl/widgets.h` | Declarations for all control types |
| `visualHost.h/cpp` | `ibVisualHost` — who holds the form; no window, the frame it draws |
| `ctrl/` | Individual control implementations (see Form System) |

The client's side is `frmclient/visualView/` (`visualHostClient.h/cpp` — the tab's view drawn from that frame;
`visualHostClientPages.h/cpp` — the strip of the pages beside an object's form).

---

## Bytecode Engine

### Compiler Pipeline

```
Source text (ibString)
        │
        ▼
 ibTranslateCode::Load() → Translate()
   Lexer: fills m_listLexem (vector<ibLexem>)
   Each ibLexem: { type, keyword/delimiter number, string data, ibVariant, line, position }
        │
        ▼
 ibCompileCode::Compile()       (ibCompileCode : public ibTranslateCode)
   Recursive-descent parser
   Emits ibByteUnit records into ibByteCode
   Resolves forward function references in a second pass
        │
        ▼
 ibByteCode
   m_listCode  : vector<ibByteUnit>          — instruction stream, 44 bytes a step
   m_listSource: vector<ibByteSource>        — the texts it was compiled of (module, document, file); a step names
                 its own by number
   m_listConst : vector<ibValue>             — constant pool (primitives)
   m_listVar   : vector<ibByteCodeVarInfo>   — unified symbol table,
                 kind-tagged {Local, Export, External, Context, ContextProp, Protected}
   m_listFunc  : vector<ibByteFunction>      — unified function table,
                 kind-tagged {Local, Export, ContextMethod, Lambda, Protected}
   (names live on m_strRealName; storage is vector — stable order for AOT)
        │
        ▼
 ibProcUnit::Execute()
   Stack machine with ibRunContext frames
   Dispatches on ibByteUnit::m_numOper
```

### Opcode Categories

The 82 opcodes are the `OPER_*` enumerators of `src/engine/core/compiler/codeDef.h`. They fall into these groups:

| Category | Opcodes |
|---|---|
| Arithmetic | `OPER_ADD`, `OPER_SUB`, `OPER_MULT`, `OPER_DIV`, `OPER_MOD`, `OPER_INVERT` |
| Comparison | `OPER_GT`, `OPER_EQ`, `OPER_LS`, `OPER_GE`, `OPER_LE`, `OPER_NE` |
| Logical | `OPER_NOT`, `OPER_AND`, `OPER_OR` |
| Control flow | `OPER_GOTO`, `OPER_IF`, `OPER_FOR`, `OPER_FOREACH`, `OPER_IN`, `OPER_NEXT`, `OPER_NEXT_ITER` |
| Variables | `OPER_LET`, `OPER_CONST`, `OPER_CONSTN`, `OPER_SET`, `OPER_SETREF`, `OPER_SETCONST` |
| Functions | `OPER_FUNC`, `OPER_ENDFUNC`, `OPER_FUNC_PARAM`, `OPER_FUNC_LOCAL`, `OPER_CALL`, `OPER_CALL_METHOD`, `OPER_RET` |
| Names from outside the module | `OPER_CTX_BEGIN`, `OPER_CTX_END`, `OPER_GET_EXTERN` / `OPER_SET_EXTERN`, `OPER_GET_SCOPE` / `OPER_SET_SCOPE`, `OPER_GET_CONTEXT` / `OPER_SET_CONTEXT` |
| Lambdas | `OPER_LFUNC` (anonymous body entry — materialises an `ibValueFunction` value at its dest slot in one step), `OPER_ENDLFUNC` (body close — distinct from `OPER_FUNC`/`OPER_ENDFUNC` so a containing named-function's module-init skip doesn't terminate on a nested lambda's terminator), `OPER_CALL_LAMBDA` (dynamic call — target read from a slot at runtime, must wrap an `ibValueFunction`). See [lambda.md](private/lambda.md). `OPER_FUNC_PTR` was an earlier separate materialise opcode — retired; doc references kept for git-blame readability only. |
| LINQ | `OPER_CALL_LINQ` — universal pipeline method on an iterable receiver (Where / Select / OrderBy / GroupBy / Join / Skip / Take / Aggregate / ...). Compile-side detects LINQ method names at chain-method emit time and chooses this opcode over `OPER_CALL_METHOD`; runtime reads the `ibValue::ibLinqMethod` enum id directly from `m_param3.m_numIndex` (no const-string lookup, no `FindMethod` walk) and dispatches through the virtual `ibValue::DispatchLinqMethod`. The block form (`from … select`) compiles into a loop over a collection of its own: `OPER_LINQ_NARROW` (the clauses the source takes over), `OPER_LINQ_LOCK`, `OPER_LINQ_SEEN` (distinct), `OPER_LINQ_KEEP`, `OPER_LINQ_WINDOW`, `OPER_LINQ_RESULT`, `OPER_LINQ_BUCKET` / `OPER_LINQ_BUCKET_GET` (group, join), `OPER_LINQ_ROW` / `OPER_LINQ_FIELD`. See [linq.md](private/linq.md). |
| Arrays | `OPER_GET_ARRAY`, `OPER_SET_ARRAY`, `OPER_CHECK_ARRAY`, `OPER_SET_ARRAY_SIZE`, `OPER_ENTER_A`, `OPER_GET_A`, `OPER_SET_A` |
| Objects | `OPER_NEW`, `OPER_SET_TYPE` |
| Exceptions | `OPER_TRY`, `OPER_ENDTRY`, `OPER_RAISE`, `OPER_RAISE_T` |
| Optimised const variants | `OPER_ADDCONS`, `OPER_SUBCONS`, `OPER_MULTCONS`, `OPER_DIVCONS`, `OPER_MODCONS`, `OPER_GTCONS`, etc. |

Each opcode has type-specialised variants selected by adding `TYPE_DELTA1` (number), `TYPE_DELTA2` (string), `TYPE_DELTA3` (date), or `TYPE_DELTA4` (boolean) to the base opcode. The `TYPE_DELTAn` macros must stay **parenthesised** — a missing outer paren silently breaks `%`/`/` uses (add/subtract are unaffected), which once left the `shortLet` peephole dead; see [compiler-pipeline.md](private/compiler-pipeline.md) §3.1.

### Execution Model

`ibProcUnit` maintains a linked list of parent `ibProcUnit` objects representing the module scope chain. Each call creates an `ibRunContext` holding the local variable array. Exceptions are thrown by value and caught by const reference (standard C++): `throw ibBackendInterruptException();` (often through static `Error()` helpers like `ibBackendRuntimeException::Error(_("..."))`) caught as `catch (const ibBackendException& err)`. `ibBackendException` has a virtual destructor so catching by base preserves dynamic type for `dynamic_cast`. Rethrow uses bare `throw;`. The previous throw-by-pointer / `catch(const ibBackendException*)` pattern is fully removed.

### Keyword Inventory

65 keywords defined in `KEY_*` enumerators (`core/compiler/codeDef.h`, `KEY_IF=0` … before the `LastKeyWord` sentinel), in lock-step with `s_listKeyWord[]` in `core/compiler/translateCode.cpp` — a `static_assert` keeps the two the same length. Groups:
- Control / structure — `KEY_IF`, `KEY_FOR`, `KEY_FOREACH`, `KEY_WHILE`, `KEY_PROCEDURE`, `KEY_FUNCTION`, `KEY_TRY`, `KEY_EXCEPT`, `KEY_ENDTRY`, `KEY_RAISE`, `KEY_RETURN`, `KEY_NEW`, …
- Access modifiers (leading) — `KEY_PUBLIC` (was `Export`), `KEY_PRIVATE`, `KEY_PROTECTED`; `KEY_CACHED` beside one of them — a function's answers remembered
- Preprocessor — `KEY_DEFINE`, `KEY_UNDEF`, `KEY_IFDEF`, `KEY_IFNDEF`, `KEY_ELSEDEF`, `KEY_ENDIFDEF`, `KEY_REGION`, `KEY_ENDREGION`
- LINQ — `KEY_FROM`, `KEY_WHERE`, `KEY_SELECT`, `KEY_ORDERBY`, `KEY_ASCENDING`, `KEY_DESCENDING`, `KEY_TAKE`, `KEY_SKIP`, `KEY_DISTINCT`, `KEY_JOIN`, `KEY_ON`, `KEY_EQUALS`, `KEY_GROUP`, `KEY_BY`, `KEY_INTO` (`KEY_IN` is reused from `Foreach`)
- Access policy — `KEY_RESTRICT` (`restrict <id> in <src> join … where …` — the row-level-security filter; see [access-policy-rls.md](private/access-policy-rls.md))
- A LINQ block's lock — `KEY_LOCK`, `KEY_SHARED` ([record-locks.md](public/record-locks.md))

Keywords are English-only — there are no Cyrillic / Russian-language synonyms. Two parallel syntax modes share these keywords and compile to the same bytecode:
- **VES** — Visual-Basic-style: `If c Then … EndIf`, `Foreach x In coll Do … EndDo`, `Procedure F() … EndProcedure`. Keyword-fenced blocks.
- **CES** — C-style: `if (c) { … }`, `Foreach (x In coll) { … }`, `Procedure F() { … }`. Brace-delimited. Default for new applications since 2026-05-10.

Mode is the session's (`ibCompileCode::SetCodeStyle()` writes its `ibCompileState`, taken from its base's application); serialised applications preserve their stored Syntax flag (`ves` / `ces`).

---

## Metadata System

### ibValueMetaObject

`ibValueMetaObject` (defined in `src/engine/backend/metaCollection/metaObject.h`) is the abstract base for all application objects. It extends `ibValueDynamicMembers` (which extends `ibValue`, so it can be assigned to script variables) and `ibPropertyObjectHelper<ibValueMetaObject>` (so properties appear in the studio's object inspector), plus `ibAccessObject` / `ibInterfaceObject`.

Key attributes:
- `ibMetaId m_metaId` — numeric identifier within the application
- `ibGuid m_metaGuid` — globally-unique GUID
- `ibString GetName()` / `GetSynonym()` — developer name and user-visible synonym
- `ibMetaData* m_metaData` — back-pointer to the owning metadata container

### Thirteen Business Object Types

| Type | Class | File |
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

The last two landed 2026-09-10 (committed 2026-09-11). A **recalculation** is not an object: it is the
register's property `UseRecalculation`. See *Calculation Objects* below.

Beside the thirteen the tree holds two that read or guard them. A **`DocumentJournal`** (`partial/documentJournal.h`)
stores nothing: its rows are one union of its documents, each read under its own rights. A **`Sequence`**
(`partial/sequence.h`) is a register's heir with two tables, the registrations a document's posting writes and the
border up to which the postings are in order ([sequence-arc.md](private/sequence-arc.md)). A **`ScheduledJob`**
(`partial/parameterizedJob.h`) is a reference whose every row is a job with its own schedule; the fixed kind is
`PredefinedJob` ([jobs.md](public/jobs.md)).

### Inheritance Chain (simplified)

```
ibValue
  └─ ibValueMetaObject
       ├─ ibValueMetaObjectAttribute         (scalar field descriptor)
       ├─ ibValueMetaObjectStoredValue       (one value per base, a column of sys_const)
       │    ├─ ibValueMetaObjectConstant
       │    └─ ibValueMetaObjectFeatureOption
       ├─ ibValueMetaObjectRecordData        (record-based objects)
       │    ├─ ibValueMetaObjectRecordDataMutableRef
       │    │    └─ ibValueMetaObjectRecordDataRecorderRef   (records movements → sits in time)
       │    │         └─ ibValueMetaObjectDocument
       │    ├─ ibValueMetaObjectRecordDataHierarchyMutableRef
       │    │    ├─ ibValueMetaObjectCatalog
       │    │    ├─ ibValueMetaObjectChartOfCharacteristicTypes
       │    │    ├─ ibValueMetaObjectChartOfAccounts
       │    │    ├─ ibValueMetaObjectChartOfCalculationTypes
       │    │    └─ ibValueMetaObjectParameterizedJob      (the ScheduledJob)
       │    └─ ibValueMetaObjectRecordDataExt
       │         ├─ ibValueMetaObjectDataTool
       │         └─ ibValueMetaObjectReport
       ├─ ibValueMetaObjectRegisterData
       │    ├─ ibValueMetaObjectInformationRegister
       │    ├─ ibValueMetaObjectAccumulationRegister
       │    ├─ ibValueMetaObjectAccountingRegister
       │    ├─ ibValueMetaObjectCalculationRegister
       │    └─ ibValueMetaObjectSequence
       ├─ ibValueMetaObjectDocumentJournal
       └─ ibValueMetaObjectRecordDataEnumRef
            └─ ibValueMetaObjectEnumeration
```

#### The recorder layer (2026-08-23)

`ibValueMetaObjectRecordDataRecorderRef` sits between the mutable-ref base and the document, beside the
hierarchy layer rather than above it: `MutableRef` splits into **what RECORDS** (this) and **what is
ARRANGED IN A TREE** (`…HierarchyMutableRef`), and a metatype takes the one it is.

It exists because the metaobject side had lost a distinction the VALUE side has had since 2026-05-25
(`ibValueRecordDataObjectRecorderRef` — "ref with movements": posting, the register cascade, un-posting
on a deletion mark). Without its twin, everything a recorder owns had to sit on the shared base — and
from there a **catalogue inherited it too**.

Four things live on it, because they are one fact:

* the **number** and the **date** — what a recorded fact is looked up by and placed in time (both indexed);
* the **record description** — which registers it writes into, plus registering / clearing this metatype's
  reference in each register's `Recorder` attribute (that is what makes `Recorder = <this document>`
  expressible at all);
* the **moment** — the date plus the record standing at it. Not stored: its column is constructed from
  the date and the reference and lives in the recorder's own queryable (`ibRecorderQueryable`, which
  vends it beside the attributes exactly as `ibTabularQueryable` vends a section's `Ref`).

A **document** is therefore a recorder plus one fact of its own: whether it is posted. And "a catalogue
has no point in time" stopped being a rule anybody enforces — a catalogue is simply not a recorder, so
there is nothing to build a moment from and nothing offered in its field tree.

### Open/Close — the runtime image (`ibMetaImage`)

A metadata's **open state is the presence of its image**, not a separate boolean. `ibMetaData` (`src/engine/backend/metaData.h`) holds `std::shared_ptr<ibMetaImage> m_image`: nullptr = closed, live = open. `IsOpen()` returns `m_image != nullptr`.

- **`ibMetaImage`** aggregates everything a run fills and a close discards: the type-ctor factory (`ibCtorRegistry<ibCtorMetaValueType>`), the shared-module skeleton (`ibModuleStorage`), and the studio-only compile-value cache (`ibCompileValueCache`). The registry **owns its ctors via `shared_ptr`**, so dropping the image frees them — no manual cleanup. The image is non-copyable / non-movable; lifetime is managed only through the shared_ptr.
- **`LoadGuard`** (nested in `ibMetaData`) is the RAII transaction. Its ctor creates the image (asserting the metadata was closed); the dtor drops it — *unless* `Commit()` ran. A raised `ibBackendException` (or any early return) unwinds through the dtor, the image is dropped, and the state is exactly the closed state it started from ("the load never happened").
- `m_factoryCtorCountChanges` (the monotonic compiler-cache invalidation counter) deliberately lives on `ibMetaData`, *outside* the image, so dropping the image never resets it.
- Each metadata kind builds its own studio infrastructure via `CreateStudioCache()` (cache + module-manager for studio kinds; `nullptr` for runtime / external data tool / report). The compile cache is `nullptr` on runtime applications — callers gate with `if (auto* cc = metaData->GetCompileCache())`, not `appData->StudioMode()`.

`RunDatabase()` / `CloseDatabase()` (overridden per subclass) drive the run/close cascade under `LoadGuard`. `LoadDatabase()` / `SaveDatabase()` are the buffer-level entry points on `ibMetaDataApplicationBase`; they reach `LoadApplicationFromBuffer` / `SaveApplicationToBuffer`.

### Serialization — `ibDataNode` + format providers

Metadata serialization runs through a uniform, format-agnostic tree (`src/engine/core/serialize/dataBuilder.h`):

- **`ibDataNode`** — one self-similar node of the structure tree (clsid + metaId + one set of named fields + child nodes; fields and properties have been one set since 2026-10-26). A metaobject contributes its data into a node; a composite value can itself *be* a child node (`ibDataKind::Child`).
- **`ibFormatProvider`** — abstract `Write(node, writer)` / `Read(reader, node)`. Concrete providers:
  - `ibBinaryProvider` — the packet: OES-RPC, the node's own bytes (`OES1`, the version — 3, the only one read — a length, the root node; every container says how long it is and how many it holds, text UTF-16LE, a guid its 16 bytes). The same bytes are the node in memory, in storage (the application, form blobs) and on the client protocol's WebSocket; `Read` checks a packet once, where it comes in. Read + write.
  - `ibJsonProvider` (`serialize/provider/jsonProvider.{h,cpp}`) — JSON for a repository, an assistant and a human reader. `Read` is a full parser: MCP and the client protocol's HTTP `POST` parse every JSON-RPC request through it (`rpc/rpcMessage.cpp`, before any login), so it refuses nesting past 256 containers, and `ibFileProvider` reads an application's node files through it. The view is lossy by design (Date → ISO string, Guid → its text, the type by name with a synthetic `TypeDesc`): a typed reader gets a date or a guid back from its text (`AsDate`, `AsGuid`), but the node read back is not the node written byte for byte — `ibBinaryProvider` round-trips, and `ibXmlProvider` in text.
  - `ibFileProvider` (`serialize/provider/fileProvider.{h,cpp}`) — an application as a directory of files: a node file per object in `ibJsonProvider`'s form, module texts and binaries beside it ([application-files.md](public/application-files.md)).
  - `ibXmlProvider` (`serialize/provider/xmlProvider.{h,cpp}`) — the node as XML, lossless: `<Node Type Id>` holds `<Field Name>` (a kind other than a string named by `Kind`, a string XML 1.0 cannot hold as base64), `<Raw>` and `<Children>`; a value's node says its type by XML Schema's means (`xsi:type`, `xsi:nil`), and a primitive is its text; Write→Read→Write gives the same text. Read + write.
- **`ibDataBuilder`** owns the root node and drives `Save(provider, writer)` / `Load(provider, reader)`.

A node is held as its packet's bytes and read where it lies; `ibReaderMemory` / `ibWriterMemory` carry a packet where a stream is asked for. Each metadata class registers a `ibClassId` CLSID (e.g. `MD_CAT` for Catalog) used as the per-node type discriminator.

File-level export/import goes through `ibMetaDataApplicationBase`: `LoadApplicationFromFile()` / `SaveApplicationToFile()` — one file, the binary packet — and `LoadApplicationFromFiles()` / `SaveApplicationToFiles()` — a directory of text files, or the same set held in memory as a node. (The former separate `metadataApplicationXML.cpp` / `metadataApplicationJSON.cpp` and the `SaveConfigToXML/JSON` API were replaced by the provider model.)

### Accounting Objects

Three metadata types support double-entry bookkeeping. Built and applied to a live Firebird base
(2026-08-13) — the write path, the account rules, the five virtual tables and the trigger-maintained
totals bundle; see [accounting-register-arc.md](private/accounting-register-arc.md) for what is still absent.

⚠ The word **Subconto** is gone from the engine (2026-08-12): it was a calque carried over from
older accounting software rather than a name in its own right, and the concept is
an **account dimension** whose KIND is a characteristic. Only the opaque CLSID body key
`MD_SKTB` kept its spelling, being a key rather than a name.

| Type | CLSID | Purpose |
|---|---|---|
| ChartOfCharacteristicTypes | `MD_CHRC` | The account dimensions' KINDS — each element stores an `ibTypeDescription` narrowing what values that kind admits |
| ChartOfAccounts | `MD_CHOA` | Chart of accounts with AccountType (Active/Passive/AP), OffBalance, the accounting kinds it declares (two branches of its own: `MD_ACKD` — a boolean field of every account; `MD_ADKD` — a tick-box column of the account's kinds table), the maximum dimension count, and the predefined `AccountDimensionKinds` tabular section |
| AccountingRegister | `MD_AREG` | Double-entry register. One-sided: RecordType (Debit/Credit) + Account + N *(kind, value)* AccountDimension slots; correspondence: AccountDr / AccountCr + N slots per side, and a dimension or resource with `Balance` cleared kept per side as hidden `<Field>Dr` / `<Field>Cr` attributes. Totals per side at two grains (per account and breakdown, per account). Balance / Turnovers / DrCrTurnovers / BalanceAndTurnovers / RecordsWithAccountDimensions |

Bindings: AccountingRegister → ChartOfAccounts (via `ibPropertyChartOfAccounts`), ChartOfAccounts → ChartOfCharacteristicTypes (via `ibPropertyChartOfCharacteristicTypes`). Each binding has its own property class. Since 2026-09-10 (committed 2026-09-11) every chart binding is edited by ONE studio editor, `ibPGChartBindingProperty` (`frmclient/propertyManager/property/advprop/advpropChartBinding.cpp`), which replaced a copy per chart: the candidates and whether one chart or a set may be ticked are the property's own answer (`GetValueList` → `ibPropertyChoiceMode`), and only an accepted dialog changes the value.

### Calculation Objects

Two metadata types and one subordinate support calculation — payroll accruals and deductions whose
types displace one another over days, take a base from other types' results, and go stale when those
change. Built 2026-09-10, committed 2026-09-11; verified by running a payroll application on a live
Firebird base. See [payroll-arc.md § 11](private/payroll-arc.md) for the design as built.

| Type | CLSID | Purpose |
|---|---|---|
| ChartOfCalculationTypes | `MD_CHCL` | The calculation TYPES — a hierarchical chart with `UseActionPeriod`, `BaseDependence` (`None` / `ByActionPeriod` / `ByRegistrationPeriod`), `BaseCharts`, and three predefined relation sections of one class, `ibValueMetaObjectCalculationTypeRelationTable` (`MD_DSTB`): `Displacing`, `Base`, `Leading`. A row is an edge from the type that owns it to the type it names |
| CalculationRegister | `MD_CREG` | Movements subordinate to a recorder, keyed by (recorder, line), no record manager. Standard attributes `CalculationType`, `RegistrationPeriod` (its one period — no `Period` column), `Storno`; `ActionPeriod` / `ActionPeriodStart` / `ActionPeriodEnd` with `UseActionPeriod`; `BasePeriodStart` / `BasePeriodEnd` with `UseBasePeriod`. The actual action periods are a reading of the records (source `CalculationRegister.<Register>.ActualActionPeriod`); with a `Schedule` bound (an information register, its value resource, its date dimension, a dimension link per other dimension), `CalculationRegister.<Register>.ScheduleData` reads the schedule summed over each record's periods; with `UseRecalculation` the record-set write keeps the recalculation marks — one table of the register's own columns, read as `CalculationRegister.<Register>.Recalculation`; `GetBase` is a function of the records (a record's line and the manager), and the same reading is the source `CalculationRegister.<Register>.Base<BaseRegister>` — a table per register the chart takes a base from |

The calculation logic that is not a metaobject — days, intervals, the relations, displacement, what
a change leads — lives in `backend/calculation/calculation.{h,cpp}`; the metaobjects read and write,
that file decides.

Bindings: CalculationRegister → ChartOfCalculationTypes (via `ibPropertyChartOfCalculationTypes`, exactly one — the save refuses an empty binding), ChartOfCalculationTypes → the other charts its `Base` and `Leading` sections may name (`BaseCharts`, the same property class in set mode, `ibPropertyChoiceMode::Mult`). Both are edited by the shared chart-binding editor above.

---

## Sessions and Runtime Ownership

OES distinguishes between **metadata** (compile-time, process-wide, shared) and **runtime state** (per-session, bound to one user context).

### ibSession

`ibSession` (`src/engine/backend/session/session.h`) is the unit of runtime state:

- **Identity** (`ibSessionIdentity`) — guid, userName, userGuid, computer, address (host:port for web), appMode, started timestamp, pid
- **Kind** (`ibSessionKind`) — Service (a server's own login) / BackgroundJob / ScheduledJob / SystemJob / Workspace / Studio (a client of the protocol: working in the application, or on it) / HttpService (one request to an HTTP service) / Assistant (an assistant from outside, signed in at the base's address). The kind, not the run mode, says what a session is: a job or a client lives in whatever process hosts it, and its run mode is its host's.
- **State machine** — `ibSessionState` (Created / Added / Rejected / Stopping / Gone), `ibAuthState` (Anonymous / Authenticated / AuthFailed)
- **User info** — `ibUserInfo` (formerly `ibApplicationDataUserInfo`) — OES-user (from `sys_user` table), distinct from the DB-level admin user used to open the database connection. No session keeps a password: a program started beside a client is given its password by the client (`ibApplicationData::RunApplication`). `ibUserInfo` itself owns sys_user CRUD as static factories — `appData` no longer mediates.
- **Working date** — `m_workDate` per-session (replaces the legacy static `ibValueSystemFunction::ms_workDate` so two web sessions don't step on each other).
- **Translate state** — `ibTranslateState`: explicit override, the user's language, the application's own, and the resolved code (`override || user || application`). Selects which metadata synonym / form-label translation is shown. Per-session, so concurrent web tabs each render their own user's language and two bases in one process each keep their own. Distinct from the engine's UI gettext (`ibDictionary`, the base's locale per thread). Read through `ibBackendLocalization::GetUserLanguage()`.
- **Compile state** — `ibCompileState`: the code style (CES / VES) the session's modules compile in, taken from its base's application. Like the interpreter's `ibProcUnitState`, a thread with no session (coderunner, tests) has its own `thread_local` one.
- **Root module manager** — `m_root : ibValuePtr<ibValueModuleManagerRuntimeApplication>`. Created via `EnsureRoot()` in `ibSessionRegistry::NotifyAuthenticated`, right after `AcquireMetaData` and before the `OnAuthenticated` listeners. Stays nullptr for sessions that never run scripts — **the Studio never creates a root** (`EnsureRoot` is gated on `StudioMode()`; it uses the lightweight `ibValueModuleManagerStudio` in the compile cache instead), and likewise WebServer technical / Launcher. Objects/records/modules reach the right manager through the `ibSession::GetEditModuleManager(metaData)` seam (Studio → compile-cache studio manager; runtime → `m_root`). See [module-manager-split.md](private/module-manager-split.md).
- **Frame** — `virtual ibBackendDocFrame* GetFrame() const { return nullptr; }` on base `ibSession`. Frame storage lives on derived sessions that have one (`ibClientSession::SetFrame(ibClientFrame*)`, `frmserver/client/clientSession.h` — a protocol client's). Base has no `m_frame` field — null means "no frame on this session" (coderunner, a server's technical session). The frame belongs to the session that created it, not to a process-wide singleton.
- **Per-session debug** — optional `ibDebugSession` (CV/mutex + per-session watch expressions + run context) so concurrent web sessions can each enter their own debug loop without blocking.
- **Exclusive (monopoly) mode** — `m_exclusive`. At most one session in the registry holds it; while held, every other Connect parks until release.
- **Server back-link** — `m_server : weak_ptr<ibSession>` from a server-spawned client to the session that hosts it (e.g., a WebClient → its WebServer). Used by shutdown logic, cluster topology, and admin UI.

`ibSession::Current()` is the canonical "session this code is currently working on". One rule in every host:

- **The thread's binding** — a thread that bound a session (`ibSessionScope`, `ibSessionThreadBinding`, a job's run) works for it.
- **Else the base's fallback** — the process's own session there (the application server's login; the studio's in a file base). A job or a workspace never becomes it.

`ibSessionScope` (legacy) and `ibSessionThreadBinding` (preferred for app entry points) are the RAII helpers that bind a session to the calling thread. The interpreter no longer reads global `thread_local` state directly: `ibProcUnitState` lives under `ibSession` (`session.h`), and the only `thread_local` slot in `session.cpp` is a fallback for sessionless callers (coderunner sandbox / system bootstrap). The worker pool (`workerPool.h` + `workerPoolHeadless.cpp`) leases a session into a thread via `tl_currentLease` and runs the request on it.

Runtime ProcUnits live on per-session descriptors. The session's root `ibValueModuleManagerRuntimeApplication` (`ibSession::m_root`) owns shared modules, forms, and per-instance object runtimes; each child is its own descriptor (`ibRuntimeModuleDataObject`) carrying its own `shared_ptr<ibProcUnit>`. Concurrent web sessions therefore each work on their own descriptor instances — no shared ProcUnit, no cross-session execution mutex. See [runtime-facade.md](private/runtime-facade.md) for the descriptor composition / parent chain details.

### ibSessionRegistry

`ibSessionRegistry` (`src/engine/backend/session/sessionRegistry.h`) is the base's session manager — one per base, owned by its `ibApplicationInstance`:

- **Single-consumer queue + priority** — one registry thread processes `Add / Attach / Detach / Remove / SetActivity` requests (Urgent → Normal → Low → Background). All DB mutation for `sys_session` happens on this thread.
- **Liveness via heartbeat on `lastActive`** — each process's `JobHeartbeatOwn` UPDATEs `lastActive` on its own `sys_session` rows every ~1s. Any row trailing `now` by more than `kStaleCutoffSec` (10s, in `sessionRegistry.cpp`) is treated as a zombie and DELETEd by another process's sweep. The earlier row-lock-as-source-of-truth design (a long-running `SELECT ... WITH LOCK` over own-session rows, probed via `TryProbeRowLock`) was **rolled back** — it self-deadlocked (see [session-registry.md](private/session-registry.md) §4); only retirement comments remain in code. Record write protection is a separate concern — the optimistic `DataVersion` check and the base's lock file (`sys.locks`, `backend/lock/`), see [record-locks.md](private/record-locks.md).
- **Connect/Disconnect API** — `ibApplicationInstance::CreateSession` calls `registry.Connect(req)` which returns an `ibSessionTicket` (RAII, dtor submits Remove@Urgent).
- **Single mutator of session state.** `ibSession`'s state-machine mutators (`Transition`, `TransitionAuth`, `SetIdentity`, `SetInserted`, `WaitForState`, `WaitForAuth`) and auth-flow setters (`SetUserInfo`) are private under `friend ibSessionRegistry`. The public façade `ibSessionRegistry::InstallUser(s, info)` is the only entry point for auth bring-up — `appData` and login dialogs route through it, never poke session internals directly.
- **Cluster snapshot** — `ibSessionRegistry::GetClusterSnapshot()` returns `ibSessionSnapshot` (formerly `ibApplicationDataSessionArray` on `appData`), refreshed every ~3s by `JobRefreshSnapshot`. Snapshot now lives in `backend/session/sessionSnapshot.{h,cpp}`.

The registry supports multiple concurrent sessions (a server's clients, a file base's connections) through the same mechanism.

### Runtime ownership

**Compile state — none is kept; the bytecode stays.** `ibRuntimeModuleDataObject::Compile()` (`backend/moduleInfo.cpp`) takes the module's `ibByteCode` from the application's `ibByteCodeStorage` (`backend/metaData.h`), which reads the rows of the AOT cache (`sys_bytecode_cache` via `ibByteCodeCache`) as the application opens. Only on a miss is a local `ibCompileModule` made, which compiles and goes when the bytecode is made. **One bytecode per module, the same for every session**: it is given out read-only (`ibByteCodeConstPtr`) and written no more. A descriptor holds its share of it, its binds (`m_binds`) and its ProcUnit, the last two its session's own. The cached blob is `ibByteCode::SerializeAOT/DeserializeAOT` (magic `'PBC1'`; see the [compiler module table](#srcenginebackendcompiler)). A row is found only under the key it was written with — an MD5 of the format version (`kAOTFormatVersion`), the engine hash taken at build time (`kEngineFingerprint`: the compiler, the interpreter and the built-in registry) and the application's digest — so a saved application, a compiler change or a new built-in is a miss and a recompile, never a stale hit. A compiler stands under its parent's bytecode alone, whether that parent was compiled or loaded, so a name has one walk and one address. Not cached: bytecode compiled under an eval (a watch or the debugger's sandbox; its host frame is an extra rung) and an external report or data tool (it has no application digest; it compiles when opened). See [compiler-pipeline.md § 4a](private/compiler-pipeline.md).

**Runtime state — per-session, owned via descriptors.** Each session owns its own runtime tree:

```
ibSession::m_root  →  ibValueModuleManagerRuntimeApplication  (per-session root)
                       │
                       ├── ibValueModuleUnit             (per shared module)
                       │     └── m_procUnit : shared_ptr<ibProcUnit>
                       ├── ibValueModuleUnit             (per shared module)
                       │     └── m_procUnit : shared_ptr<ibProcUnit>
                       └── ...
```

- The root manager's `m_procUnit` is the session's main module ProcUnit.
- Each shared module wraps a child `ibRuntimeModuleDataObject` (`backend/moduleInfo.h`) carrying its own `shared_ptr<ibProcUnit>` and `shared_ptr<ibBindTable>`, and a share of the module's bytecode. The ProcUnit is made by the first call into the module (`ibValueRuntimeModuleUnit::GetProcUnit`): an application has hundreds of modules and a session calls a few. Context handles (`ThisObject`/`ThisForm`), scope containers, export handles (`Controls`/`DataSource`/…) and a module's own injected locals (a constant's `Value`) are registered once via `Bind{Context,Scope,Export,Local}Variable`; each `Execute` fills a binder made for that call from them — they replaced the hand-rolled `PrepareNames`/`AppendProp` name surface. See [Name binding](private/name-binding.md).
- A global module is a bind on the root too (`BindGlobalModule`, through `ibCompilableSourceCode`): it has no compile of its own, its lexems are read in front of the root's text and its names are the root's.
- Forms, per-instance catalog/document runtimes, external data tools / reports hang off as children of the root via the same descriptor mixin (`m_parent` raw-pointer chain; container enforces parent-outlives-child).
- Concurrent sessions therefore run on **physically separate** ProcUnit instances. Frame stacks, locals and binders are per session; the bytecode they run is one.

**`m_runtimeMutex` guards bring-up vs teardown, not execution.** `ibValueModuleManager::AttachRuntime(session)` (called from `ibSession::CompileRoot` at login, on every run mode; an application that does not start throws there and the login is refused) builds the runtime tree under the lock. `DetachRuntime(session)` drops it under the same lock. Per-session script execution does NOT take this lock — different sessions execute in parallel on their own descriptors.

**Worker pool dispatch.** Script execution runs on a worker thread leased via `ibWorkerPool` (`backend/session/workerPool.h` + headless impl). Each request leases a session into `tl_currentLease` for the call's duration; `ibSession::Current()` resolves through this slot. Every host runs it (`appHost.cpp`) — a thin client's file base, the web host and the application server alike — each request leased onto a worker of the process's one pool; a script that waits parks a fiber (`core/fiber`) on its thread, which goes on serving other sessions until `Wake` resumes it. The script interpreter never touches global `thread_local` state directly — `ibProcUnitState` lives under `ibSession`, the one `thread_local` fallback in `session.cpp` exists only for sessionless callers (coderunner sandbox / system bootstrap).

**Same model for every host** — the only difference is session count. The `ibSessionRegistry + ibSession + ibSessionScope + per-session runtime tree + worker pool` stack is identical across all run modes.

**Bytecode self-contained.** `ibByteCode` holds its own moduleName, rootContext, parent-bytecode ref, and dependency manifest. It has no pointer back to a compiler: the compiler is gone by the time the bytecode runs, and running code holds its bytecode through a shared_ptr.

### Studio — compile only

A studio session (`Studio`) has no runtime — `AttachRuntime` returns early for a studio kind. It holds neither a compiler nor bytecode: each question about a text (autocomplete, syntax check) gets a compile chain made for it (`CreateCompiler`, up the descriptors' `m_parent`, each with its binds), which goes with the answer. Global modules are bound here as in the runtime, so a text sees their names and a broken one is reported. Scripts are not executed. Autocomplete reads bound names off that chain (`ibValueAtCaret` / `ibNamesAtCaret`, `backend/compiler/scriptComplete.h`); the editor keeps only its lexer. See [Name binding § Studio](private/name-binding.md#studio--surfacing-the-same-binds). Debug sessions attach to the process that runs the application over its debug port — see [Debugger Architecture](#debugger-architecture).

---

## Database Abstraction

### Class Hierarchy

```
ibDatabaseLayer  (abstract — databaseLayer.h)
  ├─ ibDatabaseLayerFirebird   (databaseLayer/firebird/)
  ├─ ibDatabaseLayerPostgres   (databaseLayer/postgres/)
  ├─ ibDatabaseLayerSQLite     (databaseLayer/sqllite/)
  └─ ibDatabaseLayerODBC       (databaseLayer/odbc/)

ibDatabaseResultSet  (abstract)
  ├─ ibDatabaseResultSetFirebird
  ├─ ibDatabaseResultSetPostgres
  ├─ ibDatabaseResultSetSQLite
  └─ ibDatabaseResultSetODBC

ibPreparedStatement  (abstract)
  ├─ ibPreparedStatementFirebird
  ├─ ibPreparedStatementPostgres
  ├─ ibPreparedStatementSQLite
  └─ ibPreparedStatementODBC
```

### Access Pattern

All database access goes through the `db_query` macro, which is `ibApplicationInstance::GetDatabaseLayer()` — it resolves through the connection pool of the thread's base and returns a `std::shared_ptr<ibDatabaseLayer>` (the active checked-out layer). Example:

```cpp
ibDatabaseResultSet* rs = db_query->RunQueryWithResults(
    ibT("SELECT * FROM %s WHERE guid = ?"), table_name);
```

Every driver folder except `odbc/` contains an `engine/` subdirectory with the vendored native client library; ODBC links the system driver manager (`odbc32` / `odbccp32`).

### Where the physical schema comes from

> ⭐⭐ **THE DIFF BETWEEN TWO APPLICATIONS CARRIES ALL THE INFORMATION.** The apply is a function of
> exactly two arguments — the baseline (the active application) and the target (the edited one) —
> and it brings the database to a schema matching the target exactly. The live catalogue is never
> consulted, and **physical introspection is banned**: insuring against the physics turns a drift
> from a defect into a normal state and deletes the only signal that the mechanism is broken. The
> guarantee covers a base *we* created and have maintained through restructurings; a base changed
> from outside is not a warranty case.

Stated as policy 2026-08-14. The rule, its scope, the three physical reads that remain legitimate,
and the four things it already forces (rollback-able apply, publication last, compensated second
phase, schema settings must serialise) are in
**[schema-authority.md](private/schema-authority.md)**. The differ itself is
`query/provider/database/structure/schemaSnapshot.{h,cpp}`.

---

## Form System

### ibValueForm Hierarchy

`backend_form.h` declares two sibling backend interfaces, both rooted under `ibBackendValue`:

- `ibBackendControlFrame` — the abstract control interface (any control, including a form root, presents this).
- `ibBackendValueForm` — the abstract form interface.

The concrete `ibValueForm` (`frmserver/visualView/ctrl/form.h`) multiply-inherits both (plus `ibRuntimeModuleDataObject` for its per-instance ProcUnit):

```
ibValueForm  (concrete — frmserver/visualView/ctrl/form.h)
  : public ibValueFrame
  , public ibBackendValueForm        (abstract — backend_form.h)
  , public ibRuntimeModuleDataObject (per-instance compile module + ProcUnit)
```

`ibValueForm` owns the complete control tree for one open form. The static entry point `ibBackendValueForm::CreateNewForm()` instantiates the form; the higher-level orchestrator is `ibValueMetaObjectFormBase::CreateAndBuildForm()` (`metaCollection/metaFormObject.h`), which resolves the form descriptor from metadata and builds the control tree (see [Form Open](#form-open)). The verb a caller actually uses is `ibValueMetaObjectFormBase::GetObjectForm()` — virtual, answered by the form's own kind (a shared form stands alone, an object form asks the object that owns it). Full map: [form-engine.md](private/form-engine.md).

### Attribute binding

A form no longer holds a single hard-wired data object. It owns a registry of typed
**attributes** (`ibFormAttributeValue` wrapping `ibValueFormAttribute`); controls bind by a
metaId **PATH** whose head selects an attribute (the gate), resolved through one
`Get/SetValueByAttributePath` pair. The source object passed on open lands in the MAIN
attribute. See [form-attribute-binding.md](private/form-attribute-binding.md).

### Visual controls — 10 registered + 4 system-kind children

Implemented in `src/engine/frmserver/visualView/ctrl/` (drawn by `frmclient/visualView/ctrl/`), verified 2026-12-22
by grepping `CONTROL_TYPE_REGISTER`. Every one derives `ibValueFrame` (`frame.cpp`). The four system-kind children are registered via `S_CONTROL_TYPE_REGISTER`:
ClientForm, Page, TableColumn, ColumnLayout (added with column groups, 2026-08-17; renamed from
TableboxColumn and TableboxColumnGroup with the table, Tablebox → Table, 2026-11-24; Notebook and NotebookPage →
Pages and Page, Gridbox → Spreadsheet, Textbox → TextArea, Htmlbox → Html, Chartbox → Chart the same day). A control's
place in its sizer is no node of the tree: it is the control's own attached child (`ibSizerItem`, `sizerItem.h`),
made by a window and a layout, its properties written on the control's node (2026-11-23). The four sizers (box, wrap,
grid, framed box) are one Layout whose View is a child, as a field's is (2026-11-23); a table column's view (Input,
Flag, Label) is a child too, and the caption and the line are one Static whose View is Text or Line (2026-11-24).
Choice, ComboBox, ListBox and ToolBar (with Tool / ToolSeparator) were the desktop front's only and went with it.

| Control | File |
|---|---|
| Button | `button.cpp` |
| Field — its view a child: Input, Flag, Label, Switch, Gauge, Slider | `field.cpp/.h`, `fieldView<View>.cpp` |
| Form (root) | `form.cpp` |
| Spreadsheet | `gridBox.cpp/.h` |
| Html | `htmlBox.cpp/.h` |
| Layout — its Grouping (a column, a row, a row that wraps, a grid) and its Accent | `layout.cpp/.h` |
| Pages — its children Page | `notebook.cpp/.h`, `notebookPage.cpp` |
| Static — a decoration, its view a child: Text, Line | `static.cpp/.h`, `staticView<View>.cpp` |
| Table — a column's view a child: Input, Flag, Label | `tableBox.cpp/.h`, `tableBoxColumn*.cpp` |
| TextArea | `textBox.cpp/.h` |
| Chart | `chartBox.cpp/.h` |

### Form Rendering

`ibVisualHost` (frmserver) holds the form and writes it as a frame — no window. The client draws that frame:
`ibVisualHostClient` (frmclient) builds deskgui's controls from it, and what the person does goes back over the
[client protocol](public/client-protocol.md) to the form's script event handlers. A patch answers what the client
shows: a field's text the person committed and the server put otherwise (a reference not found, a value refused) is
named in the answer's patch, so the field shows the server's text at once.

---

## Debugger Architecture

### Client-Server Model

```
the debuggee — whatever runs the application       the studio
(appserver, webserver,                               appstudio.exe — the client in its session
 a thin client's file base)                          on the server, reached over the client protocol
      │                                                     │
ibDebuggerServer ◄──── WebSocket /debugger ────────► ibDebuggerClient
(backend/debugger/, on core/net)                     (backend/debugger/)

Ports: 7700–7709, the first free one  (ibPort::Debugger, core/net/ports.h)
```

The studio's debugger is the server's: the engine's `ibDebuggerClient` lives in the studio's session where
the base is, and `appstudio/backend/debugger/` is its facade — a command goes as `debug {Command}` on a second
connection of the same client, bound to the first (`ibProtocol::ibDebug`, protocol 6), and what the engine says comes
back as news on it. The breakpoints at the editor's lines stay with the editor; the store they are kept in is the
server's.

### Connection Types (`ConnectionType` enum)

| Value | Purpose |
|---|---|
| `ConnectionType_Scanner` | Studio scanning for debuggable processes |
| `ConnectionType_Waiter` | Enterprise waiting for a connection |
| `ConnectionType_Debugger` | Active debug session |

### Command Flow

The studio sends `CommandId` packets; the debuggee responds with `EventId` packets:

```
Studio                           Debuggee
   │  CommandId_VerifyConnection      │
   │ ────────────────────────────────►│
   │  CommandId_SetConnectionType     │
   │ ◄────────────────────────────────│
   │  CommandId_StartSession          │
   │ ────────────────────────────────►│
   │  EventId_SessionStart            │
   │ ◄────────────────────────────────│
   │  CommandId_ToggleBreakpoint      │
   │ ────────────────────────────────►│
   │  CommandId_Continue              │
   │ ────────────────────────────────►│
   │  EventId_EnterLoop               │
   │ ◄────────────────────────────────│
   │  CommandId_GetArrayBreakpoint    │
   │  CommandId_SetLocalVariables     │
   │  CommandId_SetStack              │
   │ ◄────────────────────────────────│
```

The port's I/O threads only move bytes: each command is one binary WebSocket message (`SendCommand` / `RecvCommand`), handed in order to the debug thread — a `std::thread` of `ibDebuggerServer::ibDebuggerServerConnection`, the one the session registry knows as the debugger's. A packet that cannot be read — shorter than what it claims to hold, or a string with no terminator — ends that connection, with a line in the technology journal; the debuggee goes on running. The studio's end does the same with a packet it cannot read.

---

## Key Data Flows

### User Login (file base)

```
appworkspace.exe / appstudio.exe --file=… (a file base: fileserver, in the client's process)
  └─ ibApplicationInstance::CreateAppDataEnv(ibFileInstanceRequest{ server, port, user, pwd, db, locale })
       └─ ibDatabaseLayer::Open(server, port, db, ibUser, ibPwd)   # DB-level admin connection
            └─ ibClientInstance::CreateSession (frmserver) — on the client's login over the protocol
                 └─ appData->CreateSession<ibClientSession>(Workspace | Studio, …)
                 # registry runs Connect(req) under the session factory:
                 #   - Submit(Add, Normal), waits state Added
                 #   - Add handler INSERTs the sys_session row
                 └─ ibClientFrame::Create — the frame at once, before the login: the session's way to the person
            └─ ibClientHost::Run — one work on the session's own worker: Open, then Start
                 └─ ibClientInstance::Open → session->Open(user, password)   # auth orchestration
                      └─ ticket.Attach(user, pwd) — Submit(Attach, Normal)
                           └─ ibApplicationInstance::AuthenticateUser
                                  (PBKDF2, re-hashed below the policy)
                                └─ InstallUser writes session->m_userInfo
                                     └─ NotifyAuthenticated phases (registry-driven; the application
                                        ran as the base opened):
                                          1. session->AcquireMetaData() — its own reference
                                             (a studio's: an application of its own, loaded and run)
                                             session->EnsureRoot() — CreateRoot(GetMetaData())
                                          2. OnAuthenticated — session->CompileRoot()
                                                             + mm->AttachRuntime(s)
                                                                — main ProcUnit + Execute top-level
                                                             (a failure: the frame's error window —
                                                              BackendError, a question the Run answers)
                 └─ ibClientInstance::Start → frame->OnCreate() — the menus by the rights
                      └─ frame->AllowRun() — StartMainModule: BeforeStart / OnStart
                      — the client draws what the protocol answers
```

### Form Open

> The full map of this layer — who builds a form, what its identity is, how it reaches a
> window and how it dies — is [form-engine.md](private/form-engine.md). The chain below is the
> one-screen version.

```
Script, or a client's command over the protocol:
OpenForm("Catalog.Products.ListForm")
  └─ ibValueMetaObjectFormBase::CreateAndBuildForm(request, metaForm, owner, srcObj)
       └─ ibSession::CurrentFrame()->CreateNewForm(request, metaFormObject, ownerControl, srcObject)
              # session-owned frame: ibClientFrame (frmserver)
            └─ ibValueForm constructed (per-instance compileModule + ProcUnit)
                 └─ LoadFormData / BuildForm — control tree built from metadata
                      └─ frame creates the doc-view child (ibClientChildFrame)
                           └─ ibVisualHost created (no window: the frame the client draws)
                                └─ controls instantiated and laid out
                                     └─ OnOpen() script handler via ibProcUnit::CallAsProc()
```

### Document Save

```
Script: Write()   (or user presses Save)
  └─ ibValueRecordDataObject::Write()
       └─ ibDatabaseLayer::BeginTransaction()
            └─ generate SQL INSERT/UPDATE for main table
                 └─ iterate tabular sections → INSERT/UPDATE child rows
                      └─ post RegisterRecords() for registers if Document
                           └─ ibDatabaseLayer::Commit()
                                └─ OnWrite() script handler called
```

### Session Teardown (a protocol client)

```
ibClientInstance::OnExit (frmserver) — the client logs out, or its connection is gone
  └─ session->WakeDebugLoop(); session->Cancel()   # a parked or waiting script unwinds first
       └─ on the session's worker: frame->CloseDocuments() (form dtors)
            └─ ExitMainModule (BeforeExit / OnExit events, under m_runtimeMutex)
                 └─ session->ClearRoot() → mm->DetachRuntime(s) — release descriptor ProcUnits
                                                     bound to this session
                      └─ m_frame.reset — the frame releases the session's holder
                           └─ ticket.reset → Submit(Remove, Urgent)
                                └─ registry DELETE sys_session row
```

---

## Localization (UI gettext)

Two parallel translation surfaces exist; do not confuse them:

- **Application language** — the session's translate state (`ibTranslateState::m_resolvedLanguageCode`), selects metadata synonyms / form-label translations stored *inside* the application. See `ibBackendLocalization::GetUserLanguage` / `SetUserLanguage`.
- **Engine UI language** — gettext catalogs under `lang/`, laid out as the programs read them: the template `lang/open_es.pot`, and per language `lang/<code>/open_es.po`, read as written — nothing compiles it (2026-11-23; a `.mo` stood beside it until then). Strings wrapped in `_("...")` macros across `src/engine/**` end up in the `.po` and are looked up by the engine's own `ibDictionary` (`core/localization/dictionary.h`), one per language, chosen per thread by the base it works for ([translations.md](public/translations.md)). A program finds `lang/` beside it, or walking up from its folder in a build tree; the packages carry `lang/`. The browser page reads the same `.po` by the same rules, served by the web server at `lang/` (`www/src/localization.js`: `_(text)`, `_(text, context)`, and `labelText` for a stock word the thin client takes with its mnemonic, `&OK`).

**Workflow** (when adding new `_()` strings):

```
# Regenerate the template from current sources (uses Poedit's gettext tools).
xgettext --from-code=UTF-8 --keyword=_ --keyword=ibTRANSLATE --keyword=RuntimeError \
         --keyword=ibPLURAL:1,2 --keyword=ibGETTEXT_IN_CONTEXT:1c,2 --keyword=ibTRANSLATE_IN_CONTEXT:1c,2 --language=C++ --no-wrap \
         --output=lang/open_es.pot --files-from=<list-of-cpp-files>

# The browser page's own words join it: its _(text) and _(text, context) (src/engine/webserver/www/src/localization.js).
# Its msgids are ASCII, as the C++ ones are: xgettext drops a dash or an ellipsis it cannot write.
xgettext --join-existing --from-code=UTF-8 --keyword=_:1 --keyword=_:1,2c --language=JavaScript --no-wrap \
         --output=lang/open_es.pot $(find src/engine/webserver/www/src -name '*.js')

# Merge new entries into each language file (preserves existing translations).
msgmerge --no-wrap --update --backup=none lang/ru/open_es.po lang/open_es.pot
msgmerge --no-wrap --update --backup=none lang/uk/open_es.po lang/open_es.pot

# Translate empty msgstr entries (manually or in Poedit). Nothing is compiled: the programs read the .po itself.
```

wx's own words in the forked code (stock labels, cursor names) are in the same `open_es` - there is one catalog. Their
translations came from wx's `locale/<code>.po` once, as a compendium: `msgmerge --no-wrap --update --backup=none
--no-fuzzy-matching --compendium=<wx>/locale/ru.po lang/ru/open_es.po lang/open_es.pot`
([translations.md](public/translations.md)).

The Poedit GUI (`File → Open` on the .po) does Step 1 + the editing UI in one shot. CLI route is faster for batch updates from CI.

One English word with two meanings takes a context for the special one: `ibGETTEXT_IN_CONTEXT("document attribute", "Number")` is translated apart from `_("Number")`.
