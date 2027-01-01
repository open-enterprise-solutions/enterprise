# Build Instructions

This document covers how to build OES on Windows (MSBuild), macOS (CMake), and Linux (CMake).

---

## Table of Contents

1. [Prerequisites](#prerequisites)
2. [Cloning and Submodules](#cloning-and-submodules)
3. [Windows — MSBuild](#windows--msbuild)
4. [macOS — CMake](#macos--cmake)
5. [Linux — CMake](#linux--cmake)
6. [wxWidgets Submodule Details](#wxwidgets-submodule-details)
7. [Database Setup](#database-setup)
8. [Build Output](#build-output)
9. [Common Issues and Solutions](#common-issues-and-solutions)

---

## Prerequisites

### Windows

| Requirement | Minimum version | Notes |
|---|---|---|
| Visual Studio | 2022 (17.x) | "Desktop development with C++" workload; platform toolset is `v143` |
| Windows SDK | 10.0 (latest) | Installed by VS workload (`WindowsTargetPlatformVersion=10.0`) |
| CMake | Any recent | Only for the CMake presets. The MSBuild build does not need it: `backend.vcxproj` computes the engine hash in the bytecode cache key itself (an inline MSBuild task, the same rule as `compiler/engineFingerprint.cmake`) |
| Git | Any recent | For submodule initialisation |

MSBuild (`enterprise.sln`) is the shipping build on Windows. CMake (`CMakeLists.txt` at repo root) is the build for macOS / Linux — **and it also works on Windows**: `CMakePresets.json` ships four host-conditioned presets (`windows-x64-debug`, `windows-x64-release`, `windows-x86-debug`, `windows-x86-release`), and that is the path the Google Test targets are built through (see [engineering-playbook/10-testing.md](private/engineering-playbook/10-testing.md)).

```cmd
cmake --preset windows-x64-debug
cmake --build --preset windows-x64-debug
```

### macOS

| Requirement | Notes |
|---|---|
| Xcode Command Line Tools | `xcode-select --install` |
| CMake 3.20+ | `brew install cmake` |
| Ninja | `brew install ninja` — what every preset of `CMakePresets.json` generates for |

wxWidgets is built from its submodule; a system wx is not used. No database client is needed to build: the Firebird
and PostgreSQL drivers carry their headers in the tree and load the client at run time. To run on a file base the
program needs the Firebird 5 kit in `_fb/` beside it ([Firebird](#firebird-primary)).

### Linux (Ubuntu 22.04 / Debian 12)

```bash
sudo apt update
sudo apt install -y \
    build-essential \
    cmake \
    ninja-build \
    git \
    pkg-config \
    libgtk-3-dev \
    uuid-dev \
    libsqlite3-dev
```

`libgtk-3-dev` and `uuid-dev` are **not optional**: the build defines `__WXGTK__` and the CMake configure step
pkg-checks `gtk+-3.0`, so wx will not configure without it; and under GTK `guid.cpp` generates guids through libuuid's `uuid_generate`, which `core` links against. `ninja-build` is what the
`linux-debug` / `linux-release` presets generate for. Firebird and PostgreSQL need no `-dev` package: both drivers
carry their headers in the tree and load the client at run time. `-DOES_USE_ODBC=ON` needs `unixodbc-dev`.

**No system wxWidgets package is needed** — wxWidgets 3.3.4 is built from the in-tree submodule
by the CMake build (see below); a distro `libwxgtk` would be both unused and older.

For other distributions, install the equivalent packages.

---

## Cloning and Submodules

```bash
git clone https://github.com/open-enterprise-solutions/enterprise.git
cd enterprise

# Initialise the submodules: wxWidgets (src/3rdparty/wxWidgets, pinned to the v3.3.4 tag) and the other third-party trees
git submodule update --init --recursive
```

The `--recursive` flag is required because wxWidgets itself contains submodules.

**A CMake configure fetches what is missing.** wxWidgets, cpp-httplib, Mbed TLS, nlohmann/json, Asio, llhttp, LodePNG, lunasvg, zint, libharu, Expat and ICU are
each checked before use, and one that is not there is fetched with `git submodule update --init --recursive` for
that path (three attempts); only a tree with no git, or no network, stops with the command to run. A
checkout that fetched less than the tree needs - an older workflow, a partial clone - still builds.

**A third-party header is named by its library** — `src/3rdparty` is on every include path:
`<cpp-httplib/httplib.h>`, `<nlohmann/json.hpp>` (from its `single_include`, also on the path), Mbed TLS's
`<mbedtls/…>` and wx's `<wx/…>` from their own include folders. Mbed TLS is the core's: linked into core only
(`core/tls` declares it), and into the test binary for its reference TLS servers (cpp-httplib's); every other
module asks the core for a cipher, a random byte, TLS. The core's network (`core/net`) has two more — Asio
(`<asio.hpp>`, standalone, release `asio-1-39-0` — its headers in the submodule's own `include/` since 1.38, not
`asio/include/` — compiled once in `core/net/asio.cpp`; private to core — no header of
`core/net` includes it) and llhttp (`<llhttp.h>`, branch `release/v9.4.4`, which
carries the generated C sources; built as the static `llhttp` target, linked into core only). The core's pictures
(`core/graphics/picture.h`) have LodePNG (`<lodepng.h>`, one source, `LODEPNG_NO_COMPILE_DISK`; the static `lodepng`
target, `core/graphics/lodepng/lodepng.vcxproj` in the solution, linked into core only). SVG is the core's too:
lunasvg (`<lunasvg.h>`, with plutovg inside it, release `v3.5.0`, taken as released — nothing in it is changed, a
newer release is a new gitlink; built by its own CMake as the static `lunasvg` and `plutovg` targets, and under MSBuild
by `core/graphics/lunasvg/lunasvg.vcxproj`, which compiles every source file it has; read in
`core/graphics/picture.cpp` alone — `ibPicture::FromSvg`). Barcodes are zint's (`<zint.h>`, release `2.16.0`, taken as
released; built by its own CMake as the static `zint-static` target, its library alone, and under MSBuild by
`core/graphics/zint/zint.vcxproj`; read in `core/graphics/barcode.cpp` alone — `ibBarcode`). PDF is the core's the same way: libharu (`<hpdf.h>`,
release `v2.4.6`, taken as released; built by its own CMake as the static `hpdf` target — after wx, its zlib the
core's, no libpng — and under MSBuild by `core/pdf/libharu/libharu.vcxproj`, every `.c` it has plus the configuration
header its CMake would write; read in `core/pdf/pdfDocument.cpp` alone — `ibPdfDocument`). A language's rules are
the core's too: ICU (`src/3rdparty/icu`, release `79.1`, taken as released, shallow — its history is gigabytes) is
compiled static into core, its C interface read in `core/localization/` (`numberInWords.cpp`, `calendarName.cpp`,
`datePattern.cpp`, `firstWeekDay.cpp`, `language.cpp`, `locale.cpp`, `character.cpp`, `numberSeparator.cpp`,
`collation.cpp`, `timeZone.cpp`) and `core/regEx.cpp` alone, nothing of it exported. Its data lies in the tree,
`core/localization/icu/icudt79l.dat`, and is linked into core as one object (`icudata.obj`, or `icudata.S` on Linux
and macOS) written by ICU's `genccode`, never a file beside it. The file is ICU's data builder's, from the submodule's
sources with `core/localization/icu/icu-data-filter.json`, which leaves out what the core does not ask for (break
rules and dictionaries, converters, transliteration, character names). A new ICU release or a changed filter makes
it anew, in the same commit — the one step that needs Python 3: `cmake --build <dir> --target icudt-dat` builds `genrb`
and `icupkg` and replaces the file. Under MSBuild the projects are `core/localization/icu/` — `icu`, `icutu`,
`genccode` and `icudt`, the data.
Time zones are ICU's as well: the IANA rules its data carries, the same on every system — a server needs no
`tzdata` package, and the rules move with the ICU release.

XML is the core's as well: Expat (`<expat.h>`, tag `R_2_11_0`; the static `expat` target, its configuration
`core/xml/expat/expat_config.h`, `core/xml/expat/expat.vcxproj` in the solution, linked into core only), read and
written through `core/xml/xmlText.h`.

The desktop's code editor has Scintilla and Lexilla (`src/3rdparty/scintilla` 5.6.9, `src/3rdparty/lexilla` 5.5.5).
**Lexilla is a submodule** (its official repository, `ScintillaOrg/lexilla`, at the release tag `rel-5-5-5`);
**Scintilla is a release copy**: its own source is Mercurial, and GitHub has only unofficial mirrors. Built as the
static `scintilla` and `lexilla` targets (`deskgui/univ/stc/scintilla/scintilla.vcxproj`,
`deskgui/univ/stc/lexilla/lexilla.vcxproj` in the solution), linked into deskgui only, under its `ibStyledTextCtrl`.
Updating Lexilla is moving the submodule to the new release tag; updating Scintilla is replacing its folder with the
new release archive; then the control is regenerated: `py -3.9 gen_iface.py` in `deskgui/univ/stc`.

**nlohmann/json is the upstream repository, pinned to a release** (`src/3rdparty/nlohmann`). Updating it is
moving the pin:
`git -C src/3rdparty/nlohmann fetch --tags && git -C src/3rdparty/nlohmann checkout vX.Y.Z`, then commit
the new pointer.

**Take them all; the private one takes itself out.** `docs/private` is a **private** repository
(`enterprise-docs`) that nothing in the build reads, and a bare `--init --recursive` used to fail on
it for anyone outside the organisation, before a single file was compiled. It now carries
`update = none` in `.gitmodules`, which a fetch naming no path obeys, so the line above takes
every submodule this tree names and leaves that one alone. CI runs exactly the same line, which
is why nothing has to be added here when a submodule is. Members who want the documentation ask for
it by hand, and `--checkout` is what overrides the line:

```bash
git submodule update --init --checkout docs/private
```

To move the submodules to the commits this tree pins, after a `git pull` - `--init` because a pull can
bring a submodule that was not there before:

```bash
git submodule update --init --recursive
```

---

## Windows — MSBuild

### Visual Studio IDE

1. Open `enterprise.sln` in Visual Studio 2022.
2. Select the desired configuration from the toolbar. The solution exposes four
   pairs (the `x86` solution platform maps to the `Win32` project platform):
   - `Debug|x86` — 32-bit debug build
   - `Debug|x64` — 64-bit debug build
   - `Release|x86` — 32-bit release build
   - `Release|x64` — 64-bit release build
3. Press **Build > Build Solution** (`Ctrl+Shift+B`).

### Command Line (MSBuild)

Open a **Developer Command Prompt for VS** (not a regular cmd.exe):

```cmd
cd C:\path\to\enterprise

# 64-bit release
msbuild enterprise.sln /p:Configuration=Release /p:Platform=x64 /m /nologo

# 32-bit debug
msbuild enterprise.sln /p:Configuration=Debug /p:Platform=x86 /m /nologo
```

Use `/p:Platform=x86` or `/p:Platform=x64` (the solution does not expose a
`Win32` platform name). The `/m` flag enables parallel compilation; note that
`Common.props` sets `MultiProcessorCompilation=false` for `Debug` (incremental
linking) and true for `Release`, **but `backend.vcxproj` overrides it back to
true per-configuration** — so `/MP` is active in all four configurations for the
largest project. Add `/v:m` for minimal verbosity or `/v:d`
for detailed output.

Just My Code is off in every configuration (`<SupportJustMyCode>false</SupportJustMyCode>`,
`ConfigurationDefs.props`, 2026-11-14), as it is in the CMake tree: `/JMC` puts a call in every
function's prologue — 14.5 % of a Debug posting, 42 % of a loop of built-in calls. Visual Studio's
"Just My Code" stepping follows it.

### Build Output (Windows)

After a successful build (the `Platform` value `x86`/`x64` maps to the output
folder `Win32`/`Win64`):

```
bin\
  Win32\            (Platform=x86)
    Debug\      or  Release\
      core.dll
      backend.dll
      protocol.dll
      frmserver.dll
      deskgui.dll
      frmclient.dll
      fileserver.dll
      appworkspace.exe
      appstudio.exe
      apptesting.exe
      launcher.exe
      appserver.exe
      appcluster.exe
      appcluster-tray.exe
      appcluster-console.exe
      coderunner.exe
      webserver.exe
      plugins\simple-plugin.dll
  Win64\            (Platform=x64)
    ...
```

`core.dll` is the shared layer under `backend.dll` and `frmclient.dll` (no wx); every
project that links `backend.lib` also links `core.lib`.

**Resources (Windows).** Every program and library has a `<name>.rc` that names itself — description, file name,
`VFT_APP` or `VFT_DLL`, a program's icon — and includes `core/version.rc2`, the one version resource: company,
product, copyright, and the version, which is the platform's (`OES_VERSION_MAJOR/MINOR/RELEASE` in `core/build.h`).
Every program also merges `core/program.manifest` into the manifest
the linker makes: Windows 10 and later, long paths; `appserver` and `webserver` merge `core/server.manifest` as well: the
segment heap. The linker adds asInvoker, wx the common controls 6 (its
`defs.h`); per-monitor DPI awareness is not declared — wx's default. The vcxproj compiles them; CMake does not.
`webserver.exe` is the web server: the site and the client protocol for browsers. `protocol.dll`, `frmserver.dll`, `frmclient.dll`, `fileserver.dll`, `appworkspace.exe` and
`appstudio.exe` are the thin client and its server side ([thin-client.md](public/thin-client.md)). `simple-plugin.dll` is the plugin example; it builds into
`bin\<Platform>\<Configuration>\plugins\` — the directory the plugin manager scans at
startup.

> **Build ORDER is declared in the solution, and every project declares it** (fixed 2026-08-20).
> `simple-plugin` used to fail a parallel `msbuild /t:Rebuild /m` with
> `LNK1104: cannot open backend.lib` — it links `backend.lib` but was the one project with **no
> `ProjectSection(ProjectDependencies)`**, so nothing ordered it after `backend`. An incremental
> build hid it (the .lib was already there from last time), which is why it read for a while as "a
> known race, not a defect". If a new project links another's output, give it the dependency section
> its neighbours have.

> 🛑 **A new `virtual` in a class the two DLLs share needs a FULL rebuild** (paid for
> 2026-08-26). A virtual added **in the middle** of a class shifts every slot after it in the
> vtable; whoever was not recompiled keeps calling by the old index and lands in a different
> method. What that looks like is **not** a link error and not a message — it is an access
> violation whose frame is nonsense: `ebp` holding a code address rather than a stack one, a
> `kb` of repeating frames four bytes apart. Adding `ibDocument::GetSaveFilter()` after
> `SaveAs()` and building incrementally crashed the client in `InitDocument`.
>
> Two rules follow. **Rebuild the solution** (`/t:Rebuild`) after touching a virtual in
> `backend`/`frmserver`/`frmclient` public headers — MSBuild tracks header dependencies, but nothing checks
> that a stale `.dll` from an earlier run is still in `bin\`. And when the addition is optional,
> **put it at the END of the class**, where it only grows the table instead of renumbering it.

Firebird embedded libraries (`fbclient.dll`,
`ib_util.dll`, ICU) are expected alongside the executables — they ship in the
repo's prebuilt `_fb` payload and are copied next to the binaries.

### Build Configurations

`ConfigurationDefs.props` defines preprocessor macros per configuration
(keyed on `$(Configuration)` only — platform-independent):

| Configuration | Macros defined |
|---|---|
| `Debug` (any platform) | `DEBUG` |
| `Release` (any platform) | `NDEBUG` |
| `Mixed` / `Mixed_Dedicated` | `DEBUG`, `MIXED` |

Every configuration also gets `$(OesDriverDefines)` — `OES_USE_FIREBIRD;OES_USE_POSTGRESQL;OES_USE_ODBC`,
declared once at the top of the same file, so which drivers are compiled in is one statement rather
than six. ⚠ A project only receives it if its own `ItemDefinitionGroup` keeps the
`%(PreprocessorDefinitions)` token: without it MSBuild does not merge what the project inherits.
Three projects had dropped the token from their `Release` groups, and a Release build came out with
**not one** `OES_USE_*` macro defined — no Firebird, no PostgreSQL, no ODBC — which surfaced as a
file base that would not open and could not say why (`#ifndef OES_USE_FIREBIRD → return false` is a
bare `false`: no exception, no error chain, no code). Fixed 2026-08-15; keep the token.

The shared `Common.props` adds `USE_TBB_PARALLEL` and the CRT-workaround
macros to every TU, and a `CopyMsvcCRT` target that copies
`msvcp140.dll` / `vcruntime140*.dll` next to `Release` binaries.

---

## macOS — CMake

CMake cross-platform build is available. wxWidgets 3.3.4 is built from the in-tree submodule.

```bash
cd /path/to/enterprise

# Ensure the wxWidgets submodule is initialised
git submodule update --init --recursive

# Configure (Debug)
cmake -B build -DCMAKE_BUILD_TYPE=Debug

# Configure (Release)
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build — IMPORTANT: limit parallel jobs on 16GB RAM machines
cmake --build build --parallel 3

# For 32GB+ RAM, you can use more parallelism:
cmake --build build --parallel 6
```

> **Warning:** Using `--parallel` without a limit (all CPU cores) on machines with 16GB RAM will cause an OOM crash during wxWidgets compilation. Always limit to 3 jobs on 16GB.

### CMake Options

| Option | Default | Description |
|---|---|---|
| `OES_USE_FIREBIRD` | OFF | Enable Firebird database driver (fbclient loaded dynamically at runtime) |
| `OES_USE_POSTGRESQL` | OFF | Enable PostgreSQL database driver (libpq loaded dynamically at runtime) |
| `OES_USE_ODBC` | OFF | Enable ODBC database driver |
| `OES_FB_LOCALSERVER` | ON | Firebird out-of-process local server (Phase 6, leader-election); needs `firebird.exe` in `_fb/` at runtime |
| `OES_USE_TBB` | (undeclared) | Intel TBB parallelism (`USE_TBB_PARALLEL`); **not declared via `option()`** in the root `CMakeLists.txt` — only read by `backend/CMakeLists.txt`, so it never appears in `cmake-gui` / `ccmake`. Pass `-DOES_USE_TBB=ON` explicitly if you want it |
| `BUILD_TESTING` | OFF | Build the Google Test suite under `tests/` |
| `OES_SANITIZE` | (empty) | Sanitizers passed to `-fsanitize=`: `address`, `undefined`, `address,undefined`, `thread` (MSVC takes it as `/fsanitize=`, where only `address` applies, without a leak detector). CI builds `address,undefined` and `thread` (see [Continuous integration](#continuous-integration)). Under `thread` the fiber switch reports itself to ThreadSanitizer (`ibFiber::SwitchTo`), since TSan cannot see the assembly switch |

SQLite is always enabled (embedded sources, no option). `OES_USE_FIREBIRD`
and `OES_USE_POSTGRESQL` link their clients dynamically, so a system library
is not required to build — CMake locates one only opportunistically.

Example with PostgreSQL:
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DOES_USE_POSTGRESQL=ON
```

### Build Targets

The root `CMakeLists.txt` adds sixteen engine subdirectories, each with its own
`CMakeLists.txt`, in this order — `core` first, `backend` second:

| Target | Type |
|---|---|
| core | shared lib (`CORE_EXPORTS`; no wx — of its tree only `wxzlib` where the system has no zlib; plus libuuid / CoreFoundation for `guid.cpp`) |
| backend | shared lib (`BACKEND_EXPORTS`, links `core` PUBLIC) |
| protocol | shared lib (`PROTOCOL_EXPORTS`, links `core` PUBLIC — the journal is one per process) |
| frmserver | shared lib (`FRMSERVER_EXPORTS`) |
| fileserver | shared lib (`FILESERVER_EXPORTS`) |
| deskgui | shared lib (`DESKGUI_EXPORTS`, links `core`, Scintilla and Lexilla) — the desktop's user interface library |
| frmclient | shared lib (`FRMCLIENT_EXPORTS`, links `core` + `protocol` + `deskgui`) |
| appserver | executable (console) — the application server; `daemon` is kept as an alias target |
| appcluster | executable (console, or a service) — one or more servers per base of the folder; links `core` alone |
| appcluster-tray | executable (GUI) — the cluster's tray; links `core` alone |
| appcluster-console | executable (GUI) — the clusters' console: their bases added and taken away; links `core`, `deskgui`, `protocol` and wx, no `backend` |
| webserver | executable (console) — the web server |
| appworkspace | executable (GUI) — the workspace |
| appstudio | executable (GUI) — the studio |
| apptesting | executable (GUI) — the application testing: its scenarios run |
| launcher | executable (GUI) — links `core`, `deskgui`, `protocol` and wx; no `backend`, it holds no base |
| coderunner | executable (GUI) — links `backend`, `deskgui` and wx |
| simple-plugin | shared lib (plugin example) |

### macOS-specific Notes

- wxWidgets is built from the submodule via `add_subdirectory()` — no system wxWidgets needed
- Core, protocol, backend, frmserver and fileserver link no wx and have no wx include path — a wx type there is a
  compile error; every socket is the core's (`core/net`)
- Firebird embedded is not available via Homebrew: `.github/firebird-kit-macos.sh` makes the kit (`./fbkit`), to be
  put as `_fb/` in the program folder
- App bundles (`appstudio.app`, `appworkspace.app`, `launcher.app`) are created automatically
  by CMake, and this path is **exercised, not merely declared**: the desktop front's bundles were
  built on a real Mac, with the icon placed into `Resources` and `Info.plist` filled in
  (`CFBundleIdentifier`, `CFBundleExecutable`, icon name). Treat the `if(APPLE)` branches in the
  appstudio / appworkspace / launcher CMake files as working code, not scaffolding
- **Inside a bundle, the program folder is the one that holds the `.app`** (`core/fileSystem.h`).
  A program running from `X.app/Contents/MacOS/` looks beside the bundle for everything a Windows
  or Linux build keeps beside its executable: `backend.conf`, `lang/`, `help/`, `plugins/`, `_fb/`,
  `web/`, the application server's default `server/`, `libfileserver.dylib`, and the other
  programs (as `<name>.app` or flat; `ibExecutablePath(name)` finds one). A binary outside a bundle uses its own folder
- **A program running from a bundle writes its logs under `~/Library/Logs/OES`**: `journal/`,
  `crashdumps/` and `oes-debug.log`. The folder beside an installed `.app` is usually
  `/Applications`, which a normal user cannot write. A binary outside a bundle — and every
  Windows or Linux program — keeps them in the program folder

---

## Linux — CMake

```bash
cd /path/to/enterprise

git submodule update --init --recursive

# Configure
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build (limit parallelism based on available RAM)
cmake --build build --parallel 3    # 16GB RAM
cmake --build build --parallel 6    # 32GB+ RAM
```

wxWidgets 3.3.4 is built from the in-tree submodule automatically. No system wxWidgets required.

The same CMake options and build targets apply as described in the [macOS section](#macos--cmake).

---

## wxWidgets Submodule Details

wxWidgets 3.3.4 lives as a git submodule at `src/3rdparty/wxWidgets`, pinned
to the `v3.3.4` release tag (3.3 releases are cut from wxWidgets `master`, so
there is no branch to track). A bump checks out the new tag and runs
`git submodule update --init --recursive` inside it: wx's own third-party
libraries move with it.

```
.gitmodules entry:
  path   = src/3rdparty/wxWidgets
  url    = https://github.com/wxWidgets/wxWidgets.git
```

- **Windows (MSBuild):** the solution links the **pre-built** wxWidgets
  binaries under `$(oes3rdParty)wxWidgets\lib\vc_dll` (x86) /
  `…\lib\vc_x64_dll` (x64), plus the `mswu` includes
  (`oes3rdParty` = `$(SolutionDir)src\3rdparty\`).
  The libraries are `wxmsw33u*` / `wxbase33u*` (release) and `wxmsw33ud*`
  (debug). The submodule source is not compiled by the MSBuild build. The
  DLLs carry the full version in their names (`wxbase334ud_vc_custom.dll`),
  so after a bump the new ones are copied next to the executables in
  `bin\<Platform>\<Configuration>\`.
  Build those binaries as C++20, like the engine: copy
  `build\msw\cxx20.props` to `build\msw\wx_local.props` (wx ignores it in git
  and every wx project imports it), then build `build\msw\wx_vc17.sln`.
- **macOS / Linux (CMake):** wxWidgets is built from the submodule via
  `add_subdirectory()` as **shared** libraries (`wxBUILD_SHARED=ON`,
  monolithic OFF; tests/samples/demos disabled), with the engine's C++
  standard (`wxBUILD_CXX_STANDARD` = `CMAKE_CXX_STANDARD`). No system
  wxWidgets is needed, and no separate `configure` step is required.

---

## Database Setup

### Firebird (Primary)

Firebird Embedded is the default engine, version 5: an older one is refused as the base opens. The engine is a kit in
`_fb/` in the program folder, and the driver loads the client from there first.

- **Windows:** nothing to install. The embedded payload is vendored in-repo under `src/engine/backend/databaseLayer/firebird/engine/dll/` (`fbclient_x86.dll` / `fbclient_x64.dll`, `ib_util_*.dll`, ICU, `firebird.msg`, `firebird.conf`) and the `backend` project copies it to `bin\<Platform>\<Configuration>\_fb\` on build.
- **Linux/macOS:** the packages carry the kit. For a build of your own, run `.github/firebird-kit-linux.sh` or `.github/firebird-kit-macos.sh` from the repository root (the official Firebird 5, pinned, with the ICU the bases need) and put the `fbkit` folder it makes beside the programs as `_fb`. No distribution ships version 5.

A new file base is made by the studio: `appstudio --file=<empty folder>`, or a base added in the launcher as **File (local database)** and opened with **Studio (GUI)**. No server process is needed.

### PostgreSQL (Optional)

To keep a base in PostgreSQL, start a PostgreSQL server and an application cluster (`appcluster`), and add the base in the cluster's console, `appcluster-console`: it makes the database when there is none ([application-cluster.md](public/application-cluster.md)). Studio and Workspace open it by its address, `oes://server/<base>`; no client connects to the DBMS. The `libpq` client library is loaded at run time: the Windows build carries it, Linux and macOS take the system's.

### SQLite, ODBC

These drivers are compiled in but are intended for secondary/plugin use. No additional setup is required for SQLite (statically linked), which serves tests and logging rather than production. ODBC requires a configured DSN, and is the base an MSSQL layer derives from.

---

## Build Output

Paths use the `oesPlatform` macro (`Win32` for `x86`, `Win64` for `x64`):

| Directory | Contents |
|---|---|
| `bin\Win32\Debug\` (etc.) | DLLs and EXEs (Windows) |
| `lib\Win32\Debug\` (etc.) | Import / static libraries |
| `intermediate\Win32\Debug\<ProjectName>\` | Object files and PCH |

---

## Continuous integration

`.github/workflows/ci.yml` (added 2026-08-02) runs on pushes to `develop` / `master`, on PRs into
`develop`, and on demand (`workflow_dispatch`). Ten jobs:

| Job | Runner | What it proves |
|---|---|---|
| **Review rules** | ubuntu-22.04 | The change keeps the rules a script can check: `.github/lint.sh` over the commits between the base and the head, before any build ([development.md](development.md)). |
| **Tests (browser client)** | ubuntu-22.04 | The browser client's own modules (`src/engine/webserver/www`) in a real browser (Chromium through Playwright), the server a fake in the page (`tests/web`). Nothing to build, so a change to the page is heard within a minute. |
| **Tests (Linux, Debug)** | ubuntu-22.04 | The backend suite (`oes_tests`) passes. The primary signal. |
| **Build (Windows, x64 Debug)** | windows-2022 | The shipping platform still compiles under MSVC, and the suite passes there too. |
| **Dialect (PostgreSQL, Debug)** | ubuntu-22.04 | A second DBMS actually executes, against a `postgres:16` service container. The connection arrives through the environment and the target skips itself when `OES_PG_USER` is unset — which is what lets the same binary be a no-op on a developer machine. |
| **Firebird (Linux, Debug)** | ubuntu-22.04 | Firebird actually executes. The pinned Firebird 5 kit (`.github/firebird-kit-linux.sh`, the one the nightly package ships) is laid out as `_fb/` beside `oes_tests`, and the `Firebird*` tests run through the embedded engine — no server. The tests skip where no client loads; here a skip FAILS the job, since a kit that stopped loading would otherwise leave it green. Added 2026-09-22. |
| **Tests (Linux, ASan + UBSan)** | ubuntu-22.04 | The suite of *Tests (Linux, Debug)* built with `-DOES_SANITIZE=address,undefined`: no use after free, no overflow, no undefined behaviour, and — LeakSanitizer rides in with ASan on Linux — no leak at exit. Leak detection is off while BUILDING, because `gtest_discover_tests` runs each binary then. **Not blocking yet** (`continue-on-error`): the first runs are a harvest; the job becomes blocking once it is fixed. Added 2026-09-22. |
| **Tests (Linux, TSan)** | ubuntu-24.04 | No data race in the code a fiber can race. `oes_tests` built with `-DOES_SANITIZE=thread` and run on the suites that park a fiber, share a session, pool a connection, take a lock or run the job manager (`WorkerPool*`, `Fiber*`, `SessionHolder`, `SessionDbLayer`, `ConnectionPool`, `SocketLockFix`, `JobManager`, `JobSchedule`) — not the whole backend. The fiber switch is assembly TSan cannot see, so `ibFiber` tells it which fiber runs (`__tsan_switch_to_fiber`). **Blocking**: a race in our code fails the job; `.github/tsan-suppressions.txt` takes third-party code only, each line with its reason. GCC 13, hence the newer runner: GCC 11's libtsan reports a double lock of a destroyed mutex when a fiber locks a mutex on the calling thread's stack, and GCC 13 does not. Added 2026-10-10. |
| **Tests (macOS 15, arm64, Debug)** | macos-15 | The third toolchain, and a different CPU with it: AArch64 (unsigned `char`, a weaker memory model, its own alignment), Apple libc++ rather than libstdc++, and wx against Cocoa instead of GTK — including the `APPLE` branch of `guid.cpp` (CFUUID) that nothing else compiles. Added 2026-08-03; on macos-15 since 2026-11-06, when GitHub retired macos-14. |
| **Benchmarks (Linux, Release) — record only** | ubuntu-22.04 | The only job that builds Release. It runs on `develop` and `master` (and on demand), never on a PR, and **gates nothing** — `|| true`, no threshold: a benchmark that fails CI on a shared runner becomes a flaky test nobody trusts. A performance figure is worth what it is worth next to the commit it belongs to, so develop pays the ~16 minutes of building wx from scratch. |

The three general jobs (Linux, Windows, macOS) each also run a **Build the applications** step.
Until 2026-08-03 CI built only test targets, so the programs were never compiled by it at all — a
break in an executable's own sources reached a developer before it reached the pipeline. The step is
cheap: the libraries are already built by the steps above it. On Linux (under Xvfb) and on macOS the
job then starts `coderunner`, `launcher`, `appstudio` and `appworkspace`, the last two on a file base
over the Firebird kit, takes a picture of each screen (the `look-*` artifact, 14 days) and asks each
to stop; one that fell leaves its stack in the log.

A job whose tests failed names them on the check's own page, each with what it expected (`.github/name-failures.sh`): the log, which
asks for a login, is for what that does not say.

State on 2026-08-03, the day the matrix first agreed (job logs): **all four jobs green.** Linux
**919/919** (96.6 s, job ~33 min), Windows **919/919** (132 s, ~37 min), macOS arm64 **919/919**
(163 s, ~22 min — the fastest of the three), GUI **26/26** under Xvfb. Every platform links every
application.

State on 2026-08-07: the suite has grown to **1166** and the GUI job to **38**, and the three
general jobs still report the same number as each other — which is the property being watched;
919 was never the property. That run was **red on all three at once** (1157/1166): nine
`JobManager` cases, one cause in the engine rather than in any toolchain, fixed the same day
(ROADMAP § 1b). The GUI job did not exit — [portability.md § 4](portability.md); the job went with
the desktop front on 2026-10-27. On 2026-12-22 `tests/` holds about 3 900 `TEST` cases.

Three toolchains, three standard libraries, two CPU architectures, one identical test count.
The six defects the macOS toolchain surfaced on its first runs — and what the warning noise was
hiding — are in [portability.md § 3](portability.md).

**The macOS job is not a first compile.** A colleague has been building the tree on a Mac locally
— which is why [portability.md § 3](portability.md) listed macOS as "not in CI" rather than as
unbuilt — and the `APPLE` branches in the launcher / appworkspace / appstudio CMake files
are worked out, not placeholders. What the job adds is not the first build but the *standing* one:
the platform stops depending on a single machine and on someone remembering to try it before a
release. Anything it does surface belongs in [portability.md](portability.md) as a rule.

Five notes on why it is shaped this way — each one paid for by a wasted round:

- **Everything goes through the CMake presets, including Windows.** `enterprise.sln` carries 28
  C++ projects and none is wxWidgets, so MSBuild cannot bootstrap a clean runner — it expects wx
  libraries to exist already. The preset path builds wx from the submodule. So CI never builds
  `enterprise.sln`: a step only the solution runs — `backend.vcxproj`'s own
  `EngineFingerprint` task, say — is checked by a local build alone.
- **No build-directory cache.** Caching `build/` keyed on the submodule commit looks obvious and
  is wrong with Ninja: `actions/cache` restores files with the *current* timestamp, so every
  restored object looks newer than its source and the build skips work it needed to do. The
  Windows job spent a round failing to link symbols the committed code no longer referenced,
  because it was linking a stale object file. A compiler cache (ccache / sccache, keyed on
  content) is the right optimisation; a timestamp-keyed one lies.
- **The jobs build the driver set the release ships** (Firebird + PostgreSQL on). Neither needs a
  system client to *compile* — both carry in-tree headers and load their client at runtime — so
  enabling them costs no dependency and stops CI from testing a configuration nobody builds.
  ODBC stays off because nothing
  exercises it.
- **Build every test target, not just `oes_tests`.** `ctest` registers them all, so
  building one reports the rest as `<name>_NOT_BUILT` failures.
- **A failing `bin/…tests.exe` step is often the LISTING, not a test.** `gtest_discover_tests`
  runs each freshly linked executable to enumerate its cases, and CMake allows it 5 seconds by
  default; overrun that and the *build* fails with empty output and `Process terminated due to
  timeout`. It happened on 2026-08-26 to `oes_string_tests`, which links nothing of ours beyond
  wxBase. The budget is for the machine rather than the program — the same listing takes 0.02 s
  locally, and 0.09–0.37 s for the backend-linking suite — so `tests/CMakeLists.txt` registers
  every suite through one `oes_discover_tests()` wrapper carrying `DISCOVERY_TIMEOUT 120`. Add a
  new suite through that wrapper, not through `gtest_discover_tests` directly.
- **The solution compiles no tests.** `enterprise.sln` carries the shipping projects and nothing
  from `tests/` — the test tree is reached through CMake only. So a rename or a header move that a
  local `Debug|x86` build accepts can still leave test sources naming a file that no longer exists,
  and CI is what says so. Three did, on 2026-08-20
  ([portability.md § 1.10](portability.md)).

On a crash, the Linux job runs the two smallest failing tests under `gdb` and prints a backtrace:
`ctest` reports only the signal, and a 40-minute round trip is too expensive to spend on a guess.

### Nightly release (added 2026-09-17)

`.github/workflows/nightly.yml` builds **Release on the three platforms every night at 23:00 UTC**
(02:00 in Kyiv in summer) — only when `develop` moved since the last nightly — and publishes them as
one pre-release under the tag `nightly`, replaced each time. Users take it from one stable address,
`https://github.com/open-enterprise-solutions/enterprise/releases/tag/nightly`, or the files directly
under `…/releases/download/nightly/`:

| File | Built on | What the user needs |
|---|---|---|
| `oes-nightly-windows-x64.zip` | windows-2022, `windows-x64-release` | Nothing: Firebird (`_fb/`), the PostgreSQL client, the MSVC runtime and the translations are inside. |
| `oes-nightly-linux-x64.tar.gz` | ubuntu-22.04, `linux-release` | Ubuntu 22.04 / Debian 12 or newer, GTK 3; `libpq` for a server base. Firebird 5 is inside. |
| `oes-nightly-macos-arm64.dmg` | macos-15, `macos-release` | Apple Silicon, macOS 14 or later (`CMAKE_OSX_DEPLOYMENT_TARGET` in the preset: unset, the programs would ask for the runner's own macOS). Firebird 5 is inside. Signed ad hoc only, so every file arrives quarantined: once, after dragging the folder to Applications, `find /Applications/OES -exec xattr -d com.apple.quarantine {} \; 2>/dev/null`. Right-click → Open is not enough — it lets one app through while the launcher starts the others — and macOS 15 no longer offers it. |

**Firebird 5 on Linux and macOS comes from the official release, pinned in the workflow** (5.0.4, the
URLs hard-coded): no distribution ships version 5 (Ubuntu 22.04 and Debian 12 have 3, which cannot open
these bases), so the job downloads it before packing and lays it out in `_fb/` as Firebird's own tree —
the Linux tarball's `opt/firebird`, the macOS package's `Firebird.framework/Resources` (unpacked with
`pkgutil --expand-full`, nothing installed). Left out as in the Windows kit: the profiler, trace and UDR
plugins; `firebird.conf` is the Windows kit's own (SuperClassic). Linux adds the one library the kit
takes from the system and Ubuntu does not install by default, `libtommath.so.1`, from the runner's
package. Both carry **ICU 63.1**, the ICU the Windows kit carries: a base registers its strings' Unicode
order under the ICU that made it and Firebird refuses that order under another, so every kit carries the
one Firebird asks for first (63.1), never the system's and never the 71.1 Firebird's macOS build brings —
on Linux Debian 10's `libicu63`, pinned by its hash; on macOS ICU's released source, pinned by its hash and
built by the kit script, since nobody releases 63.1 for arm64. The
kit's libraries find each other on their own — `$ORIGIN/../lib` on Linux, `@rpath/lib/…`
answered by the programs' rpath to `_fb` on macOS — and the engine loads `_fb/lib/libfbclient` by its
full path (`firebirdInterface.cpp`; a POSIX loader has no `SetDllDirectory`, so a bare name found the
system's alone), with `_fb` looked for in the program folder — beside the executable, or beside the
`.app` for a program inside a bundle (`firebirdBootstrap.cpp`, `core/fileSystem.h`).
Each packing script then **creates a UTF8 base embedded, with a case-insensitive Unicode collation, and
reads a row back** — Firebird's own `isql` put into the kit for that minute — because resolved libraries
are not a working engine: the engine plugin, the character sets and ICU are loaded at run time. And the
example bases are asked a comparison in that collation through the same kit (`read-bases.sh`, from
`package-bases.sh` on Linux and `package-macos.sh`): a base made on another system whose ICU the kit
lacks is refused there, not on the demo server or a Mac. A base too big for git is kept as its unload
(`database.osv`, the studio's Administration → Save): `package-bases.sh` makes its `sys.fdb` with the package's own
studio, `appstudio --file=<folder> --load-database=<unload>` under `xvfb-run`, so it is made under the kit it ships
with; `package-macos.sh` finds no `sys.fdb` in it and asks it nothing.

It is a separate workflow from `ci.yml`: no tests (CI runs them on every push), Release built from
scratch, only the programs' own targets (`appworkspace fileserver appstudio launcher coderunner appserver
appcluster appcluster-tray appcluster-console webserver simple-plugin`; fileserver is named because the thin client
loads it and nothing links it).
The release is published only when **all three** packed, so it never offers one platform from tonight
beside another from last week. Each packing script under `.github/nightly/` **refuses** a tree that
would not start — a missing piece, or a library that does not resolve from the unpacked folder — and
the job fails instead of publishing it.

What had to change for a CMake tree to be the same as the Visual Studio one, found while doing it:

- **The database clients** — `backend.vcxproj` copies the Firebird kit into `_fb/` (renaming the `_x64`
  files, leaving out `default_profiler`, `fbtrace`, `udr_engine`) and libpq with OpenSSL beside the
  binaries; CMake copied nothing, so a CMake-built Windows tree opened no file base at all. The backend's
  post-build step now copies the same files under the same names. ⚠ OpenSSL keeps its `-x64` names on
  x64 — that is what the x64 libpq imports — and only x86 renames the pair.
- **The stack** — `Common.props` reserves 8 MB (`/STACK:8388608`, measured: 1 MB killed the process at a
  script depth of 75); the root `CMakeLists.txt` now says the same for MSVC.
- **`backend.conf`** is copied beside the binaries, as the vcxproj does.
- **`plugins/`** — the plugin's plain output directory lost to the root's per-configuration one and it
  landed beside the executables, where the plugin manager never looks.
- **Found and left for later:** the Windows `.rc` files (icon, version resource) are compiled by the
  vcxproj only; a CMake-built `.exe` has no icon.

**The packages are made to run from wherever they are unpacked.** A build-tree binary carries the
absolute build directory as its library path: the Linux script rewrites every ELF file to `$ORIGIN`
(RUNPATH is not inherited, so the wx libraries get it too), the macOS script rewrites every Mach-O to
`@executable_path/../../..` (bundles), `@executable_path` (flat programs), `@loader_path` (dylibs) and
re-signs it ad hoc, since arm64 refuses a binary whose signature an edit broke. The macOS image holds one
`OES` folder to be moved as a whole: the applications stand beside their libraries and find each other
as siblings.

⚠ **A schedule runs from the default branch.** GitHub reads `on: schedule` (and offers *Run workflow*)
only from the workflow file on `master`; what it builds is `develop`. The workflow also runs only in
`open-enterprise-solutions/enterprise`, not in a fork the tree is pushed to.

---

## Common Issues and Solutions

### wxWidgets headers not found

**Symptom:** `fatal error: wx/wx.h: No such file or directory`

**Fix:** Run `git submodule update --init --recursive`. On Windows, verify the wxWidgets pre-built binaries are in `src\3rdparty\wxWidgets\`.

### Firebird embedded not found at runtime

**Symptom:** `Could not find Firebird client library` dialog on startup.

**Fix:** Put the Firebird 5 kit into `_fb/` in the program folder. On Windows building `backend` copies it there; on Linux and macOS the kit scripts make it ([Firebird](#firebird-primary)).

### MSVC C++20 features not available

**Symptom:** Compilation errors about `std::execution` or structured bindings.

**Fix:** Ensure the **MSVC v143** toolset is selected (the projects set
`<PlatformToolset>v143</PlatformToolset>`). Go to **Project Properties >
General > Platform Toolset** and install the VS 2022 C++ toolset if missing.

### Linker error: unresolved external symbol in `backend.dll`

**Symptom:** `LNK2001` errors when building frmserver, fileserver or executables.

**Fix:** Build `backend` first. In the solution, right-click the failing project, select **Project Dependencies**, and ensure `backend` is checked.

### `cmake` not found while MSBuild builds `backend`

**Symptom:** `backend` stops before compiling anything: `MSB3073: The command "cmake -D OES_COMPILER_DIR=…" exited with code 9009`.

**Fix:** Pull: the project no longer calls cmake (2026-10-10). The `EngineFingerprint` target computes the hash
in MSBuild and writes `engineFingerprintBuild.h`, which the bytecode cache includes.

### CMake cannot find wxWidgets

**Symptom:** `Could not find wxWidgets`

**Fix:** Run `git submodule update --init --recursive`. The CMake build uses the in-tree submodule automatically.

### Out of memory during build (macOS/Linux)

**Symptom:** System freezes, "Your system has run out of application memory" dialog, or OOM killer terminates compiler.

**Fix:** Limit parallel build jobs. On 16GB RAM use `--parallel 3`, on 8GB use `--parallel 2`. Close heavy applications (browsers, IDEs) before building.

### wxWidgets submodule corrupted after OOM

**Symptom:** `fatal: Unable to find current revision in submodule path 'src/3rdparty/wxWidgets'`

**Fix:**
```bash
rm -rf src/3rdparty/wxWidgets
git submodule update --init --recursive
```

### Build of another OES process is running

**Symptom:** `LNK1168: cannot open <name>.exe for writing` during link.

**Fix:** Close any running OES processes (`appworkspace.exe`, `appstudio.exe`,
`launcher.exe`, `appserver.exe`) before linking — they hold the output file open.
