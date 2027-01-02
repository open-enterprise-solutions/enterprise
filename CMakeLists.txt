# =============================================================================
# OES Enterprise — Root CMake Build System
# =============================================================================
#
# Cross-platform build for the Open Enterprise Solutions platform.
# Windows also supports the MSBuild solution (enterprise.sln).
#
# Quick start:
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build --parallel
#
# Optional database drivers (all OFF by default except SQLite which is embedded):
#   -DOES_USE_FIREBIRD=ON
#   -DOES_USE_POSTGRESQL=ON
#   -DOES_USE_ODBC=ON
#
# =============================================================================

cmake_minimum_required(VERSION 3.20)

project(enterprise
    VERSION 1.0
    DESCRIPTION "Open Enterprise Solutions — cross-platform low-code enterprise application platform"
    LANGUAGES CXX C
)

# ---------------------------------------------------------------------------
# C++ standard
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# No C++20 modules here — and without this every source is scanned for them first.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    set(CMAKE_OBJCXX_EXTENSIONS OFF)
endif()

# ---------------------------------------------------------------------------
# Export compile_commands.json for IDE / clangd support
# ---------------------------------------------------------------------------

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Output directories — mirrors the MSBuild layout from Common.props
# ---------------------------------------------------------------------------

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# Per-config output directories (multi-config generators like Xcode, VS)
foreach(CONFIG_TYPE IN ITEMS Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER "${CONFIG_TYPE}" CONFIG_UPPER)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/bin/${CONFIG_TYPE}")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/bin/${CONFIG_TYPE}")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/lib/${CONFIG_TYPE}")
endforeach()

# ---------------------------------------------------------------------------
# Options — optional database drivers
# ---------------------------------------------------------------------------

option(BUILD_TESTING       "Build unit tests (Google Test)"     OFF)

option(OES_USE_FIREBIRD    "Enable Firebird database driver"    OFF)
option(OES_USE_POSTGRESQL  "Enable PostgreSQL database driver"  OFF)
option(OES_USE_ODBC        "Enable ODBC database driver"        OFF)

# Phase-6 local FB server — required for shared-file (leader-election)
# deployments so the leader process can expose a TCP listener that
# followers connect to. ON by default since leader-mode is the primary
# multi-user story for the FB driver. The `firebird.exe` binary is not
# vendored in the repo (~5 MB, version-specific); operator drops FB 5's
# `bin/firebird.exe` into `src/engine/backend/databaseLayer/firebird/
# engine/dll/` and it gets copied into `_fb/` at build time. Build still
# works without the binary, but leader-mode will degrade to embedded-
# only single-user. Turn OFF to exclude the spawn code entirely (saves
# ~20 KB, drops winsock dependency in the TU).
option(OES_FB_LOCALSERVER  "Enable Firebird out-of-process local server (Phase 6)" ON)

# SQLite is always available (embedded sources in the project).

# ---------------------------------------------------------------------------
# Link-time code generation (Release)
# ---------------------------------------------------------------------------
#
# The interpreter's hot loop crosses translation units on nearly every opcode:
# ibProcUnit::Execute (procUnit.cpp) calls ibNumber::Compare / operator+= /
# operator*= (fnumber.cpp) for the arithmetic and ibByteCode::Find* /
# ibValue::Find* for name resolution. Their fast paths are a handful of
# instructions each — ibNumber::Compare's is TryImmInts plus one int64
# three-way compare — but without whole-program view the compiler cannot see
# any of those bodies, so every one costs a real call plus the register spill
# a call forces.
#
# Measured 2026-08-08, Release x64 MSVC 19.42, min-of-4, quiet machine
# (tests/bench_runtime.cpp). Ranges did not overlap on any of these four:
#   arith loop      116.2 -> 95.0 ns   (-18%)
#   method resolve  297.8 -> 251.1 ns  (-16%)
#   LINQ            1029  -> 936 ns    (-9%)
#   recursion       364.1 -> 345.2 ns  (-5%)
# host->script and string concat landed inside their own run-to-run spread and
# are NOT claimed. Full oes_tests suite stayed green (1102 passed / 0 failed),
# which is the check that matters here: LTCG reorders and inlines across the
# module boundary, so the destruction order of ibApplicationData, the inline
# registry variables and the pointer-to-member in ibMemberTable are all
# exercised under it.
#
# ON for MSVC only, because that is where the numbers above were taken. GCC and
# Clang would use -flto, which is a different implementation with a different
# link-time cost, and the CI budget for the Linux / macOS jobs has not been
# measured against it — turn the option on there once it has been.
if(MSVC)
    option(OES_ENABLE_LTO "Link-time code generation for Release builds" ON)
else()
    option(OES_ENABLE_LTO "Link-time code generation for Release builds" OFF)
endif()

if(OES_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT OES_IPO_SUPPORTED OUTPUT OES_IPO_MESSAGE)
    if(OES_IPO_SUPPORTED)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
        message(STATUS "LTO/LTCG ............ ON (Release)")
    else()
        message(STATUS "LTO/LTCG ............ unsupported: ${OES_IPO_MESSAGE}")
    endif()
endif()

# ---------------------------------------------------------------------------
# How deep a script may recurse — 8 MB of stack, as Common.props gives the Visual Studio build
# (<StackReserveSize>, where the measurement is written down: the default 1 MB killed the process at
# Depth(75), silently, long before the engine's own recursion guard at 200 could speak). The linker
# decides it, so it is said here for every executable; a CMake-built Windows tree used to run on 1 MB.
# Linux and macOS give the main thread 8 MB already. The second number is what a thread has committed
# ahead: ibFiber::kStackCommit (core/fiber/fiber.h) says why; change them together.
# ---------------------------------------------------------------------------
if(MSVC)
    string(APPEND CMAKE_EXE_LINKER_FLAGS " /STACK:8388608,262144")
endif()

# ---------------------------------------------------------------------------
# The sources are UTF-8, and /utf-8 tells MSVC so — for every target below, another tree's too, as Common.props
# tells the Visual Studio build. Without it a file with no BOM is read in the machine's ANSI code page:
# ibT("При") became u"РџСЂРё" (2026-10-29), webserver's "oess://…" said "oess://вЂ¦", and a narrow literal held
# what that page made of it, so one source gave two machines different bytes. GCC and Clang read UTF-8 already.
# ---------------------------------------------------------------------------
if(MSVC)
    add_compile_options(/utf-8)
endif()

