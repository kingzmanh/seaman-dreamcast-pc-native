#!/usr/bin/env python3
"""recompsh4.py - static recompiler: Hitachi SH-4 machine code -> C (one C function per SH-4 function).

usage: recompsh4.py BIN OUTDIR [options]
  --base ADDR        load address of BIN (default 0x8C010000)
  --entry ADDR       entry point(s), repeatable (default: base)
  --names FILE       'ADDR NAME ...' lines (dcsig output, our lists): seeds + comments
  --seeds FILE       extra function entries, one hex address per line (missing-code log works too)
  --replace FILE     'ADDR c_name' lines: calls to ADDR go to our native C function c_name(sh4_t*)
  --per-file N       functions per generated .c file (default 300)
  --no-ptr-scan      do not seed functions from aligned words that point at a plausible function start

Output: OUTDIR/sh4_funcs.h (prototypes), OUTDIR/sh4_table.c (address -> function table, sorted),
OUTDIR/sh4_code_NNN.c, OUTDIR/recomp_report.txt (functions, jump tables, unresolved jumps).

Model (see sh4rt.h): the CPU state lives in sh4_t; a call (bsr/jsr) is a C call, rts is a C return.
Branch delay slots are emitted in place with the branch condition/target taken first. Indirect jumps
that are switch tables become C switches; any other indirect jump goes through sh4_dispatch(), which
calls the function compiled for that address (missing addresses are logged by the runtime and fed
back with --seeds). FPSCR.PR/SZ are tracked per instruction; where they are not known the code
tests them at run time.
"""
import argparse
import os
import struct
import sys
from collections import defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from sh4dis import decode  # noqa: E402

SYSR = {0: 'mach', 1: 'macl', 2: 'pr', 5: 'fpul', 6: 'fpscr'}
CTRL = {0: 'sr', 1: 'gbr', 2: 'vbr', 3: 'ssr', 4: 'spc', 6: 'sgr', 7: 'dbr'}
UNKNOWN = None


class Image:
    def __init__(self, data, base):
        self.data, self.base, self.end = data, base, base + len(data)

    def ok(self, a, n=2):
        return self.base <= a and a + n <= self.end

    def u16(self, a):
        return struct.unpack_from('<H', self.data, a - self.base)[0]

    def u32(self, a):
        return struct.unpack_from('<I', self.data, a - self.base)[0]

    def s16(self, a):
        return struct.unpack_from('<h', self.data, a - self.base)[0]

    def s8(self, a):
        return struct.unpack_from('<b', self.data, a - self.base)[0]

    def insn(self, a):
        return decode(self.u16(a), a)


# ---------------------------------------------------------------- register effects

def gpr_dests(i):
    """GPRs an instruction writes (conservative where unsure)."""
    op, n, m = i.op, i.n, i.m
    if op in ('mov', 'mov_imm', 'mov.l_pcrel', 'mov.w_pcrel', 'add', 'add_imm', 'addc', 'addv', 'sub', 'subc', 'subv',
              'and', 'or', 'xor', 'not', 'neg', 'negc', 'extu.b', 'extu.w', 'exts.b', 'exts.w', 'swap.b', 'swap.w',
              'xtrct', 'shll', 'shal', 'shlr', 'shar', 'rotl', 'rotr', 'rotcl', 'rotcr', 'shll2', 'shll8', 'shll16',
              'shlr2', 'shlr8', 'shlr16', 'shad', 'shld', 'dt', 'movt', 'sts', 'stc', 'stc_bank', 'div1',
              'mov.b_ld', 'mov.w_ld', 'mov.l_ld', 'mov.l_ld_disp', 'mov.b_ld_r0', 'mov.w_ld_r0', 'mov.l_ld_r0'):
        return {n}
    if op in ('mov.b_post', 'mov.w_post', 'mov.l_post', 'mac.w', 'mac.l'):
        return {n, m}
    if op in ('mov.b_pre', 'mov.w_pre', 'mov.l_pre', 'sts.l', 'stc.l', 'stc.l_bank', 'fmov_pre'):
        return {n}
    if op in ('lds.l', 'ldc.l', 'ldc.l_bank', 'fmov_post'):
        return {m}
    if op in ('mova', 'mov.b_ld_disp_r0', 'mov.w_ld_disp_r0', 'mov.b_ld_gbr', 'mov.w_ld_gbr', 'mov.l_ld_gbr',
              'and_imm', 'or_imm', 'xor_imm'):
        return {0}
    if op in ('ldc', 'ldc.l') and i.imm == 0:      # ldc to SR may switch register banks
        return set(range(8))
    if op == 'illegal':
        return set(range(16))
    return set()


# ---------------------------------------------------------------- analysis

class Func:
    def __init__(self, entry):
        self.entry = entry
        self.insns = {}          # addr -> Insn (primary instructions and delay slots)
        self.slot = set()        # addresses decoded as delay slots
        self.primary = set()     # addresses reached as normal instructions
        self.labels = set()
        self.fall = {}           # addr of last insn of a run -> next addr it falls into (already visited)
        self.tables = {}         # branch addr -> list of targets
        self.consts = {}         # jsr/jmp addr -> resolved target
        self.mode = {}           # addr -> (pr, sz) with None = unknown
        self.errors = []


