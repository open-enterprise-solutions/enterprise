#!/usr/bin/env bash
# The Firebird 5 kit for Linux x64 or arm64 (the machine it runs on decides) — the official build, PINNED,
# laid out as Firebird's own tree (lib/, plugins/, intl/, tzdata/, firebird.msg, …) in ./fbkit. A program
# finds it as `_fb/` beside itself and loads `_fb/lib/libfbclient.so.2` by path (firebirdInterface.cpp);
# the kit's libraries find each other through `$ORIGIN/../lib`.
#
# ONE KIT FOR TWO USERS: the nightly package ships it (nightly.yml), and the CI job that runs the tests
# against a live Firebird lays it out beside the test binary (ci.yml, tests-firebird) — so what the tests
# ran on is what the package carries.
#
# The one library the kit does not carry is libtommath, which Ubuntu does not install by default; it is
# taken from the runner's own package and put beside the kit's libraries. The plugins the Windows kit leaves
# out (profiler, trace, UDR) are left out here too, and firebird.conf is the Windows kit's own —
# SuperClassic, so two programs can open one base.
#
# ⭐ ICU 63.1 GOES INTO THE KIT, as the Windows kit carries it (icu*63.dll). A base registers its UNICODE
# collation under the ICU that made it (COLL-VERSION 153.88 for 63.1), and Firebird refuses that collation
# under any other - at the first query, not at the open. The official Linux build carries no ICU and took
# the system's, so a base made on Windows read no string on Debian 12 (the demo, 2026-12-04). Firebird asks
# for 63.1 first, its "favorite" (getConversionICU), by the names libicuuc.so.63.1 / libicui18n.so.63.1,
# through its own `$ORIGIN/../lib`; the three libraries find each other by `$ORIGIN` (patchelf). Taken as
# released: Debian 10's libicu63, pinned by its hash.
#
# Run from the repository root. Needs patchelf. Leaves ./fbkit (the kit) and ./fb5root (the unpacked build —
# package-linux.sh takes isql from it for its smoke test).
set -euo pipefail

case "$(uname -m)" in
  x86_64)  arch=x64;   triplet=x86_64-linux-gnu;  deb=amd64; icu_sha256=38f65aaec4ee088f65330cf636c1cd6edef38109c80559836ecf38e2390a5761 ;;
  aarch64) arch=arm64; triplet=aarch64-linux-gnu; deb=arm64; icu_sha256=6f68c1514e49692dc88c3adb3f3dbac4a8c8a9ca2cbebf6320f7c3836b7a5a8d ;;
  *)       echo "::error::No Firebird kit for $(uname -m)"; exit 1 ;;
esac
build="Firebird-5.0.4.1812-0-linux-$arch"

curl -fsSL -o fb5.tar.gz "https://github.com/FirebirdSQL/firebird/releases/download/v5.0.4/$build.tar.gz"
tar xzf fb5.tar.gz
mkdir -p fb5root fbkit
tar xzf "$build/buildroot.tar.gz" -C fb5root
fb=fb5root/opt/firebird
cp -a "$fb/lib" "$fb/plugins" "$fb/intl" "$fb/tzdata" "$fb/firebird.msg" "$fb/security5.fdb" "$fb/plugins.conf" fbkit/
rm -rf fbkit/plugins/udr fbkit/plugins/libDefault_Profiler.so fbkit/plugins/libfbtrace.so \
       fbkit/plugins/libudr_engine.so fbkit/plugins/udr_engine.conf
cp src/engine/backend/databaseLayer/firebird/engine/dll/firebird.conf fbkit/
apt-get download libtommath1
dpkg-deb -x libtommath1_*.deb tommath
cp -a "tommath/usr/lib/$triplet"/libtommath.so.1* fbkit/lib/
icu_deb="libicu63_63.1-6+deb10u3_$deb.deb"
curl -fsSL -o "$icu_deb" "https://archive.debian.org/debian/pool/main/i/icu/$icu_deb"
echo "$icu_sha256  $icu_deb" | sha256sum -c -
dpkg-deb -x "$icu_deb" icu63
for lib in libicudata libicuuc libicui18n; do
  cp -a "icu63/usr/lib/$triplet/$lib.so.63.1" "icu63/usr/lib/$triplet/$lib.so.63" fbkit/lib/
  patchelf --set-rpath '$ORIGIN' "fbkit/lib/$lib.so.63.1"
done
ls -la fbkit fbkit/lib fbkit/plugins