# ---------------------------------------------------------------------------
# Sanitizers
# ---------------------------------------------------------------------------
#
# The leak hunt on Windows leans on the MSVC debug CRT: an exit dump of every
# surviving block, plus the opt-in tracker in core/diagnostics/leakTracker
# that names who allocated them. Neither exists here, and neither is worth
# reimplementing — LeakSanitizer already reports leaks with full stacks, and it
# rides in with AddressSanitizer.
#
#     cmake -B build -DCMAKE_BUILD_TYPE=Debug -DOES_SANITIZE=address
#
# The procedure is the same on every platform (see
# docs/private/engineering-playbook/25-memory-leaks.md); only the instrument differs.
# Accepts anything the toolchain does: address, undefined, thread,
# address,undefined. OFF by default — ASan roughly doubles memory and costs
# ~2x runtime, which is not what an ordinary debug build should pay.
set(OES_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. address or address,undefined")

if(OES_SANITIZE)
    if(MSVC)
        # MSVC ships ASan but not LSan — /fsanitize=address finds overflows and
        # use-after-free, never leaks. Leaks on Windows are the debug CRT's job,
        # so say so rather than let the flag imply cover it does not give.
        message(WARNING
            "OES_SANITIZE on MSVC: /fsanitize=address has no leak detector. "
            "Use a Debug build and the CRT dump (docs/private/engineering-playbook/25-memory-leaks.md).")
        add_compile_options(/fsanitize=${OES_SANITIZE})
    else()
        add_compile_options(-fsanitize=${OES_SANITIZE} -fno-omit-frame-pointer -g)
        add_link_options(-fsanitize=${OES_SANITIZE})
    endif()
endif()

# ---------------------------------------------------------------------------
# Convenience paths
# ---------------------------------------------------------------------------

set(OES_SRC_DIR      "${CMAKE_SOURCE_DIR}/src")
set(OES_ENGINE_DIR   "${OES_SRC_DIR}/engine")
set(OES_3RDPARTY_DIR "${OES_SRC_DIR}/3rdparty")

# ⭐ A SUBMODULE THE BUILD NEEDS IS FETCHED BY THE BUILD. `oes_require_submodule(<dir under 3rdparty> <a file in
# it>)` is asked for every one of them - cpp-httplib here, Mbed TLS and wxWidgets where they are added - and a
# missing one is fetched on the spot, with everything under it, before anything reads it.
#
# 🛑 IT USED TO STOP AND SAY WHAT TO RUN, and a build whose checkout fetched less than the tree now needs
# stopped there with it: the nightly is started from the workflow file of the default branch, which still
# fetched wxWidgets alone, so the night after the HTTP stack came in ended at configure on every platform -
# "cpp-httplib submodule not found" (2026-09-26). The tree knows what it needs; the checkout does not.
#
# Tried again with a longer wait, as .github/fetch-submodules.sh does: GitHub answers a clone with 503 now and
# then. Only a tree that cannot be fetched at all - no git, not a checkout, no network - still stops here,
# saying where the submodule was looked for.
function(oes_require_submodule name marker)
    set(dir "${OES_3RDPARTY_DIR}/${name}")
    if(EXISTS "${dir}/${marker}")
        return()
    endif()
    find_package(Git QUIET)
    if(GIT_FOUND AND EXISTS "${CMAKE_SOURCE_DIR}/.git")
        foreach(attempt 1 2 3)
            message(STATUS "Fetching the ${name} submodule (attempt ${attempt} of 3)")
            execute_process(
                COMMAND "${GIT_EXECUTABLE}" submodule update --init --recursive -- "src/3rdparty/${name}"
                WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
                RESULT_VARIABLE fetched)
            if(fetched EQUAL 0 AND EXISTS "${dir}/${marker}")
                return()
            endif()
            if(attempt LESS 3)
                math(EXPR wait "${attempt} * 30")
                execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep "${wait}")
            endif()
        endforeach()
    endif()
    message(FATAL_ERROR
        "${name} submodule not found at ${dir}, and it could not be fetched.\n"
        "Run: git submodule update --init --recursive"
    )
endfunction()

# Said here rather than three hundred lines later, as a header that cannot be opened.
oes_require_submodule(cpp-httplib httplib.h)
oes_require_submodule(nlohmann single_include/nlohmann/json.hpp)

# ---------------------------------------------------------------------------
# Platform detection and global compile definitions
# ---------------------------------------------------------------------------

# Common to all platforms
add_compile_definitions(_UNICODE UNICODE)

# cpp-httplib, for every translation unit that includes it (the tests' reference servers and clients): its
# inline functions read these, and two units compiled under two values of one macro are
# one definition too many - so the whole build says it once. ConfigurationDefs.props says the same for the
# solution.
#   EXPECT_100_THRESHOLD=0 - the client does not add `Expect: 100-continue` to a body of 1 KB or more by
#   itself: a server that does not speak it answers a second late or not at all.
#   SEND_FLAGS=MSG_NOSIGNAL - off Windows a write to a peer that hung up raises SIGPIPE, whose default
#   ends the process; the flag keeps it an error the caller sees.
add_compile_definitions(CPPHTTPLIB_EXPECT_100_THRESHOLD=0)
if(NOT WIN32 AND NOT APPLE)
    add_compile_definitions(CPPHTTPLIB_SEND_FLAGS=MSG_NOSIGNAL)
endif()

# MBED TLS - THE CORE'S (core/tls): a submodule built here - nothing installed, nothing from the system (the tree
# holds OpenSSL only as a run-time client of PostgreSQL, without headers). Its tests and programs stay out; the
# generated files are in the tag, so no Python is needed. Linked by the core alone, PRIVATE: a cipher, a random
# byte, TLS are asked of the core (core/crypto, core/net). The one other user is the test binary, whose
# reference TLS servers are cpp-httplib's (tests/CMakeLists.txt).
oes_require_submodule(mbedtls CMakeLists.txt)
# ⚠ A STATIC LIBRARY THAT GOES INTO A SHARED ONE HAS TO BE POSITION-INDEPENDENT. core is a shared
# library and Mbed TLS builds static ones, which say nothing about -fPIC; on a Linux whose gcc defaults to
# PIE that is a link error ("relocation R_X86_64_PC32 ... recompile with -fPIC") and nowhere else. It is the
# DIRECTORY variable rather than a target property, because the targets do not exist until the subdirectory
# below has been read - and there are five of them, not three: mbedcrypto pulls everest and p256m, which go
# into the same shared library. The old value is put back afterwards so that nothing else in this build
# changes: wxWidgets and the executables are compiled exactly as they were.
set(OES_PIC_WAS ${CMAKE_POSITION_INDEPENDENT_CODE})
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# ⚠ AND HIDDEN. A copy per module is the design (core/tls/oes_mbedtls_threading.h): the core and a test binary
# each link their own. Compiled with the default visibility, on Linux every shared library also
# EXPORTS its copy, and the loader binds the copies' globals to the first one loaded - one module's state read
# through another's (ASan: odr-violation on mbedtls_ssl_tls13_labels, oes_protocol_test against libcore.so).
# Hidden, each copy stays its module's, as Windows and macOS keep them anyway. Put back afterwards, as PIC is.
set(OES_C_VISIBILITY_WAS ${CMAKE_C_VISIBILITY_PRESET})
set(CMAKE_C_VISIBILITY_PRESET hidden)
# What this build needs on top of Mbed TLS's own configuration - threads, above all (the file says why). The
# directory goes on the include path for the whole build because Mbed TLS's OWN sources include
# threading_alt.h by that name (library/threading.h), and so do the two translation units of ours that hand
# the mutexes over.
set(MBEDTLS_USER_CONFIG_FILE "${OES_ENGINE_DIR}/core/tls/oes_mbedtls_config.h" CACHE FILEPATH "Mbed TLS: what this build adds to its configuration" FORCE)
include_directories("${OES_ENGINE_DIR}/core/tls")
set(ENABLE_TESTING OFF CACHE BOOL "Mbed TLS: its own tests" FORCE)
set(ENABLE_PROGRAMS OFF CACHE BOOL "Mbed TLS: its sample programs" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "Mbed TLS: -Werror" FORCE)
set(GEN_FILES OFF CACHE BOOL "Mbed TLS: regenerate its generated sources" FORCE)
# Off Windows the configuration above takes Mbed TLS's own pthread mutexes, and its CMake links pthread only
# when asked: without this its libraries use the functions and name the library for nobody, resolving by
# accident through whatever the consumer happens to link (on glibc 2.34 and later pthread is inside libc).
set(LINK_WITH_PTHREAD ON CACHE BOOL "Mbed TLS: link the thread library it takes its mutexes from" FORCE)
add_subdirectory(src/3rdparty/mbedtls EXCLUDE_FROM_ALL)
set(CMAKE_POSITION_INDEPENDENT_CODE ${OES_PIC_WAS})
set(CMAKE_C_VISIBILITY_PRESET ${OES_C_VISIBILITY_WAS})