class Recomp:
    def __init__(self, img, names, replace):
        self.img, self.names, self.replace = img, names, replace
        self.entries = set()
        self.funcs = {}
        self.unresolved = []
        self.jump_tables = 0
        self.ptr_seeds = 0
        self.emit_replaced = False
        self.scan_data_pointers = True

    def plausible_code(self, a):
        if not self.img.ok(a, 4) or a & 1:
            return False
        for k in range(6):
            if not self.img.ok(a + 2 * k):
                return False
            i = self.img.insn(a + 2 * k)
            if i.op == 'illegal':
                return False
            if i.kind in ('ret', 'branch', 'jump'):
                return True
        return True

    # backward scan for the value of a register just before addr (same straight-line run only)
    def reg_value(self, f, addr, reg, depth=0):
        a = addr - 2
        for _ in range(24):
            if a not in f.insns or a in f.slot and a not in f.primary:
                return None
            i = f.insns[a]
            if i.delay and a != addr - 2:
                return None
            if reg in gpr_dests(i):
                if i.op == 'mov.l_pcrel' and self.img.ok(i.target, 4):
                    return self.img.u32(i.target)
                if i.op == 'mov.w_pcrel' and self.img.ok(i.target, 2):
                    return self.img.s16(i.target) & 0xFFFFFFFF
                if i.op == 'mova':
                    return i.target
                if i.op == 'mov_imm':
                    return i.imm & 0xFFFFFFFF
                if i.op == 'mov' and depth < 4:
                    return self.reg_value(f, a, i.m, depth + 1)
                return None
            if a in f.labels:
                return None
            a -= 2
        return None

    def find_writer(self, f, addr, reg):
        a = addr - 2
        for _ in range(24):
            if a not in f.insns:
                return None, None
            i = f.insns[a]
            if reg in gpr_dests(i):
                return a, i
            if a in f.labels:
                return None, None
            a -= 2
        return None, None

    def jump_table(self, f, addr, ins):
        """SHC switch: mova tbl,r0 ; [shll/add/ext...] ; mov.x @(r0,rk),rn ; [shll...] ; braf rn | add r0,rn ; jmp @rn."""
        reg = ins.m
        post = []
        a = addr
        rel_base = addr + 4 if ins.op == 'braf' else None
        for _ in range(6):
            wa, w = self.find_writer(f, a, reg)
            if w is None:
                return None
            if w.op in ('shll', 'shll2') or (w.op == 'add' and w.m == w.n == reg) or w.op in ('extu.b', 'extu.w', 'exts.b', 'exts.w'):
                post.append(w.op if w.op != 'add' else 'shll')
                a = wa
                continue
            if w.op == 'add' and ins.op == 'jmp' and w.n == reg and rel_base is None:
                base = self.reg_value(f, wa, w.m)
                if base is None:
                    return None
                rel_base = base
                a = wa
                continue
            if w.op in ('mov.b_ld_r0', 'mov.w_ld_r0', 'mov.l_ld_r0'):
                size = {'mov.b_ld_r0': 1, 'mov.w_ld_r0': 2, 'mov.l_ld_r0': 4}[w.op]
                # @(r0,rm): the table base is whichever of the two registers holds a known address
                tbl = self.reg_value(f, wa, w.m) if w.m != 0 else None
                if tbl is None or not self.img.ok(tbl, size):
                    tbl = self.reg_value(f, wa, 0)
                if tbl is None or not self.img.ok(tbl, size):
                    return None
                break
            return None
        else:
            return None
        bound = self.switch_bound(f, wa)
        targets, k, lowest = [], 0, None
        while k < 1024:
            ea = tbl + k * size
            if not self.img.ok(ea, size):
                break
            if bound is None and lowest is not None and ea >= lowest:
                break
            if bound is not None and k >= bound:
                break
            v = {1: self.img.s8, 2: self.img.s16, 4: self.img.u32}[size](ea)
            for p in reversed(post):
                if p == 'shll':
                    v = (v << 1)
                elif p == 'shll2':
                    v = (v << 2)
                elif p == 'extu.b':
                    v &= 0xFF
                elif p == 'extu.w':
                    v &= 0xFFFF
            if rel_base is not None:
                t = (rel_base + v) & 0xFFFFFFFF
            else:
                t = v & 0xFFFFFFFF
            if t & 1 or not self.img.ok(t) or self.img.insn(t).op == 'illegal':
                break
            if rel_base is None and not (f.entry - 0x10000 <= t < f.entry + 0x10000):
                break
            targets.append(t)
            if t > tbl and (lowest is None or t < lowest):
                lowest = t
            k += 1
        return targets or None

    def switch_bound(self, f, addr):
        """cmp/hi or cmp/hs against a small constant just before the table load -> number of cases."""
        a = addr - 2
        for _ in range(12):
            if a not in f.insns:
                return None
            i = f.insns[a]
            if i.op in ('cmp/hi', 'cmp/hs'):
                v = self.reg_value(f, a, i.m)
                if v is not None and v < 4096:
                    return v + 1 if i.op == 'cmp/hi' else v
                return None
            if i.op == 'cmp/eq_imm':
                return None
            a -= 2
        return None

    def explore(self, entry):
        img = self.img
        f = Func(entry)
        state = {}
        stack = [(entry, (0, 0))]
        while stack:
            a, mode = stack.pop()
            prev = None
            while True:
                if a in state:
                    old = state[a]
                    merged = tuple(x if x == y else None for x, y in zip(old, mode))
                    if merged == old:
                        if prev is not None:
                            f.fall[prev] = a
                            f.labels.add(a)
                        break
                    mode = merged
                if not img.ok(a):
                    f.errors.append('runs out of the image at %08X' % a)
                    break
                ins = img.insn(a)
                state[a] = mode
                f.insns[a] = ins
                f.primary.add(a)
                f.mode[a] = mode
                if ins.op == 'illegal' and ins.word != 0x0000:
                    f.errors.append('illegal instruction %04X at %08X' % (ins.word, a))
                    break
                if ins.delay:
                    if not img.ok(a + 2):
                        f.errors.append('delay slot outside image at %08X' % a)
                        break
                    s = img.insn(a + 2)
                    f.insns.setdefault(a + 2, s)
                    f.slot.add(a + 2)
                    f.mode[a + 2] = self.after(mode, ins, f, a)
                    smode = self.after(mode, s, f, a + 2)
                else:
                    smode = None
                k = ins.kind
                if k == 'cbranch':
                    t = ins.target
                    nm = smode if ins.delay else mode
                    if t in self.entries and t != entry:
                        pass
                    else:
                        f.labels.add(t)
                        stack.append((t, nm))
                    prev, a, mode = (a + 2 if ins.delay else a), a + (4 if ins.delay else 2), nm
                    continue
                if k == 'branch':
                    t = ins.target
                    if not (t in self.entries and t != entry):
                        f.labels.add(t)
                        stack.append((t, smode))
                    break
                if k == 'call':
                    if ins.op == 'bsr':
                        self.entries.add(ins.target)
                    elif ins.op == 'jsr':
                        v = self.reg_value(f, a, ins.m)
                        if v is not None and self.plausible_code(v):
                            f.consts[a] = v
                            self.entries.add(v)
                    prev, a, mode = a + 2, a + 4, smode
                    continue
                if k == 'jump':
                    v = self.reg_value(f, a, ins.m) if ins.op == 'jmp' else None
                    if v is not None and self.plausible_code(v):
                        f.consts[a] = v
                        if v == entry or (f.entry <= v < a and v not in self.entries and False):
                            pass
                        self.entries.add(v)
                    else:
                        tb = self.jump_table(f, a, ins)
                        if tb:
                            f.tables[a] = tb
                            self.jump_tables += 1
                            for t in tb:
                                f.labels.add(t)
                                stack.append((t, smode))
                        else:
                            self.unresolved.append((entry, a, ins.text))
                    break
                if k in ('ret', 'rte'):
                    break
                if k == 'trap':
                    pass
                mode = self.after(mode, ins, f, a)
                prev, a = a, a + 2
        return f

    def after(self, mode, ins, f, a):
        pr, sz = mode
        if ins.op == 'fschg':
            return (pr, None if sz is None else sz ^ 1)
        if ins.op in ('lds', 'lds.l') and ins.imm == 6:
            v = self.reg_value(f, a, ins.m) if ins.op == 'lds' else None
            if v is not None:
                return ((v >> 19) & 1, (v >> 20) & 1)
            return (None, None)
        return mode

    def data_pointer_seeds(self):
        """words anywhere in the image that point into the code span at a spot no function covers yet and
        that decodes cleanly: functions reached only through pointer tables (methods, callbacks)."""
        covered = set()
        for f in self.funcs.values():
            covered.update(f.insns)
            covered.update(a + 1 for a in f.insns)
        if not covered:
            return 0
        lo, hi = min(covered), max(covered)
        new = 0
        data = self.img.data
        for off in range(0, len(data) - 3, 2):
            a = self.img.base + off
            if a in covered:
                continue
            v = struct.unpack_from('<I', data, off)[0]
            if v & 1 or not (lo <= v <= hi) or v in covered or v in self.entries:
                continue
            if self.plausible_code(v):
                self.entries.add(v)
                new += 1
        return new

    def run(self, max_rounds=60):
        done = set()
        for r in range(max_rounds):
            todo = sorted(self.entries - done)
            if not todo:
                if self.scan_data_pointers and self.data_pointer_seeds():
                    continue
                break
            for e in todo:
                done.add(e)
                if (e in self.replace and not self.emit_replaced) or not self.img.ok(e) or e & 1:
                    continue
                self.funcs[e] = self.explore(e)
        # second pass: re-explore with the final entry set so branches into other functions become tail calls
        for e in list(self.funcs):
            self.funcs[e] = self.explore(e)


