#!/usr/bin/env python3
"""gdiextract.py - extract the files of a Dreamcast GD-ROM image (.gdi + raw tracks).

Usage: gdiextract.py DISC.gdi OUTDIR

Writes OUTDIR/IP.BIN (the 16 boot sectors of the high-density area), every ISO9660 file of the
last data track, and OUTDIR/_disc.txt (IP.BIN fields + file list with LBA and size).
Raw 2352-byte sectors (mode 1: user data at +16) and cooked 2048-byte tracks are both handled.
Files on a GD-ROM may point into the low-density tracks or earlier high-density tracks, so the
reader maps any absolute LBA onto the track that holds it.
"""
import os
import shlex
import struct
import sys


class Track:
    def __init__(self, num, lba, ttype, ssize, path):
        self.num, self.lba, self.type, self.ssize, self.path = num, lba, ttype, ssize, path
        self.count = os.path.getsize(path) // ssize
        self.f = open(path, 'rb')

    def read(self, lba, n=1):
        out = bytearray()
        for i in range(n):
            rel = lba + i - self.lba
            self.f.seek(rel * self.ssize)
            raw = self.f.read(self.ssize)
            if self.ssize == 2352:
                mode = raw[15] if len(raw) > 15 else 1
                off = 24 if mode == 2 else 16
                out += raw[off:off + 2048]
            else:
                out += raw[:2048]
        return bytes(out)


class Disc:
    def __init__(self, gdi):
        base = os.path.dirname(os.path.abspath(gdi))
        lines = [l for l in open(gdi, encoding='utf-8', errors='replace').read().splitlines() if l.strip()]
        self.tracks = []
        for l in lines[1:]:
            p = shlex.split(l, posix=True)
            self.tracks.append(Track(int(p[0]), int(p[1]), int(p[2]), int(p[3]), os.path.join(base, p[4])))
        self.data = [t for t in self.tracks if t.type == 4]

    def track_for(self, lba):
        for t in sorted(self.tracks, key=lambda t: t.lba, reverse=True):
            if t.lba <= lba < t.lba + t.count:
                return t
        raise ValueError('LBA %d outside every track' % lba)

    def read(self, lba, n=1):
        out = bytearray()
        for i in range(n):
            out += self.track_for(lba + i).read(lba + i)
        return bytes(out)


def ip_fields(ip):
    f = lambda a, b: ip[a:b].decode('ascii', 'replace').rstrip()
    return [('hardware', f(0x00, 0x10)), ('maker', f(0x10, 0x20)), ('device', f(0x20, 0x30)),
            ('area', f(0x30, 0x38)), ('peripherals', f(0x38, 0x40)), ('product', f(0x40, 0x4A)),
            ('version', f(0x4A, 0x50)), ('date', f(0x50, 0x60)), ('boot file', f(0x60, 0x70)),
            ('company', f(0x70, 0x80)), ('title', f(0x80, 0x100))]


def walk(disc, lba, size, path, out, listing):
    data = disc.read(lba, (size + 2047) // 2048)
    pos = 0
    while pos < size:
        ln = data[pos]
        if ln == 0:                       # records never cross a sector: skip to the next one
            pos = (pos // 2048 + 1) * 2048
            continue
        rec = data[pos:pos + ln]
        elba, esize, flags, nlen = struct.unpack_from('<I', rec, 2)[0], struct.unpack_from('<I', rec, 10)[0], rec[25], rec[32]
        name = rec[33:33 + nlen]
        pos += ln
        if name in (b'\x00', b'\x01'):
            continue
        name = name.decode('ascii', 'replace').split(';')[0]
        rel = path + '/' + name if path else name
        if flags & 2:
            os.makedirs(os.path.join(out, rel), exist_ok=True)
            walk(disc, elba, esize, rel, out, listing)
        else:
            dst = os.path.join(out, rel)
            with open(dst, 'wb') as fo:
                left, cur = esize, elba
                while left > 0:
                    n = min(left, 2048 * 256)
                    fo.write(disc.read(cur, (n + 2047) // 2048)[:n])
                    cur += (n + 2047) // 2048
                    left -= n
            listing.append((rel, elba, esize))


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    disc, out = Disc(sys.argv[1]), sys.argv[2]
    os.makedirs(out, exist_ok=True)
    hd = [t for t in disc.data if t.lba >= 45000] or disc.data
    first, last = hd[0], disc.data[-1]
    ip = disc.read(first.lba, 16)
    open(os.path.join(out, 'IP.BIN'), 'wb').write(ip)
    pvd = None
    for t in [last] + hd + disc.data:     # the PVD is 16 sectors into the high-density area
        cand = disc.read(t.lba + 16)
        if cand[1:6] == b'CD001':
            pvd = cand
            break
    if pvd is None:
        sys.exit('no ISO9660 volume descriptor found')
    root = pvd[156:156 + 34]
    listing = []
    walk(disc, struct.unpack_from('<I', root, 2)[0], struct.unpack_from('<I', root, 10)[0], '', out, listing)
    with open(os.path.join(out, '_disc.txt'), 'w', encoding='utf-8') as f:
        for k, v in ip_fields(ip):
            f.write('%-12s %s\n' % (k + ':', v))
        f.write('\n%-40s %8s %12s\n' % ('file', 'lba', 'size'))
        for rel, lba, size in sorted(listing):
            f.write('%-40s %8d %12d\n' % (rel, lba, size))
    print('%d files -> %s' % (len(listing), out))
    for k, v in ip_fields(ip):
        print('%-12s %s' % (k + ':', v))


if __name__ == '__main__':
    main()
