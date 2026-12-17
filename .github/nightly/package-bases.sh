#!/usr/bin/env bash
# Pack the example bases into the nightly's bases tarball.
#
# Usage: package-bases.sh <examples> <programs> <out.tar.gz>
#
# What goes in: every folder of <examples> that holds an infobase.conf - that file is what makes a folder a base -
# as bases/<folder>/, whole. The demo server (tools/demo-server) publishes each one under its folder's name.
#
# ⭐ A BASE MAY COME AS ITS UNLOAD (database.osv, the studio's Administration → Save) instead of its sys.fdb: a base's
# sys.fdb is hundreds of megabytes, its unload a few, and GitHub takes no file over 100 MB (the demo, 2026-12-17: 308 MB,
# unloaded 6.6). Such a base is MADE here, by the studio of <programs> (package-linux.sh's oes/) - `appstudio
# --load-database`, under xvfb, a GTK program - with tonight's engine and the kit's Firebird and ICU, and packed as its
# sys.fdb, the unload left behind.
#
# ⭐ THE BASES TRAVEL WITH THE PROGRAMS OF THE SAME COMMIT. A base that needs tonight's engine lands in the commit
# that brings the engine, and the nightly packs both from it - so a server that takes them from one release never
# opens a base with a build that does not know it.
#
# It REFUSES rather than packs nothing: a release with no bases would leave the demo with nothing to show.
#
# ⭐ AND IT REFUSES A FILE BASE THIS RELEASE'S FIREBIRD DOES NOT READ THE STRINGS OF (read-bases.sh), through the kit
# the workflow laid out (fbkit/) and Firebird's own isql (fb5root/) - a base made here as well. Run after
# firebird-kit-linux.sh and package-linux.sh.
set -euo pipefail

examples="$1"
programs="$2"
out="$3"
stage="$PWD/bases"

rm -rf "$stage"
mkdir -p "$stage"

count=0
for conf in "$examples"/*/infobase.conf; do
  [ -e "$conf" ] || continue
  name="$(basename "$(dirname "$conf")")"
  cp -a "$(dirname "$conf")" "$stage/$name"
  if [ ! -e "$stage/$name/sys.fdb" ] && [ -e "$stage/$name/database.osv" ]; then
    if ! xvfb-run -a -s "-screen 0 1280x800x24" "$programs/appstudio" --file="$stage/$name" \
         --load-database="$stage/$name/database.osv"; then
      echo "::error::$name: the base was not made from its unload - the studio's journal says why:"
      journal="$(ls -t "$programs"/journal/appstudio_*.log 2>/dev/null | head -n 1 || true)"
      [ -n "$journal" ] && tail -n 80 "$journal"
      exit 1
    fi
    rm -f "$stage/$name/database.osv"
    echo "made from its unload: $name"
  fi
  [ -e "$stage/$name/sys.fdb" ] || { echo "::error::$name: no sys.fdb and no database.osv"; exit 1; }
  echo "base: $name"
  count=$((count + 1))
done
[ "$count" -gt 0 ] || { echo "::error::No base in $examples - no folder holds an infobase.conf"; exit 1; }

check="$(mktemp -d)"
cp -a fbkit "$check/_fb"
mkdir -p "$check/_fb/bin"
cp -a fb5root/opt/firebird/bin/isql "$check/_fb/bin/isql"
bash "$(dirname "${BASH_SOURCE[0]}")/read-bases.sh" "$check/_fb" "$stage"
rm -rf "$check"

tar -czf "$out" -C "$PWD" bases
ls -la "$out"
