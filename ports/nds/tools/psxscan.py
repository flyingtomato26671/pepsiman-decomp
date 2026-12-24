#!/usr/bin/env python3
"""Reads the user's SLPS_017.62 and config/symbols, and reports what the DS
port has to relocate: the 32-bit words in the data sections that look like
PlayStation addresses. Output is numbers only (no game bytes), safe to paste.

usage: python3 -I ports/nds/tools/psxscan.py [disk/SLPS_017.62]
"""
import re
import struct
import sys

BASE = 0x80010000
HDR = 0x800
END = 0x800FAE80  # end of .bss
# (name, start, end) in vram, from docs/CONTRIBUTING.md
REGIONS = [
    ("rodata", 0x80010000, 0x8001316C),
    ("text", 0x8001316C, 0x80072484),
    ("data", 0x80072484, 0x800954C4),
    ("sdata", 0x800954C4, 0x800956D0),
]
BSS = ("bss", 0x800956D0, END)


def region(a):
    for n, s, e in REGIONS + [BSS]:
        if s <= a < e:
            return n
    return None


def load_symbols(path="config/symbols.slps01762.pepsiman.txt"):
    syms = {}
    pat = re.compile(r"^(\w+)\s*=\s*(0x[0-9A-Fa-f]+);\s*(?://\s*(.*))?")
    for line in open(path):
        m = pat.match(line)
        if m:
            syms[int(m.group(2), 16)] = (m.group(1), m.group(3) or "")
    return syms


def main():
    exe = sys.argv[1] if len(sys.argv) > 1 else "disk/SLPS_017.62"
    data = open(exe, "rb").read()
    print("file size 0x%X" % len(data), "magic", data[:8])
    syms = load_symbols()
    funcs = {a for a, (n, c) in syms.items() if "type:func" in c}
    by_region = {}
    for a in syms:
        by_region[region(a)] = by_region.get(region(a), 0) + 1
    print("symbols per region:", by_region, "functions:", len(funcs))

    for name, s, e in REGIONS:
        if name == "text":
            continue
        counts = {}
        examples = {}
        off = s - BASE + HDR
        last = min(e - BASE + HDR, len(data))
        for o in range(off, last - 3, 4):
            (w,) = struct.unpack_from("<I", data, o)
            if BASE <= w < END:
                tgt = region(w)
                exact = w in syms
                kind = (tgt, "func" if w in funcs else ("sym" if exact else "mid"))
                counts[kind] = counts.get(kind, 0) + 1
                if kind[1] == "mid" and len(examples.setdefault(kind, [])) < 6:
                    examples[kind].append((hex(o - HDR + BASE), hex(w)))
        print("\n== words in %s that point into the image ==" % name)
        for k in sorted(counts):
            print("  ->%-7s %-5s %6d" % (k[0], k[1], counts[k]))
        for k, v in examples.items():
            print("  examples of mid-symbol", k, v)


if __name__ == "__main__":
    main()