# THE CORE'S HTTP (core/net) — the engine's: llhttp parses the requests, Asio carries the sockets (both
# the core's alone). llhttp is built here from the three C files of its release branch, as
# core/net/llhttp/llhttp.vcxproj builds them: its own CMake writes into the submodule's tree and asks for CMake 3.25.
# Asio is header-only, compiled once inside the core (core/net/asio.cpp).
oes_require_submodule(llhttp include/llhttp.h)
oes_require_submodule(asio include/asio.hpp)
add_library(llhttp STATIC
    "${OES_3RDPARTY_DIR}/llhttp/src/llhttp.c"
    "${OES_3RDPARTY_DIR}/llhttp/src/http.c"
    "${OES_3RDPARTY_DIR}/llhttp/src/api.c"
)
target_include_directories(llhttp PUBLIC "${OES_3RDPARTY_DIR}/llhttp/include")
set_target_properties(llhttp PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Another tree's generated C: its warnings are not ours to read.
if(MSVC)
    target_compile_options(llhttp PRIVATE /W0)
else()
    target_compile_options(llhttp PRIVATE -w)
endif()

# THE CORE'S PNG (core/graphics/picture.h) — a picture as data is read, scaled and written without a wx image, so the
# server needs none. lodepng is one file with its own inflate and deflate, built here as
# core/graphics/lodepng/lodepng.vcxproj builds it; a picture comes as bytes, never from lodepng's own file reading.
oes_require_submodule(lodepng lodepng.h)
add_library(lodepng STATIC "${OES_3RDPARTY_DIR}/lodepng/lodepng.cpp")
target_include_directories(lodepng PUBLIC "${OES_3RDPARTY_DIR}/lodepng")
target_compile_definitions(lodepng PRIVATE LODEPNG_NO_COMPILE_DISK)
set_target_properties(lodepng PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(lodepng PRIVATE /W0)
else()
    target_compile_options(lodepng PRIVATE -w)
endif()

# THE CORE'S XML (core/xml) — expat, under the script's XMLReader, so that nothing reads XML through wx.
# Built here from its C files, as core/xml/expat/expat.vcxproj builds them, with the one configuration both use
# (core/xml/expat/expat_config.h: expat's own CMake would probe the machine and write into its build tree).
# Entropy for the hash salt is one file of expat's per platform: rand_s, arc4random_buf, getrandom and /dev/urandom.
oes_require_submodule(expat expat/lib/expat.h)
set(OES_EXPAT_SOURCES
    "${OES_3RDPARTY_DIR}/expat/expat/lib/xcs.c"
    "${OES_3RDPARTY_DIR}/expat/expat/lib/xmlparse.c"
    "${OES_3RDPARTY_DIR}/expat/expat/lib/xmlrole.c"
    "${OES_3RDPARTY_DIR}/expat/expat/lib/xmltok.c"
)
if(WIN32)
    list(APPEND OES_EXPAT_SOURCES "${OES_3RDPARTY_DIR}/expat/expat/lib/random_rand_s.c")
elseif(APPLE)
    list(APPEND OES_EXPAT_SOURCES "${OES_3RDPARTY_DIR}/expat/expat/lib/random_arc4random_buf.c")
else()
    list(APPEND OES_EXPAT_SOURCES
        "${OES_3RDPARTY_DIR}/expat/expat/lib/random_getrandom.c"
        "${OES_3RDPARTY_DIR}/expat/expat/lib/random_dev_urandom.c")
endif()
add_library(expat STATIC ${OES_EXPAT_SOURCES})
target_include_directories(expat
    PUBLIC  "${OES_3RDPARTY_DIR}/expat/expat/lib"
    PRIVATE "${CMAKE_SOURCE_DIR}/src/engine/core/xml/expat")
target_compile_definitions(expat PUBLIC XML_STATIC)
# Hidden, like Mbed TLS above: wx's XML library links the SYSTEM expat on Linux, and an exported XML_* of ours
# would interpose with it in one process - a parser made by one copy and driven by the other.
set_target_properties(expat PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
if(MSVC)
    target_compile_options(expat PRIVATE /W0)
else()
    target_compile_options(expat PRIVATE -w)
endif()

# THE CORE'S SVG (ibPicture::FromSvg, core/graphics/picture.cpp) — lunasvg, and plutovg under it that draws: an SVG
# read and drawn into pixels the core writes as a PNG. Taken as it is released, through its OWN CMake - its sources and
# its definitions are its own, so a new release is a new gitlink and nothing here changes (Max, 2026-11-25: "whoever
# keeps the SVG format up, we pull their updates"); core/graphics/lunasvg/lunasvg.vcxproj builds the same. Static,
# its examples off; hidden as it is already, and position-independent, as it goes into the shared core.
oes_require_submodule(lunasvg include/lunasvg.h)
set(OES_SHARED_WAS ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "lunasvg: its examples" FORCE)
add_subdirectory(src/3rdparty/lunasvg EXCLUDE_FROM_ALL)
set(BUILD_SHARED_LIBS ${OES_SHARED_WAS})
set_target_properties(lunasvg plutovg PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(lunasvg PRIVATE /W0)
    target_compile_options(plutovg PRIVATE /W0)
else()
    target_compile_options(lunasvg PRIVATE -w)
    target_compile_options(plutovg PRIVATE -w)
endif()

# THE CORE'S BARCODES (core/graphics/barcode.cpp) — zint's encoding library, as it is released, through its OWN CMake:
# the library alone, static - no program, no Qt, no libpng (a code is taken as its SVG), no GS1 engine of another tree.
# core/graphics/zint/zint.vcxproj builds the same.
oes_require_submodule(zint backend/zint.h)
set(ZINT_SHARED OFF CACHE BOOL "zint: its shared library" FORCE)
set(ZINT_STATIC ON CACHE BOOL "zint: its static library" FORCE)
set(ZINT_FRONTEND OFF CACHE BOOL "zint: its program" FORCE)
set(ZINT_USE_QT OFF CACHE BOOL "zint: its Qt library" FORCE)
set(ZINT_USE_PNG OFF CACHE BOOL "zint: PNG through libpng" FORCE)
set(ZINT_USE_GS1SE OFF CACHE BOOL "zint: the GS1 Syntax Engine" FORCE)
set(ZINT_UNINSTALL OFF CACHE BOOL "zint: an uninstall target" FORCE)
add_subdirectory(src/3rdparty/zint EXCLUDE_FROM_ALL)
set_target_properties(zint-static PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
if(MSVC)
    target_compile_options(zint-static PRIVATE /W0)
else()
    target_compile_options(zint-static PRIVATE -w)
endif()

# THE CORE'S LANGUAGE RULES — ICU, read in core/localization/ and core/regEx.cpp alone: a number in words, a number's
# plural category, the capital a sentence starts with, the calendar's names, a date pattern, the week's first day, a
# locale's language, a letter and its case, a number's separators, the order of words, the time zones' rules (the IANA
# database ICU carries) and a regular expression. Taken as it is released (icu4c of the submodule; a new release is a
# new gitlink), and built here as core/localization/icu/*.vcxproj build it - ICU has no CMake of its own:
#   icu      - ONE static library of its common and i18n, every .cpp; each folder keeps the definition its own build gives
#              it (a common file refuses to compile without U_COMMON_IMPLEMENTATION, an i18n one without
#              U_I18N_IMPLEMENTATION); U_STATIC_IMPLEMENTATION, hidden and position-independent, so nothing of it is seen
#              past the core. C++17 and C11 as its own build asks; precise floating point (made before the /fp:fast below).
#   icutu, genccode - its tool library and the tool that writes its data as an object, on its stub data.
#   icudt    - its data, core/localization/icu/icudt<version>l.dat, written by genccode as ONE object whose one
#              symbol is ICU's data entry point: an object file on Windows (no DLL export), assembly elsewhere
#              (hidden: U_HIDE_DATA_SYMBOL). The core links it after icu, so ICU finds its data inside the core.
#   icudt-dat - that file anew, only when asked for and only with Python 3: built from the submodule's sources by
#              ICU's data builder (on genrb) with the filter of what the core carries
#              (core/localization/icu/icu-data-filter.json), and packed by icupkg - for a new ICU release or a changed
#              filter, and committed with it. The file is named for its release, so a release without its data stops
#              the build at icudt.
oes_require_submodule(icu icu4c/source/common/unicode/uvernum.h)
set(OES_ICU_SOURCE "${OES_3RDPARTY_DIR}/icu/icu4c/source")
file(STRINGS "${OES_ICU_SOURCE}/common/unicode/uvernum.h" OES_ICU_MAJOR REGEX "^#define U_ICU_VERSION_MAJOR_NUM [0-9]+")
string(REGEX MATCH "[0-9]+$" OES_ICU_MAJOR "${OES_ICU_MAJOR}")
find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter)   # icudt-dat's alone

# What every ICU target here is built with (core/localization/icu/icu.props for the projects).
function(oes_icu_target target)
    target_include_directories(${target} PRIVATE "${OES_ICU_SOURCE}/common" "${OES_ICU_SOURCE}/i18n")
    target_compile_definitions(${target} PRIVATE U_STATIC_IMPLEMENTATION U_ATTRIBUTE_DEPRECATED=)
    set_target_properties(${target} PROPERTIES CXX_STANDARD 17 C_STANDARD 11 POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden C_VISIBILITY_PRESET hidden)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_DEPRECATE)
        target_compile_options(${target} PRIVATE /W0)
    else()
        target_compile_options(${target} PRIVATE -w)
    endif()
endfunction()

file(GLOB OES_ICU_COMMON_SOURCES "${OES_ICU_SOURCE}/common/*.cpp")
file(GLOB OES_ICU_I18N_SOURCES "${OES_ICU_SOURCE}/i18n/*.cpp")
if(WIN32)
    set_source_files_properties(${OES_ICU_COMMON_SOURCES} PROPERTIES
        COMPILE_DEFINITIONS "U_COMMON_IMPLEMENTATION;U_PLATFORM_USES_ONLY_WIN32_API=1")
else()
    set_source_files_properties(${OES_ICU_COMMON_SOURCES} PROPERTIES COMPILE_DEFINITIONS U_COMMON_IMPLEMENTATION)
endif()
set_source_files_properties(${OES_ICU_I18N_SOURCES} PROPERTIES COMPILE_DEFINITIONS U_I18N_IMPLEMENTATION)
add_library(icu STATIC ${OES_ICU_COMMON_SOURCES} ${OES_ICU_I18N_SOURCES})
oes_icu_target(icu)
target_link_libraries(icu PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

file(GLOB OES_ICU_TOOLUTIL_SOURCES "${OES_ICU_SOURCE}/tools/toolutil/*.cpp")
add_library(icutu STATIC ${OES_ICU_TOOLUTIL_SOURCES})
oes_icu_target(icutu)
target_include_directories(icutu PRIVATE "${OES_ICU_SOURCE}/tools/toolutil")
target_compile_definitions(icutu PRIVATE U_TOOLUTIL_IMPLEMENTATION)

# The tools where ICU's data builder looks for them: <dir>/<tool> in its unix-exec mode, <dir>/<tool>/out/<tool>.exe in its
# windows-exec one. `$<0:>` keeps a multi-configuration generator from adding a folder per configuration.
set(OES_ICU_TOOL_DIR "${CMAKE_BINARY_DIR}/icutools")
file(GLOB OES_ICU_GENRB_SOURCES "${OES_ICU_SOURCE}/tools/genrb/*.c" "${OES_ICU_SOURCE}/tools/genrb/*.cpp")
list(REMOVE_ITEM OES_ICU_GENRB_SOURCES "${OES_ICU_SOURCE}/tools/genrb/derb.cpp")   # another tool, a main of its own
file(GLOB OES_ICU_ICUPKG_SOURCES "${OES_ICU_SOURCE}/tools/icupkg/*.cpp")
file(GLOB OES_ICU_GENCCODE_SOURCES "${OES_ICU_SOURCE}/tools/genccode/*.c")
foreach(tool genrb icupkg genccode)
    string(TOUPPER ${tool} upper)
    add_executable(${tool} ${OES_ICU_${upper}_SOURCES} "${OES_ICU_SOURCE}/stubdata/stubdata.cpp")
    oes_icu_target(${tool})
    target_include_directories(${tool} PRIVATE "${OES_ICU_SOURCE}/tools/toolutil")
    target_link_libraries(${tool} PRIVATE icutu icu)
    if(WIN32)
        set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OES_ICU_TOOL_DIR}/${tool}/out$<0:>")
    else()
        set_target_properties(${tool} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${OES_ICU_TOOL_DIR}$<0:>")
    endif()
endforeach()
set_target_properties(genrb icupkg PROPERTIES EXCLUDE_FROM_ALL ON)   # icudt-dat's alone

set(OES_ICU_DATA_DIR "${CMAKE_BINARY_DIR}/icudt")
set(OES_ICU_DATA_HOME "${CMAKE_SOURCE_DIR}/src/engine/core/localization/icu")
set(OES_ICU_DATA_PACKAGE "${OES_ICU_DATA_HOME}/icudt${OES_ICU_MAJOR}l.dat")
if(WIN32)
    set(OES_ICU_DATA_MODE windows-exec --tool_cfg out)
    set(OES_ICU_DATA_OBJECT "${OES_ICU_DATA_DIR}/icudata.obj")
    set(OES_ICU_GENCCODE_FORM -o --skip-dll-export)
elseif(APPLE)
    set(OES_ICU_DATA_MODE unix-exec)
    set(OES_ICU_DATA_OBJECT "${OES_ICU_DATA_DIR}/icudata.S")
    set(OES_ICU_GENCCODE_FORM -a gcc-darwin)
else()
    set(OES_ICU_DATA_MODE unix-exec)
    set(OES_ICU_DATA_OBJECT "${OES_ICU_DATA_DIR}/icudata.S")
    set(OES_ICU_GENCCODE_FORM -a gcc)
endif()
add_custom_command(
    OUTPUT "${OES_ICU_DATA_OBJECT}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${OES_ICU_DATA_DIR}"
    COMMAND $<TARGET_FILE:genccode> ${OES_ICU_GENCCODE_FORM} -d "${OES_ICU_DATA_DIR}" -f icudata
        -e icudt${OES_ICU_MAJOR} "${OES_ICU_DATA_PACKAGE}"
    DEPENDS genccode "${OES_ICU_DATA_PACKAGE}"
    COMMENT "ICU data: the languages' rules into one object for the core"
    VERBATIM)
if(Python3_Interpreter_FOUND)
    # An earlier release's file goes with it: each is named for its release.
    file(GLOB OES_ICU_DATA_PACKAGES "${OES_ICU_DATA_HOME}/icudt*l.dat")
    add_custom_target(icudt-dat
        COMMAND ${CMAKE_COMMAND} -E env "PYTHONPATH=${OES_ICU_SOURCE}/python"
            "${Python3_EXECUTABLE}" -B -m icutools.databuilder --mode ${OES_ICU_DATA_MODE}
            --src_dir "${OES_ICU_SOURCE}/data" --filter_file "${OES_ICU_DATA_HOME}/icu-data-filter.json"
            --tool_dir "${OES_ICU_TOOL_DIR}" --out_dir "${OES_ICU_DATA_DIR}/build" --tmp_dir "${OES_ICU_DATA_DIR}/tmp"
        COMMAND ${CMAKE_COMMAND} -E rm -f ${OES_ICU_DATA_PACKAGES} "${OES_ICU_DATA_PACKAGE}"
        COMMAND $<TARGET_FILE:icupkg> -tl -s "${OES_ICU_DATA_DIR}/build" -a "${OES_ICU_DATA_DIR}/tmp/icudata.lst"
            new "${OES_ICU_DATA_PACKAGE}"
        COMMENT "ICU data from the submodule's sources, filtered, into core/localization/icu"
        VERBATIM)
    add_dependencies(icudt-dat genrb icupkg)
endif()
if(WIN32)
    set_source_files_properties("${OES_ICU_DATA_OBJECT}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
else()
    enable_language(ASM)
    set_source_files_properties("${OES_ICU_DATA_OBJECT}" PROPERTIES COMPILE_DEFINITIONS U_HIDE_DATA_SYMBOL)
endif()
add_library(icudt STATIC "${OES_ICU_DATA_OBJECT}")
set_target_properties(icudt PROPERTIES LINKER_LANGUAGE C POSITION_INDEPENDENT_CODE ON)

# THE CODE EDITOR'S COMPONENT (deskgui/univ/stc) — Scintilla, and the lexers Lexilla names, under the editor's host in
# deskgui: in src/3rdparty (Scintilla a release copy, Lexilla a submodule), built here from the files their own Visual
# Studio projects compile, as deskgui/univ/stc/scintilla/scintilla.vcxproj and deskgui/univ/stc/lexilla/lexilla.vcxproj
# build them. Their
# platform folders are not compiled: the platform is the host's PlatWX. Hidden like the libraries above, so that
# deskgui shows only what DESKGUI_API shows; LEXILLA_NO_EXPORT keeps Lexilla's entry points from asking otherwise.
file(GLOB OES_SCINTILLA_SOURCES "${OES_3RDPARTY_DIR}/scintilla/src/*.cxx")
add_library(scintilla STATIC ${OES_SCINTILLA_SOURCES})
target_include_directories(scintilla PUBLIC
    "${OES_3RDPARTY_DIR}/scintilla/include"
    "${OES_3RDPARTY_DIR}/scintilla/src")
set_target_properties(scintilla PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
file(GLOB OES_LEXILLA_SOURCES
    "${OES_3RDPARTY_DIR}/lexilla/lexers/*.cxx"
    "${OES_3RDPARTY_DIR}/lexilla/lexlib/*.cxx")
add_library(lexilla STATIC ${OES_LEXILLA_SOURCES} "${OES_3RDPARTY_DIR}/lexilla/src/Lexilla.cxx")
target_include_directories(lexilla
    PUBLIC  "${OES_3RDPARTY_DIR}/lexilla/include"
    PRIVATE "${OES_3RDPARTY_DIR}/lexilla/lexlib")
target_link_libraries(lexilla PUBLIC scintilla)
target_compile_definitions(lexilla PRIVATE LEXILLA_NO_EXPORT)
set_target_properties(lexilla PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
# Another tree's sources: their warnings are not ours to read.
if(MSVC)
    target_compile_options(scintilla PRIVATE /W0)
    target_compile_options(lexilla PRIVATE /W0)
else()
    target_compile_options(scintilla PRIVATE -w)
    target_compile_options(lexilla PRIVATE -w)
endif()

if(WIN32)
    add_compile_definitions(
        WIN32
        __WXMSW__
        WXUSINGDLL
        _CRT_SECURE_NO_WARNINGS
        _CRT_SECURE_NO_DEPRECATE=1
        _CRT_NON_CONFORMING_SWPRINTFS=1
        _SCL_SECURE_NO_WARNINGS=1
        # C++20 deprecates atomic_load/store over shared_ptr for std::atomic<std::shared_ptr>, which Apple
        # Clang's libc++ does not have yet: the free functions stay the one spelling all three compile.
        _SILENCE_CXX20_OLD_SHARED_PTR_ATOMIC_SUPPORT_DEPRECATION_WARNING
    )
elseif(APPLE)
    add_compile_definitions(
        __WXOSX__
    )
elseif(UNIX)
    add_compile_definitions(
        __WXGTK__
    )
endif()

# Configuration-specific defines
add_compile_definitions(
    $<$<CONFIG:Debug>:DEBUG>
    $<$<CONFIG:Release>:NDEBUG>
    $<$<CONFIG:RelWithDebInfo>:DEBUG>
    $<$<CONFIG:MinSizeRel>:NDEBUG>
)

# ---------------------------------------------------------------------------
# Compiler flags
# ---------------------------------------------------------------------------

if(MSVC)
    # Match the MSBuild settings: fast floating point, RTTI enabled, W1, and
    # /MP multi-processor compilation (the .vcxproj files already set
    # <MultiProcessorCompilation>true</MultiProcessorCompilation>). Without /MP
    # a single big target like backend compiles its hundreds of .cpp serially
    # even under `cmake --build --parallel` (which only parallelises across
    # targets) — /MP fans them across cores.
    # /W4 matches the Debug configurations of the .vcxproj files. At /W1 this build saw
    # less than the shipping one, which made it useless as the control against GCC: a
    # warning the developer's own Visual Studio prints would have passed CI unnoticed.
    add_compile_options(/fp:fast /GR /W4 /MP /bigobj)
    # Same suppressions as Common.props, and for the same reason: they mirror what the
    # GCC build turns off, so a warning seen on one toolchain is seen on the other.
    add_compile_options(/wd4251 /wd4275 /wd4458 /wd4100 /wd4127 /wd4018 /wd4389 /wd4245)
else()
    # GCC / Clang
    add_compile_options(-Wall -Wno-unused-parameter -Wno-sign-compare)

    # Silence the two classes that BURY everything else. The first GCC build of the tree
    # produced ~48,000 warnings, of which ~44,000 were unknown-pragma and ~2,800 attributes
    # — and buried in them were three -Wreturn-local-addr lines naming the exact cause of 33
    # crashing tests. A warning nobody can find is a warning nobody acts on.
    #
    #   unknown-pragmas — `#pragma region` / `endregion`, an editor folding hint MSVC
    #                     understands and GCC does not. Nothing to fix in the code.
    #   attributes      — BACKEND_API (dllexport/dllimport) written on elaborated type
    #                     specifiers, e.g. `class BACKEND_API ibValue` inside a typedef,
    #                     where the attribute is simply ignored off-Windows.
    #
    # Deliberately NOT silenced: -Wreorder and -Wswitch. Both were cleaned at the SOURCE
    # on 2026-08-03 rather than switched off — the 83 -Wswitch lines became an explicit
    # `default:` (or an explicit TYPE_LAST case where the switch really is exhaustive, so
    # a new value still warns), and the -Wreorder ones left in our code were the three
    # ibCompileCode ctors, whose lists now follow declaration order. What remained came
    # from the vendored forks, which compile quiet per the rule above.
    add_compile_options(-Wno-unknown-pragmas -Wno-attributes)

    # Clang adds a third one of the same kind, and it is the loudest yet: the first
    # macOS build produced 67,318 warning lines, of which 66,563 — 99% — were
    # -Winconsistent-missing-override. GCC has no equivalent in -Wall, so this is
    # new information, but not information anyone can act on in that volume: the
    # property hierarchy marks roughly half its overrides, the headers reach most
    # of the backend, and every unmarked one reprints in every TU that includes
    # them. It buried the four classes that DID matter (an undefined inline, ten
    # NULL-vs-non-pointer comparisons, 649 hidden virtuals, and the one real
    # error). Silenced to keep the next real finding visible — marking the
    # overrides is a separate pass over ~100 declarations in 27 headers, and is
    # worth doing: `override` is what catches a base signature drifting.
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        add_compile_options(
            -Wno-inconsistent-missing-override
            -Wno-deprecated-declarations
        )
    endif()
endif()

# ---------------------------------------------------------------------------
# Global include directories — mirrors AdditionalIncludeDirectories from
# Common.props: .;$(SolutionDir);$(oesSrcDir);$(oesEngine);$(oes3rdParty);$(oes3rdParty)nlohmann\single_include
# ---------------------------------------------------------------------------

# A third-party header is named by its library: <cpp-httplib/httplib.h>, <nlohmann/json.hpp> (its single_include).
include_directories(
    "${CMAKE_SOURCE_DIR}"
    "${OES_SRC_DIR}"
    "${OES_ENGINE_DIR}"
    "${OES_3RDPARTY_DIR}"
    "${OES_3RDPARTY_DIR}/nlohmann/single_include"
)

# ---------------------------------------------------------------------------
# wxWidgets — build from submodule at src/3rdparty/wxWidgets
# ---------------------------------------------------------------------------

# Configure wxWidgets build options before add_subdirectory
set(wxBUILD_SHARED   ON  CACHE BOOL "Build wxWidgets as shared libraries" FORCE)
set(wxBUILD_MONOLITHIC OFF CACHE BOOL "Build wxWidgets as a single library" FORCE)
# wx follows CMAKE_CXX_STANDARD only when its option is not cached yet; an existing build tree keeps the old one.
set(wxBUILD_CXX_STANDARD ${CMAKE_CXX_STANDARD} CACHE STRING "C++ standard used to build wxWidgets targets" FORCE)

# Disable wxWidgets components we do not need to speed up the build
set(wxBUILD_TESTS    OFF CACHE BOOL "" FORCE)
set(wxBUILD_SAMPLES  OFF CACHE BOOL "" FORCE)
set(wxBUILD_DEMOS    OFF CACHE BOOL "" FORCE)
set(wxBUILD_BENCHMARKS OFF CACHE BOOL "" FORCE)
# wx's property grid is not ours to link: the grid is the desktop library's own fork (deskgui/univ/propgrid), which
# asks nothing of this switch. Off, wx builds no wxpropgrid library and no XRC handler for it.
set(wxUSE_PROPGRID OFF CACHE BOOL "" FORCE)
# …nor its AUI: the docking, the tool bar and the notebook are the desktop library's fork (deskgui/univ/aui, 2026-11-11),
# drawn by the theme. Off, wx builds no wxaui library and no XRC handlers for it.
set(wxUSE_AUI OFF CACHE BOOL "" FORCE)
# …nor its debug report: a crash is the core's guard's (core/diagnostics/crashGuard.h - the minidump and the log), and
# no program shows wx's report (2026-11-13). Off, wx builds no wxqa library.
set(wxUSE_DEBUGREPORT OFF CACHE BOOL "" FORCE)
# …nor its XML: what a program reads and writes as XML is the core's (core/xml - ibXmlDocument, ibXmlWriter), and with it
# what wx builds on its XML - the XRC resources and the rich text control, which no program places (2026-11-13). Off, wx
# builds no wxxml, wxxrc or wxrichtext library.
set(wxUSE_XML      OFF CACHE BOOL "" FORCE)
set(wxUSE_XRC      OFF CACHE BOOL "" FORCE)
set(wxUSE_RICHTEXT OFF CACHE BOOL "" FORCE)

# wx's own copies of the libraries whose name a user's system does not promise. On Linux wx takes the system's
# when the build machine has them, and the build machine has what GTK's development packages pull in: the
# 2026-10-29 nightly asked for libpcre2-32.so.0, which a fresh Debian 12 lacks (the demo's web server did not
# start), and for libjpeg.so.8 and libtiff.so.5 - Ubuntu 22.04's names, where Debian 12 and Ubuntu 24.04 have
# .62 and .6. Windows and macOS build these copies already. zlib, expat and libpng stay the system's: one name
# everywhere.
set(wxUSE_REGEX   builtin CACHE STRING "" FORCE)
set(wxUSE_LIBJPEG builtin CACHE STRING "" FORCE)
set(wxUSE_LIBTIFF builtin CACHE STRING "" FORCE)

# Ensure the submodule directory exists (fetched when it does not - see oes_require_submodule)
oes_require_submodule(wxWidgets CMakeLists.txt)

add_subdirectory("${OES_3RDPARTY_DIR}/wxWidgets" "${CMAKE_BINARY_DIR}/wxWidgets")

# ---------------------------------------------------------------------------
# Vendored code compiles QUIET.
#
# wxWidgets and the C libraries it bundles (libwebp, libpng, libtiff, zlib, ...) are
# not ours to fix, and at /W4 they DROWN the build we can act on: of the 703 MSVC
# warnings in the 2026-08-02 CI run, 305 were a single C4244 family inside libwebp and
# not one came from src/engine. Same story for GCC's unused-variable / reorder counts.
#
# Their warnings are silenced at the TARGET level, not by lowering the project-wide
# level: our own code keeps /W4 and -Wall, so what is left in a log is ours.
# ---------------------------------------------------------------------------
function(oes_silence_directory_targets dir)
    get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        if(NOT _type STREQUAL "INTERFACE_LIBRARY" AND NOT _type STREQUAL "UTILITY")
            if(MSVC)
                target_compile_options(${_t} PRIVATE /W0)
            else()
                target_compile_options(${_t} PRIVATE -w)
            endif()
        endif()
    endforeach()

    get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    foreach(_s IN LISTS _subdirs)
        oes_silence_directory_targets("${_s}")
    endforeach()
endfunction()

oes_silence_directory_targets("${OES_3RDPARTY_DIR}/wxWidgets")

# After add_subdirectory, wxWidgets targets (wx::core, wx::base, wx::html, etc.)
# are available as imported targets.

# THE CORE'S PDF (ibPdfDocument, core/pdf/pdfDocument.cpp) — libharu: a PDF file, its pages, the TrueType fonts
# embedded in it. Taken as it is released, through its OWN CMake, as lunasvg is (Max, 2026-11-25: whoever keeps the
# format up, we pull their releases); core/pdf/libharu/libharu.vcxproj builds the same. Here, after wx, because its
# zlib is the one the core links: wx's copy where wx builds one, else the system's. No libpng - the core puts no PNG
# into a PDF, and a server's package must not ask a bare system for one. Static, hidden, position-independent, as it
# goes into the shared core; its CMake asks for 3.10, so its option(BUILD_SHARED_LIBS ... ON) keeps the OFF set here
# only under the new rule for option().
oes_require_submodule(libharu include/hpdf.h)
set(OES_SHARED_WAS ${BUILD_SHARED_LIBS})
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CMAKE_DISABLE_FIND_PACKAGE_PNG TRUE)
if(TARGET wxzlib)
    set(ZLIB_INCLUDE_DIR "${OES_3RDPARTY_DIR}/wxWidgets/src/zlib" CACHE PATH "zlib: wx's copy, the core's" FORCE)
    set(ZLIB_LIBRARY wxzlib CACHE STRING "zlib: wx's copy, the core's" FORCE)
endif()
add_subdirectory(src/3rdparty/libharu EXCLUDE_FROM_ALL)
unset(CMAKE_DISABLE_FIND_PACKAGE_PNG)
unset(CMAKE_POLICY_DEFAULT_CMP0077)
set(BUILD_SHARED_LIBS ${OES_SHARED_WAS})
set_target_properties(hpdf PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
# Its headers and the one its CMake writes (hpdf_config.h), for whoever links it: its CMake names them for itself only.
target_include_directories(hpdf INTERFACE
    "${OES_3RDPARTY_DIR}/libharu/include" "${CMAKE_BINARY_DIR}/src/3rdparty/libharu/include")
oes_silence_directory_targets("${OES_3RDPARTY_DIR}/libharu")

# ---------------------------------------------------------------------------
# Optional database drivers — find system libraries
# ---------------------------------------------------------------------------

if(OES_USE_FIREBIRD)
    # fbclient is loaded dynamically at runtime (firebirdInterface.cpp ->
    # ibDynamicLibrary::Load, core/dynamicLibrary.cpp) and the driver compiles against the
    # in-tree headers under databaseLayer/firebird/engine. A system fbclient is
    # therefore NOT required to build or link — locate it only opportunistically
    # so packagers that prefer an explicit dependency can still find it.
    find_library(FIREBIRD_LIBRARY NAMES fbclient fbclient_ms
        HINTS
            "$ENV{FIREBIRD_HOME}/lib"
            "/Library/Frameworks/Firebird.framework/Versions/A/Libraries"
            "/Library/Frameworks/Firebird.framework/Versions/A/Resources/lib"
            "/usr/lib"
            "/usr/local/lib"
            "/opt/firebird/lib"
    )
    add_compile_definitions(OES_USE_FIREBIRD)

    if(APPLE)
        # ⭐ THE FRAMEWORK CANNOT LOAD ITSELF — an rpath of ours has to stand in for the one
        # the package forgot.
        #
        # The official macOS Firebird package ships
        # `Firebird.framework/Versions/A/Resources/lib/libfbclient.dylib` linked against
        # `@rpath/lib/libtommath.dylib` while carrying NO LC_RPATH of its own. `@rpath` is
        # resolved against the load commands of the image that INITIATES the load — here
        # the core's `ibDynamicLibrary::Load`, asked by firebirdInterface.cpp — so with nothing to
        # substitute, dyld gives up:
        #
        #   Library not loaded: @rpath/lib/libtommath.dylib
        #   Reason: no LC_RPATH's found
        #
        # The symptom is indistinguishable from "Firebird is not installed": Init() returns
        # false on the failed Load and the startup dialog says the infobase could not be
        # opened, with the framework sitting right there on disk. Naming the framework's
        # Resources directory in OUR rpath makes `@rpath/lib/libtommath.dylib` resolve to
        # the file that is already beside fbclient. Costs nothing when Firebird is absent —
        # a non-existent rpath entry is simply skipped.
        #
        # BOTH directories are needed, for two different lookups:
        #   Resources     — resolves `@rpath/lib/libtommath.dylib` (and fbclient's other
        #                   siblings) once fbclient itself is in.
        #   Resources/lib — lets the FIRST Load in ibInterfaceFirebird::Init() succeed on the
        #                   bare name `libfbclient.dylib`. Without it that call fails, wx logs
        #                   "Failed to load shared library" at error level, and the user is
        #                   shown an alert about a library that the very next line loads
        #                   successfully through the hard-coded framework path.
        #
        # And FIRST, the kit beside the programs — `_fb/`, Firebird's own tree, which firebirdInterface.cpp
        # loads by path before it tries the framework. Its libraries are `@rpath/lib/…` like the framework's,
        # and two images answer for them, as in the package (package-macos.sh gives the same entries):
        #   @loader_path/_fb                — libcore, which loads fbclient: the program folder's `_fb`, the
        #                                     bundles standing beside libcore (and a plain program's own);
        #   @executable_path/../../../_fb   — the PROGRAM, whose rpath dyld reads for the engine plugin
        #                                     fbclient loads (`plugins/libEngine13.dylib` needs
        #                                     `@rpath/lib/libfbclient.dylib`): a bundle's is three folders
        #                                     down, X.app/Contents/MacOS — `@loader_path/_fb` there named
        #                                     Contents/MacOS/_fb (2026-11-13, CI look-macos: "Error loading
        #                                     plugin Engine13"). A plain program's names nothing and is skipped.
        # Found here, a build tree opens a file base on the kit as the package does — the CI's look of the
        # desktop runs the designer and the application so (ci.yml, .github/firebird-kit-macos.sh).
        #
        # Set before the engine's add_subdirectory() calls so every target below inherits it;
        # wxWidgets is added earlier and is deliberately untouched.
        foreach(_fb_rpath
                "@loader_path/_fb"
                "@executable_path/../../../_fb"
                "/Library/Frameworks/Firebird.framework/Versions/A/Resources/lib"
                "/Library/Frameworks/Firebird.framework/Versions/A/Resources")
            list(APPEND CMAKE_BUILD_RPATH   "${_fb_rpath}")
            list(APPEND CMAKE_INSTALL_RPATH "${_fb_rpath}")
        endforeach()
        unset(_fb_rpath)
    endif()
    if(FIREBIRD_LIBRARY)
        message(STATUS "Firebird client found (optional): ${FIREBIRD_LIBRARY}")
    else()
        message(STATUS "Firebird client not found — driver loads fbclient dynamically at runtime")
    endif()
    if(OES_FB_LOCALSERVER)
        add_compile_definitions(OES_FB_LOCALSERVER)
        message(STATUS "OES_FB_LOCALSERVER: ON — firebird.exe must be present in _fb/ at runtime")
    endif()
endif()

if(OES_USE_POSTGRESQL)
    # libpq is likewise loaded dynamically at runtime and the driver compiles
    # against the in-tree headers under databaseLayer/postgres/engine, so a
    # system libpq is not required to build. Locate it only opportunistically.
    find_package(PostgreSQL QUIET)
    add_compile_definitions(OES_USE_POSTGRESQL)
    if(PostgreSQL_FOUND)
        message(STATUS "PostgreSQL client found (optional): ${PostgreSQL_LIBRARIES}")
    else()
        message(STATUS "PostgreSQL client not found — driver loads libpq dynamically at runtime")
    endif()
endif()

if(OES_USE_ODBC)
    if(WIN32)
        # ODBC is a system library on Windows (odbc32.lib)
        set(ODBC_LIBRARIES odbc32 odbccp32)
    else()
        find_library(ODBC_LIBRARY NAMES odbc unixODBC
            HINTS "/usr/lib" "/usr/local/lib"
        )
        find_path(ODBC_INCLUDE_DIR NAMES sql.h
            HINTS "/usr/include" "/usr/local/include"
        )
        if(NOT ODBC_LIBRARY)
            message(FATAL_ERROR "OES_USE_ODBC is ON but ODBC library was not found.")
        endif()
        set(ODBC_LIBRARIES "${ODBC_LIBRARY}")
    endif()
    add_compile_definitions(OES_USE_ODBC)
    message(STATUS "ODBC enabled: ${ODBC_LIBRARIES}")
endif()

# ---------------------------------------------------------------------------
# Platform libraries
# ---------------------------------------------------------------------------

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    find_package(PkgConfig)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(GTK3 QUIET gtk+-3.0)
    endif()
endif()

# ---------------------------------------------------------------------------
# Engine subdirectories
#
# Each subdirectory must provide its own CMakeLists.txt defining its target.
# The expected target names and types are:
#
#   backend       — SHARED library  (defines BACKEND_EXPORTS)
#   frmserver     — SHARED library  (defines FRMSERVER_EXPORTS; the server's frontend and the client protocol)
#   deskgui       — SHARED library  (defines DESKGUI_EXPORTS; the desktop's user interface library: what its programs draw their windows with)
#   frmclient      — SHARED library  (defines FRMCLIENT_EXPORTS; the thin client's core — the protocol's client half)
#   fileserver    — SHARED library  (defines FILESERVER_EXPORTS; a file base for the thin client, loaded by frmclient)
#   appserver     — executable      (console subsystem; the application server — `daemon` is its alias)
#   appcluster    — executable      (console subsystem, or a service; a server per base of the folder — links core alone)
#   appcluster-tray — executable    (GUI subsystem; the cluster's tray — links core alone)
#   appcluster-console — executable (GUI subsystem; the clusters' bases added and taken away — no backend)
#   webserver     — executable      (console subsystem; the bases' transport for browsers — links protocol alone)
#   appworkspace   — executable      (GUI subsystem; the thin runtime — links frmclient alone)
#   appstudio — executable      (GUI subsystem; the thin designer — links frmclient alone)
#   launcher      — executable      (GUI subsystem)
#   coderunner    — executable      (GUI subsystem)
#   simple-plugin  — SHARED library  (plugin example)
# ---------------------------------------------------------------------------

# A REFERENCE TO A TEMPORARY IS AN ERROR, not a warning, in our code (here, so the third-party trees above keep
# their own): `const ibString& GetBuffer() const` over a std::wstring member returned a string that died in the
# getter, and 147 tests crashed at exit in the pool's drain (2026-10-27).
if(MSVC)
    add_compile_options(/we4172)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Werror=return-stack-address)
else()
    add_compile_options(-Werror=return-local-addr)
endif()

add_subdirectory("${OES_ENGINE_DIR}/core")
add_subdirectory("${OES_ENGINE_DIR}/backend")
add_subdirectory("${OES_ENGINE_DIR}/protocol")
add_subdirectory("${OES_ENGINE_DIR}/frmserver")
add_subdirectory("${OES_ENGINE_DIR}/fileserver")
add_subdirectory("${OES_ENGINE_DIR}/deskgui")
add_subdirectory("${OES_ENGINE_DIR}/frmclient")
add_subdirectory("${OES_ENGINE_DIR}/appserver")
add_subdirectory("${OES_ENGINE_DIR}/appcluster")
add_subdirectory("${OES_ENGINE_DIR}/appcluster-tray")
add_subdirectory("${OES_ENGINE_DIR}/appcluster-console")
add_subdirectory("${OES_ENGINE_DIR}/webserver")
add_subdirectory("${OES_ENGINE_DIR}/appworkspace")
add_subdirectory("${OES_ENGINE_DIR}/apptesting")
add_subdirectory("${OES_ENGINE_DIR}/appstudio")
add_subdirectory("${OES_ENGINE_DIR}/launcher")
add_subdirectory("${OES_ENGINE_DIR}/coderunner")
add_subdirectory("${OES_ENGINE_DIR}/simple-plugin")

# ⭐ WHAT A PACKAGE IS MADE OF (.github/nightly/package-*): the programs, and the libraries no target links - fileserver is loaded as a file
# base is opened. Named here, beside them, and built by this one name: the night reads its recipe from `master` and builds `develop`, so
# a program added to the second was not in the list of the first, and the package was refused for it (apptesting, 2027-01-02).
add_custom_target(programs DEPENDS
    appworkspace appstudio apptesting launcher coderunner
    appserver appcluster appcluster-tray appcluster-console webserver
    fileserver simple-plugin)

# ⭐ EACH OF OUR LIBRARIES AND PROGRAMS ANSWERS FOR ITS OWN SYMBOLS (ELF: Linux, the BSDs). A file base loads fileserver into the
# client (dlopen, protocol/connectionFile.cpp), backend and frmserver with it, over the client's libraries already
# in the process - and 75 classes are exported under one name on both sides (ibMetaData, ibValueMetaObject,
# ibApplicationInstance, ibValueForm, ...). ELF binds a reference to the FIRST definition of its name in the process:
# backend's own calls ran the client's ibMetaData, whose factory knows no type of the engine - "Object with id ... is
# not exist" thirty times, then a segmentation fault (appstudio on a new file base, CI's look step, 2026-11-12).
# A version node per library binds each reference to the library it was linked against, as a DLL's import does on
# Windows and the two-level namespace on macOS. The programs take one too: an executable is searched FIRST, and a
# definition with no version answers a versioned reference - appstudio exports the client's ibValue and
# ibValueMetaObject (frmclient defines the same names, so ld puts the program's copies out), and backend's destructor
# ran the client's, a segmentation fault in ibPropertyObject::RemoveAttachedObject (the same step, after the libraries
# had theirs). Written only when it changes (file(CONFIGURE)): a map rewritten at every configure would relink every
# library.
# ⭐ AND ON macOS ITS WEAK ONES. macOS binds a reference to its library - except a WEAK definition (an inline member
# function, a vtable with no key function, a template's code), which dyld makes one across the process: a definition
# that is not weak wins, else the first loaded. backend's inline ibPropertyStringBase::GetValueAsString ran the client's
# (frmclient defines the name out of line), which asked backend's WriteNodeValue again - the stack overflowed
# (appstudio on a new file base, CI's look step, 2026-11-13). There every target of ours hides its inline member
# functions, as Xcode does by default (GCC_INLINES_ARE_PRIVATE_EXTERN): each library calls its own, and a static local
# of one stays one (clang keeps it visible).
if(UNIX)
    get_property(_oes_dirs DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY SUBDIRECTORIES)
    foreach(_oes_dir IN LISTS _oes_dirs)
        string(FIND "${_oes_dir}" "${OES_ENGINE_DIR}/" _oes_at)
        if(NOT _oes_at EQUAL 0)
            continue()
        endif()
        get_property(_oes_targets DIRECTORY "${_oes_dir}" PROPERTY BUILDSYSTEM_TARGETS)
        foreach(_oes_target IN LISTS _oes_targets)
            get_target_property(_oes_type ${_oes_target} TYPE)
            if(APPLE)
                if(NOT _oes_type STREQUAL "INTERFACE_LIBRARY" AND NOT _oes_type STREQUAL "UTILITY")
                    set_property(TARGET ${_oes_target} PROPERTY VISIBILITY_INLINES_HIDDEN ON)
                endif()
                continue()
            endif()
            if(NOT _oes_type STREQUAL "SHARED_LIBRARY" AND NOT _oes_type STREQUAL "MODULE_LIBRARY"
               AND NOT _oes_type STREQUAL "EXECUTABLE")
                continue()
            endif()
            string(MAKE_C_IDENTIFIER "OES_${_oes_target}" _oes_node)
            string(TOUPPER "${_oes_node}" _oes_node)
            set(_oes_map "${CMAKE_BINARY_DIR}/symbols/${_oes_target}.map")
            file(CONFIGURE OUTPUT "${_oes_map}" CONTENT "${_oes_node} { *; };\n" @ONLY)
            target_link_options(${_oes_target} PRIVATE "LINKER:--version-script=${_oes_map}")
            set_property(TARGET ${_oes_target} APPEND PROPERTY LINK_DEPENDS "${_oes_map}")
        endforeach()
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Unit tests (Google Test)
# ---------------------------------------------------------------------------

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Summary
# ---------------------------------------------------------------------------

message(STATUS "")
message(STATUS "=== OES Enterprise Build Configuration ===")
message(STATUS "  Version ........... ${PROJECT_VERSION}")
message(STATUS "  C++ Standard ...... ${CMAKE_CXX_STANDARD}")
message(STATUS "  Build Type ........ ${CMAKE_BUILD_TYPE}")
message(STATUS "  Platform .......... ${CMAKE_SYSTEM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Compiler .......... ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Install prefix .... ${CMAKE_INSTALL_PREFIX}")
message(STATUS "  wxWidgets ......... submodule (shared)")
message(STATUS "  Firebird .......... ${OES_USE_FIREBIRD}")
message(STATUS "  PostgreSQL ........ ${OES_USE_POSTGRESQL}")
message(STATUS "  ODBC .............. ${OES_USE_ODBC}")
message(STATUS "  SQLite ............ ON (embedded, tests + logging only)")
message(STATUS "  Tests ............. ${BUILD_TESTING}")
message(STATUS "  Sanitizers ........ ${OES_SANITIZE}")
message(STATUS "=============================================")
message(STATUS "")
