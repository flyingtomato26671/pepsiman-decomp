#!/usr/bin/env python3
"""Runs the DS port's game side (pepsi_main) in a Unicorn ARM emulator, with
the DS layer replaced by no-ops, and reports the first bad memory access with
the function it happened in. A stand-in for hardware while there is none:
no libnds, no GX, no CD; only the game's code on the stubs.

usage: python3 -I run.py game.elf [max_vblanks]
"""
import sys
from elftools.elf.elffile import ELFFile
from unicorn import *
from unicorn.arm_const import *

elf = ELFFile(open(sys.argv[1], "rb"))
maxv = int(sys.argv[2]) if len(sys.argv) > 2 else 600
mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
PAGE = 0x1000
def mapr(lo, hi):
    lo &= ~(PAGE - 1); hi = (hi + PAGE - 1) & ~(PAGE - 1)
    try: mu.mem_map(lo, hi - lo)
    except UcError: pass
for seg in elf.iter_segments():
    if seg["p_type"] != "PT_LOAD": continue
    lo, hi = seg["p_vaddr"], seg["p_vaddr"] + seg["p_memsz"]
    # merge with neighbours already mapped
    lo_p, hi_p = lo & ~(PAGE-1), (hi + PAGE - 1) & ~(PAGE-1)
    for a in range(lo_p, hi_p, PAGE):
        try: mu.mem_map(a, PAGE)
        except UcError: pass
    mu.mem_write(lo, seg.data())
syms = {}
for s in elf.get_section_by_name(".symtab").iter_symbols():
    if s["st_info"]["type"] in ("STT_FUNC", "STT_OBJECT") and s.name:
        syms[s.name] = s["st_value"] & ~1
funcs = sorted((v, k) for k, v in syms.items())
import bisect
def where(a):
    i = bisect.bisect_right([f[0] for f in funcs], a) - 1
    return "%s+0x%x" % (funcs[i][1], a - funcs[i][0]) if i >= 0 else "?"
STACK = 0x0A000000
mu.mem_map(STACK - 0x100000, 0x100000)
HALT = 0x0B000000
mu.mem_map(HALT, PAGE)
mu.mem_write(HALT, b"\xfe\xe7")  # b .
mu.reg_write(UC_ARM_REG_SP, STACK - 16)
mu.reg_write(UC_ARM_REG_LR, HALT | 1)
vb = [0]
def code(uc, addr, size, ud):
    if addr == syms["dsPortWaitVBlank"]:
        vb[0] += 1
        if vb[0] >= maxv:
            uc.emu_stop()
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR) & ~1)
        # return to the caller, Thumb
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
mu.hook_add(UC_HOOK_CODE, code, begin=syms["dsPortWaitVBlank"], end=syms["dsPortWaitVBlank"] + 2)
minsp = [STACK]
deep = {}
def sp_watch(uc, addr, size, ud):
    sp = uc.reg_read(UC_ARM_REG_SP)
    if sp < minsp[0]:
        minsp[0] = sp
        deep["at"] = where(addr)
mu.hook_add(UC_HOOK_CODE, sp_watch)
def bad(uc, access, addr, size, value, ud):
    pc = uc.reg_read(UC_ARM_REG_PC)
    print("BAD ACCESS type=%d addr=0x%08x size=%d  pc=0x%08x (%s) lr=%s" % (access, addr, size, pc, where(pc), where(uc.reg_read(UC_ARM_REG_LR))))
    return False
mu.hook_add(UC_HOOK_MEM_UNMAPPED, bad)
frames = []
def gm():
    try:
        return int.from_bytes(mu.mem_read(syms["gGameMode"], 2), "little")
    except Exception:
        return -1
try:
    mu.emu_start(syms["pepsi_main"] | 1, HALT, count=400_000_000)
except UcError as e:
    print("stopped:", e, "pc", where(mu.reg_read(UC_ARM_REG_PC)))
print("deepest stack: %d bytes (in %s)" % (STACK - 16 - minsp[0], deep.get("at")))
print("vblanks reached:", vb[0], " gGameMode:", gm())