# ---------------------------------------------------------------- code generation

def h(v):
    return '0x%08Xu' % (v & 0xFFFFFFFF)


def fname(a):
    return 'f_%08X' % a


class Gen:
    def __init__(self, rc):
        self.rc = rc
        self.img = rc.img

    def callee(self, t):
        if t in self.rc.replace:
            return self.rc.replace[t]
        if t in self.rc.funcs:
            return fname(t)
        return None

    def poll(self, t, a):
        """loop back-edges check for pending interrupts (SH4_POLL is empty unless the runtime wants it)"""
        return 'SH4_POLL(c); ' if t <= a else ''

    def call(self, t):
        c = self.callee(t)
        return '%s(c);' % c if c else 'sh4_dispatch(c, %s);' % h(t)

    def tail(self, t):
        return '%s return;' % self.call(t)

    def fpu(self, mode, which, a, b):
        """emit a if the FPSCR bit is 0, b if 1, runtime test if unknown."""
        bit = mode[0] if which == 'pr' else mode[1]
        if bit == 0:
            return a
        if bit == 1:
            return b
        return 'if (c->fpscr & %s) { %s } else { %s }' % ('FPSCR_PR' if which == 'pr' else 'FPSCR_SZ', b, a)

    def insn(self, f, a, i):
        """C for one non-branch instruction."""
        n, m = i.n, i.m
        R = lambda x: 'c->r[%d]' % x
        mode = f.mode.get(a, (None, None))
        op = i.op
        imm = i.imm
        if op == 'nop':
            return ''
        if op == 'mov':
            return '%s = %s;' % (R(n), R(m))
        if op == 'mov_imm':
            return '%s = %s;' % (R(n), h(imm))
        if op == 'mov.l_pcrel':
            return '%s = %s;' % (R(n), h(self.img.u32(i.target))) if self.img.ok(i.target, 4) else '%s = RD32(%s);' % (R(n), h(i.target))
        if op == 'mov.w_pcrel':
            return '%s = %s;' % (R(n), h(self.img.s16(i.target))) if self.img.ok(i.target, 2) else '%s = (uint32_t)(int16_t)RD16(%s);' % (R(n), h(i.target))
        if op == 'mova':
            return '%s = %s;' % (R(0), h(i.target))
        LD = {'b': '(uint32_t)(int8_t)RD8(%s)', 'w': '(uint32_t)(int16_t)RD16(%s)', 'l': 'RD32(%s)'}
        ST = {'b': 'WR8(%s, %s);', 'w': 'WR16(%s, %s);', 'l': 'WR32(%s, %s);'}
        SZ = {'b': 1, 'w': 2, 'l': 4}
        if op in ('mov.b_ld', 'mov.w_ld', 'mov.l_ld'):
            return '%s = %s;' % (R(n), LD[op[4]] % R(m))
        if op in ('mov.b_st', 'mov.w_st', 'mov.l_st'):
            return ST[op[4]] % (R(n), R(m))
        if op in ('mov.b_pre', 'mov.w_pre', 'mov.l_pre'):
            s = op[4]
            return '{ uint32_t a_ = %s - %d; %s %s = a_; }' % (R(n), SZ[s], ST[s] % ('a_', R(m)), R(n))
        if op in ('mov.b_post', 'mov.w_post', 'mov.l_post'):
            s = op[4]
            if n == m:
                return '%s = %s;' % (R(n), LD[s] % R(m))
            return '{ uint32_t a_ = %s; %s = a_ + %d; %s = %s; }' % (R(m), R(m), SZ[s], R(n), LD[s] % 'a_')
        if op in ('mov.b_st_r0', 'mov.w_st_r0', 'mov.l_st_r0'):
            return ST[op[4]] % ('%s + %s' % (R(n), R(0)), R(m))
        if op in ('mov.b_ld_r0', 'mov.w_ld_r0', 'mov.l_ld_r0'):
            return '%s = %s;' % (R(n), LD[op[4]] % ('%s + %s' % (R(m), R(0))))
        if op == 'mov.l_st_disp':
            return ST['l'] % ('%s + %d' % (R(n), i.disp), R(m))
        if op == 'mov.l_ld_disp':
            return '%s = %s;' % (R(n), LD['l'] % ('%s + %d' % (R(m), i.disp)))
        if op in ('mov.b_st_disp_r0', 'mov.w_st_disp_r0'):
            return ST[op[4]] % ('%s + %d' % (R(n), i.disp), R(0))
        if op in ('mov.b_ld_disp_r0', 'mov.w_ld_disp_r0'):
            return '%s = %s;' % (R(0), LD[op[4]] % ('%s + %d' % (R(m), i.disp)))
        if op in ('mov.b_st_gbr', 'mov.w_st_gbr', 'mov.l_st_gbr'):
            return ST[op[4]] % ('c->gbr + %d' % i.disp, R(0))
        if op in ('mov.b_ld_gbr', 'mov.w_ld_gbr', 'mov.l_ld_gbr'):
            return '%s = %s;' % (R(0), LD[op[4]] % ('c->gbr + %d' % i.disp))
        if op == 'movca.l':
            return ST['l'] % (R(n), R(0))
        # arithmetic
        if op == 'add':
            return '%s += %s;' % (R(n), R(m))
        if op == 'add_imm':
            return '%s += %s;' % (R(n), h(imm))
        if op == 'addc':
            return '{ uint32_t a_ = %s, s_ = a_ + %s, r_ = s_ + c->t; c->t = (a_ > s_) | (s_ > r_); %s = r_; }' % (R(n), R(m), R(n))
        if op == 'addv':
            return '{ uint32_t a_ = %s, b_ = %s, r_ = a_ + b_; c->t = ((~(a_ ^ b_) & (a_ ^ r_)) >> 31); %s = r_; }' % (R(n), R(m), R(n))
        if op == 'sub':
            return '%s -= %s;' % (R(n), R(m))
        if op == 'subc':
            return '{ uint32_t a_ = %s, s_ = a_ - %s, r_ = s_ - c->t; c->t = (a_ < s_) | (s_ < r_); %s = r_; }' % (R(n), R(m), R(n))
        if op == 'subv':
            return '{ uint32_t a_ = %s, b_ = %s, r_ = a_ - b_; c->t = (((a_ ^ b_) & (a_ ^ r_)) >> 31); %s = r_; }' % (R(n), R(m), R(n))
        if op == 'neg':
            return '%s = 0u - %s;' % (R(n), R(m))
        if op == 'negc':
            return '{ uint32_t t_ = 0u - %s, r_ = t_ - c->t; c->t = (0u < t_) | (t_ < r_); %s = r_; }' % (R(m), R(n))
        if op == 'dt':
            return '%s -= 1; c->t = (%s == 0);' % (R(n), R(n))
        cmps = {'cmp/eq': '%s == %s', 'cmp/hs': '%s >= %s', 'cmp/hi': '%s > %s',
                'cmp/ge': '(int32_t)%s >= (int32_t)%s', 'cmp/gt': '(int32_t)%s > (int32_t)%s'}
        if op in cmps:
            return 'c->t = (%s);' % (cmps[op] % (R(n), R(m)))
        if op == 'cmp/pz':
            return 'c->t = ((int32_t)%s >= 0);' % R(n)
        if op == 'cmp/pl':
            return 'c->t = ((int32_t)%s > 0);' % R(n)
        if op == 'cmp/eq_imm':
            return 'c->t = (%s == %s);' % (R(0), h(imm))
        if op == 'cmp/str':
            return '{ uint32_t x_ = %s ^ %s; c->t = !(x_ & 0xFF) || !(x_ & 0xFF00) || !(x_ & 0xFF0000) || !(x_ & 0xFF000000u); }' % (R(n), R(m))
        if op in ('and', 'or', 'xor'):
            return '%s %s= %s;' % (R(n), {'and': '&', 'or': '|', 'xor': '^'}[op], R(m))
        if op in ('and_imm', 'or_imm', 'xor_imm'):
            return '%s %s= %du;' % (R(0), {'and_imm': '&', 'or_imm': '|', 'xor_imm': '^'}[op], imm)
        if op == 'tst':
            return 'c->t = ((%s & %s) == 0);' % (R(n), R(m))
        if op == 'tst_imm':
            return 'c->t = ((%s & %du) == 0);' % (R(0), imm)
        if op in ('and.b_gbr', 'or.b_gbr', 'xor.b_gbr'):
            o = {'and.b_gbr': '&', 'or.b_gbr': '|', 'xor.b_gbr': '^'}[op]
            return '{ uint32_t a_ = c->gbr + %s; WR8(a_, RD8(a_) %s %du); }' % (R(0), o, imm)
        if op == 'tst.b_gbr':
            return 'c->t = ((RD8(c->gbr + %s) & %du) == 0);' % (R(0), imm)
        if op == 'tas.b':
            return '{ uint32_t a_ = %s; uint8_t v_ = RD8(a_); c->t = (v_ == 0); WR8(a_, v_ | 0x80); }' % R(n)
        if op == 'not':
            return '%s = ~%s;' % (R(n), R(m))
        if op == 'extu.b':
            return '%s = %s & 0xFF;' % (R(n), R(m))
        if op == 'extu.w':
            return '%s = %s & 0xFFFF;' % (R(n), R(m))
        if op == 'exts.b':
            return '%s = (uint32_t)(int8_t)%s;' % (R(n), R(m))
        if op == 'exts.w':
            return '%s = (uint32_t)(int16_t)%s;' % (R(n), R(m))
        if op == 'swap.b':
            return '{ uint32_t v_ = %s; %s = (v_ & 0xFFFF0000u) | ((v_ & 0xFF) << 8) | ((v_ >> 8) & 0xFF); }' % (R(m), R(n))
        if op == 'swap.w':
            return '{ uint32_t v_ = %s; %s = (v_ << 16) | (v_ >> 16); }' % (R(m), R(n))
        if op == 'xtrct':
            return '%s = (%s << 16) | (%s >> 16);' % (R(n), R(m), R(n))
        sh = {'shll': 'c->t = %(r)s >> 31; %(r)s <<= 1;', 'shal': 'c->t = %(r)s >> 31; %(r)s <<= 1;',
              'shlr': 'c->t = %(r)s & 1; %(r)s >>= 1;', 'shar': 'c->t = %(r)s & 1; %(r)s = (uint32_t)((int32_t)%(r)s >> 1);',
              'rotl': 'c->t = %(r)s >> 31; %(r)s = (%(r)s << 1) | c->t;', 'rotr': 'c->t = %(r)s & 1; %(r)s = (%(r)s >> 1) | (c->t << 31);',
              'rotcl': '{ uint32_t o_ = %(r)s >> 31; %(r)s = (%(r)s << 1) | c->t; c->t = o_; }',
              'rotcr': '{ uint32_t o_ = %(r)s & 1; %(r)s = (%(r)s >> 1) | (c->t << 31); c->t = o_; }',
              'shll2': '%(r)s <<= 2;', 'shll8': '%(r)s <<= 8;', 'shll16': '%(r)s <<= 16;',
              'shlr2': '%(r)s >>= 2;', 'shlr8': '%(r)s >>= 8;', 'shlr16': '%(r)s >>= 16;'}
        if op in sh:
            return sh[op] % {'r': R(n)}
        if op == 'shad':
            return '%s = sh4_shad(%s, %s);' % (R(n), R(n), R(m))
        if op == 'shld':
            return '%s = sh4_shld(%s, %s);' % (R(n), R(n), R(m))
        if op == 'movt':
            return '%s = c->t;' % R(n)
        if op == 'clrt':
            return 'c->t = 0;'
        if op == 'sett':
            return 'c->t = 1;'
        if op == 'clrmac':
            return 'c->mach = c->macl = 0;'
        if op == 'clrs':
            return 'c->s = 0;'
        if op == 'sets':
            return 'c->s = 1;'
        if op == 'mul.l':
            return 'c->macl = %s * %s;' % (R(n), R(m))
        if op == 'mulu.w':
            return 'c->macl = (uint32_t)(uint16_t)%s * (uint16_t)%s;' % (R(n), R(m))
        if op == 'muls.w':
            return 'c->macl = (uint32_t)((int32_t)(int16_t)%s * (int16_t)%s);' % (R(n), R(m))
        if op == 'dmulu.l':
            return '{ uint64_t p_ = (uint64_t)%s * %s; c->mach = (uint32_t)(p_ >> 32); c->macl = (uint32_t)p_; }' % (R(n), R(m))
        if op == 'dmuls.l':
            return '{ int64_t p_ = (int64_t)(int32_t)%s * (int32_t)%s; c->mach = (uint32_t)((uint64_t)p_ >> 32); c->macl = (uint32_t)p_; }' % (R(n), R(m))
        if op == 'mac.w':
            return 'sh4_macw(c, %d, %d);' % (n, m)
        if op == 'mac.l':
            return 'sh4_macl(c, %d, %d);' % (n, m)
        if op == 'div0u':
            return 'c->q = c->m = c->t = 0;'
        if op == 'div0s':
            return 'c->q = %s >> 31; c->m = %s >> 31; c->t = c->q ^ c->m;' % (R(n), R(m))
        if op == 'div1':
            return 'sh4_div1(c, %d, %d);' % (n, m)
        # system / control registers
        if op == 'sts':
            return '%s = %s;' % (R(n), 'c->fpscr' if imm == 6 else 'c->' + SYSR[imm])
        if op == 'sts.l':
            v = 'c->fpscr' if imm == 6 else 'c->' + SYSR[imm]
            return '{ uint32_t a_ = %s - 4; WR32(a_, %s); %s = a_; }' % (R(n), v, R(n))
        if op == 'lds':
            if imm == 6:
                return 'sh4_set_fpscr(c, %s);' % R(m)
            return 'c->%s = %s;' % (SYSR[imm], R(m))
        if op == 'lds.l':
            v = 'RD32(a_)'
            tgt = 'sh4_set_fpscr(c, %s);' % v if imm == 6 else 'c->%s = %s;' % (SYSR[imm], v)
            return '{ uint32_t a_ = %s; %s = a_ + 4; %s }' % (R(m), R(m), tgt)
        if op == 'stc':
            return '%s = %s;' % (R(n), 'sh4_get_sr(c)' if imm == 0 else 'c->' + CTRL[imm])
        if op == 'stc.l':
            v = 'sh4_get_sr(c)' if imm == 0 else 'c->' + CTRL[imm]
            return '{ uint32_t a_ = %s - 4; WR32(a_, %s); %s = a_; }' % (R(n), v, R(n))
        if op == 'ldc':
            return 'sh4_set_sr(c, %s);' % R(m) if imm == 0 else 'c->%s = %s;' % (CTRL[imm], R(m))
        if op == 'ldc.l':
            tgt = 'sh4_set_sr(c, RD32(a_));' if imm == 0 else 'c->%s = RD32(a_);' % CTRL[imm]
            return '{ uint32_t a_ = %s; %s = a_ + 4; %s }' % (R(m), R(m), tgt)
        if op == 'stc_bank':
            return '%s = c->rbank[%d];' % (R(n), m)
        if op == 'stc.l_bank':
            return '{ uint32_t a_ = %s - 4; WR32(a_, c->rbank[%d]); %s = a_; }' % (R(n), m, R(n))
        if op == 'ldc_bank':
            return 'c->rbank[%d] = %s;' % (n, R(m))
        if op == 'ldc.l_bank':
            return '{ uint32_t a_ = %s; %s = a_ + 4; c->rbank[%d] = RD32(a_); }' % (R(m), R(m), n)
        if op == 'pref':
            return 'sh4_pref(c, %s);' % R(n)
        if op in ('ocbi', 'ocbp', 'ocbwb', 'ldtlb'):
            return ''
        if op == 'sleep':
            return 'sh4_sleep(c);'
        if op == 'trapa':
            return 'sh4_trapa(c, %d, %s);' % (imm, h(a + 2))
        # FPU
        F = lambda x: 'c->fr.f[%d]' % x
        U = lambda x: 'c->fr.u[%d]' % x
        if op in ('fadd', 'fsub', 'fmul', 'fdiv'):
            o = {'fadd': '+', 'fsub': '-', 'fmul': '*', 'fdiv': '/'}[op]
            return self.fpu(mode, 'pr', '%s %s= %s;' % (F(n), o, F(m)),
                            'sh4_setdr(c, %d, sh4_getdr(c, %d) %s sh4_getdr(c, %d));' % (n & 14, n & 14, o, m & 14))
        if op in ('fcmp/eq', 'fcmp/gt'):
            o = '==' if op == 'fcmp/eq' else '>'
            return self.fpu(mode, 'pr', 'c->t = (%s %s %s);' % (F(n), o, F(m)),
                            'c->t = (sh4_getdr(c, %d) %s sh4_getdr(c, %d));' % (n & 14, o, m & 14))
        if op == 'fmov':
            return self.fpu(mode, 'sz', '%s = %s;' % (U(n), U(m)), 'sh4_fmov64(c, %d, %d);' % (n, m))
        if op in ('fmov_ld', 'fmov_ld_r0', 'fmov_post'):
            addr = R(m) if op != 'fmov_ld_r0' else '%s + %s' % (R(m), R(0))
            s32 = '%s = RD32(%s);' % (U(n), addr)
            s64 = 'sh4_fld64(c, %d, %s);' % (n, addr)
            if op == 'fmov_post':
                return self.fpu(mode, 'sz', '%s %s += 4;' % (s32, R(m)), '%s %s += 8;' % (s64, R(m)))
            return self.fpu(mode, 'sz', s32, s64)
        if op in ('fmov_st', 'fmov_st_r0'):
            addr = R(n) if op == 'fmov_st' else '%s + %s' % (R(n), R(0))
            return self.fpu(mode, 'sz', 'WR32(%s, %s);' % (addr, U(m)), 'sh4_fst64(c, %d, %s);' % (m, addr))
        if op == 'fmov_pre':
            return self.fpu(mode, 'sz', '{ uint32_t a_ = %s - 4; WR32(a_, %s); %s = a_; }' % (R(n), U(m), R(n)),
                            '{ uint32_t a_ = %s - 8; sh4_fst64(c, %d, a_); %s = a_; }' % (R(n), m, R(n)))
        if op == 'fsts':
            return '%s = c->fpul;' % U(n)
        if op == 'flds':
            return 'c->fpul = %s;' % U(m)
        if op == 'float':
            return self.fpu(mode, 'pr', '%s = (float)(int32_t)c->fpul;' % F(n), 'sh4_setdr(c, %d, (double)(int32_t)c->fpul);' % (n & 14))
        if op == 'ftrc':
            return self.fpu(mode, 'pr', 'c->fpul = sh4_ftrc(%s);' % F(m), 'c->fpul = sh4_ftrc_d(sh4_getdr(c, %d));' % (m & 14))
        if op == 'fneg':
            return self.fpu(mode, 'pr', '%s ^= 0x80000000u;' % U(n), '%s ^= 0x80000000u;' % U(n & 14))
        if op == 'fabs':
            return self.fpu(mode, 'pr', '%s &= 0x7FFFFFFFu;' % U(n), '%s &= 0x7FFFFFFFu;' % U(n & 14))
        if op == 'fsqrt':
            return self.fpu(mode, 'pr', '%s = sqrtf(%s);' % (F(n), F(n)), 'sh4_setdr(c, %d, sqrt(sh4_getdr(c, %d)));' % (n & 14, n & 14))
        if op == 'fsrra':
            return '%s = 1.0f / sqrtf(%s);' % (F(n), F(n))
        if op == 'fldi0':
            return '%s = 0;' % U(n)
        if op == 'fldi1':
            return '%s = 0x3F800000u;' % U(n)
        if op == 'fmac':
            return '%s = %s * %s + %s;' % (F(n), F(0), F(m), F(n))
        if op == 'fcnvsd':
            return 'sh4_setdr(c, %d, (double)sh4_u2f(c->fpul));' % n
        if op == 'fcnvds':
            return 'c->fpul = sh4_f2u((float)sh4_getdr(c, %d));' % m
        if op == 'fipr':
            return 'sh4_fipr(c, %d, %d);' % (m, n)
        if op == 'ftrv':
            return 'sh4_ftrv(c, %d);' % n
        if op == 'fsca':
            return 'sh4_fsca(c, %d);' % n
        if op == 'frchg':
            return 'sh4_set_fpscr(c, c->fpscr ^ FPSCR_FR);'
        if op == 'fschg':
            return 'c->fpscr ^= FPSCR_SZ;'
        if i.word == 0x0000:
            # Hitachi's run-time library puts 0x0000 in delay slots (e.g. its C++ member-call thunk);
            # the SH7091 runs it as a no-op
            return '/* 0x0000: no-op */'
        return 'sh4_illegal(c, %s, 0x%04X);' % (h(a), i.word)

    def func(self, f, out):
        img = self.img
        name = self.rc.names.get(f.entry)
        out.append('void %s(sh4_t* c)%s\n{' % (fname(f.entry), '  /* %s */' % name if name else ''))
        out.append('    SH4_ENTER(%s);' % h(f.entry))
        first = len(out)
        order = sorted(a for a in f.insns if a in f.primary or a in f.labels)
        if order and order[0] != f.entry:
            # code below the entry belongs to this function too (shared tails, loops placed first):
            # execution must still start at the entry
            f.labels.add(f.entry)
            out.append('    goto L_%08X;' % f.entry)
        emitted_after = None
        for idx, a in enumerate(order):
            i = f.insns[a]
            if a in f.labels:
                out.append('L_%08X:' % a)
            if a in f.slot and a not in f.primary and a not in f.labels:
                continue
            if a not in f.primary:
                # label on a delay slot reached only as a branch target: run it as a normal instruction
                code = self.insn(f, a, i)
                out.append('    %s' % code if code else '    ;')
                nxt = a + 2
                out.append('    goto L_%08X;' % nxt)
                f.labels.add(nxt)
                continue
            if i.delay:
                s = f.insns[a + 2]
                if s.delay or s.kind:
                    slot = 'sh4_illegal_slot(c, %s);' % h(a + 2)
                else:
                    slot = self.insn(f, a + 2, s)
                out.append('    ' + self.branch(f, a, i, slot))
            elif i.kind == 'cbranch':
                t = i.target
                if t in f.labels:
                    out.append('    if (%sc->t) { %sgoto L_%08X; }' % ('!' if i.op == 'bf' else '', self.poll(t, a), t))
                else:
                    out.append('    if (%sc->t) { %s }' % ('!' if i.op == 'bf' else '', self.tail(t)))
            elif i.kind == 'trap':
                out.append('    ' + self.insn(f, a, i))
            else:
                code = self.insn(f, a, i)
                if code:
                    out.append('    ' + code)
            last = a + 2 if i.delay else a
            if last in f.fall:
                out.append('    goto L_%08X;' % f.fall[last])
        if f.errors:
            out.append('    sh4_bad_code(c, %s);  /* %s */' % (h(f.entry), '; '.join(f.errors[:3])))
        for k in range(first, len(out)):
            out[k] = out[k].replace(' return;', ' SH4_RETURN;')
        out.append('    SH4_LEAVE();\n}\n')

    def branch(self, f, a, i, slot):
        op = i.op
        if op in ('bt/s', 'bf/s'):
            t = i.target
            cond = 'c->t' if op == 'bt/s' else '!c->t'
            jump = '{ %sgoto L_%08X; }' % (self.poll(t, a), t) if t in f.labels else '{ %s }' % self.tail(t)
            return '{ uint32_t k_ = %s; %s if (k_) %s }' % (cond, slot, jump)
        if op == 'bra':
            t = i.target
            return '%s %s' % (slot, '%sgoto L_%08X;' % (self.poll(t, a), t) if t in f.labels else self.tail(t))
        if op == 'bsr':
            return 'c->pr = %s; %s %s' % (h(a + 4), slot, self.call(i.target))
        if op == 'jsr':
            t = f.consts.get(a)
            if t is not None:
                return 'c->pr = %s; %s %s' % (h(a + 4), slot, self.call(t))
            return '{ uint32_t j_ = c->r[%d]; c->pr = %s; %s sh4_dispatch(c, j_); }' % (i.m, h(a + 4), slot)
        if op == 'bsrf':
            return '{ uint32_t j_ = c->r[%d] + %s; c->pr = %s; %s sh4_dispatch(c, j_); }' % (i.m, h(a + 4), h(a + 4), slot)
        if op in ('jmp', 'braf'):
            t = f.consts.get(a)
            if t is not None:
                return '%s %s' % (slot, self.tail(t))
            tgt = 'c->r[%d]' % i.m if op == 'jmp' else 'c->r[%d] + %s' % (i.m, h(a + 4))
            if a in f.tables:
                cases = ' '.join('case %s: goto L_%08X;' % (h(t), t) for t in sorted(set(f.tables[a])))
                return '{ uint32_t j_ = %s; %s switch (j_) { %s default: sh4_dispatch(c, j_); return; } }' % (tgt, slot, cases)
            return '{ uint32_t j_ = %s; %s sh4_dispatch(c, j_); return; }' % (tgt, slot)
        if op == 'rts':
            return '%s return;' % slot
        if op == 'rte':
            return '%s sh4_rte(c); return;' % slot
        return 'sh4_illegal(c, %s, 0x%04X);' % (h(a), i.word)


