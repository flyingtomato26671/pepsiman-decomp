#!/bin/bash
# Parse-check the game's C against psyz's headers (HOST_BUILD). Reports the
# errors per unit; the libgs ones are expected until compat/libgs.h exists.
# usage: ports/nds/tools/host_check.sh PSYZ_DIR
set -u
PSYZ=${1:?path to a psyz checkout}
cd "$(dirname "$0")/../../.."
total=0
for f in src/*.c src/ovl/ovl*.c; do
  n=$(gcc -std=gnu89 -w -fsyntax-only -DHOST_BUILD -I include -I "$PSYZ/psyz/include" -I src "$f" 2>&1 | grep -c error)
  total=$((total + n))
  [ "$n" -gt 0 ] && echo "$n $f"
done
echo "$total errors in total"
