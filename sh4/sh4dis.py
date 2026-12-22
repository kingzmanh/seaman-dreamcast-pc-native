#!/usr/bin/env python3
"""sh4dis.py - Hitachi SH-4 (Dreamcast SH7091) instruction decoder and disassembler.

decode(word, pc) -> Insn with:
  op      canonical operation name (e.g. 'mov.l_pcrel', 'bsr', 'fadd')
  text    readable disassembly
  n, m, imm, disp   fields as decoded (disp already scaled; imm sign-extended where the ISA does)
  target  branch target or PC-relative address (or None)
  kind    '' | 'branch' | 'cbranch' | 'call' | 'jump' | 'ret' | 'rte' | 'trap'
  delay   True when the instruction has a delay slot
  size    data size of a PC-relative load (2 or 4), else 0

FPU instructions decode the same way whatever FPSCR.PR/SZ is; the recompiler picks the meaning.

CLI: sh4dis.py FILE [load_addr=0x8C010000] [start] [count]
"""
import struct
import sys

CTRL = {0: 'sr', 1: 'gbr', 2: 'vbr', 3: 'ssr', 4: 'spc'}
SYSR = {0: 'mach', 1: 'macl', 2: 'pr', 5: 'fpul', 6: 'fpscr'}


class Insn:
    __slots__ = ('word', 'pc', 'op', 'text', 'n', 'm', 'imm', 'disp', 'target', 'kind', 'delay', 'size')

    def __init__(self, word, pc, op, text, n=None, m=None, imm=None, disp=None, target=None,
                 kind='', delay=False, size=0):
        self.word, self.pc, self.op, self.text = word, pc, op, text
        self.n, self.m, self.imm, self.disp, self.target = n, m, imm, disp, target
        self.kind, self.delay, self.size = kind, delay, size

    def __repr__(self):
        return '%08X: %04X  %s' % (self.pc, self.word, self.text)


def s8(v):
    return v - 0x100 if v & 0x80 else v


def s12(v):
    return v - 0x1000 if v & 0x800 else v


