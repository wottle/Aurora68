#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# lisa-app-png.py - what tools/lisa/lisa-app.sh does with the Lisa's screens (the PBMs lisarun saves):
#
#   lisa-app-png.py IN.pbm OUT.png                    the screen as a picture (black on white, as the Lisa shows it)
#   lisa-app-png.py --diff A.pbm B.pbm [X0 Y0 X1 Y1]  how many pixels differ (inside the region, if one is given)
import os
import struct
import sys
import zlib

sys.dont_write_bytecode = True


def read_pbm(path):
    data = open(path, 'rb').read()
    if not data.startswith(b'P4'):
        raise SystemExit('%s is not a P4 PBM' % path)
    parts, pos = [], 2
    while len(parts) < 2:
        while data[pos:pos + 1].isspace():
            pos += 1
        start = pos
        while not data[pos:pos + 1].isspace():
            pos += 1
        parts.append(int(data[start:pos]))
    pos += 1                                    # the one white space after the height
    w, h = parts
    stride = (w + 7) // 8
    return w, h, [data[pos + stride * y:pos + stride * (y + 1)] for y in range(h)]


def pixel(rows, x, y):
    return (rows[y][x >> 3] >> (7 - (x & 7))) & 1


def to_png(src, dst):
    w, h, rows = read_pbm(src)
    raw = b''.join(b'\0' + bytes(0 if pixel(rows, x, y) else 255 for x in range(w)) for y in range(h))

    def chunk(kind, body):
        crc = zlib.crc32(kind + body) & 0xffffffff
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', crc)
    png = (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 0, 0, 0, 0)) +
           chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))
    open(dst, 'wb').write(png)


def diff(a, b, region):
    wa, ha, ra = read_pbm(a)
    wb, hb, rb = read_pbm(b)
    if (wa, ha) != (wb, hb):
        return wa * ha
    x0, y0, x1, y1 = region or (0, 0, wa, ha)
    return sum(1 for y in range(max(y0, 0), min(y1, ha)) for x in range(max(x0, 0), min(x1, wa))
               if pixel(ra, x, y) != pixel(rb, x, y))


def main(argv):
    if len(argv) >= 4 and argv[1] == '--diff':
        region = tuple(int(v) for v in argv[4:8]) if len(argv) >= 8 else None
        print(diff(argv[2], argv[3], region))
        return 0
    if len(argv) == 3:
        to_png(argv[1], argv[2])
        return 0
    sys.stderr.write(__doc__ if False else open(os.path.abspath(__file__)).read().split('\n\n')[0] + '\n')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
