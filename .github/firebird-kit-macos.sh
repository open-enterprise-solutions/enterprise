#!/usr/bin/env bash
# The Firebird 5 kit for macOS arm64 — the official build, PINNED, laid out as Firebird's own tree (lib/ with
# ICU and tommath, plugins/, intl/, tzdata/, firebird.msg, …) in ./fbkit. It ships as an installer package;
# `pkgutil --expand-full` unpacks it without installing anything, and the framework's Resources are the
# whole tree. A program finds it as `_fb/` beside itself and loads `_fb/lib/libfbclient.dylib` by path
# (firebirdInterface.cpp); the kit's libraries name each other `@rpath/lib/…` and carry no rpath of their
# own, so the images that load them answer: libcore's `@loader_path/_fb` for fbclient, the program's own
# rpath for the engine plugin fbclient loads - in the build tree both from CMakeLists.txt, in the package
# from package-macos.sh.
#
# ONE KIT FOR TWO USERS, as on Linux (firebird-kit-linux.sh): the nightly package ships it (nightly.yml),
# and the CI job that shoots the desktop lays it out beside the programs (ci.yml, tests-macos-arm), so the
# designer and the application there open a file base on what the package carries.
#
# The plugins the Windows kit leaves out (profiler, trace, UDR, the samples) are left out here too, and
# firebird.conf is the Windows kit's own — SuperClassic, so two programs can open one base.
#
# ⭐ ICU 63.1 GOES INTO THE KIT IN PLACE OF THE 71.1 FIREBIRD'S BUILD CARRIES. A base keeps its strings' Unicode
# order under the ICU that registered it and Firebird refuses that order under another, so every kit carries the one
# Firebird asks for first — 63.1, as the Windows kit and the Linux one (firebird-kit-linux.sh) do — and a base made
# on one system reads on the others (the demo, 2026-12-04). Nobody releases 63.1 built for arm64, so ICU's released
# source is built here, pinned by its hash, by ICU's own configure. Firebird loads `lib/libicuuc.63.1.dylib`, found
# through the program's rpath to `_fb` as 71.1 was; the libraries name each other `@loader_path/…`, as Firebird's
# build names its 71.1, and are signed again (ad hoc) after the names are rewritten.
#
# 🛑 `--enable-rpath`, OR THE DATA LIBRARY IS THE STUB. Without it ICU 63 names a library by its bare file name, and
# pkgdata — which links the data library — reads that name's flag with the name cut off and glues the two
# (`-install_namelibicudata.63.dylib`): the link fails, make goes on, the 34 KB stub stays in its place, and Firebird
# finds no acceptable ICU (the nightly, 2026-12-04). With it every library is named by its full path, which the loop
# below rewrites; the rpath to the build folder it leaves is deleted there.
#
# Run from the repository root. Leaves ./fbkit (the kit) and ./fb5pkg (the unpacked package —
# package-macos.sh takes isql from it for its smoke test).
set -euo pipefail

curl -fsSL -o fb5.pkg "https://github.com/FirebirdSQL/firebird/releases/download/v5.0.4/Firebird-5.0.4.1812-0-macos-arm64.pkg"
pkgutil --expand-full fb5.pkg fb5pkg
res=fb5pkg/Firebird.pkg/Payload/Versions/A/Resources
mkdir -p fbkit
for item in lib plugins intl tzdata firebird.msg security5.fdb plugins.conf; do
  if [ -e "$res/$item" ]; then cp -a "$res/$item" fbkit/; fi
done
rm -rf fbkit/plugins/udr fbkit/plugins/libDefault_Profiler.dylib fbkit/plugins/libfbtrace.dylib \
       fbkit/plugins/libudr_engine.dylib fbkit/plugins/udr_engine.conf \
       fbkit/plugins/libfbSample* fbkit/plugins/fbSample*
cp src/engine/backend/databaseLayer/firebird/engine/dll/firebird.conf fbkit/

curl -fsSL -o icu63.tgz "https://github.com/unicode-org/icu/releases/download/release-63-1/icu4c-63_1-src.tgz"
echo "05c490b69454fce5860b7e8e2821231674af0a11d7ef2febea9a32512998cb9d  icu63.tgz" | shasum -a 256 -c -
mkdir -p icu63
tar -xzf icu63.tgz -C icu63
icu="$PWD/icu63/out"
(cd icu63/icu/source \
  && export MACOSX_DEPLOYMENT_TARGET=14.0 \
  && ./configure --prefix="$icu" --enable-rpath --disable-samples --disable-tests --disable-extras --disable-icuio \
       --disable-layoutex > ../../configure.log \
  && make -j"$(sysctl -n hw.ncpu)" > ../../make.log \
  && make install > ../../install.log) \
  || { echo "::error::ICU 63.1 did not build"; tail -n 50 icu63/configure.log icu63/make.log icu63/install.log; exit 1; }
# A pkgdata that fails does not fail make: the data library would be the stub, and only Firebird would say so.
if [ "$(stat -f%z "$icu/lib/libicudata.63.1.dylib")" -lt 1000000 ]; then
  echo "::error::ICU 63.1's data library is the stub - pkgdata did not link the data:"
  ls -la "$icu/lib"
  tail -n 50 icu63/make.log
  exit 1
fi
rm -f fbkit/lib/libicu*
for lib in libicudata libicuuc libicui18n; do
  cp -a "$icu/lib/$lib.63.1.dylib" "$icu/lib/$lib.63.dylib" fbkit/lib/
  install_name_tool -id "@rpath/lib/$lib.63.dylib" \
    -change "$icu/lib/libicudata.63.dylib" "@loader_path/libicudata.63.dylib" \
    -change "$icu/lib/libicuuc.63.dylib" "@loader_path/libicuuc.63.dylib" "fbkit/lib/$lib.63.1.dylib"
  if otool -l "fbkit/lib/$lib.63.1.dylib" | grep -qF "path $icu/lib "; then
    install_name_tool -delete_rpath "$icu/lib" "fbkit/lib/$lib.63.1.dylib"
  fi
  if otool -L "fbkit/lib/$lib.63.1.dylib" | grep -qF "$icu"; then
    echo "::error::$lib.63.1.dylib still names the folder it was built in:"
    otool -L "fbkit/lib/$lib.63.1.dylib"
    exit 1
  fi
  codesign --force --sign - "fbkit/lib/$lib.63.1.dylib"
done
ls -la fbkit fbkit/lib fbkit/plugins