def decode(w, pc):
    hi = w >> 12
    n = (w >> 8) & 15
    m = (w >> 4) & 15
    lo = w & 15
    lo8 = w & 0xFF
    I = lambda op, text, **k: Insn(w, pc, op, text, **k)

    if hi == 0:
        if lo == 2:
            if m < 5:
                return I('stc', 'stc %s,r%d' % (CTRL[m], n), n=n, imm=m)
            if m & 8:
                return I('stc_bank', 'stc r%d_bank,r%d' % (m & 7, n), n=n, m=m & 7)
        if lo == 3:
            if m == 0:
                return I('bsrf', 'bsrf r%d' % n, m=n, kind='call', delay=True)
            if m == 2:
                return I('braf', 'braf r%d' % n, m=n, kind='jump', delay=True)
            if m == 8:
                return I('pref', 'pref @r%d' % n, n=n)
            if m == 9:
                return I('ocbi', 'ocbi @r%d' % n, n=n)
            if m == 10:
                return I('ocbp', 'ocbp @r%d' % n, n=n)
            if m == 11:
                return I('ocbwb', 'ocbwb @r%d' % n, n=n)
            if m == 12:
                return I('movca.l', 'movca.l r0,@r%d' % n, n=n)
        if lo in (4, 5, 6):
            sz = 'bwl'[lo - 4]
            return I('mov.%s_st_r0' % sz, 'mov.%s r%d,@(r0,r%d)' % (sz, m, n), n=n, m=m)
        if lo == 7:
            return I('mul.l', 'mul.l r%d,r%d' % (m, n), n=n, m=m)
        if lo == 8 and n == 0:
            t = {0: 'clrt', 1: 'sett', 2: 'clrmac', 3: 'ldtlb', 4: 'clrs', 5: 'sets'}.get(m)
            if t:
                return I(t, t)
        if lo == 9:
            if n == 0 and m == 0:
                return I('nop', 'nop')
            if n == 0 and m == 1:
                return I('div0u', 'div0u')
            if m == 2:
                return I('movt', 'movt r%d' % n, n=n)
        if lo == 10:
            if m in SYSR:
                return I('sts', 'sts %s,r%d' % (SYSR[m], n), n=n, imm=m)
            if m == 3:
                return I('stc', 'stc sgr,r%d' % n, n=n, imm=6)
            if m == 15:
                return I('stc', 'stc dbr,r%d' % n, n=n, imm=7)
        if lo == 11 and n == 0:
            if m == 0:
                return I('rts', 'rts', kind='ret', delay=True)
            if m == 1:
                return I('sleep', 'sleep')
            if m == 2:
                return I('rte', 'rte', kind='rte', delay=True)
        if lo in (12, 13, 14):
            sz = 'bwl'[lo - 12]
            return I('mov.%s_ld_r0' % sz, 'mov.%s @(r0,r%d),r%d' % (sz, m, n), n=n, m=m)
        if lo == 15:
            return I('mac.l', 'mac.l @r%d+,@r%d+' % (m, n), n=n, m=m)
        return I('illegal', '.word 0x%04X' % w)

    if hi == 1:
        d = lo * 4
        return I('mov.l_st_disp', 'mov.l r%d,@(%d,r%d)' % (m, d, n), n=n, m=m, disp=d)

    if hi == 2:
        t = {0: ('mov.b_st', 'mov.b r%d,@r%d'), 1: ('mov.w_st', 'mov.w r%d,@r%d'), 2: ('mov.l_st', 'mov.l r%d,@r%d'),
             4: ('mov.b_pre', 'mov.b r%d,@-r%d'), 5: ('mov.w_pre', 'mov.w r%d,@-r%d'), 6: ('mov.l_pre', 'mov.l r%d,@-r%d'),
             7: ('div0s', 'div0s r%d,r%d'), 8: ('tst', 'tst r%d,r%d'), 9: ('and', 'and r%d,r%d'), 10: ('xor', 'xor r%d,r%d'),
             11: ('or', 'or r%d,r%d'), 12: ('cmp/str', 'cmp/str r%d,r%d'), 13: ('xtrct', 'xtrct r%d,r%d'),
             14: ('mulu.w', 'mulu.w r%d,r%d'), 15: ('muls.w', 'muls.w r%d,r%d')}.get(lo)
        if t:
            return I(t[0], t[1] % (m, n), n=n, m=m)
        return I('illegal', '.word 0x%04X' % w)

    if hi == 3:
        t = {0: 'cmp/eq', 2: 'cmp/hs', 3: 'cmp/ge', 4: 'div1', 5: 'dmulu.l', 6: 'cmp/hi', 7: 'cmp/gt', 8: 'sub',
             10: 'subc', 11: 'subv', 12: 'add', 13: 'dmuls.l', 14: 'addc', 15: 'addv'}.get(lo)
        if t:
            return I(t, '%s r%d,r%d' % (t, m, n), n=n, m=m)
        return I('illegal', '.word 0x%04X' % w)

    if hi == 4:
        k = (m << 4) | lo
        one = {0x00: 'shll', 0x10: 'dt', 0x20: 'shal', 0x01: 'shlr', 0x11: 'cmp/pz', 0x21: 'shar',
               0x04: 'rotl', 0x24: 'rotcl', 0x05: 'rotr', 0x25: 'rotcr', 0x15: 'cmp/pl',
               0x08: 'shll2', 0x18: 'shll8', 0x28: 'shll16', 0x09: 'shlr2', 0x19: 'shlr8', 0x29: 'shlr16'}
        if k in one:
            return I(one[k], '%s r%d' % (one[k], n), n=n)
        if lo == 2:
            if m in SYSR:
                return I('sts.l', 'sts.l %s,@-r%d' % (SYSR[m], n), n=n, imm=m)
            if m == 3:
                return I('stc.l', 'stc.l sgr,@-r%d' % n, n=n, imm=6)
            if m == 15:
                return I('stc.l', 'stc.l dbr,@-r%d' % n, n=n, imm=7)
        if lo == 3:
            if m < 5:
                return I('stc.l', 'stc.l %s,@-r%d' % (CTRL[m], n), n=n, imm=m)
            if m & 8:
                return I('stc.l_bank', 'stc.l r%d_bank,@-r%d' % (m & 7, n), n=n, m=m & 7)
        if lo == 6:
            if m in SYSR:
                return I('lds.l', 'lds.l @r%d+,%s' % (n, SYSR[m]), m=n, imm=m)
            if m == 15:
                return I('ldc.l', 'ldc.l @r%d+,dbr' % n, m=n, imm=7)
        if lo == 7:
            if m < 5:
                return I('ldc.l', 'ldc.l @r%d+,%s' % (n, CTRL[m]), m=n, imm=m)
            if m & 8:
                return I('ldc.l_bank', 'ldc.l @r%d+,r%d_bank' % (n, m & 7), m=n, n=m & 7)
        if lo == 10:
            if m in SYSR:
                return I('lds', 'lds r%d,%s' % (n, SYSR[m]), m=n, imm=m)
            if m == 15:
                return I('ldc', 'ldc r%d,dbr' % n, m=n, imm=7)
        if lo == 11:
            if m == 0:
                return I('jsr', 'jsr @r%d' % n, m=n, kind='call', delay=True)
            if m == 1:
                return I('tas.b', 'tas.b @r%d' % n, n=n)
            if m == 2:
                return I('jmp', 'jmp @r%d' % n, m=n, kind='jump', delay=True)
        if lo == 12:
            return I('shad', 'shad r%d,r%d' % (m, n), n=n, m=m)
        if lo == 13:
            return I('shld', 'shld r%d,r%d' % (m, n), n=n, m=m)
        if lo == 14:
            if m < 5:
                return I('ldc', 'ldc r%d,%s' % (n, CTRL[m]), m=n, imm=m)
            if m & 8:
                return I('ldc_bank', 'ldc r%d,r%d_bank' % (n, m & 7), m=n, n=m & 7)
        if lo == 15:
            return I('mac.w', 'mac.w @r%d+,@r%d+' % (m, n), n=n, m=m)
        return I('illegal', '.word 0x%04X' % w)

    if hi == 5:
        d = lo * 4
        return I('mov.l_ld_disp', 'mov.l @(%d,r%d),r%d' % (d, m, n), n=n, m=m, disp=d)

    if hi == 6:
        t = ['mov.b_ld', 'mov.w_ld', 'mov.l_ld', 'mov', 'mov.b_post', 'mov.w_post', 'mov.l_post', 'not',
             'swap.b', 'swap.w', 'negc', 'neg', 'extu.b', 'extu.w', 'exts.b', 'exts.w'][lo]
        fmt = {0: 'mov.b @r%d,r%d', 1: 'mov.w @r%d,r%d', 2: 'mov.l @r%d,r%d', 4: 'mov.b @r%d+,r%d',
               5: 'mov.w @r%d+,r%d', 6: 'mov.l @r%d+,r%d'}.get(lo, t + ' r%d,r%d')
        return I(t, fmt % (m, n), n=n, m=m)

    if hi == 7:
        i = s8(lo8)
        return I('add_imm', 'add #%d,r%d' % (i, n), n=n, imm=i)

    if hi == 8:
        if n == 0:
            return I('mov.b_st_disp_r0', 'mov.b r0,@(%d,r%d)' % (lo, m), n=m, disp=lo)
        if n == 1:
            return I('mov.w_st_disp_r0', 'mov.w r0,@(%d,r%d)' % (lo * 2, m), n=m, disp=lo * 2)
        if n == 4:
            return I('mov.b_ld_disp_r0', 'mov.b @(%d,r%d),r0' % (lo, m), m=m, disp=lo)
        if n == 5:
            return I('mov.w_ld_disp_r0', 'mov.w @(%d,r%d),r0' % (lo * 2, m), m=m, disp=lo * 2)
        if n == 8:
            i = s8(lo8)
            return I('cmp/eq_imm', 'cmp/eq #%d,r0' % i, imm=i)
        if n in (9, 11, 13, 15):
            t = {9: 'bt', 11: 'bf', 13: 'bt/s', 15: 'bf/s'}[n]
            tg = (pc + 4 + s8(lo8) * 2) & 0xFFFFFFFF
            return I(t, '%s 0x%08X' % (t, tg), target=tg, kind='cbranch', delay=n in (13, 15))
        return I('illegal', '.word 0x%04X' % w)

    if hi == 9:
        tg = (pc + 4 + lo8 * 2) & 0xFFFFFFFF
        return I('mov.w_pcrel', 'mov.w @(0x%08X),r%d' % (tg, n), n=n, target=tg, size=2)

    if hi in (10, 11):
        tg = (pc + 4 + s12(w & 0xFFF) * 2) & 0xFFFFFFFF
        if hi == 10:
            return I('bra', 'bra 0x%08X' % tg, target=tg, kind='branch', delay=True)
        return I('bsr', 'bsr 0x%08X' % tg, target=tg, kind='call', delay=True)

    if hi == 12:
        if n == 0:
            return I('mov.b_st_gbr', 'mov.b r0,@(%d,gbr)' % lo8, disp=lo8)
        if n == 1:
            return I('mov.w_st_gbr', 'mov.w r0,@(%d,gbr)' % (lo8 * 2), disp=lo8 * 2)
        if n == 2:
            return I('mov.l_st_gbr', 'mov.l r0,@(%d,gbr)' % (lo8 * 4), disp=lo8 * 4)
        if n == 3:
            return I('trapa', 'trapa #%d' % lo8, imm=lo8, kind='trap')
        if n == 4:
            return I('mov.b_ld_gbr', 'mov.b @(%d,gbr),r0' % lo8, disp=lo8)
        if n == 5:
            return I('mov.w_ld_gbr', 'mov.w @(%d,gbr),r0' % (lo8 * 2), disp=lo8 * 2)
        if n == 6:
            return I('mov.l_ld_gbr', 'mov.l @(%d,gbr),r0' % (lo8 * 4), disp=lo8 * 4)
        if n == 7:
            tg = ((pc + 4) & ~3) + lo8 * 4
            return I('mova', 'mova @(0x%08X),r0' % tg, target=tg & 0xFFFFFFFF)
        t = {8: 'tst_imm', 9: 'and_imm', 10: 'xor_imm', 11: 'or_imm',
             12: 'tst.b_gbr', 13: 'and.b_gbr', 14: 'xor.b_gbr', 15: 'or.b_gbr'}[n]
        txt = ('%s #%d,r0' if n < 12 else '%s #%d,@(r0,gbr)') % (t.split('_')[0], lo8)
        return I(t, txt, imm=lo8)

    if hi == 13:
        tg = ((pc + 4) & ~3) + lo8 * 4
        return I('mov.l_pcrel', 'mov.l @(0x%08X),r%d' % (tg & 0xFFFFFFFF, n), n=n, target=tg & 0xFFFFFFFF, size=4)

    if hi == 14:
        i = s8(lo8)
        return I('mov_imm', 'mov #%d,r%d' % (i, n), n=n, imm=i)

    # hi == 15: FPU
    t = {0: 'fadd', 1: 'fsub', 2: 'fmul', 3: 'fdiv', 4: 'fcmp/eq', 5: 'fcmp/gt'}.get(lo)
    if t:
        return I(t, '%s fr%d,fr%d' % (t, m, n), n=n, m=m)
    if lo == 6:
        return I('fmov_ld_r0', 'fmov.s @(r0,r%d),fr%d' % (m, n), n=n, m=m)
    if lo == 7:
        return I('fmov_st_r0', 'fmov.s fr%d,@(r0,r%d)' % (m, n), n=n, m=m)
    if lo == 8:
        return I('fmov_ld', 'fmov.s @r%d,fr%d' % (m, n), n=n, m=m)
    if lo == 9:
        return I('fmov_post', 'fmov.s @r%d+,fr%d' % (m, n), n=n, m=m)
    if lo == 10:
        return I('fmov_st', 'fmov.s fr%d,@r%d' % (m, n), n=n, m=m)
    if lo == 11:
        return I('fmov_pre', 'fmov.s fr%d,@-r%d' % (m, n), n=n, m=m)
    if lo == 12:
        return I('fmov', 'fmov fr%d,fr%d' % (m, n), n=n, m=m)
    if lo == 14:
        return I('fmac', 'fmac fr0,fr%d,fr%d' % (m, n), n=n, m=m)
    if lo == 13:
        one = {0: 'fsts', 2: 'float', 4: 'fneg', 5: 'fabs', 6: 'fsqrt', 7: 'fsrra', 8: 'fldi0', 9: 'fldi1'}
        if m in one:
            t = one[m]
            txt = {'fsts': 'fsts fpul,fr%d', 'float': 'float fpul,fr%d'}.get(t, t + ' fr%d') % n
            return I(t, txt, n=n)
        if m == 1:
            return I('flds', 'flds fr%d,fpul' % n, m=n)
        if m == 3:
            return I('ftrc', 'ftrc fr%d,fpul' % n, m=n)
        if m == 10 and not n & 1:
            return I('fcnvsd', 'fcnvsd fpul,dr%d' % n, n=n)
        if m == 11 and not n & 1:
            return I('fcnvds', 'fcnvds dr%d,fpul' % n, m=n)
        if m == 14:
            return I('fipr', 'fipr fv%d,fv%d' % ((n & 3) * 4, (n >> 2) * 4), n=(n >> 2) * 4, m=(n & 3) * 4)
        if m == 15:
            if n & 3 == 1:
                return I('ftrv', 'ftrv xmtrx,fv%d' % ((n >> 2) * 4), n=(n >> 2) * 4)
            if not n & 1:
                return I('fsca', 'fsca fpul,dr%d' % n, n=n)
            if n == 3:
                return I('fschg', 'fschg')
            if n == 11:
                return I('frchg', 'frchg')
    return I('illegal', '.word 0x%04X' % w)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    data = open(sys.argv[1], 'rb').read()
    base = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x8C010000
    start = int(sys.argv[3], 0) if len(sys.argv) > 3 else base
    count = int(sys.argv[4], 0) if len(sys.argv) > 4 else 64
    pc = start
    for _ in range(count):
        off = pc - base
        if off < 0 or off + 2 > len(data):
            break
        w = struct.unpack_from('<H', data, off)[0]
        ins = decode(w, pc)
        extra = ''
        if ins.size and ins.target is not None and 0 <= ins.target - base < len(data) - ins.size + 1:
            v = struct.unpack_from('<I' if ins.size == 4 else '<h', data, ins.target - base)[0]
            extra = '    ; =0x%X' % (v & 0xFFFFFFFF)
        print('%r%s' % (ins, extra))
        pc += 2


if __name__ == '__main__':
    main()
