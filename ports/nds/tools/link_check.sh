#!/bin/bash
# Cross-compiles every source the DS build uses with zig cc (pip install ziglang)
# for ARM, links them against musl and reports the symbols still undefined.
# Only libnds symbols may remain. Needs a psyz checkout (fetch_psyz.sh) and
# build/gen (make gen) or, for a dry run, FAKE_EXE=file.
# usage: ports/nds/tools/link_check.sh [PSYZ_DIR]
set -u
cd "$(dirname "$0")/../../.."
PSYZ=$(cd "${1:-ports/nds/psyz}" && pwd)
T=${TMPDIR:-/tmp}/ds_link_check; rm -rf "$T"; mkdir -p "$T"
ZC="python3 -m ziglang cc -target thumb-linux-musleabi -mcpu=arm946e_s"
GF="-std=gnu89 -w -O2 -D__psyz -DHOST_BUILD -I ports/nds/compat -I include -I $PSYZ/psyz/include -I src -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-implicit-function-declaration -Wno-return-mismatch"
PF="-std=gnu11 -w -O2 -D__psyz -I ports/nds/compat -I $PSYZ/psyz/include -I $PSYZ/psyz/src -I $PSYZ/psyz/src/psyz -I $PSYZ/decomp/include -I $PSYZ/decomp/src"
fail=0
for f in src/*.c; do
  X=; [ "$f" = src/main.c ] && X=-Dmain=pepsi_main
  $ZC $GF $X -c "$f" -o "$T/$(echo "$f" | tr / _).o" 2>"$T/err" || { echo "FAIL $f"; head -3 "$T/err"; fail=1; }
done
# overlays: raw, renamed per overlay, dispatcher
mkdir -p "$T/raw" "$T/ovl"
for f in src/ovl/ovl[0-9]*.c; do
  $ZC $GF -c "$f" -o "$T/raw/$(basename "${f%.c}").o" 2>"$T/err" || { echo "FAIL $f"; head -3 "$T/err"; fail=1; }
done
for f in psyz/src/psyz/libgte.c psyz/src/psyz/libgte_sw_sqrt.c decomp/src/libgte/ratan.c decomp/src/libgte/msc02.c decomp/src/libc2/rand.c; do
  $ZC $PF -c "$PSYZ/$f" -o "$T/psyz_$(basename "$f").o" 2>"$T/err" || { echo "FAIL $f"; head -3 "$T/err"; fail=1; }
done
for f in ports/nds/src/pq_*.c; do $ZC $GF -I ports/nds/src -c "$f" -o "$T/$(basename "$f").o" 2>"$T/err" || { echo "FAIL $f"; head -5 "$T/err"; fail=1; }; done
$ZC $GF -I ports/nds/src -c ports/nds/src/psyq_stubs.c -o "$T/stubs.o" 2>"$T/err" || { echo "FAIL stubs"; head -5 "$T/err"; fail=1; }
$ZC $GF -I ports/nds/src -c ports/nds/src/ds_main.c -o "$T/ds_main.o" 2>/dev/null || true
[ $fail = 1 ] && exit 1
python3 -I ports/nds/tools/ovlgen.py --nm llvm-nm --out "$T/ovl" --ovl "$T"/raw/*.o --other "$T"/*.o
for o in "$T"/raw/*.o; do llvm-objcopy --redefine-syms="$T/ovl/redef_$(basename "$o").txt" "$o" "$T/ovl_$(basename "$o")"; done
sed '/^\.syntax/d' "$T/ovl/dispatch.s" > "$T/ovl/d.s"
python3 -m ziglang cc -target arm-linux-musleabi -mcpu=arm946e_s -c "$T/ovl/d.s" -o "$T/dispatch.o" 2>&1 | head -3
# globals the C defines: datagen leaves those to the C
llvm-nm -S --defined-only "$T"/*.o | awk 'NF==4 && $3 ~ /^[A-Z]$/ {print $4, $2}' > "$T/cdefs.txt"
python3 -I ports/nds/tools/datagen.py --exe "${FAKE_EXE:-disk/SLPS_017.62}" --out ports/nds/build/gen --cdefs "$T/cdefs.txt" | head -2
for s in psxdata; do
  sed '/^\.syntax/d' ports/nds/build/gen/$s.s > "$T/$s.s"
  (cd ports/nds/build/gen && $ZC -c "$T/$s.s" -o "$T/$s.o") 2>"$T/err" || { echo "FAIL $s"; head -3 "$T/err"; fail=1; }
done
llvm-nm -u "$T"/*.o | grep " U " | awk '{print $2}' | sort -u > "$T/und"
llvm-nm --defined-only "$T"/*.o | awk 'NF==3{print $3}' | sort -u > "$T/def"
echo "undefined after the link (libnds, newlib, compiler runtime only is fine):"
comm -23 "$T/und" "$T/def" | tr '\n' ' '; echo
# a static test image for tools/emu/run.py (ds_disc.c and ds_main.c need libnds: the shim replaces them)
if [ -n "${EMU:-}" ]; then
  rm -f "$T/ds_main.o" "$T/ds_disc.o"
  python3 -m ziglang cc -target arm-linux-musleabi -mcpu=arm946e_s -static -w -fno-sanitize=undefined -O1 -Wl,-e,pepsi_main -Wl,--wrap=LoadOverlay -Wl,--wrap=PlayMovie \
    -o "$T/game.elf" "$T"/*.o ports/nds/tools/emu/shim.c 2>&1 | grep -v "^>>>\|warning" | head -5
  echo "emu image: $T/game.elf"
fi