def read_addr_file(path):
    out = {}
    for line in open(path, encoding='utf-8', errors='replace'):
        p = line.split()
        if not p or p[0].startswith('#'):
            continue
        try:
            a = int(p[0], 16)
        except ValueError:
            continue
        out[a] = p[1] if len(p) > 1 else None
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('bin')
    ap.add_argument('out')
    ap.add_argument('--base', default='0x8C010000')
    ap.add_argument('--entry', action='append', default=[])
    ap.add_argument('--names', action='append', default=[])
    ap.add_argument('--seeds', action='append', default=[])
    ap.add_argument('--replace')
    ap.add_argument('--per-file', type=int, default=300)
    ap.add_argument('--no-ptr-scan', action='store_true')
    ap.add_argument('--emit-replaced', action='store_true', help='still generate f_ADDR code of replaced functions (for patches)')
    a = ap.parse_args()
    base = int(a.base, 0)
    img = Image(open(a.bin, 'rb').read(), base)
    names = {}
    for p in a.names:
        names.update({k: v for k, v in read_addr_file(p).items() if v})
    replace = read_addr_file(a.replace) if a.replace else {}
    rc = Recomp(img, names, replace)
    rc.emit_replaced = a.emit_replaced
    rc.entries.update(int(e, 0) for e in (a.entry or [hex(base)]))
    for k in names:
        if img.ok(k) and not k & 1:
            rc.entries.add(k)
    for p in a.seeds:
        rc.entries.update(k for k in read_addr_file(p) if img.ok(k) and not k & 1)
    if not a.no_ptr_scan:
        # aligned words pointing at a plausible function start: right after an rts + delay slot
        # (optionally one nop of padding), or at a typical prologue
        for off in range(0, len(img.data) - 3, 4):
            v = struct.unpack_from('<I', img.data, off)[0]
            if not img.ok(v) or v & 1 or v in rc.entries or not rc.plausible_code(v):
                continue
            after_rts = img.ok(v - 4) and img.u16(v - 4) == 0x000B or                 img.ok(v - 6) and img.u16(v - 2) == 0x0009 and img.u16(v - 6) == 0x000B
            i0 = img.insn(v)
            prologue = i0.op in ('mov.l_pre', 'sts.l', 'add_imm', 'fmov_pre') and i0.n == 15
            if after_rts or prologue:
                rc.entries.add(v)
                rc.ptr_seeds += 1
    rc.run()
    os.makedirs(a.out, exist_ok=True)
    g = Gen(rc)
    funcs = sorted(rc.funcs)
    with open(os.path.join(a.out, 'sh4_funcs.h'), 'w', newline='\n') as fh:
        fh.write('/* generated by recompsh4.py - do not edit */\n#pragma once\n#include "sh4rt.h"\n')
        for e in funcs:
            fh.write('void %s(sh4_t* c);\n' % fname(e))
        for e, cn in sorted(replace.items()):
            fh.write('void %s(sh4_t* c);  /* replaces %08X */\n' % (cn, e))
    with open(os.path.join(a.out, 'sh4_table.c'), 'w', newline='\n') as fh:
        fh.write('/* generated by recompsh4.py - do not edit */\n#include "sh4_funcs.h"\n')
        allf = sorted([(e, fname(e)) for e in funcs if e not in replace] + [(e, cn) for e, cn in replace.items()])
        fh.write('const sh4_func_entry sh4_func_table[] = {\n')
        for e, cn in allf:
            fh.write('    { %s, %s },\n' % (h(e), cn))
        fh.write('};\nconst unsigned sh4_func_count = %d;\n' % len(allf))
    nfile = 0
    for k in range(0, len(funcs), a.per_file):
        out = ['/* generated by recompsh4.py - do not edit */', '#include "sh4_funcs.h"', '#include <math.h>', '']
        for e in funcs[k:k + a.per_file]:
            g.func(rc.funcs[e], out)
        with open(os.path.join(a.out, 'sh4_code_%03d.c' % nfile), 'w', newline='\n') as fh:
            fh.write('\n'.join(out) + '\n')
        nfile += 1
    nins = sum(len(f.primary) for f in rc.funcs.values())
    with open(os.path.join(a.out, 'recomp_report.txt'), 'w') as fr:
        fr.write('%d functions, %d instructions, %d jump tables, %d unresolved indirect jumps, %d files\n' %
                 (len(funcs), nins, rc.jump_tables, len(rc.unresolved), nfile))
        for e in funcs:
            f = rc.funcs[e]
            if f.errors:
                fr.write('ERR %08X %s: %s\n' % (e, names.get(e, ''), '; '.join(f.errors[:3])))
        for e, a2, t in rc.unresolved:
            fr.write('UNRESOLVED in %08X at %08X: %s\n' % (e, a2, t))
    print('%d functions, %d instructions, %d jump tables, %d unresolved indirect jumps -> %s' %
          (len(funcs), nins, rc.jump_tables, len(rc.unresolved), a.out))


if __name__ == '__main__':
    main()
