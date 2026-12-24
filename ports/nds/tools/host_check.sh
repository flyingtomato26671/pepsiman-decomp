#!/bin/bash
# Parse-check the game's C against psyz's headers plus ports/nds/compat.
# usage: ports/nds/tools/host_check.sh PSYZ_DIR [--link]
#   --link: also compile each unit to an object and list the symbols still
#           undefined (what ports/nds/src/stubs.c must provide)
set -u
PSYZ=${1:?path to a psyz checkout}
cd "$(dirname "$0")/../../.."
INC="-I ports/nds/compat -I include -I $PSYZ/psyz/include -I src"
total=0
for f in src/*.c src/ovl/ovl*.c; do
  n=$(gcc -std=gnu89 -w -fsyntax-only -DHOST_BUILD $INC "$f" 2>&1 | grep -c error)
  total=$((total + n))
  [ "$n" -gt 0 ] && echo "$n $f"
done
echo "$total errors in total"
if [ "${2:-}" = "--link" ]; then
  T=$(mktemp -d)
  for f in src/*.c src/ovl/ovl*.c; do
    gcc -std=gnu89 -w -c -DHOST_BUILD $INC "$f" -o "$T/$(basename "$f").o" 2>/dev/null
  done
  nm -u "$T"/*.o | grep " U " | awk '{print $2}' | sort -u > "$T/und"
  nm --defined-only "$T"/*.o | awk 'NF==3{print $3}' | sort -u > "$T/def"
  comm -23 "$T/und" "$T/def"
  rm -rf "$T"
fi
