#!/usr/bin/env bash
# Refuse a Firebird kit that does not read the strings of the example bases.
#
# Usage: read-bases.sh <kit with bin/isql> <examples>
#
# ⭐ A BASE KEEPS ITS STRINGS' UNICODE ORDER UNDER THE ICU THAT REGISTERED IT, and Firebird refuses that order under
# another - at the first query, not at the open: the demo opened a base made on Windows and refused every query on
# Debian 12 (2026-12-04). So every kit carries ICU 63.1 (firebird-kit-linux.sh, firebird-kit-macos.sh), and the
# sys.fdb of each base of <examples> is copied and asked one comparison in that order, through the kit as the package
# lays it out and Firebird's own isql put into it: package-bases.sh asks the Linux kit the demo runs, package-macos.sh
# the Mac one. A base is what package-bases.sh packs — a folder with an infobase.conf: a folder without one is not
# packed, and is not asked. A base kept as its unload (database.osv) has no sys.fdb until package-bases.sh makes one,
# under this kit: it is asked then, and package-macos.sh passes it by.
set -euo pipefail

fb="$1"
examples="$2"
check="$(mktemp -d)"
cat > "$check/read.sql" <<'SQL'
SELECT COUNT(*) AS READ_ FROM RDB$DATABASE WHERE _UTF8 'a' COLLATE UNICODE < _UTF8 'b';
SQL

for conf in "$examples"/*/infobase.conf; do
  fdb="$(dirname "$conf")/sys.fdb"
  [ -e "$fdb" ] || continue
  name="$(basename "$(dirname "$fdb")")"
  cp "$fdb" "$check/sys.fdb"
  if ! FIREBIRD="$fb" "$fb/bin/isql" -q -user SYSDBA -i "$check/read.sql" "$check/sys.fdb" > "$check/out.txt" 2>&1 \
     || ! grep -Eq '^[[:space:]]*1[[:space:]]*$' "$check/out.txt"; then
    echo "::error::$name: this Firebird does not read the base's strings:"
    cat "$check/out.txt"
    exit 1
  fi
  echo "reads its strings: $name"
  rm -f "$check/sys.fdb"
done
rm -rf "$check"
