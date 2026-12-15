#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
#
# fujinet-screen.py - looks at the screens tools/lisa/fujinet-check.sh saves (PBM, as lisarun's script writes
# them), against reference crops (PBM too, in tools/lisa/fujinet-check/).
#
# Backstory (15 December 2026): the check has to tell from a picture whether LisaFuji's three tests said PASS and
# whether Lisa Store has a catalog. The programs draw their text in the Lisa's own fonts at places that do not
# change from run to run, so a crop of a passing screen is the answer to look for; a little room is allowed
# around the place where it was found.
#
#   fujinet-screen.py crop SCREEN X Y W H OUT     the ink inside the box, trimmed to it, to OUT (plain PBM, P1)
#   fujinet-screen.py find SCREEN REF X Y W H     exit 0 if REF lies wholly inside the box (its top left corner
#                                                 anywhere it fits), 1 if not; says where
#   fujinet-screen.py ink SCREEN X Y W H          the number of black pixels in the box
#   fujinet-screen.py png SCREEN OUT              a PNG of the screen (needs Pillow; says so if it is missing)
import sys


def read_pbm(path):
    """width, height and rows of 0/1 (1 black)"""
    with open(path, 'rb') as f:
        data = f.read()
    words, at = [], 0
    while len(words) < 3:
        while data[at:at + 1].isspace():
            at += 1
        if data[at:at + 1] == b'#':
            while data[at:at + 1] not in (b'\n', b''):
                at += 1
            continue
        start = at
        while not data[at:at + 1].isspace():
            at += 1
        words.append(data[start:at])
        if words[0] == b'P1' and len(words) == 3:
            break
    kind, w, h = words[0], int(words[1]), int(words[2])
    at += 1
    rows = []
    if kind == b'P4':
        stride = (w + 7) // 8
        for y in range(h):
            line = data[at + y * stride:at + (y + 1) * stride]
            rows.append([(line[x >> 3] >> (7 - (x & 7))) & 1 for x in range(w)])
    elif kind == b'P1':
        bits = [c - 48 for c in data[at:] if c in (48, 49)]
        rows = [bits[y * w:(y + 1) * w] for y in range(h)]
    else:
        raise ValueError('%s: not a PBM' % path)
    return w, h, rows


def box(rows, x, y, w, h):
    return [r[x:x + w] for r in rows[y:y + h]]


def trim(rows):
    ys = [i for i, r in enumerate(rows) if any(r)]
    if not ys:
        return []
    xs = [i for r in rows for i, b in enumerate(r) if b]
    left, right = min(xs), max(xs)
    return [r[left:right + 1] for r in rows[ys[0]:ys[-1] + 1]]


def main(argv):
    if len(argv) == 8 and argv[1] == 'crop':
        _, _, rows = read_pbm(argv[2])
        x, y, w, h = map(int, argv[3:7])
        part = trim(box(rows, x, y, w, h))
        if not part:
            sys.stderr.write('fujinet-screen.py: nothing drawn in that box\n')
            return 1
        with open(argv[7], 'w') as f:
            f.write('P1\n%d %d\n' % (len(part[0]), len(part)))
            for r in part:
                f.write(''.join(str(b) for b in r) + '\n')
        return 0
    if len(argv) == 8 and argv[1] == 'find':
        _, _, rows = read_pbm(argv[2])
        rw, rh, ref = read_pbm(argv[3])
        x, y, w, h = map(int, argv[4:8])
        want = [tuple(r) for r in ref]
        for top in range(y, y + h - rh + 1):
            for left in range(x, x + w - rw + 1):
                if all(tuple(rows[top + j][left:left + rw]) == want[j] for j in range(rh)):
                    print('%s at %d,%d' % (argv[3], left, top))
                    return 0
        print('%s: not on the screen in %d,%d %dx%d' % (argv[3], x, y, w, h))
        return 1
    if len(argv) == 7 and argv[1] == 'ink':
        _, _, rows = read_pbm(argv[2])
        x, y, w, h = map(int, argv[3:7])
        print(sum(sum(r) for r in box(rows, x, y, w, h)))
        return 0
    if len(argv) == 4 and argv[1] == 'png':
        try:
            from PIL import Image
        except ImportError:
            print('fujinet-screen.py: no Pillow here: no PNG of %s' % argv[2])
            return 0
        Image.open(argv[2]).save(argv[3])
        return 0
    sys.stderr.write('usage: fujinet-screen.py crop SCREEN X Y W H OUT | find SCREEN REF X Y W H | '
                     'ink SCREEN X Y W H | png SCREEN OUT\n')
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
